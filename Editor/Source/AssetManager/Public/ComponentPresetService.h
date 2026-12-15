#pragma once

#include "ReflectionRegistry.h"

#include <entt/entity/registry.hpp>

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Editor
{
    struct ComponentPresetAsset
    {
        static constexpr std::uint32_t CurrentSchemaVersion = 1;

        std::uint32_t SchemaVersion = CurrentSchemaVersion;
        std::string TargetType;
        std::string Description;
        std::vector<std::string> IncludedProperties;
        std::string ValuesJson = "{}";
    };

    struct ComponentPresetPropertyDiff
    {
        std::string PropertyName;
        std::string CurrentValue;
        std::string PresetValue;
        bool Changed = false;
        bool Included = true;
    };

    enum class EComponentPresetError : std::uint8_t
    {
        None = 0,
        NotInitialized,
        InvalidEntity,
        ComponentNotFound,
        ComponentNotPresettable,
        TypeMismatch,
        InvalidSchemaVersion,
        InvalidDocument,
        EmptyPreset,
        IoFailed,
        SerializationFailed
    };

    struct ComponentPresetResult
    {
        EComponentPresetError Code = EComponentPresetError::None;
        std::string Message;

        [[nodiscard]] explicit operator bool() const noexcept { return Code == EComponentPresetError::None; }
    };

    class ComponentPresetService
    {
    public:
        static constexpr std::string_view FileExtension = ".bampreset.json";

        [[nodiscard]] static bool IsComponentPresettable(const Engine::ComponentReflectionEntry& entry);
        [[nodiscard]] static bool IsPropertyPresettable(const reflection::PropertyInfo& property);
        [[nodiscard]] static std::vector<std::string> ListPresettableProperties(const Engine::ComponentReflectionEntry& entry);
        [[nodiscard]] static std::filesystem::path EnsurePresetExtension(const std::filesystem::path& path);

        [[nodiscard]] static ComponentPresetResult CaptureFromComponent(
            const entt::registry& world, entt::entity entity, const Engine::ComponentReflectionEntry& entry,
            ComponentPresetAsset& outPreset, std::span<const std::string> includeFilter = {});

        [[nodiscard]] static ComponentPresetResult SerializeToJson(
            const ComponentPresetAsset& preset, std::string& outJson);
        [[nodiscard]] static ComponentPresetResult DeserializeFromJson(
            std::string_view json, ComponentPresetAsset& outPreset);

        [[nodiscard]] static ComponentPresetResult SavePresetFile(
            const std::filesystem::path& path, const ComponentPresetAsset& preset);
        [[nodiscard]] static ComponentPresetResult LoadPresetFile(
            const std::filesystem::path& path, ComponentPresetAsset& outPreset);

        [[nodiscard]] static ComponentPresetResult BuildDiffPreview(
            const entt::registry& world, entt::entity entity, const Engine::ComponentReflectionEntry& entry,
            const ComponentPresetAsset& preset, std::vector<ComponentPresetPropertyDiff>& outDiffs);

        [[nodiscard]] static ComponentPresetResult ApplyToComponent(
            entt::registry& world, entt::entity entity, const Engine::ComponentReflectionEntry& entry,
            const ComponentPresetAsset& preset, std::span<const std::string> selectedProperties = {});
    };
}
