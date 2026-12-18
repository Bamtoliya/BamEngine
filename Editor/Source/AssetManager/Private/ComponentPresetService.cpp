#include "ComponentPresetService.h"

#include "RenderComponents.h"
#include "ColliderComponent.h"
#include "Collider2DComponent.h"
#include "TerrainComponent.h"

#include <archive/JsonArchive.h>
#include <glaze/json.hpp>
#include <reflection_archive/ReflectionArchiveAdapter.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <unordered_set>
#include <utility>

namespace Editor
{
    namespace
    {
        bool ReadBoolMeta(const reflection::Metadata& metadata, std::string_view key, bool fallback)
        {
            const auto* entry = metadata.Find(key);
            const auto* value = entry != nullptr ? std::get_if<bool>(entry) : nullptr;
            return value != nullptr ? *value : fallback;
        }

        bool IsExcludedComponentTypeName(std::string_view qualifiedName)
        {
            static constexpr std::string_view kExcludedTypes[] = {
                "Engine::IDComponent",
                "Engine::NameComponent",
                "Engine::FlagComponent",
                "Engine::HierarchyComponent",
                "Engine::TransformComponent",
                "Engine::WorldTransformComponent",
                "Engine::PrefabInstanceComponent",
                "Engine::ModelInstanceComponent",
                "Engine::ModelSourceComponent",
                "Engine::UIInteractionStateComponent"
            };

            for (const std::string_view excluded : kExcludedTypes)
            {
                if (qualifiedName == excluded)
                    return true;
            }
            return false;
        }

        std::wstring ToLowerAsciiWide(std::wstring_view text)
        {
            std::wstring lower;
            lower.reserve(text.size());
            for (const wchar_t ch : text)
            {
                if (ch >= L'A' && ch <= L'Z')
                    lower.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
                else
                    lower.push_back(ch);
            }
            return lower;
        }

        using JsonNode = archive::detail::ArchiveValue;

        bool ParseJsonObject(std::string_view json, JsonNode& outObject)
        {
            constexpr std::string_view kUtf8Bom{ "\xEF\xBB\xBF", 3 };
            if (json.starts_with(kUtf8Bom))
                json.remove_prefix(kUtf8Bom.size());

            std::string text(json);
            if (glz::validate_json(text))
                return false;

            JsonNode parsed;
            if (glz::read_json(parsed, text) || !parsed.is_object())
                return false;

            outObject = std::move(parsed);
            return true;
        }

        std::string FormatCompactJsonValue(const JsonNode& value)
        {
            std::string compact;
            if (glz::write_json(value, compact))
                return {};
            return compact;
        }

        std::string FormatArchiveError(const archive::ArchiveResult& result)
        {
            if (!result.Field.empty())
                return "Archive error at field '" + result.Field + "'";
            return "Archive serialization error";
        }

        ComponentPresetResult ValidateTarget(
            const entt::registry& world, entt::entity entity, const Engine::ComponentReflectionEntry& entry)
        {
            if (!Engine::ReflectionRegistry::IsCreated())
                return { EComponentPresetError::NotInitialized, "ReflectionRegistry is not initialized." };
            if (entity == entt::null || !world.valid(entity))
                return { EComponentPresetError::InvalidEntity, "Target entity is not valid." };
            if (!ComponentPresetService::IsComponentPresettable(entry))
                return { EComponentPresetError::ComponentNotPresettable, "Component type is excluded from presets." };
            if (!entry.Has(world, entity))
                return { EComponentPresetError::ComponentNotFound, "Target entity does not have this component." };
            return {};
        }

        void InvalidateComponentCachesIfNeeded(
            entt::registry& world, entt::entity entity, const Engine::ComponentReflectionEntry& entry)
        {
            if (entry.Type == std::type_index(typeid(Engine::CameraComponent)))
            {
                if (auto* camera = world.try_get<Engine::CameraComponent>(entity))
                    camera->InvalidateCache();
            }
            else if (entry.Type == std::type_index(typeid(Engine::LightComponent)))
            {
                if (auto* light = world.try_get<Engine::LightComponent>(entity))
                    light->InvalidateCache();
            }
            else if (entry.Type == std::type_index(typeid(Engine::ColliderComponent)))
            {
                if (auto* collider = world.try_get<Engine::ColliderComponent>(entity))
                    collider->MarkDirty();
            }
            else if (entry.Type == std::type_index(typeid(Engine::Collider2DComponent)))
            {
                if (auto* collider2D = world.try_get<Engine::Collider2DComponent>(entity))
                    collider2D->MarkDirty();
            }
            else if (entry.Type == std::type_index(typeid(Engine::TerrainComponent)))
            {
                if (auto* terrain = world.try_get<Engine::TerrainComponent>(entity))
                {
                    terrain->MarkHeightDirty();
                    terrain->MarkSplatDirty();
                    terrain->MarkAttributeDirty();
                    terrain->MarkWaterDirty();
                }
            }
        }
    }

    bool ComponentPresetService::IsComponentPresettable(const Engine::ComponentReflectionEntry& entry)
    {
        if (entry.ReflectionType == nullptr || entry.Has == nullptr || entry.View == nullptr ||
            entry.Edit == nullptr || entry.Copy == nullptr)
            return false;

        if (entry.ReflectionType->Properties.empty() && entry.ReflectionType->Bases.empty())
            return false;

        if (!ReadBoolMeta(entry.ReflectionType->Metadata, "Visible", true))
            return false;

        bool serializeEnabled = true;
        if (!archive_reflection::IsSerializationEnabled(
                entry.ReflectionType->Metadata, entry.ReflectionType->QualifiedName, serializeEnabled) || !serializeEnabled)
        {
            return false;
        }

        return !IsExcludedComponentTypeName(entry.ReflectionType->QualifiedName);
    }

    bool ComponentPresetService::IsPropertyPresettable(const reflection::PropertyInfo& property)
    {
        if (!property.CanWrite())
            return false;

        if (!ReadBoolMeta(property.Metadata, "Visible", true))
            return false;

        if (ReadBoolMeta(property.Metadata, "ReadOnly", false))
            return false;

        bool serializeEnabled = true;
        if (!archive_reflection::IsSerializationEnabled(property.Metadata, property.Name, serializeEnabled) || !serializeEnabled)
            return false;

        return true;
    }

    std::vector<std::string> ComponentPresetService::ListPresettableProperties(
        const Engine::ComponentReflectionEntry& entry)
    {
        std::vector<std::string> names;
        if (!Engine::ReflectionRegistry::IsCreated() || !IsComponentPresettable(entry))
            return names;

        const auto defaultView = entry.Default != nullptr ? entry.Default() : reflection::ObjectView{};
        if (!defaultView.IsValid())
        {
            for (const auto& property : entry.ReflectionType->Properties)
            {
                if (IsPropertyPresettable(property))
                    names.push_back(property.Name);
            }
            return names;
        }

        const auto& registry = Engine::ReflectionRegistry::Get().GetRegistry();
        static_cast<void>(archive_reflection::detail::VisitProperties(*entry.ReflectionType, defaultView, &registry,
            [&](const reflection::PropertyInfo& property, const reflection::ObjectView&) -> archive::ArchiveResult
            {
                if (IsPropertyPresettable(property))
                    names.push_back(property.Name);
                return {};
            }));
        return names;
    }

    std::filesystem::path ComponentPresetService::EnsurePresetExtension(const std::filesystem::path& path)
    {
        if (path.empty())
            return path;

        const std::wstring lowerName = ToLowerAsciiWide(path.filename().wstring());
        if (lowerName.ends_with(L".bampreset.json"))
            return path;

        std::filesystem::path normalized = path;
        if (lowerName.ends_with(L".json"))
            normalized.replace_extension();

        normalized += L".bampreset.json";
        return normalized;
    }

    ComponentPresetResult ComponentPresetService::CaptureFromComponent(
        const entt::registry& world, entt::entity entity, const Engine::ComponentReflectionEntry& entry,
        ComponentPresetAsset& outPreset, std::span<const std::string> includeFilter)
    {
        if (const auto valid = ValidateTarget(world, entity, entry); !valid)
            return valid;

        const reflection::ObjectView object = entry.View(world, entity);
        if (!object.IsValid())
            return { EComponentPresetError::ComponentNotFound, "Could not obtain component view." };

        std::unordered_set<std::string_view> filterSet;
        filterSet.reserve(includeFilter.size());
        for (const auto& name : includeFilter)
            filterSet.insert(name);

        const auto& reflectionRegistry = Engine::ReflectionRegistry::Get();
        const auto& registry = reflectionRegistry.GetRegistry();
        const auto& codecs = reflectionRegistry.GetPropertyCodecs();

        archive::JsonArchive valuesArchive;
        std::vector<std::string> capturedNames;

        const auto visitResult = archive_reflection::detail::VisitProperties(
            *entry.ReflectionType, object, &registry,
            [&](const reflection::PropertyInfo& property, const reflection::ObjectView& owner) -> archive::ArchiveResult
            {
                if (!IsPropertyPresettable(property))
                    return {};

                if (!filterSet.empty() && !filterSet.contains(property.Name))
                    return {};

                const auto writeRes = archive_reflection::detail::WriteProperty(
                    valuesArchive, property, owner, &registry, &codecs);
                if (!writeRes)
                    return writeRes;

                capturedNames.push_back(property.Name);
                return {};
            });

        if (!visitResult)
            return { EComponentPresetError::SerializationFailed, FormatArchiveError(visitResult) };

        if (capturedNames.empty())
            return { EComponentPresetError::EmptyPreset, "No presettable properties were captured." };

        std::string valuesJson;
        if (const auto jsonRes = valuesArchive.ToJson(valuesJson); !jsonRes)
            return { EComponentPresetError::SerializationFailed, FormatArchiveError(jsonRes) };

        outPreset.SchemaVersion = ComponentPresetAsset::CurrentSchemaVersion;
        outPreset.TargetType = entry.ReflectionType->QualifiedName;
        outPreset.IncludedProperties = std::move(capturedNames);
        outPreset.ValuesJson = std::move(valuesJson);
        return {};
    }

    ComponentPresetResult ComponentPresetService::SerializeToJson(
        const ComponentPresetAsset& preset, std::string& outJson)
    {
        if (preset.SchemaVersion != ComponentPresetAsset::CurrentSchemaVersion)
            return { EComponentPresetError::InvalidSchemaVersion, "Unsupported preset schema version." };

        if (preset.TargetType.empty())
            return { EComponentPresetError::InvalidDocument, "Preset TargetType is empty." };

        JsonNode valuesObject;
        if (!ParseJsonObject(preset.ValuesJson, valuesObject))
            return { EComponentPresetError::InvalidDocument, "Preset ValuesJson is not a valid JSON object." };

        JsonNode root;
        root.data = JsonNode::object_t{};
        auto& rootObj = root.get_object();
        rootObj["SchemaVersion"].data = static_cast<std::uint64_t>(preset.SchemaVersion);
        rootObj["TargetType"].data = preset.TargetType;
        rootObj["Description"].data = preset.Description;

        JsonNode::array_t includedArray;
        includedArray.reserve(preset.IncludedProperties.size());
        for (const auto& name : preset.IncludedProperties)
        {
            JsonNode item;
            item.data = name;
            includedArray.push_back(std::move(item));
        }
        rootObj["IncludedProperties"].data = std::move(includedArray);
        rootObj["Values"] = std::move(valuesObject);

        std::string compact;
        if (glz::write_json(root, compact))
            return { EComponentPresetError::SerializationFailed, "Failed to encode preset JSON." };

        archive::JsonArchive formatter;
        if (const auto parseRes = formatter.Parse(compact); !parseRes)
            return { EComponentPresetError::SerializationFailed, FormatArchiveError(parseRes) };

        if (const auto prettyRes = formatter.ToJson(outJson); !prettyRes)
            return { EComponentPresetError::SerializationFailed, FormatArchiveError(prettyRes) };

        return {};
    }

    ComponentPresetResult ComponentPresetService::DeserializeFromJson(
        std::string_view json, ComponentPresetAsset& outPreset)
    {
        archive::JsonArchive doc;
        if (const auto parseRes = doc.Parse(json); !parseRes)
            return { EComponentPresetError::InvalidDocument, "Invalid preset JSON document." };

        std::uint32_t schemaVersion = 0;
        if (const auto verRes = doc.Read("SchemaVersion", schemaVersion); !verRes)
            return { EComponentPresetError::InvalidDocument, "Missing or invalid SchemaVersion." };

        if (schemaVersion != ComponentPresetAsset::CurrentSchemaVersion)
        {
            return { EComponentPresetError::InvalidSchemaVersion,
                "Unsupported preset SchemaVersion: " + std::to_string(schemaVersion) };
        }

        std::string targetType;
        if (const auto typeRes = doc.Read("TargetType", targetType); !typeRes || targetType.empty())
            return { EComponentPresetError::InvalidDocument, "Missing or empty TargetType." };

        std::string description;
        bool hasDescription = false;
        if (doc.HasField("Description", hasDescription) && hasDescription)
            static_cast<void>(doc.Read("Description", description));

        std::vector<std::string> includedProperties;
        bool hasIncluded = false;
        if (doc.HasField("IncludedProperties", hasIncluded) && hasIncluded)
        {
            if (const auto arrRes = doc.ReadArray("IncludedProperties", includedProperties); !arrRes)
                return { EComponentPresetError::InvalidDocument, "Invalid IncludedProperties array." };
        }

        JsonNode root;
        if (!ParseJsonObject(json, root))
            return { EComponentPresetError::InvalidDocument, "Failed to parse preset JSON object." };

        const auto& rootObj = root.get_object();
        const auto valuesIt = rootObj.find("Values");
        if (valuesIt == rootObj.end() || !valuesIt->second.is_object())
            return { EComponentPresetError::InvalidDocument, "Missing or invalid Values object." };

        const auto& valuesMap = valuesIt->second.get_object();
        if (includedProperties.empty())
        {
            includedProperties.reserve(valuesMap.size());
            for (const auto& [key, _] : valuesMap)
                includedProperties.push_back(key);
        }

        std::string valuesJson = FormatCompactJsonValue(valuesIt->second);
        if (valuesJson.empty())
            return { EComponentPresetError::SerializationFailed, "Failed to serialize preset Values object." };

        archive::JsonArchive verifyValues;
        if (!verifyValues.Parse(valuesJson))
            return { EComponentPresetError::InvalidDocument, "Preset Values object failed archive validation." };

        outPreset.SchemaVersion = schemaVersion;
        outPreset.TargetType = std::move(targetType);
        outPreset.Description = std::move(description);
        outPreset.IncludedProperties = std::move(includedProperties);
        outPreset.ValuesJson = std::move(valuesJson);
        return {};
    }

    ComponentPresetResult ComponentPresetService::SavePresetFile(
        const std::filesystem::path& path, const ComponentPresetAsset& preset)
    {
        if (path.empty())
            return { EComponentPresetError::IoFailed, "Preset file path is empty." };

        std::string json;
        if (const auto serRes = SerializeToJson(preset, json); !serRes)
            return serRes;

        std::error_code ec;
        if (path.has_parent_path())
            std::filesystem::create_directories(path.parent_path(), ec);

        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file.is_open())
            return { EComponentPresetError::IoFailed, "Could not open preset file for writing." };

        file.write(json.data(), static_cast<std::streamsize>(json.size()));
        if (!file.good())
            return { EComponentPresetError::IoFailed, "Failed while writing preset file." };

        return {};
    }

    ComponentPresetResult ComponentPresetService::LoadPresetFile(
        const std::filesystem::path& path, ComponentPresetAsset& outPreset)
    {
        if (path.empty())
            return { EComponentPresetError::IoFailed, "Preset file path is empty." };

        std::error_code ec;
        if (!std::filesystem::exists(path, ec) || ec)
            return { EComponentPresetError::IoFailed, "Preset file does not exist." };

        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
            return { EComponentPresetError::IoFailed, "Could not open preset file for reading." };

        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (text.empty())
            return { EComponentPresetError::InvalidDocument, "Preset file is empty." };

        return DeserializeFromJson(text, outPreset);
    }

    ComponentPresetResult ComponentPresetService::BuildDiffPreview(
        const entt::registry& world, entt::entity entity, const Engine::ComponentReflectionEntry& entry,
        const ComponentPresetAsset& preset, std::vector<ComponentPresetPropertyDiff>& outDiffs)
    {
        outDiffs.clear();

        if (const auto valid = ValidateTarget(world, entity, entry); !valid)
            return valid;

        if (preset.SchemaVersion != ComponentPresetAsset::CurrentSchemaVersion)
            return { EComponentPresetError::InvalidSchemaVersion, "Unsupported preset schema version." };

        if (preset.TargetType != entry.ReflectionType->QualifiedName)
        {
            return { EComponentPresetError::TypeMismatch,
                "Preset target type '" + preset.TargetType + "' does not match component '" +
                    entry.ReflectionType->QualifiedName + "'." };
        }

        JsonNode presetValues;
        if (!ParseJsonObject(preset.ValuesJson, presetValues))
            return { EComponentPresetError::InvalidDocument, "Invalid preset ValuesJson." };

        ComponentPresetAsset currentSnapshot;
        if (const auto capRes = CaptureFromComponent(world, entity, entry, currentSnapshot); !capRes)
            return capRes;

        JsonNode currentValues;
        if (!ParseJsonObject(currentSnapshot.ValuesJson, currentValues))
            return { EComponentPresetError::SerializationFailed, "Failed to parse current component snapshot." };

        const auto& presetMap = presetValues.get_object();
        const auto& currentMap = currentValues.get_object();

        std::unordered_set<std::string_view> presettableSet;
        presettableSet.reserve(currentSnapshot.IncludedProperties.size());
        for (const auto& name : currentSnapshot.IncludedProperties)
            presettableSet.insert(name);

        std::vector<std::string> candidateNames;
        if (!preset.IncludedProperties.empty())
        {
            candidateNames = preset.IncludedProperties;
        }
        else
        {
            candidateNames.reserve(presetMap.size());
            for (const auto& [key, _] : presetMap)
                candidateNames.push_back(key);
        }

        std::unordered_set<std::string_view> seen;
        for (const auto& propName : candidateNames)
        {
            if (!seen.insert(propName).second)
                continue;
            if (!presettableSet.contains(propName))
                continue;

            const auto presetIt = presetMap.find(propName);
            if (presetIt == presetMap.end())
                continue;

            const auto currentIt = currentMap.find(propName);
            const std::string currentText = currentIt != currentMap.end() ? FormatCompactJsonValue(currentIt->second) : "";
            const std::string presetText = FormatCompactJsonValue(presetIt->second);

            ComponentPresetPropertyDiff diff;
            diff.PropertyName = propName;
            diff.CurrentValue = currentText;
            diff.PresetValue = presetText;
            diff.Changed = (currentText != presetText);
            diff.Included = true;
            outDiffs.push_back(std::move(diff));
        }

        if (outDiffs.empty())
            return { EComponentPresetError::EmptyPreset, "Preset contains no applicable properties for this component." };

        return {};
    }

    ComponentPresetResult ComponentPresetService::ApplyToComponent(
        entt::registry& world, entt::entity entity, const Engine::ComponentReflectionEntry& entry,
        const ComponentPresetAsset& preset, std::span<const std::string> selectedProperties)
    {
        if (const auto valid = ValidateTarget(world, entity, entry); !valid)
            return valid;

        if (preset.SchemaVersion != ComponentPresetAsset::CurrentSchemaVersion)
            return { EComponentPresetError::InvalidSchemaVersion, "Unsupported preset schema version." };

        if (preset.TargetType != entry.ReflectionType->QualifiedName)
        {
            return { EComponentPresetError::TypeMismatch,
                "Preset target type '" + preset.TargetType + "' does not match component '" +
                    entry.ReflectionType->QualifiedName + "'." };
        }

        archive::JsonArchive presetArchive;
        if (const auto parseRes = presetArchive.Parse(preset.ValuesJson); !parseRes)
            return { EComponentPresetError::InvalidDocument, "Invalid preset ValuesJson." };

        std::unordered_set<std::string_view> allowedSet;
        if (!selectedProperties.empty())
        {
            allowedSet.reserve(selectedProperties.size());
            for (const auto& name : selectedProperties)
                allowedSet.insert(name);
        }
        else if (!preset.IncludedProperties.empty())
        {
            allowedSet.reserve(preset.IncludedProperties.size());
            for (const auto& name : preset.IncludedProperties)
                allowedSet.insert(name);
        }

        std::unordered_set<std::string_view> includedInPreset;
        includedInPreset.reserve(preset.IncludedProperties.size());
        for (const auto& name : preset.IncludedProperties)
            includedInPreset.insert(name);

        const reflection::ObjectView object = entry.Edit(world, entity);
        if (!object.IsValid() || object.IsReadOnly())
            return { EComponentPresetError::ComponentNotFound, "Could not obtain writable component view." };

        // 롤백 안전성: 중간 프로퍼티 역직렬화 실패 시 컴포넌트 원본을 복원한다.
        entt::registry backupWorld;
        const entt::entity backupEntity = backupWorld.create();
        const bool hasBackup = entry.Copy != nullptr && entry.Copy(world, entity, backupWorld, backupEntity);

        const auto& reflectionRegistry = Engine::ReflectionRegistry::Get();
        const auto& registry = reflectionRegistry.GetRegistry();
        const auto& codecs = reflectionRegistry.GetPropertyCodecs();

        std::size_t appliedCount = 0;
        const auto applyRes = archive_reflection::detail::VisitProperties(
            *entry.ReflectionType, object, &registry,
            [&](const reflection::PropertyInfo& property, const reflection::ObjectView& owner) -> archive::ArchiveResult
            {
                if (!IsPropertyPresettable(property))
                    return {};

                if (!allowedSet.empty() && !allowedSet.contains(property.Name))
                    return {};

                if (!includedInPreset.empty() && !includedInPreset.contains(property.Name))
                    return {};

                bool exists = false;
                if (const auto fieldRes = presetArchive.HasField(property.Name, exists); !fieldRes)
                    return fieldRes;
                if (!exists)
                    return {};

                const auto readRes = archive_reflection::detail::ReadProperty(
                    presetArchive, property, owner, &registry, &codecs);
                if (!readRes)
                    return readRes;

                ++appliedCount;
                return {};
            });

        if (!applyRes)
        {
            if (hasBackup)
                static_cast<void>(entry.Copy(backupWorld, backupEntity, world, entity));
            return { EComponentPresetError::SerializationFailed, FormatArchiveError(applyRes) };
        }

        if (appliedCount == 0)
            return { EComponentPresetError::EmptyPreset, "No matching properties were applied from preset." };

        InvalidateComponentCachesIfNeeded(world, entity, entry);
        return {};
    }
}
