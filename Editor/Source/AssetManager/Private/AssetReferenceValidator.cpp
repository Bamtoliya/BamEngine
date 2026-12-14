#include "AssetReferenceValidator.h"
#include "AssetReferenceTimings.h"
#include "PlatformPath.h"
#include "AnimatorStateMachine.h"
#include "GraphSystem.h"
#include "ResourceBinaryHeader.h"
#include "AssetIdResolver.h"
#include "ResourceHandleArchiveAdapter.h"
#include "ResourceBundlePath.h"
#include "PakArchive.h"
#include "ReflectionRegistry.h"
#include "Logger.h"
#include <archive/JsonArchive.h>
#include <algorithm>
#include <chrono>
#include <iterator>
#include <fstream>
#include <sstream>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include "Functions.h"
#include <archive/ArchiveValue.h>
#include <reflection_archive/ReflectionArchiveAdapter.h>
#include <glaze/beve.hpp>
#include <glaze/glaze.hpp>
#include <fmt/format.h>
#include <set>
#include <string_view>
#include <tuple>
#include <Windows.h>


namespace Editor
{
    namespace
    {
        bool IsAssetIdMetadataFile(const std::filesystem::path& path)
        {
            const auto name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
            return name.ends_with(".bamassetid");
        }

        // 내장 리소스 및 셰이더 내부 심볼릭 식별자 (코드 생성 메모리 전용 리소스 포함, 검증 제외 목록)
        bool IsBuiltinResourceIdentifier(const std::string& pathStr)
        {
            std::string normalized = pathStr;
            std::replace(normalized.begin(), normalized.end(), '\\', '/');
            const std::string lower = Engine::ToLowerStr(normalized);

            static const std::unordered_set<std::string> builtins = {
                "fullscreenquad", "fullscreenquadvs", "lightingps", "defaultps", "defaultvs",
                "spheremesh", "quadmesh", "cubemesh", "planemesh", "cylindermesh", "capsulemesh",
                "watergridmesh", "terraingridmesh", "splineteststrip", "__skymesh_sphere__",
                "engine://mesh/quad", "engine://texture/defaultbrdflut",
                "materialpreviewps", "clientpresentps", "viewportchannelps",
                "shadowdepthps", "shadowdepthvs", "shadowdepthskinningvs", "gbufferps", "gbuffervs",
                "gbufferskinningvs", "skyps", "skyvs", "terrainps", "terrainvs", "uips", "uivs",
                "resources/material/tonemappingmaterial", "resources/material/coloradjustmentsmaterial",
                "resources/material/vignettematerial", "resources/material/chromaticaberrationmaterial",
                "resources/material/filmgrainmaterial", "resources/material/lensdistortionmaterial",
                "resources/material/sharpenmaterial", "vfxpreviewgroundmatinst"
            };

            if (builtins.contains(lower)) return true;
            if (lower.starts_with("postprocess_") && !lower.ends_with(".cso") && !lower.ends_with(".hlsl") &&
                !lower.ends_with(".spv") && !lower.ends_with(".wgsl"))
                return true;
            if (lower.starts_with("liveshader/"))
                return true;
            if (lower.starts_with("resources/shader/") && !lower.ends_with(".cso") && !lower.ends_with(".hlsl") &&
                !lower.ends_with(".spv") && !lower.ends_with(".wgsl"))
                return true;

            return false;
        }

        bool ReadTextFile(const std::filesystem::path& path, std::string& outContent)
        {
            std::ifstream file(path, std::ios::binary);
            if (!file.is_open()) return false;
            std::ostringstream ss;
            ss << file.rdbuf();
            if (file.bad() || ss.bad()) return false;
            outContent = ss.str();
            return true;
        }

        enum class ReferenceKind { Handle, AnimatorController, DirectFile, Graph };
        using ReferenceFields = std::map<std::pair<std::string, ReferenceKind>, const char*>;
        using ReferenceJson = glz::generic_u64;

        bool ParseReferenceDocument(std::string_view text, ReferenceJson& document)
        {
            if (text.starts_with("\xEF\xBB\xBF"))
                text.remove_prefix(3);
            return !text.empty() && !glz::validate_json(text) && !glz::read_json(document, text) && document.is_object();
        }

        class MigrationJsonLocator
        {
        public:
            explicit MigrationJsonLocator(std::string_view text, bool trackObjects = false)
                : m_Text(text), m_TrackObjects(trackObjects)
            {
                if (m_Text.starts_with("\xEF\xBB\xBF")) m_Position = 3;
            }

            bool Locate()
            {
                SkipWhitespace();
                if (m_Position == m_Text.size() || m_Text[m_Position] != '{' || !ReadValue(0)) return false;
                SkipWhitespace();
                return m_Position == m_Text.size();
            }

            size_t RootEnd() const { return m_RootEnd; }
            size_t MappingEnd() const { return m_MappingEnd; }
            size_t SceneEnd() const { return m_SceneEnd; }
            size_t SceneMappingEnd() const { return m_SceneMappingEnd; }
            const std::vector<size_t>& ResourceReferenceEnds() const { return m_ResourceReferenceEnds; }
            size_t ObjectEnd(const std::string& path) const
            {
                const auto found = m_ObjectEnds.find(path);
                return found == m_ObjectEnds.end() ? std::string_view::npos : found->second;
            }

            static std::string PointerToken(std::string_view value)
            {
                std::string token;
                for (const char character : value)
                {
                    if (character == '~') token += "~0";
                    else if (character == '/') token += "~1";
                    else token += character;
                }
                return token;
            }

        private:
            void SkipWhitespace()
            {
                while (m_Position < m_Text.size() &&
                    (m_Text[m_Position] == ' ' || m_Text[m_Position] == '\t' ||
                        m_Text[m_Position] == '\r' || m_Text[m_Position] == '\n'))
                    ++m_Position;
            }

            bool ReadString(std::string* decoded = nullptr)
            {
                if (m_Position == m_Text.size() || m_Text[m_Position] != '"') return false;
                const auto begin = m_Position++;
                while (m_Position < m_Text.size())
                {
                    const char character = m_Text[m_Position++];
                    if (character == '\\')
                    {
                        if (m_Position == m_Text.size()) return false;
                        ++m_Position;
                    }
                    else if (character == '"')
                    {
                        if (!decoded) return true;
                        std::string encoded(m_Text.substr(begin, m_Position - begin));
                        return !glz::read_json(*decoded, encoded);
                    }
                }
                return false;
            }

            bool ReadValue(size_t depth, bool sceneContainer = false, bool referenceArray = false,
                bool referenceEntry = false, const std::string& path = {})
            {
                if (depth > 128 || m_Position == m_Text.size()) return false;
                if (m_Text[m_Position] == '"') return ReadString();
                if (m_Text[m_Position] == '{')
                {
                    ++m_Position;
                    SkipWhitespace();
                    std::set<std::string> keys;
                    if (m_Position < m_Text.size() && m_Text[m_Position] == '}')
                    {
                        if (depth == 0) m_RootEnd = m_Position;
                        if (sceneContainer) m_SceneEnd = m_Position;
                        if (referenceEntry) m_ResourceReferenceEnds.push_back(m_Position);
                        if (m_TrackObjects) m_ObjectEnds.emplace(path, m_Position);
                        ++m_Position;
                        return true;
                    }
                    while (m_Position < m_Text.size())
                    {
                        std::string key;
                        if (!ReadString(&key) || !keys.insert(key).second) return false;
                        SkipWhitespace();
                        if (m_Position == m_Text.size() || m_Text[m_Position++] != ':') return false;
                        SkipWhitespace();
                        const auto valueStart = m_Position;
                        const auto childPath = m_TrackObjects ? path + "/" + PointerToken(key) : std::string{};
                        if (!ReadValue(depth + 1, depth == 0 && (key == "Scene" || key == "Prefab"),
                            sceneContainer && key == "ResourceReferences", false, childPath)) return false;
                        if (depth == 0 && key == "AssetPathReferences")
                        {
                            if (m_Text[valueStart] == '[') m_MappingEnd = m_Position - 1;
                        }
                        if (sceneContainer && key == "AssetPathReferences" && m_Text[valueStart] == '[')
                            m_SceneMappingEnd = m_Position - 1;
                        SkipWhitespace();
                        if (m_Position == m_Text.size()) return false;
                        if (m_Text[m_Position] == '}')
                        {
                            if (depth == 0) m_RootEnd = m_Position;
                            if (sceneContainer) m_SceneEnd = m_Position;
                            if (referenceEntry) m_ResourceReferenceEnds.push_back(m_Position);
                            if (m_TrackObjects) m_ObjectEnds.emplace(path, m_Position);
                            ++m_Position;
                            return true;
                        }
                        if (m_Text[m_Position++] != ',') return false;
                        SkipWhitespace();
                    }
                    return false;
                }
                if (m_Text[m_Position] == '[')
                {
                    ++m_Position;
                    SkipWhitespace();
                    if (m_Position < m_Text.size() && m_Text[m_Position] == ']') { ++m_Position; return true; }
                    size_t index = 0;
                    while (m_Position < m_Text.size())
                    {
                        const auto childPath = m_TrackObjects ? path + "/" + std::to_string(index) : std::string{};
                        if (!ReadValue(depth + 1, false, false, referenceArray, childPath)) return false;
                        ++index;
                        SkipWhitespace();
                        if (m_Position == m_Text.size()) return false;
                        if (m_Text[m_Position] == ']') { ++m_Position; return true; }
                        if (m_Text[m_Position++] != ',') return false;
                        SkipWhitespace();
                    }
                    return false;
                }
                const auto begin = m_Position;
                while (m_Position < m_Text.size() && m_Text[m_Position] != ',' && m_Text[m_Position] != '}' &&
                    m_Text[m_Position] != ']' && m_Text[m_Position] != ' ' && m_Text[m_Position] != '\t' &&
                    m_Text[m_Position] != '\r' && m_Text[m_Position] != '\n')
                    ++m_Position;
                return m_Position != begin;
            }

            std::string_view m_Text;
            bool m_TrackObjects = false;
            size_t m_Position = 0;
            size_t m_RootEnd = std::string_view::npos;
            size_t m_MappingEnd = std::string_view::npos;
            size_t m_SceneEnd = std::string_view::npos;
            size_t m_SceneMappingEnd = std::string_view::npos;
            std::vector<size_t> m_ResourceReferenceEnds;
            std::map<std::string, size_t> m_ObjectEnds;
        };

        bool IsBeveReferenceDocumentPath(const std::filesystem::path& path)
        {
            const auto extension = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.extension().wstring()));
            return extension == ".bammatinst" || extension == ".bammat" || extension == ".bammodel" ||
                extension == ".bamsprite" || extension == ".bamterrainlayer" || extension == ".bamfoliage" ||
                extension == ".bameffect" || extension == ".effect" || extension == ".bamvfx" || extension == ".vfx" ||
                extension == ".bamspriteanim" ||
                extension == ".spriteanim" || extension == ".bamtimeline" || extension == ".beve";
        }

        bool ReadReferenceDocument(const std::filesystem::path& source, ReferenceJson& document)
        {
            std::string text;
            if (!ReadTextFile(source, text))
                return false;
            if (IsBeveReferenceDocumentPath(source))
            {
                archive::detail::ArchiveValue beveValue;
                const auto error = glz::read_beve(beveValue, text);
                if (!error && error.count == text.size() && beveValue.is_object())
                {
                    std::string jsonText;
                    if (!glz::write_json(beveValue, jsonText) && ParseReferenceDocument(jsonText, document))
                        return true;
                }
            }
            return ParseReferenceDocument(text, document);
        }

        bool ContainsBundleMarker(const archive::detail::ArchiveValue& value)
        {
            using Value = archive::detail::ArchiveValue;
            if (const auto* object = value.get_if<Value::object_t>())
            {
                if (object->contains("BundleReference")) return true;
                for (const auto& field : *object)
                    if (ContainsBundleMarker(field.second)) return true;
            }
            else if (const auto* array = value.get_if<Value::array_t>())
            {
                for (const auto& child : *array)
                    if (ContainsBundleMarker(child)) return true;
            }
            return false;
        }

        struct BundleDependency
        {
            std::filesystem::path Target;
            std::string Error;
            Engine::ResourceBundleReference Reference;
        };

        void CollectBundleDependencies(const ReferenceJson& value, const std::filesystem::path& source,
            std::vector<BundleDependency>& dependencies)
        {
            if (const auto* object = value.get_if<ReferenceJson::object_t>())
            {
                if (object->contains("BundleReference"))
                {
                    BundleDependency dependency;
                    std::string encoded;
                    archive::JsonArchive ar;
                    Engine::ResourceBundleReference reference;
                    auto context = Engine::MakeResourceReadContext(source);
                    std::filesystem::path root;
                    archive::ArchiveResult result;
                    if (glz::write_json(value, encoded))
                        result = { archive::ArchiveErrorCode::InvalidDocument, "BundleReference" };
                    else
                        result = ar.Decode(encoded);
                    if (result) result = archive_resource::ReadBundleReference(ar, reference);
                    if (result) dependency.Reference = reference;
                    if (result) result = archive_resource::ResolveBundleReferenceLocation(
                        context, reference, root, dependency.Target);
                    if (result)
                    {
                        Engine::ResourceBundleFileGuard guard;
                        const auto locked = guard.Lock(root, context.DocumentPath, dependency.Target);
                        if (!locked)
                        {
                            const auto& error = locked.error();
                            dependency.Error = fmt::format("BundleReference.File: code={}, path={}, system={}",
                                static_cast<int>(error.Code), Engine::Unicode::WideToUtf8(error.Path.wstring()),
                                error.SystemError.message());
                            dependency.Target.clear();
                        }
                    }
                    else
                        dependency.Error = result.Field.empty() ? "BundleReference" : result.Field;
                    dependencies.push_back(std::move(dependency));
                    return;
                }
                for (const auto& field : *object)
                    CollectBundleDependencies(field.second, source, dependencies);
            }
            else if (const auto* elements = value.get_if<ReferenceJson::array_t>())
            {
                for (const auto& element : *elements)
                    CollectBundleDependencies(element, source, dependencies);
            }
        }

        template<typename Value, typename Visitor>
        void VisitComponentAndHandleReferences(Value& value, const Visitor& visit, bool includeLuaScripts)
        {
            using Json = glz::generic_u64;

            if (auto* object = value.template get_if<Json::object_t>())
            {
                const auto nullField = object->find("Null");
                if (nullField != object->end())
                {
                    const auto* isNull = nullField->second.template get_if<bool>();
                    if (isNull && *isNull)
                        return;
                }

                const auto readString = [](const auto& fields, const char* key) -> const std::string*
                    {
                        const auto field = fields.find(key);
                        return field == fields.end() ? nullptr : field->second.template get_if<std::string>();
                    };

                const bool directPathIdEntry = object->contains("FieldPath") ||
                    (object->contains("Component") && object->contains("Property"));
                if (!directPathIdEntry)
                {
                    const auto* assetKey = readString(*object, "AssetKey");
                    const auto* assetPath = readString(*object, "AssetPath");

                    const std::string* reference = nullptr;
                    if (assetKey && !assetKey->empty() &&
                        Engine::PlatformPath::IsVirtualUri(Engine::Utf8ToPath(*assetKey).wstring()))
                        reference = assetKey;
                    else if (assetPath && !assetPath->empty())
                        reference = assetPath;
                    else
                        reference = assetKey;

                    if (reference && !reference->empty())
                        visit(*object, reference == assetKey ? "AssetKey" : "AssetPath", ReferenceKind::Handle);
                }

                const auto* type = readString(*object, "Type");
                const auto data = object->find("Data");
                if (type && data != object->end())
                {
                    if (auto* fields = data->second.template get_if<Json::object_t>())
                    {
                        const auto visitPath = [&](const char* key, ReferenceKind kind)
                        {
                            if (const auto* path = readString(*fields, key); path && !path->empty())
                                visit(*fields, key, kind);
                        };
                        if (*type == "Engine::AnimatorComponent")
                            visitPath("controllerPath", ReferenceKind::AnimatorController);
                        else if (*type == "Engine::ActionTimelineComponent")
                            visitPath("timelinePath", ReferenceKind::DirectFile);
                        else if (*type == "Engine::PrefabInstanceComponent")
                            visitPath("prefabAssetPath", ReferenceKind::DirectFile);
                        else if (*type == "Engine::GraphBindingComponent")
                            visitPath("graphFile", ReferenceKind::Graph);
                        else if (includeLuaScripts && *type == "Engine::NativeScriptComponent")
                        {
                            const auto* managed = readString(*fields, "csharpScriptFile");
                            if (!managed || managed->empty()) visitPath("luaScriptFile", ReferenceKind::DirectFile);
                        }
                        else if (*type == "Engine::TerrainComponent")
                            visitPath("DataPath", ReferenceKind::DirectFile);
                    }
                }

                for (auto& field : *object)
                    VisitComponentAndHandleReferences(field.second, visit, includeLuaScripts);
            }
            else if (auto* elements = value.template get_if<Json::array_t>())
            {
                for (auto& element : *elements)
                    VisitComponentAndHandleReferences(element, visit, includeLuaScripts);
            }
        }

        template<typename Value, typename Visitor>
        bool VisitResourceDirectPaths(Value& value, const Visitor& visit)
        {
            auto& root = value.get_object();
            const auto header = root.find("AssetHeader");
            if (header == root.end() || !header->second.is_object()) return true;
            const auto& headerFields = header->second.get_object();
            const auto type = headerFields.find("ResourceType");
            const auto* tag = type == headerFields.end() ? nullptr : type->second.template get_if<std::uint64_t>();
            if (!tag) return true;

            bool valid = true;
            const auto visitPath = [&visit, &valid](auto& fields, const char* key, const std::string& selector,
                ReferenceKind kind = ReferenceKind::DirectFile)
            {
                const auto entry = fields.find(key);
                if (entry == fields.end()) return;
                const auto* path = entry->second.template get_if<std::string>();
                if (!path) valid = false;
                else if (!path->empty()) visit(fields, key, kind, selector);
            };

            if (*tag == static_cast<std::uint64_t>(Engine::EResourceType::Material) ||
                *tag == static_cast<std::uint64_t>(Engine::EResourceType::MaterialInstance))
            {
                visitPath(root, "m_ShaderGraphPath", "m_ShaderGraphPath", ReferenceKind::Graph);
                return valid;
            }

            if (*tag == static_cast<std::uint64_t>(Engine::EResourceType::Shader))
            {
                visitPath(root, "m_DxilPath", "m_DxilPath");
                visitPath(root, "m_SpirvPath", "m_SpirvPath");
                visitPath(root, "m_WgslPath", "m_WgslPath");
                return valid;
            }

            if (*tag != static_cast<std::uint64_t>(Engine::EResourceType::ActionTimeline)) return true;

            visitPath(root, "m_ModelPath", "m_ModelPath");

            const auto tracksField = root.find("m_NotifyTracks");
            if (tracksField == root.end()) return valid;
            auto* tracks = tracksField->second.template get_if<ReferenceJson::array_t>();
            if (!tracks) return false;
            for (size_t trackIndex = 0; trackIndex < tracks->size(); ++trackIndex)
            {
                auto* fields = (*tracks)[trackIndex].template get_if<ReferenceJson::object_t>();
                if (!fields) { valid = false; continue; }
                const auto notifiesField = fields->find("Notifies");
                if (notifiesField == fields->end()) continue;
                auto* notifies = notifiesField->second.template get_if<ReferenceJson::array_t>();
                if (!notifies) { valid = false; continue; }
                for (size_t notifyIndex = 0; notifyIndex < notifies->size(); ++notifyIndex)
                {
                    auto* notifyFields = (*notifies)[notifyIndex].template get_if<ReferenceJson::object_t>();
                    if (!notifyFields) { valid = false; continue; }
                    const auto prefix = "m_NotifyTracks[" + std::to_string(trackIndex) + "].Notifies[" +
                        std::to_string(notifyIndex) + "].";
                    for (const auto* key : { "SoundPath", "VFXPath", "ParticleEffectPath", "MeshParticleEffectPath" })
                        visitPath(*notifyFields, key, prefix + key);
                }
            }
            return valid;
        }

        template<typename Value, typename Visitor>
        void VisitDocumentReferences(Value& value, const Visitor& visit, bool includeLuaScripts = false)
        {
            VisitComponentAndHandleReferences(value, visit, includeLuaScripts);
            VisitResourceDirectPaths(value, [&](auto& fields, const char* key, ReferenceKind kind, const std::string&)
            {
                visit(fields, key, kind);
            });
        }

        std::filesystem::path ResolveDocumentReference(const std::filesystem::path& rawPath, ReferenceKind kind)
        {
            using Path = Engine::PlatformPath;
            if (kind == ReferenceKind::Graph) return Engine::GraphSystem::ResolveGraphPath(rawPath);
            const auto wide = rawPath.wstring();
            auto resolved = rawPath;
            if (!rawPath.has_root_path() || Path::IsVirtualUri(wide))
            {
                resolved = kind == ReferenceKind::AnimatorController ? Engine::AnimatorStateMachine::ResolveControllerPath(rawPath)
                    : Path::ResolveUri(wide);
            }

            if (kind == ReferenceKind::Handle && resolved.extension().wstring().starts_with(L".bam"))
            {
                auto jsonPath = resolved;
                jsonPath += L".json";
                auto bevePath = resolved;
                bevePath += L".beve";
                std::error_code error;
                if (std::filesystem::is_regular_file(jsonPath, error))
                    return jsonPath;
                if (std::filesystem::is_regular_file(bevePath, error))
                    return bevePath;
                // A legacy relative alias can resolve to a missing ProjectRoot/Resources file.
                // Resolve the completed filename again so the Assets/Engine mounts can find it.
                if (!std::filesystem::is_regular_file(resolved, error))
                {
                    for (const auto* suffix : { L".json", L".beve" })
                    {
                        auto candidate = rawPath;
                        candidate += suffix;
                        candidate = Path::ResolveUri(candidate);
                        if (std::filesystem::is_regular_file(candidate, error))
                            return candidate;
                    }
                }
            }
            return resolved;
        }

        ReferenceFields ReadReferenceFields(const glz::generic_u64& document, bool includeLuaScripts = false)
        {
            ReferenceFields references;
            VisitDocumentReferences(document, [&references](const auto& fields, const char* key, ReferenceKind kind)
            {
                const auto& reference = fields.at(key).get_string();
                references.try_emplace(std::pair{ reference, kind }, key);
            }, includeLuaScripts);
            return references;
        }

        struct SerializedReferenceId
        {
            Engine::AssetId Id;
            bool IsValid = false;
            bool IsConflicting = false;
        };

        using ReferenceIdKey = std::pair<std::string, ReferenceKind>;
        using ReferenceIds = std::map<ReferenceIdKey, SerializedReferenceId>;

        struct SerializedReferenceIdIssue
        {
            std::string Reference;
            std::string Property;
            ReferenceKind Kind = ReferenceKind::Handle;
        };

        ReferenceKind GetDirectPathReferenceKind(const std::string* component, const std::string* property,
            const std::string* fieldPath)
        {
            if ((component && property && *component == "Engine.GraphBindingComponent" && *property == "graphFile") ||
                (fieldPath && *fieldPath == "m_ShaderGraphPath"))
                return ReferenceKind::Graph;
            if (component && property && *component == "Engine.AnimatorComponent" && *property == "controllerPath")
                return ReferenceKind::AnimatorController;
            return ReferenceKind::DirectFile;
        }

        void AddReferenceId(ReferenceIds& references, const std::string& reference, ReferenceKind kind,
            const Engine::AssetId& id)
        {
            const auto [entry, inserted] = references.emplace(ReferenceIdKey{ reference, kind },
                SerializedReferenceId{ id, id.IsValid(), false });
            if (!inserted && entry->second.Id != id)
                entry->second.IsConflicting = true;
        }

        template<typename Value>
        void CollectSerializedReferenceIds(const Value& value, ReferenceIds& references,
            std::vector<SerializedReferenceIdIssue>& issues)
        {
            using Json = glz::generic_u64;
            if (const auto* object = value.template get_if<Json::object_t>())
            {
                const auto readString = [](const auto& fields, const char* key) -> const std::string*
                {
                    const auto field = fields.find(key);
                    return field == fields.end() ? nullptr : field->second.template get_if<std::string>();
                };
                const auto* assetPath = readString(*object, "AssetPath");
                const auto* assetKey = readString(*object, "AssetKey");
                const auto* fieldPath = readString(*object, "FieldPath");
                const auto* component = readString(*object, "Component");
                const auto* property = readString(*object, "Property");
                const bool directPathIdEntry = fieldPath != nullptr || (component != nullptr && property != nullptr);
                const auto idField = object->find("AssetId");
                const auto* idText = idField == object->end() ? nullptr :
                    idField->second.template get_if<std::string>();

                if (directPathIdEntry || (idField != object->end() && (assetPath || assetKey)))
                {
                    const std::string* path = assetPath;
                    std::string propertyName = fieldPath ? *fieldPath :
                        (property ? *property : "AssetId");
                    const auto kind = GetDirectPathReferenceKind(component, property, fieldPath);
                    if (directPathIdEntry)
                    {
                        if (path == nullptr || path->empty() || idText == nullptr)
                        {
                            issues.push_back({ path ? *path : std::string{}, std::move(propertyName), kind });
                        }
                        else
                        {
                            Engine::AssetId id;
                            if (!Engine::AssetId::TryParse(*idText, id))
                                issues.push_back({ *path, std::move(propertyName), kind });
                            else
                                AddReferenceId(references, *path, kind, id);
                        }
                    }
                    else if (idText == nullptr)
                    {
                        const std::string* reference = assetPath && !assetPath->empty() ? assetPath : assetKey;
                        if (reference && !reference->empty())
                            issues.push_back({ *reference, "AssetId", ReferenceKind::Handle });
                    }
                    else
                    {
                        Engine::AssetId id;
                        if (!Engine::AssetId::TryParse(*idText, id))
                        {
                            const std::string* reference = assetPath && !assetPath->empty() ? assetPath : assetKey;
                            if (reference && !reference->empty())
                                issues.push_back({ *reference, "AssetId", ReferenceKind::Handle });
                        }
                        else
                        {
                            if (assetPath && !assetPath->empty())
                                AddReferenceId(references, *assetPath, ReferenceKind::Handle, id);
                            if (assetKey && !assetKey->empty())
                                AddReferenceId(references, *assetKey, ReferenceKind::Handle, id);
                        }
                    }
                }

                for (const auto& field : *object)
                    CollectSerializedReferenceIds(field.second, references, issues);
            }
            else if (const auto* elements = value.template get_if<Json::array_t>())
            {
                for (const auto& element : *elements)
                    CollectSerializedReferenceIds(element, references, issues);
            }
        }

        template<typename Value>
        size_t CountDirectPathMappingContainers(const Value& value)
        {
            size_t count = 0;
            if (const auto* object = value.template get_if<ReferenceJson::object_t>())
            {
                if (object->contains("AssetPathReferences"))
                    ++count;
                for (const auto& field : *object)
                    count += CountDirectPathMappingContainers(field.second);
            }
            else if (const auto* elements = value.template get_if<ReferenceJson::array_t>())
            {
                for (const auto& element : *elements)
                    count += CountDirectPathMappingContainers(element);
            }
            return count;
        }

        struct DirectPreviewBinding
        {
            std::string Label;
            bool HasId = false;
            Engine::AssetId Id{};
            std::uint64_t EntityId = 0;
            std::string Component;
            std::string Property;
            ReferenceKind Kind = ReferenceKind::DirectFile;
        };

        struct DirectPreviewBindings
        {
            bool Applicable = false;
            bool Valid = false;
            std::unordered_map<const ReferenceJson::object_t*, std::map<std::string, DirectPreviewBinding>> Fields;
        };

        DirectPreviewBindings ReadScenePreviewBindings(ReferenceJson& document, bool includeUnmapped = false)
        {
            DirectPreviewBindings result;
            auto& root = document.get_object();
            auto scene = root.find("Scene");
            auto prefab = root.find("Prefab");
            if ((scene == root.end()) == (prefab == root.end()))
                return result;
            auto& value = scene != root.end() ? scene->second : prefab->second;
            auto* object = value.get_if<ReferenceJson::object_t>();
            if (!object || (!includeUnmapped && !object->contains("AssetPathReferences")))
                return result;
            result.Applicable = true;

            const auto entitiesField = object->find("Entities");
            auto* entities = entitiesField == object->end() ? nullptr :
                entitiesField->second.get_if<ReferenceJson::array_t>();
            const auto mappingsField = object->find("AssetPathReferences");
            auto* mappings = mappingsField == object->end() ? nullptr :
                mappingsField->second.get_if<ReferenceJson::array_t>();
            if (!entities || (mappingsField != object->end() && !mappings))
                return result;

            using Selector = std::tuple<std::uint64_t, std::string, std::string>;
            using FieldAddress = std::pair<const ReferenceJson::object_t*, std::string>;
            std::map<Selector, FieldAddress> selectors;
            std::set<std::uint64_t> entityIds;
            for (auto& entity : *entities)
            {
                auto* entityFields = entity.get_if<ReferenceJson::object_t>();
                if (!entityFields) return result;
                const auto idField = entityFields->find("Id");
                const auto* id = idField == entityFields->end() ? nullptr :
                    idField->second.get_if<std::uint64_t>();
                const auto componentsField = entityFields->find("Components");
                auto* components = componentsField == entityFields->end() ? nullptr :
                    componentsField->second.get_if<ReferenceJson::array_t>();
                if (!id || *id == 0 || !entityIds.insert(*id).second || !components)
                    return result;

                for (auto& component : *components)
                {
                    auto* componentFields = component.get_if<ReferenceJson::object_t>();
                    if (!componentFields) return result;
                    const auto typeField = componentFields->find("Type");
                    const auto* type = typeField == componentFields->end() ? nullptr :
                        typeField->second.get_if<std::string>();
                    const auto dataField = componentFields->find("Data");
                    auto* data = dataField == componentFields->end() ? nullptr :
                        dataField->second.get_if<ReferenceJson::object_t>();
                    if (!type || !data) return result;
                    if (!type->starts_with("Engine::")) continue;
                    const char* directKey = nullptr;
                    if (*type == "Engine::AnimatorComponent") directKey = "controllerPath";
                    else if (*type == "Engine::ActionTimelineComponent") directKey = "timelinePath";
                    else if (*type == "Engine::PrefabInstanceComponent") directKey = "prefabAssetPath";
                    else if (*type == "Engine::GraphBindingComponent") directKey = "graphFile";
                    else if (*type == "Engine::NativeScriptComponent")
                    {
                        const auto managed = data->find("csharpScriptFile");
                        if (managed != data->end() && !managed->second.get_if<std::string>()) return result;
                        directKey = "luaScriptFile";
                    }
                    else if (*type == "Engine::TerrainComponent") directKey = "DataPath";
                    if (directKey)
                    {
                        const auto direct = data->find(directKey);
                        if (direct != data->end() && !direct->second.get_if<std::string>()) return result;
                    }
                    const auto componentName = "Engine." + type->substr(8);
                    bool valid = true;
                    VisitComponentAndHandleReferences(component, [&](const auto& fields, const char* key, ReferenceKind kind)
                    {
                        if (kind == ReferenceKind::Handle || &fields != data) return;
                        const auto selector = Selector{ *id, componentName, key };
                        if (!selectors.emplace(selector, FieldAddress{ &fields, key }).second)
                        {
                            valid = false;
                            return;
                        }
                        DirectPreviewBinding binding;
                        binding.Label = "Entity[" + std::to_string(*id) + "]." + componentName + "." + key;
                        binding.EntityId = *id;
                        binding.Component = componentName;
                        binding.Property = key;
                        binding.Kind = kind;
                        result.Fields[&fields].emplace(key, std::move(binding));
                    }, true);
                    if (!valid) return result;
                }
            }

            if (!mappings)
            {
                result.Valid = true;
                return result;
            }
            std::set<Selector> used;
            for (auto& mapping : *mappings)
            {
                auto* fields = mapping.get_if<ReferenceJson::object_t>();
                if (!fields) return result;
                const auto readString = [&](const char* name) -> const std::string*
                {
                    const auto field = fields->find(name);
                    return field == fields->end() ? nullptr : field->second.get_if<std::string>();
                };
                const auto idField = fields->find("EntityId");
                const auto* entityId = idField == fields->end() ? nullptr :
                    idField->second.get_if<std::uint64_t>();
                const auto* component = readString("Component");
                const auto* property = readString("Property");
                const auto* path = readString("AssetPath");
                const auto* idText = readString("AssetId");
                Engine::AssetId id;
                if (!entityId || *entityId == 0 || !component || !property || !path || path->empty() ||
                    !idText || !Engine::AssetId::TryParse(*idText, id))
                    return result;
                const Selector selector{ *entityId, *component, *property };
                const auto target = selectors.find(selector);
                if (!used.insert(selector).second || target == selectors.end())
                    return result;
                const auto& [targetFields, targetKey] = target->second;
                if (targetFields->at(targetKey).get_string() != *path)
                    return result;
                auto& binding = result.Fields.at(targetFields).at(targetKey);
                binding.HasId = true;
                binding.Id = id;
            }
            result.Valid = true;
            return result;
        }

        DirectPreviewBindings ReadResourcePreviewBindings(ReferenceJson& document, bool includeUnmapped = false)
        {
            DirectPreviewBindings result;
            auto& root = document.get_object();
            const auto mappingField = root.find("AssetPathReferences");
            if (mappingField == root.end() && !includeUnmapped)
                return result;
            const auto header = root.find("AssetHeader");
            if (header == root.end() || !header->second.is_object())
                return result;
            const auto& headerFields = header->second.get_object();
            const auto typeField = headerFields.find("ResourceType");
            const auto* type = typeField == headerFields.end() ? nullptr :
                typeField->second.get_if<std::uint64_t>();
            if (!type)
                return result;
            const bool material = *type == static_cast<std::uint64_t>(Engine::EResourceType::Material) ||
                *type == static_cast<std::uint64_t>(Engine::EResourceType::MaterialInstance);
            const bool shader = *type == static_cast<std::uint64_t>(Engine::EResourceType::Shader);
            const bool timeline = *type == static_cast<std::uint64_t>(Engine::EResourceType::ActionTimeline);
            if (!material && !shader && !timeline)
                return result;
            result.Applicable = true;

            auto* mappings = mappingField == root.end() ? nullptr :
                mappingField->second.get_if<ReferenceJson::array_t>();
            if (mappingField != root.end() &&
                (!mappings || (material && mappings->size() != 1) || (shader && mappings->empty())))
                return result;

            using FieldAddress = std::pair<const ReferenceJson::object_t*, std::string>;
            std::map<std::string, FieldAddress> selectors;
            const bool validFields = VisitResourceDirectPaths(document,
                [&](const auto& fields, const char* key, ReferenceKind, const std::string& selector)
                {
                    selectors.emplace(selector, FieldAddress{ &fields, key });
                    result.Fields[&fields].emplace(key, DirectPreviewBinding{ selector, false });
                });
            if (!validFields)
                return result;

            if (!mappings)
            {
                result.Valid = true;
                return result;
            }
            std::set<std::string> used;
            for (const auto& mapping : *mappings)
            {
                const auto* fields = mapping.get_if<ReferenceJson::object_t>();
                if (!fields) return result;
                const auto readString = [&](const char* name) -> const std::string*
                {
                    const auto field = fields->find(name);
                    return field == fields->end() ? nullptr : field->second.get_if<std::string>();
                };
                const auto* selector = readString("FieldPath");
                const auto* path = readString("AssetPath");
                const auto* idText = readString("AssetId");
                Engine::AssetId id;
                if (!selector || !path || path->empty() || !idText || !Engine::AssetId::TryParse(*idText, id))
                    return result;
                const auto target = selectors.find(*selector);
                if (!used.insert(*selector).second || target == selectors.end())
                    return result;
                const auto& [targetFields, targetKey] = target->second;
                if (targetFields->at(targetKey).get_string() != *path)
                    return result;
                auto& binding = result.Fields.at(targetFields).at(targetKey);
                binding.HasId = true;
                binding.Id = id;
            }
            result.Valid = true;
            return result;
        }

        enum class AssetIdResolutionResult { NoId, Found, Invalid, NotFound, Ambiguous, NotReady };

        AssetIdResolutionResult ResolveReferenceId(const std::string& reference, ReferenceKind kind,
            const ReferenceIds& references, std::string& outCurrentUri, Engine::AssetId& outId)
        {
            const auto entry = references.find({ reference, kind });
            if (entry == references.end())
                return AssetIdResolutionResult::NoId;
            if (!entry->second.IsValid || entry->second.IsConflicting)
                return AssetIdResolutionResult::Invalid;

            outId = entry->second.Id;
            auto* resolver = Engine::GetAssetIdResolver();
            if (resolver == nullptr)
                return AssetIdResolutionResult::NotReady;

            Engine::AssetId hintId;
            if (resolver->FindId(Engine::Utf8ToPath(reference).wstring(), hintId) && hintId == outId)
            {
                outCurrentUri = reference;
                return AssetIdResolutionResult::Found;
            }

            std::wstring currentUri;
            switch (resolver->FindPath(outId, currentUri))
            {
            case Engine::AssetIdLookup::Found:
                outCurrentUri = Engine::Unicode::WideToUtf8(currentUri);
                return AssetIdResolutionResult::Found;
            case Engine::AssetIdLookup::NotFound:
                return AssetIdResolutionResult::NotFound;
            case Engine::AssetIdLookup::Ambiguous:
                return AssetIdResolutionResult::Ambiguous;
            case Engine::AssetIdLookup::NotReady:
                return AssetIdResolutionResult::NotReady;
            }
            return AssetIdResolutionResult::NotReady;
        }

        EAssetReferenceIssueType ToAssetIdIssueType(AssetIdResolutionResult result)
        {
            switch (result)
            {
            case AssetIdResolutionResult::Invalid: return EAssetReferenceIssueType::InvalidAssetId;
            case AssetIdResolutionResult::NotFound: return EAssetReferenceIssueType::AssetIdNotFound;
            case AssetIdResolutionResult::Ambiguous: return EAssetReferenceIssueType::DuplicateAssetId;
            case AssetIdResolutionResult::NotReady: return EAssetReferenceIssueType::AssetIdIndexNotReady;
            default: return EAssetReferenceIssueType::InvalidAssetId;
            }
        }

        bool IsInAssetTree(const std::filesystem::path& file, const std::filesystem::path& root)
        {
            const auto relative = file.lexically_relative(root);
            return !relative.empty() && !relative.has_root_path() && *relative.begin() != "..";
        }

        bool IsEmptyDirectory(const std::filesystem::path& path)
        {
            std::error_code error;
            if (!std::filesystem::is_directory(path, error) || error)
                return false;
            const std::filesystem::directory_iterator entries(path, error);
            return !error && entries == std::filesystem::directory_iterator{};
        }

        bool IsMountedReference(const std::filesystem::path& file)
        {
            using Path = Engine::PlatformPath;
            const auto uri = Path::ToVirtualUri(file);
            if (Path::IsVirtualUri(uri))
                return true;

            // 구형 프로젝트는 두 마운트가 같은 Resources 디렉터리를 사용할 수 있다.
            const auto& root = Path::GetProjectAssetRoot();
            if (root != Path::GetEngineResourceRoot() || root.empty())
                return false;
            return IsInAssetTree(Path::Normalize(file), Path::Normalize(root));
        }

        bool LookupAssetIdForMigration(Engine::IAssetIdResolver* resolver, const std::wstring& uriOrPath,
            Engine::AssetId& outId, EAssetReferenceMigrationStatus& outFailureStatus)
        {
            switch (resolver->LookupId(uriOrPath, outId))
            {
            case Engine::AssetIdLookup::Found:
                if (outId.IsValid())
                    return true;
                outFailureStatus = EAssetReferenceMigrationStatus::MissingAssetId;
                return false;
            case Engine::AssetIdLookup::Ambiguous:
                outFailureStatus = EAssetReferenceMigrationStatus::DuplicateAssetId;
                return false;
            case Engine::AssetIdLookup::NotReady:
                outFailureStatus = EAssetReferenceMigrationStatus::AssetIdIndexNotReady;
                return false;
            case Engine::AssetIdLookup::NotFound:
            default:
                outFailureStatus = EAssetReferenceMigrationStatus::MissingAssetId;
                return false;
            }
        }

        void ClassifyLegacyReference(AssetReferenceMigrationItem& item, ReferenceKind kind,
            const std::filesystem::path& root, Engine::IAssetIdResolver* resolver)
        {
            namespace fs = std::filesystem;
            using Path = Engine::PlatformPath;
            const auto rawPath = Engine::Utf8ToPath(item.TargetReference);
            if (!Path::IsVirtualUri(rawPath.wstring()) && rawPath.has_root_path() && !IsMountedReference(rawPath))
            {
                item.Status = EAssetReferenceMigrationStatus::ExternalPath;
                return;
            }

            std::error_code error;
            const auto target = fs::canonical(ResolveDocumentReference(rawPath, kind), error);
            if (error || !fs::is_regular_file(target, error))
            {
                item.Status = EAssetReferenceMigrationStatus::MissingTarget;
                return;
            }
            item.ResolvedTarget = target;
            if (!IsMountedReference(target) || !IsInAssetTree(target, root))
            {
                item.Status = EAssetReferenceMigrationStatus::OutsideProjectRoot;
                return;
            }
            if (!resolver)
            {
                item.Status = EAssetReferenceMigrationStatus::AssetIdIndexNotReady;
                return;
            }

            Engine::AssetId id;
            EAssetReferenceMigrationStatus lookupFailure = EAssetReferenceMigrationStatus::MissingAssetId;
            if (!LookupAssetIdForMigration(resolver, rawPath.wstring(), id, lookupFailure))
            {
                item.Status = lookupFailure;
                return;
            }
            std::wstring currentUri;
            switch (resolver->FindPath(id, currentUri))
            {
            case Engine::AssetIdLookup::NotFound:
                item.Status = EAssetReferenceMigrationStatus::AssetIdNotFound;
                return;
            case Engine::AssetIdLookup::Ambiguous:
                item.Status = EAssetReferenceMigrationStatus::DuplicateAssetId;
                return;
            case Engine::AssetIdLookup::NotReady:
                item.Status = EAssetReferenceMigrationStatus::AssetIdIndexNotReady;
                return;
            case Engine::AssetIdLookup::Found:
                break;
            }
            const auto currentTarget = fs::canonical(ResolveDocumentReference(fs::path(currentUri), kind), error);
            if (error || !fs::is_regular_file(currentTarget, error))
                item.Status = EAssetReferenceMigrationStatus::AssetIdNotFound;
            else if (!IsMountedReference(currentTarget) || !IsInAssetTree(currentTarget, root))
                item.Status = EAssetReferenceMigrationStatus::OutsideProjectRoot;
            else if (!Path::IsSamePath(currentTarget, target))
                item.Status = EAssetReferenceMigrationStatus::IdentityPathMismatch;
            else
            {
                item.ResolvedTarget = currentTarget;
                item.AssetId = id.ToString();
                item.Status = EAssetReferenceMigrationStatus::Ready;
            }
        }

        void ClassifyExistingReference(AssetReferenceMigrationItem& item, const Engine::AssetId& id,
            const std::filesystem::path& root, Engine::IAssetIdResolver* resolver)
        {
            namespace fs = std::filesystem;
            using Path = Engine::PlatformPath;
            using Status = EAssetReferenceMigrationStatus;
            item.AssetId = id.ToString();
            if (!resolver)
            {
                item.Status = Status::AssetIdIndexNotReady;
                return;
            }
            std::wstring currentUri;
            switch (resolver->FindPath(id, currentUri))
            {
            case Engine::AssetIdLookup::NotFound: item.Status = Status::AssetIdNotFound; return;
            case Engine::AssetIdLookup::Ambiguous: item.Status = Status::DuplicateAssetId; return;
            case Engine::AssetIdLookup::NotReady: item.Status = Status::AssetIdIndexNotReady; return;
            case Engine::AssetIdLookup::Found: break;
            default: item.Status = Status::AssetIdIndexNotReady; return;
            }
            if (!Path::IsProjectUri(currentUri))
            {
                item.Status = Status::OutsideProjectRoot;
                return;
            }
            std::error_code error;
            const auto target = fs::canonical(Path::ResolveUri(fs::path(currentUri)), error);
            if (error || !fs::is_regular_file(target, error))
            {
                item.Status = Status::AssetIdNotFound;
                return;
            }
            if (!IsMountedReference(target) || !IsInAssetTree(target, root))
            {
                item.Status = Status::OutsideProjectRoot;
                return;
            }
            item.ResolvedTarget = target;
            Engine::AssetId resolvedId;
            EAssetReferenceMigrationStatus lookupFailure = Status::MissingAssetId;
            if (!LookupAssetIdForMigration(resolver, currentUri, resolvedId, lookupFailure))
            {
                item.Status = lookupFailure;
                return;
            }
            if (resolvedId != id)
            {
                item.Status = Status::IdentityPathMismatch;
                return;
            }
            item.Status = Status::Ready;
        }

        void ReportUnreadableDocument(const std::filesystem::path& source, AssetReferenceScan& scan)
        {
            AssetReferenceIssue issue;
            issue.SourceFile = Engine::PlatformPath::ToProjectRelative(source);
            issue.IssueType = EAssetReferenceIssueType::UnreadableDocument;
            scan.Issues.push_back(std::move(issue));
        }

        bool IsIncompleteReferenceScanIssue(EAssetReferenceIssueType type)
        {
            return type == EAssetReferenceIssueType::UnreadableDocument ||
                type == EAssetReferenceIssueType::InvalidAssetId ||
                type == EAssetReferenceIssueType::AssetIdNotFound ||
                type == EAssetReferenceIssueType::DuplicateAssetId ||
                type == EAssetReferenceIssueType::AssetIdIndexNotReady;
        }

        void InspectReferenceDocument(const std::filesystem::path& source, const ReferenceJson& document,
            AssetReferenceScan& scan)
        {
            using Path = Engine::PlatformPath;
            using Issue = EAssetReferenceIssueType;

            const auto relativeSource = Path::ToProjectRelative(source);
            std::set<std::filesystem::path> targets;
            ReferenceIds referenceIds;
            std::vector<SerializedReferenceIdIssue> idIssues;
            CollectSerializedReferenceIds(document, referenceIds, idIssues);
            std::set<ReferenceIdKey> invalidIdReferences;
            for (const auto& idIssue : idIssues)
            {
                invalidIdReferences.emplace(idIssue.Reference, idIssue.Kind);
                AssetReferenceIssue issue;
                issue.SourceFile = relativeSource;
                issue.PropertyName = idIssue.Property;
                issue.TargetReference = idIssue.Reference;
                issue.IssueType = Issue::InvalidAssetId;
                scan.Issues.push_back(std::move(issue));
            }

            for (const auto& [identity, property] : ReadReferenceFields(document, true))
            {
                const auto& [reference, kind] = identity;
                if (IsBuiltinResourceIdentifier(reference))
                    continue;
                if (invalidIdReferences.contains({ reference, kind }))
                    continue;

                AssetReferenceIssue issue;
                issue.SourceFile = relativeSource;
                issue.PropertyName = property;
                issue.TargetReference = reference;

                std::string currentReference;
                Engine::AssetId id;
                const auto idResult = ResolveReferenceId(reference, kind, referenceIds, currentReference, id);
                if (idResult != AssetIdResolutionResult::NoId && idResult != AssetIdResolutionResult::Found)
                {
                    issue.IssueType = ToAssetIdIssueType(idResult);
                    if (id.IsValid())
                        issue.TargetReference += " [AssetId " + id.ToString() + "]";
                    scan.Issues.push_back(std::move(issue));
                    continue;
                }

                const auto rawPath = Engine::Utf8ToPath(idResult == AssetIdResolutionResult::Found ?
                    currentReference : reference);
                const bool hasUri = Path::IsVirtualUri(rawPath.wstring());
                if (!hasUri && rawPath.has_root_path() && !IsMountedReference(rawPath))
                {
                    issue.IssueType = Issue::ExternalAbsolutePath;
                }
                else
                {
                    const auto resolved = ResolveDocumentReference(rawPath, kind);
                    std::error_code error;
                    const auto target = std::filesystem::canonical(resolved, error);
                    if (!error && std::filesystem::is_regular_file(target, error))
                    {
                        if (IsMountedReference(target))
                        {
                            if (targets.insert(target).second)
                                scan.References.push_back({ source, target });
                            continue;
                        }
                        issue.IssueType = Issue::OutsideRuntimeRoots;
                    }
                    else
                    {
                        const auto ext = rawPath.extension();
                        issue.IssueType = kind == ReferenceKind::Handle && !hasUri && (!rawPath.has_extension() ||
                            ext == ".bammat" || ext == ".bammatinst") ? Issue::InvalidExtension : Issue::MissingFile;
                    }
                }

                if (!hasUri && kind == ReferenceKind::Handle && issue.IssueType != Issue::OutsideRuntimeRoots &&
                    IsInAssetTree(source, Path::Normalize(Path::GetProjectAssetRoot())) && !Path::IsReadOnlyTarget(source) &&
                    AssetReferenceValidator::TryResolveFallbackPath(reference, issue.SuggestedFix))
                {
                    issue.CanAutoFix = true;
                }
                scan.Issues.push_back(std::move(issue));
            }
        }

        void InspectProjectDocument(const std::filesystem::path& source, AssetReferenceScan& scan,
            AssetReferenceScanTiming* timing)
        {
            using Clock = std::chrono::steady_clock;
            using Milliseconds = std::chrono::duration<double, std::milli>;
            const auto started = timing ? Clock::now() : Clock::time_point{};
            Clock::time_point parsed, inspected;
            {
                ReferenceJson document;
                const bool read = ReadReferenceDocument(source, document);
                if (timing) parsed = Clock::now();

                if (read)
                    InspectReferenceDocument(source, document, scan);
                else
                    ReportUnreadableDocument(source, scan);
                if (timing) inspected = Clock::now();
            }

            if (timing)
            {
                ++timing->Documents;
                timing->ReadParseMs += Milliseconds((parsed - started) + (Clock::now() - inspected)).count();
                timing->ResolveMs += Milliseconds(inspected - parsed).count();
            }
        }

        using RepairRequests = std::map<std::string, const AssetReferenceIssue*>;

        size_t PrepareReferenceRepair(AssetReferenceEdit& edit, const RepairRequests& requests)
        {
            ReferenceJson document;
            if (!ReadTextFile(edit.BeforePath, edit.BeforeText) || !ParseReferenceDocument(edit.BeforeText, document))
                return 0;

            AssetReferenceScan current;
            InspectReferenceDocument(edit.BeforePath, document, current);
            std::map<std::string, std::string> replacements;
            for (const auto& issue : current.Issues)
            {
                const auto request = requests.find(issue.TargetReference);
                if (issue.CanAutoFix && request != requests.end() && request->second->IssueType == issue.IssueType &&
                    request->second->SuggestedFix == issue.SuggestedFix)
                {
                    replacements.emplace(issue.TargetReference, Engine::Unicode::WideToUtf8(issue.SuggestedFix.wstring()));
                }
            }
            if (replacements.empty())
                return 0;

            size_t count = 0;
            VisitDocumentReferences(document, [&](auto& fields, const char* key, ReferenceKind kind)
            {
                if (kind != ReferenceKind::Handle)
                    return;
                const auto replacement = replacements.find(fields.at(key).get_string());
                if (replacement == replacements.end())
                    return;

                for (const char* alias : { "AssetKey", "AssetPath" })
                {
                    const auto field = fields.find(alias);
                    if (field != fields.end())
                    {
                        const auto* value = field->second.template get_if<std::string>();
                        if (value && *value == replacement->first)
                            field->second = replacement->second;
                    }
                }
                ++count;
            });
            if (count == 0 || glz::write_json(document, edit.AfterText))
                return 0;
            if (edit.BeforeText.starts_with("\xEF\xBB\xBF"))
                edit.AfterText.insert(0, "\xEF\xBB\xBF");
            return count;
        }
    }

    bool AssetReferenceValidator::TryResolveFallbackPath(const std::string& brokenPath, std::filesystem::path& outResolvedPath)
    {
        namespace fs = std::filesystem;
        using Path = Engine::PlatformPath;
        if (brokenPath.empty())
            return false;

        const auto target = Engine::Utf8ToPath(brokenPath);
        const auto mountedFile = [](const fs::path& candidate) -> fs::path
        {
            std::error_code error;
            const auto file = fs::canonical(Path::ResolveUri(candidate), error);
            if (error || !fs::is_regular_file(file, error) || !IsMountedReference(file))
                return {};
            return file;
        };

        fs::path match;
        if (target.is_absolute())
            match = mountedFile(target);

        if (match.empty() && !target.has_extension())
        {
            for (const auto* extension : { L".bammat.json", L".bammatinst.json", L".bammesh.json",
                L".bammodel.json", L".bamsprite.json", L".bamfoliage.json", L".json" })
            {
                auto candidate = target;
                candidate += extension;
                auto file = mountedFile(candidate);
                if (file.empty())
                    continue;
                if (!match.empty() && !Path::IsSamePath(match, file))
                    return false;
                match = std::move(file);
            }
        }

        if (match.empty())
        {
            const auto extension = target.extension().wstring();
            if (extension == L".bammat" || extension == L".bammatinst" ||
                extension == L".bammesh" || extension == L".bammodel" || extension == L".bamfoliage")
            {
                auto candidate = target;
                candidate += L".json";
                match = mountedFile(candidate);
            }
        }

        if (match.empty())
            return false;
        const fs::path proposed(Path::ToVirtualUri(match));
        if (proposed == target)
            return false;
        outResolvedPath = proposed;
        return true;
    }

    std::vector<AssetReferenceIssue> AssetReferenceValidator::ValidateFile(const std::filesystem::path& filePath)
    {
        AssetReferenceScan scan;
        std::error_code error;
        const auto source = std::filesystem::canonical(filePath, error);
        InspectProjectDocument(error ? filePath : source, scan, nullptr);
        return std::move(scan.Issues);
    }

    std::vector<AssetReferenceIssue> AssetReferenceValidator::ValidateBuildScene(const std::filesystem::path& scenePath,
        std::vector<std::filesystem::path>* referencedFiles, bool* hasBundleReferences)
    {
        return ValidateBuildRoot(scenePath, true, referencedFiles, hasBundleReferences);
    }

    std::vector<AssetReferenceIssue> AssetReferenceValidator::ValidateBuildAsset(const std::filesystem::path& assetPath,
        std::vector<std::filesystem::path>* referencedFiles, bool* hasBundleReferences)
    {
        return ValidateBuildRoot(assetPath, false, referencedFiles, hasBundleReferences);
    }

    std::vector<AssetReferenceIssue> AssetReferenceValidator::ValidateBuildRoot(const std::filesystem::path& rootPath,
        bool isScene, std::vector<std::filesystem::path>* referencedFiles, bool* hasBundleReferences)
    {
        namespace fs = std::filesystem;
        using Path = Engine::PlatformPath;
        using Issue = EAssetReferenceIssueType;

        std::vector<AssetReferenceIssue> issues;
        if (referencedFiles)
            referencedFiles->clear();
        if (hasBundleReferences)
            *hasBundleReferences = false;
        const auto report = [&](const fs::path& source, const std::string& target, Issue type)
            {
                AssetReferenceIssue issue{};
                issue.SourceFile = source;
                issue.TargetReference = target;
                issue.IssueType = type;
                issues.push_back(std::move(issue));
            };

        std::error_code ec;
        const auto root = fs::canonical(rootPath, ec);
        if (ec || !fs::is_regular_file(root, ec))
        {
            report(rootPath, {}, Issue::UnreadableDocument);
            return issues;
        }

        const auto rootUri = Path::ToVirtualUri(root);
        if (!Path::IsProjectUri(rootUri) && (isScene || !Path::IsMountUri(rootUri)))
        {
            report(root, {}, Issue::OutsideRuntimeRoots);
            return issues;
        }

        if (!isScene && !IsReferenceDocumentPath(root) && !IsBeveReferenceDocumentPath(root))
            return issues;

        std::vector<fs::path> pending{ root };
        std::set<fs::path> visited;
        std::set<fs::path> collected;

        while (!pending.empty())
        {
            const auto source = std::move(pending.back());
            pending.pop_back();
            if (!visited.insert(source).second)
                continue;

            glz::generic_u64 document;
            if (!ReadReferenceDocument(source, document))
            {
                report(source, {}, Issue::UnreadableDocument);
                continue;
            }

            if (isScene && source == root && !document.get_object().contains("Scene"))
            {
                report(source, {}, Issue::UnreadableDocument);
                continue;
            }

            std::vector<BundleDependency> bundleDependencies;
            CollectBundleDependencies(document, source, bundleDependencies);
            if (hasBundleReferences && !bundleDependencies.empty())
                *hasBundleReferences = true;
            for (const auto& dependency : bundleDependencies)
            {
                if (!dependency.Error.empty())
                {
                    report(source, dependency.Error, Issue::UnreadableDocument);
                    continue;
                }
                const auto uri = Path::ToVirtualUri(dependency.Target);
                if (!Path::IsProjectUri(uri) && !Path::IsEngineUri(uri) && !Path::IsMountUri(uri))
                {
                    report(source, Engine::Unicode::WideToUtf8(dependency.Target.wstring()), Issue::OutsideRuntimeRoots);
                    continue;
                }
                if (referencedFiles && collected.insert(dependency.Target).second)
                    referencedFiles->push_back(dependency.Target);
                if (IsReferenceDocumentPath(dependency.Target) || IsBeveReferenceDocumentPath(dependency.Target))
                    pending.push_back(dependency.Target);
            }

            ReferenceIds referenceIds;
            std::vector<SerializedReferenceIdIssue> idIssues;
            CollectSerializedReferenceIds(document, referenceIds, idIssues);
            std::set<ReferenceIdKey> invalidIdReferences;
            for (const auto& idIssue : idIssues)
            {
                invalidIdReferences.emplace(idIssue.Reference, idIssue.Kind);
                report(source, idIssue.Reference, Issue::InvalidAssetId);
            }

            for (const auto& referenceField : ReadReferenceFields(document, true))
            {
                const auto& [reference, kind] = referenceField.first;
                if (IsBuiltinResourceIdentifier(reference))
                    continue;
                if (invalidIdReferences.contains({ reference, kind }))
                    continue;

                std::string currentReference;
                Engine::AssetId id;
                const auto idResult = ResolveReferenceId(reference, kind, referenceIds, currentReference, id);
                if (idResult != AssetIdResolutionResult::NoId && idResult != AssetIdResolutionResult::Found)
                {
                    const auto target = id.IsValid() ?
                        reference + " [AssetId " + id.ToString() + "]" : reference;
                    report(source, target, ToAssetIdIssueType(idResult));
                    continue;
                }

                const auto rawPath = Engine::Utf8ToPath(idResult == AssetIdResolutionResult::Found ?
                    currentReference : reference);
                if (!Path::IsVirtualUri(rawPath.wstring()) && rawPath.has_root_path())
                {
                    const auto virtualUri = Path::ToVirtualUri(rawPath);
                    if (!Path::IsProjectUri(virtualUri) && !Path::IsEngineUri(virtualUri) && !Path::IsMountUri(virtualUri))
                    {
                        report(source, reference, Issue::ExternalAbsolutePath);
                        continue;
                    }
                }

                const auto resolved = ResolveDocumentReference(rawPath, kind);
                const auto file = fs::canonical(resolved, ec);
                if (ec || !fs::is_regular_file(file, ec))
                {
                    report(source, reference, Issue::MissingFile);
                    continue;
                }

                const auto uri = Path::ToVirtualUri(file);
                if (!Path::IsProjectUri(uri) && !Path::IsEngineUri(uri) && !Path::IsMountUri(uri))
                {
                    report(source, reference, Issue::OutsideRuntimeRoots);
                    continue;
                }

                if (referencedFiles && collected.insert(file).second)
                    referencedFiles->push_back(file);
                if (kind == ReferenceKind::AnimatorController || kind == ReferenceKind::Graph ||
                    IsReferenceDocumentPath(file) || IsBeveReferenceDocumentPath(file))
                    pending.push_back(file);
            }
        }

        return issues;
    }

    EBundleDocumentProbe AssetReferenceValidator::ProbeBundleDocument(const std::filesystem::path& path)
    {
        if (!IsBundleDocumentPath(path))
            return EBundleDocumentProbe::NotApplicable;

        std::string bytes;
        if (!ReadTextFile(path, bytes))
            return EBundleDocumentProbe::Unreadable;
        return ProbeBundleDocumentContents(path, bytes);
    }

    EBundleDocumentProbe AssetReferenceValidator::ProbeBundleDocumentContents(
        const std::filesystem::path& path, std::string_view bytes)
    {
        if (!IsBundleDocumentPath(path))
            return EBundleDocumentProbe::NotApplicable;
        if (bytes.empty())
            return EBundleDocumentProbe::Unreadable;

        archive::detail::ArchiveValue value;
        bool decoded = false;
        if (IsBeveReferenceDocumentPath(path))
        {
            const auto result = glz::read_beve(value, bytes);
            decoded = !result && result.count == bytes.size();
        }
        if (!decoded)
        {
            if (bytes.starts_with("\xEF\xBB\xBF")) bytes.remove_prefix(3);
            const std::string text(bytes);
            archive::detail::ArchiveValue json;
            decoded = !glz::validate_json(text) && !glz::read_json(json, text);
            if (decoded) value = std::move(json);
        }
        if (!decoded)
            return EBundleDocumentProbe::Unreadable;
        return ContainsBundleMarker(value) ? EBundleDocumentProbe::HasBundleReference
            : EBundleDocumentProbe::NoBundleReference;
    }

    bool AssetReferenceValidator::IsBundleDocumentPath(const std::filesystem::path& path)
    {
        return IsReferenceDocumentPath(path) || IsBeveReferenceDocumentPath(path);
    }

    BundlePakProbeResult AssetReferenceValidator::ProbeBundlePak(const Engine::PakReader& reader)
    {
        if (!reader.IsMounted())
            return { EBundleDocumentProbe::Unreadable, {} };
        std::vector<std::uint8_t> bytes;
        for (const auto& entry : reader.GetEntries())
        {
            const auto path = Engine::Utf8ToPath(entry.Uri);
            if (!IsBundleDocumentPath(path))
                continue;
            if (reader.ReadEntry(entry.Uri, bytes) != Engine::EResult::Success)
                return { EBundleDocumentProbe::Unreadable, entry.Uri };
            const std::string_view contents = bytes.empty() ? std::string_view{}
                : std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            const auto result = ProbeBundleDocumentContents(path, contents);
            if (result != EBundleDocumentProbe::NoBundleReference)
                return { result, entry.Uri };
        }
        return {};
    }

    bool AssetReferenceValidator::IsReferenceDocumentPath(const std::filesystem::path& path)
    {
        const auto extension = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.extension().wstring()));
        return extension == ".json" || extension == ".animator" || extension == ".bamanimator" ||
            extension == ".actiontimeline" || extension == ".bamgraph";
    }

    namespace
    {
        bool IsSaveStagingPath(const std::filesystem::path& path)
        {
            const auto matches = [](std::wstring_view name, std::wstring_view prefix)
            {
                if (!name.starts_with(prefix)) return false;
                const auto suffix = name.substr(prefix.size());
                const auto separator = suffix.find(L'-');
                if (separator == 0 || separator == suffix.npos || separator + 1 >= suffix.size()) return false;
                const auto isDigit = [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; };
                return std::ranges::all_of(suffix.substr(0, separator), isDigit) &&
                    std::ranges::all_of(suffix.substr(separator + 1), isDigit);
            };
            const auto name = path.filename().wstring();
            const auto parent = path.parent_path().filename().wstring();
            return matches(name, L".archive-save-") || matches(name, L".bamgraph-save-") ||
                (name == L"document.tmp" && matches(parent, L".archive-save-")) ||
                (name == L"graph.tmp" && matches(parent, L".bamgraph-save-"));
        }
    }

    void AssetReferenceChanges::ObserveFile(std::filesystem::path path, bool inProject, bool membershipChanged)
    {
        if (RequiresFullScan) return;
        const bool isDocument = inProject && AssetReferenceValidator::IsReferenceDocumentPath(path);
        if ((!isDocument && !membershipChanged) || IsSaveStagingPath(path)) return;

        if (isDocument) AddDocument(std::move(path));
        else RequireFullScan();
    }

    void AssetReferenceChanges::RequireFullScan()
    {
        RequiresFullScan = true;
        Documents.clear();
    }

    void AssetReferenceChanges::AddDocument(std::filesystem::path path)
    {
        if (RequiresFullScan || std::ranges::find(Documents, path) != Documents.end()) return;
        constexpr std::size_t maxDocumentsPerRefresh = 64;
        if (Documents.size() == maxDocumentsPerRefresh)
        {
            RequireFullScan();
            return;
        }
        Documents.push_back(std::move(path));
    }

    void AssetReferenceChanges::Merge(AssetReferenceChanges changes)
    {
        if (changes.RequiresFullScan)
            RequireFullScan();
        else
            for (auto& path : changes.Documents)
                AddDocument(std::move(path));
    }

    AssetReferenceScan AssetReferenceValidator::ScanProject(AssetReferenceScanTiming* timing,
        AssetReferenceScanIndex* index)
    {
        namespace fs = std::filesystem;
        using Path = Engine::PlatformPath;
        using Clock = std::chrono::steady_clock;
        using Milliseconds = std::chrono::duration<double, std::milli>;
        AssetReferenceScan scan;
        if (timing) *timing = {};
        if (index) *index = {};

        const auto started = timing ? Clock::now() : Clock::time_point{};
        const auto finishTiming = [&]
        {
            if (!timing) return;
            const auto elapsedMs = Milliseconds(Clock::now() - started).count();
            timing->TraversalMs = (std::max)(0.0, elapsedMs - timing->ReadParseMs - timing->ResolveMs);
            timing->References = scan.References.size();
            timing->Issues = scan.Issues.size();
        };

        std::error_code error;
        const auto root = fs::canonical(Path::GetProjectAssetRoot(), error);
        if (error || !fs::is_directory(root, error))
        {
            ReportUnreadableDocument(Path::GetProjectAssetRoot(), scan);
            finishTiming();
            return scan;
        }

        if (index)
        {
            index->Root = root;
            index->ProjectRoot = Path::GetProjectRoot();
            index->EngineRoot = Path::GetEngineResourceRoot();
            index->EditorRoot = Path::GetVirtualSchemeRoot(L"Editor");
        }
        // Keep scanning other directories if one subtree cannot be listed.
        std::set<fs::path> visited{ root };
        std::vector<fs::path> pending{ root };
        while (!pending.empty())
        {
            auto directory = std::move(pending.back());
            pending.pop_back();
            if (timing) ++timing->Directories;
            for (auto entry = fs::directory_iterator(directory, error);
                !error && entry != fs::directory_iterator{}; entry.increment(error))
            {
                std::error_code entryError;
                const auto status = entry->symlink_status(entryError);
                if (entryError)
                {
                    if (index) index->Root.clear();
                    ReportUnreadableDocument(entry->path(), scan);
                    continue;
                }
                if (fs::is_symlink(status))
                    continue;

                const bool isDirectory = fs::is_directory(status);
                if (isDirectory)
                {
                    const auto dirName = entry->path().filename().wstring();
                    if (dirName == L".git" || dirName == L"Temp" || dirName == L"Logs" || dirName == L"out")
                        continue;
                }
                const bool isDocument = fs::is_regular_file(status) && IsReferenceDocumentPath(entry->path());
                if (!isDirectory && !isDocument)
                    continue;

                // directory is already canonical and symlinks are skipped above, so entry->path() is canonical.
                const auto& source = entry->path();
                if (!IsInAssetTree(source, root))
                    continue;
                if (isDirectory && visited.insert(source).second)
                    pending.push_back(source);
                if (isDocument)
                {
                    if (index) index->Documents.insert(source);
                    InspectProjectDocument(source, scan, timing);
                }
            }
            if (error)
            {
                if (index) index->Root.clear();
                ReportUnreadableDocument(directory, scan);
            }
        }
        finishTiming();
        return scan;
    }

    AssetReferenceMigrationPreview AssetReferenceValidator::PreviewLegacyReferenceMigration()
    {
        namespace fs = std::filesystem;
        using Path = Engine::PlatformPath;

        AssetReferenceMigrationPreview preview;
        std::error_code error;
        const auto root = fs::canonical(Path::GetProjectAssetRoot(), error);
        if (error || !fs::is_directory(root, error))
        {
            preview.IsComplete = false;
            preview.Items.push_back({ Path::ToProjectRelative(Path::GetProjectAssetRoot()), {}, {}, {}, {},
                EAssetReferenceMigrationKind::Handle, EAssetReferenceMigrationStatus::UnreadableDocument });
            return preview;
        }

        auto* const resolver = Engine::GetAssetIdResolver();
        std::set<fs::path> visited{ root };
        std::vector<fs::path> pending{ root };
        while (!pending.empty())
        {
            auto directory = std::move(pending.back());
            pending.pop_back();
            std::error_code iterationError;
            for (auto entry = fs::directory_iterator(directory, iterationError);
                !iterationError && entry != fs::directory_iterator{}; entry.increment(iterationError))
            {
                std::error_code entryError;
                const auto status = entry->symlink_status(entryError);
                if (entryError)
                {
                    preview.IsComplete = false;
                    preview.Items.push_back({ Path::ToProjectRelative(entry->path()), {}, {}, {}, {},
                        EAssetReferenceMigrationKind::Handle, EAssetReferenceMigrationStatus::UnreadableDocument });
                    continue;
                }
                if (fs::is_symlink(status))
                    continue;

                if (fs::is_directory(status))
                {
                    const auto name = entry->path().filename().wstring();
                    if (name == L".git" || name == L"Temp" || name == L"Logs" || name == L"out")
                        continue;
                    if (visited.insert(entry->path()).second)
                        pending.push_back(entry->path());
                    continue;
                }

                if (!fs::is_regular_file(status) ||
                    (!IsReferenceDocumentPath(entry->path()) && !IsBeveReferenceDocumentPath(entry->path())))
                    continue;

                const auto& source = entry->path();
                ReferenceJson document;
                if (!ReadReferenceDocument(source, document))
                {
                    preview.IsComplete = false;
                    preview.Items.push_back({ Path::ToProjectRelative(source), {}, {}, {}, {},
                        EAssetReferenceMigrationKind::Handle, EAssetReferenceMigrationStatus::UnreadableDocument });
                    continue;
                }

                const auto mappingContainers = CountDirectPathMappingContainers(document);
                const auto sceneBindings = ReadScenePreviewBindings(document);
                const auto resourceBindings = ReadResourcePreviewBindings(document);
                const auto& directBindings = sceneBindings.Applicable ? sceneBindings : resourceBindings;
                const bool unverifiedBindings = mappingContainers != 0 &&
                    (mappingContainers != 1 || !directBindings.Applicable || !directBindings.Valid ||
                        (sceneBindings.Applicable && resourceBindings.Applicable));
                if (unverifiedBindings)
                {
                    AssetReferenceMigrationItem issue;
                    issue.SourceFile = Path::ToProjectRelative(source);
                    issue.PropertyName = "AssetPathReferences";
                    issue.Kind = EAssetReferenceMigrationKind::DirectPath;
                    issue.Status = EAssetReferenceMigrationStatus::UnverifiedDirectBinding;
                    preview.Items.push_back(std::move(issue));
                }
                VisitDocumentReferences(document, [&](const auto& fields, const char* key, ReferenceKind kind)
                {
                    const auto& reference = fields.at(key).get_string();
                    if (IsBuiltinResourceIdentifier(reference))
                        return;

                    AssetReferenceMigrationItem item;
                    item.SourceFile = Path::ToProjectRelative(source);
                    item.PropertyName = key;
                    item.TargetReference = reference;
                    item.Kind = kind == ReferenceKind::Handle ? EAssetReferenceMigrationKind::Handle :
                        EAssetReferenceMigrationKind::DirectPath;

                    if (kind == ReferenceKind::Handle)
                    {
                        const auto idField = fields.find("AssetId");
                        if (idField != fields.end())
                        {
                            const auto* text = idField->second.template get_if<std::string>();
                            Engine::AssetId id;
                            if (text && Engine::AssetId::TryParse(*text, id))
                                return;
                            item.Status = EAssetReferenceMigrationStatus::InvalidSerializedAssetId;
                            preview.Items.push_back(std::move(item));
                            return;
                        }
                    }
                    else if (mappingContainers != 0)
                    {
                        const auto component = directBindings.Fields.find(&fields);
                        if (unverifiedBindings || component == directBindings.Fields.end() ||
                            !component->second.contains(key))
                        {
                            item.Status = EAssetReferenceMigrationStatus::UnverifiedDirectBinding;
                            preview.Items.push_back(std::move(item));
                            return;
                        }
                        const auto& binding = component->second.at(key);
                        if (binding.HasId)
                            return;
                        item.PropertyName = binding.Label;
                    }

                    ClassifyLegacyReference(item, kind, root, resolver);
                    preview.Items.push_back(std::move(item));
                }, true);
            }

            if (iterationError)
            {
                preview.IsComplete = false;
                preview.Items.push_back({ Path::ToProjectRelative(directory), {}, {}, {}, {},
                    EAssetReferenceMigrationKind::Handle, EAssetReferenceMigrationStatus::UnreadableDocument });
            }
        }
        return preview;
    }

    EResourcePathMigrationPlanResult AssetReferenceValidator::PlanResourcePathMigration(
        const std::filesystem::path& path, ResourcePathMigrationPlan& plan)
    {
        namespace fs = std::filesystem;
        using Path = Engine::PlatformPath;
        using Result = EResourcePathMigrationPlanResult;
        plan = {};

        std::error_code error;
        const auto root = fs::canonical(Path::GetProjectAssetRoot(), error);
        if (error || !fs::is_directory(root, error))
            return Result::UnreadableDocument;
        const auto source = fs::canonical(path, error);
        if (error || !fs::is_regular_file(source, error))
            return Result::UnreadableDocument;
        const auto extension = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(source.extension().wstring()));
        if (!IsInAssetTree(source, root) || (extension != ".json" && extension != ".actiontimeline"))
            return Result::UnsupportedDocument;

        std::string before;
        ReferenceJson document;
        if (!ReadTextFile(source, before) || !ParseReferenceDocument(before, document))
            return Result::UnreadableDocument;
        MigrationJsonLocator locator(before);
        if (!locator.Locate())
            return Result::AmbiguousJson;
        const auto containerCount = CountDirectPathMappingContainers(document);
        if (containerCount > 1)
            return Result::InvalidMappings;
        const auto bindings = ReadResourcePreviewBindings(document, true);
        if (!bindings.Applicable)
            return Result::UnsupportedDocument;
        if (extension == ".actiontimeline")
        {
            const auto& header = document.get_object().at("AssetHeader").get_object();
            const auto* type = header.at("ResourceType").get_if<std::uint64_t>();
            if (!type || *type != static_cast<std::uint64_t>(Engine::EResourceType::ActionTimeline))
                return Result::UnsupportedDocument;
        }
        if (!bindings.Valid || (containerCount == 1 && !document.get_object().contains("AssetPathReferences")))
            return Result::InvalidMappings;

        ResourcePathMigrationPlan candidate;
        bool unresolved = false;
        bool invalidBinding = false;
        auto* const resolver = Engine::GetAssetIdResolver();
        VisitResourceDirectPaths(document, [&](const auto& fields, const char* key, ReferenceKind kind,
            const std::string& selector)
        {
            const auto& reference = fields.at(key).get_string();
            const auto field = bindings.Fields.find(&fields);
            if (field == bindings.Fields.end() || !field->second.contains(key))
            {
                invalidBinding = true;
                return;
            }
            AssetReferenceMigrationItem item;
            item.SourceFile = Path::ToProjectRelative(source);
            item.PropertyName = selector;
            item.TargetReference = reference;
            item.Kind = EAssetReferenceMigrationKind::DirectPath;
            const auto& binding = field->second.at(key);
            if (binding.HasId)
            {
                ClassifyExistingReference(item, binding.Id, root, resolver);
                if (item.Status != EAssetReferenceMigrationStatus::Ready)
                {
                    unresolved = true;
                    candidate.ExistingReferenceIssues.push_back(std::move(item));
                }
                return;
            }
            if (IsBuiltinResourceIdentifier(reference))
                return;
            ClassifyLegacyReference(item, kind, root, resolver);
            if (item.Status != EAssetReferenceMigrationStatus::Ready)
                unresolved = true;
            candidate.References.push_back(std::move(item));
        });
        if (invalidBinding)
            return Result::InvalidMappings;
        if (unresolved)
        {
            plan = std::move(candidate);
            return Result::UnresolvedReferences;
        }
        if (candidate.References.empty())
            return Result::NoChanges;

        const auto mappings = document.get_object().find("AssetPathReferences");
        const bool hasMappings = mappings != document.get_object().end();
        if (hasMappings != (locator.MappingEnd() != std::string_view::npos))
            return Result::AmbiguousJson;
        ReferenceJson::array_t entries;
        for (const auto& item : candidate.References)
        {
            ReferenceJson entry;
            entry = ReferenceJson::object_t{};
            auto& fields = entry.get_object();
            fields["FieldPath"] = item.PropertyName;
            fields["AssetPath"] = item.TargetReference;
            fields["AssetId"] = item.AssetId;
            entries.push_back(std::move(entry));
        }

        std::string serialized;
        if (glz::write_json(entries, serialized) || serialized.size() < 2)
            return Result::SerializationFailed;
        std::string after = before;
        if (hasMappings)
        {
            const auto* previous = mappings->second.get_if<ReferenceJson::array_t>();
            if (!previous) return Result::InvalidMappings;
            const auto prefix = previous->empty() ? "" : ",";
            after.insert(locator.MappingEnd(), prefix + serialized.substr(1, serialized.size() - 2));
        }
        else
        {
            after.insert(locator.RootEnd(), ",\"AssetPathReferences\":" + serialized);
        }
        ReferenceJson checked;
        if (!ParseReferenceDocument(after, checked))
            return Result::SerializationFailed;
        const auto checkedBindings = ReadResourcePreviewBindings(checked);
        if (!checkedBindings.Applicable || !checkedBindings.Valid)
            return Result::SerializationFailed;
        for (const auto& item : candidate.References)
        {
            bool found = false;
            for (const auto& field : checkedBindings.Fields)
                for (const auto& value : field.second)
                    if (value.second.Label == item.PropertyName && value.second.HasId) found = true;
            if (!found) return Result::SerializationFailed;
        }
        candidate.Edit = { source, source, std::move(before), std::move(after) };
        plan = std::move(candidate);
        return Result::Planned;
    }

    static EResourcePathMigrationPlanResult ReadSceneMigrationInput(const std::filesystem::path& path,
        std::filesystem::path& outRoot, std::filesystem::path& outSource, bool& outScene, std::string& outBefore)
    {
        namespace fs = std::filesystem;
        using Path = Engine::PlatformPath;
        using Result = EResourcePathMigrationPlanResult;

        std::error_code error;
        outRoot = fs::canonical(Path::GetProjectAssetRoot(), error);
        if (error || !fs::is_directory(outRoot, error))
            return Result::UnreadableDocument;
        outSource = fs::canonical(path, error);
        if (error || !fs::is_regular_file(outSource, error))
            return Result::UnreadableDocument;
        const auto filename = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(outSource.filename().wstring()));
        const bool scene = filename.ends_with(".bamscene.json");
        const bool prefab = filename.ends_with(".bamprefab.json");
        if (!IsInAssetTree(outSource, outRoot) || (!scene && !prefab))
            return Result::UnsupportedDocument;
        outScene = scene;
        if (!ReadTextFile(outSource, outBefore))
            return Result::UnreadableDocument;
        return Result::Planned;
    }

    static EResourcePathMigrationPlanResult PlanScenePathMigrationFromText(const std::filesystem::path& source,
        const std::filesystem::path& root, bool scene, const std::string& before, ResourcePathMigrationPlan& plan)
    {
        using Path = Engine::PlatformPath;
        using Result = EResourcePathMigrationPlanResult;
        plan = {};

        ReferenceJson document;
        if (!ParseReferenceDocument(before, document))
            return Result::UnreadableDocument;
        MigrationJsonLocator locator(before);
        if (!locator.Locate())
            return Result::AmbiguousJson;
        auto& rootFields = document.get_object();
        const auto container = rootFields.find(scene ? "Scene" : "Prefab");
        if (container == rootFields.end() || rootFields.contains(scene ? "Prefab" : "Scene"))
            return Result::UnsupportedDocument;
        auto* body = container->second.get_if<ReferenceJson::object_t>();
        if (!body)
            return Result::InvalidMappings;
        const auto count = CountDirectPathMappingContainers(document);
        const bool hasMappings = body->contains("AssetPathReferences");
        if (count > 1 || (count == 1 && !hasMappings))
            return Result::InvalidMappings;
        const auto bindings = ReadScenePreviewBindings(document, true);
        if (!bindings.Applicable || !bindings.Valid)
            return Result::InvalidMappings;

        ResourcePathMigrationPlan candidate;
        ReferenceJson::array_t entries;
        bool unresolved = false;
        auto* const resolver = Engine::GetAssetIdResolver();
        for (const auto& [fields, values] : bindings.Fields)
        {
            for (const auto& [key, binding] : values)
            {
                AssetReferenceMigrationItem item;
                item.SourceFile = Path::ToProjectRelative(source);
                item.PropertyName = binding.Label;
                item.TargetReference = fields->at(key).get_string();
                item.Kind = EAssetReferenceMigrationKind::DirectPath;
                if (binding.HasId)
                {
                    ClassifyExistingReference(item, binding.Id, root, resolver);
                    if (item.Status != EAssetReferenceMigrationStatus::Ready)
                    {
                        unresolved = true;
                        candidate.ExistingReferenceIssues.push_back(std::move(item));
                    }
                    continue;
                }
                if (IsBuiltinResourceIdentifier(item.TargetReference))
                    continue;
                ClassifyLegacyReference(item, binding.Kind, root, resolver);
                if (item.Status != EAssetReferenceMigrationStatus::Ready)
                    unresolved = true;
                else
                {
                    ReferenceJson entry;
                    entry = ReferenceJson::object_t{};
                    auto& mapping = entry.get_object();
                    mapping["EntityId"] = binding.EntityId;
                    mapping["Component"] = binding.Component;
                    mapping["Property"] = binding.Property;
                    mapping["AssetPath"] = item.TargetReference;
                    mapping["AssetId"] = item.AssetId;
                    entries.push_back(std::move(entry));
                }
                candidate.References.push_back(std::move(item));
            }
        }
        if (unresolved)
        {
            plan = std::move(candidate);
            return Result::UnresolvedReferences;
        }
        if (candidate.References.empty())
            return Result::NoChanges;
        if (locator.SceneEnd() == std::string_view::npos ||
            hasMappings != (locator.SceneMappingEnd() != std::string_view::npos))
            return Result::AmbiguousJson;

        std::string serialized;
        if (glz::write_json(entries, serialized) || serialized.size() < 2)
            return Result::SerializationFailed;
        std::string after = before;
        if (hasMappings)
        {
            const auto* previous = body->at("AssetPathReferences").get_if<ReferenceJson::array_t>();
            if (!previous) return Result::InvalidMappings;
            after.insert(locator.SceneMappingEnd(), (previous->empty() ? "" : ",") +
                serialized.substr(1, serialized.size() - 2));
        }
        else
            after.insert(locator.SceneEnd(), ",\"AssetPathReferences\":" + serialized);

        ReferenceJson checked;
        if (!ParseReferenceDocument(after, checked))
            return Result::SerializationFailed;
        const auto checkedBindings = ReadScenePreviewBindings(checked);
        if (!checkedBindings.Applicable || !checkedBindings.Valid)
            return Result::SerializationFailed;
        for (const auto& item : candidate.References)
        {
            bool found = false;
            for (const auto& field : checkedBindings.Fields)
                for (const auto& value : field.second)
                    if (value.second.Label == item.PropertyName && value.second.HasId &&
                        value.second.Id.ToString() == item.AssetId) found = true;
            if (!found) return Result::SerializationFailed;
        }
        candidate.Edit = { source, source, before, std::move(after) };
        plan = std::move(candidate);
        return Result::Planned;
    }

    EResourcePathMigrationPlanResult AssetReferenceValidator::PlanScenePathMigration(
        const std::filesystem::path& path, ResourcePathMigrationPlan& plan)
    {
        plan = {};
        std::filesystem::path root, source;
        bool scene = false;
        std::string before;
        const auto inputResult = ReadSceneMigrationInput(path, root, source, scene, before);
        if (inputResult != EResourcePathMigrationPlanResult::Planned)
            return inputResult;
        return PlanScenePathMigrationFromText(source, root, scene, before, plan);
    }

    static EResourcePathMigrationPlanResult PlanSceneResourceReferencesMigrationFromText(
        const std::filesystem::path& source, const std::filesystem::path& root, bool scene,
        const std::string& before, ResourcePathMigrationPlan& plan)
    {
        using Path = Engine::PlatformPath;
        using Result = EResourcePathMigrationPlanResult;
        using Status = EAssetReferenceMigrationStatus;
        plan = {};

        ReferenceJson document;
        if (!ParseReferenceDocument(before, document))
            return Result::UnreadableDocument;
        MigrationJsonLocator locator(before);
        if (!locator.Locate())
            return Result::AmbiguousJson;
        const auto& rootFields = document.get_object();
        const auto container = rootFields.find(scene ? "Scene" : "Prefab");
        if (container == rootFields.end() || rootFields.contains(scene ? "Prefab" : "Scene"))
            return Result::UnsupportedDocument;
        const auto* body = container->second.get_if<ReferenceJson::object_t>();
        if (!body) return Result::InvalidMappings;
        const auto list = body->find("ResourceReferences");
        if (list == body->end()) return Result::NoChanges;
        const auto* references = list->second.get_if<ReferenceJson::array_t>();
        if (!references || locator.ResourceReferenceEnds().size() != references->size())
            return Result::InvalidMappings;

        ResourcePathMigrationPlan candidate;
        std::vector<std::pair<size_t, std::string>> insertions;
        std::set<std::tuple<std::string, std::string, std::string>> originalEntries, proposedEntries;
        bool unresolved = false;
        auto* const resolver = Engine::GetAssetIdResolver();
        for (size_t index = 0; index < references->size(); ++index)
        {
            const auto* fields = (*references)[index].get_if<ReferenceJson::object_t>();
            if (!fields) return Result::InvalidMappings;
            const auto readString = [&](const char* name, std::string& value)
            {
                const auto field = fields->find(name);
                if (field == fields->end()) return true;
                const auto* text = field->second.get_if<std::string>();
                if (!text) return false;
                value = *text;
                return true;
            };
            std::string key, assetPath;
            if (!readString("AssetKey", key) || !readString("AssetPath", assetPath) ||
                (key.empty() && assetPath.empty()))
                return Result::InvalidMappings;
            const auto idField = fields->find("AssetId");
            Engine::AssetId id;
            std::string oldId;
            if (idField != fields->end())
            {
                const auto* idText = idField->second.get_if<std::string>();
                if (!idText || !Engine::AssetId::TryParse(*idText, id))
                {
                    AssetReferenceMigrationItem issue;
                    issue.SourceFile = Path::ToProjectRelative(source);
                    issue.PropertyName = std::string(scene ? "Scene" : "Prefab") +
                        ".ResourceReferences[" + std::to_string(index) + "]";
                    issue.TargetReference = assetPath.empty() ? key : assetPath;
                    issue.Kind = EAssetReferenceMigrationKind::Handle;
                    issue.Status = Status::InvalidSerializedAssetId;
                    candidate.ExistingReferenceIssues.push_back(std::move(issue));
                    unresolved = true;
                    continue;
                }
                oldId = id.ToString();
            }
            if (!originalEntries.emplace(key, assetPath, oldId).second)
                return Result::InvalidMappings;

            AssetReferenceMigrationItem item;
            item.SourceFile = Path::ToProjectRelative(source);
            item.PropertyName = std::string(scene ? "Scene" : "Prefab") +
                ".ResourceReferences[" + std::to_string(index) + "]";
            item.TargetReference = assetPath.empty() ? key : assetPath;
            item.Kind = EAssetReferenceMigrationKind::Handle;
            item.AssetId = oldId;
            if (!key.empty() && !assetPath.empty() && key != assetPath)
                item.Status = Status::UnverifiedHandleBinding;
            else if (idField != fields->end())
                ClassifyExistingReference(item, id, root, resolver);
            else if (IsBuiltinResourceIdentifier(item.TargetReference))
            {
                if (!proposedEntries.emplace(key, assetPath, oldId).second) return Result::InvalidMappings;
                continue;
            }
            else
                ClassifyLegacyReference(item, ReferenceKind::Handle, root, resolver);

            if (item.Status != Status::Ready)
            {
                unresolved = true;
                if (idField != fields->end()) candidate.ExistingReferenceIssues.push_back(std::move(item));
                else candidate.References.push_back(std::move(item));
                continue;
            }
            const auto proposedId = idField != fields->end() ? oldId : item.AssetId;
            if (!proposedEntries.emplace(key, assetPath, proposedId).second)
                return Result::InvalidMappings;
            if (idField == fields->end())
            {
                std::string serialized;
                if (glz::write_json(item.AssetId, serialized))
                    return Result::SerializationFailed;
                insertions.emplace_back(locator.ResourceReferenceEnds()[index], ",\"AssetId\":" + serialized);
                candidate.References.push_back(std::move(item));
            }
        }
        if (unresolved)
        {
            plan = std::move(candidate);
            return Result::UnresolvedReferences;
        }
        if (insertions.empty())
            return Result::NoChanges;
        std::string after = before;
        for (auto it = insertions.rbegin(); it != insertions.rend(); ++it)
            after.insert(it->first, it->second);
        ReferenceJson checked;
        if (!ParseReferenceDocument(after, checked))
            return Result::SerializationFailed;
        const auto& checkedBody = checked.get_object().at(scene ? "Scene" : "Prefab").get_object();
        const auto* checkedList = checkedBody.at("ResourceReferences").get_if<ReferenceJson::array_t>();
        if (!checkedList || checkedList->size() != references->size())
            return Result::SerializationFailed;
        for (size_t index = 0; index < references->size(); ++index)
        {
            const auto* fields = (*checkedList)[index].get_if<ReferenceJson::object_t>();
            if (!fields) return Result::SerializationFailed;
            const auto idField = fields->find("AssetId");
            const auto label = std::string(scene ? "Scene" : "Prefab") +
                ".ResourceReferences[" + std::to_string(index) + "]";
            for (const auto& item : candidate.References)
            {
                if (item.PropertyName != label) continue;
                const auto* idText = idField == fields->end() ? nullptr : idField->second.get_if<std::string>();
                if (!idText || *idText != item.AssetId) return Result::SerializationFailed;
            }
        }
        candidate.Edit = { source, source, before, std::move(after) };
        plan = std::move(candidate);
        return Result::Planned;
    }

    EResourcePathMigrationPlanResult AssetReferenceValidator::PlanSceneResourceReferencesMigration(
        const std::filesystem::path& path, ResourcePathMigrationPlan& plan)
    {
        plan = {};
        std::filesystem::path root, source;
        bool scene = false;
        std::string before;
        const auto inputResult = ReadSceneMigrationInput(path, root, source, scene, before);
        if (inputResult != EResourcePathMigrationPlanResult::Planned)
            return inputResult;
        return PlanSceneResourceReferencesMigrationFromText(source, root, scene, before, plan);
    }

    static EResourcePathMigrationPlanResult PlanSceneComponentHandleMigrationFromText(
        const std::filesystem::path& source, const std::filesystem::path& root, bool scene,
        const std::string& before, ResourcePathMigrationPlan& plan, bool spriteOnly)
    {
        using Path = Engine::PlatformPath;
        using Result = EResourcePathMigrationPlanResult;
        using Status = EAssetReferenceMigrationStatus;
        plan = {};
        if (!Engine::ReflectionRegistry::IsCreated())
            return Result::UnsupportedDocument;
        const auto& reflection = Engine::ReflectionRegistry::Get();

        ReferenceJson document;
        if (!ParseReferenceDocument(before, document))
            return Result::UnreadableDocument;
        MigrationJsonLocator locator(before, true);
        if (!locator.Locate()) return Result::AmbiguousJson;
        const auto& rootFields = document.get_object();
        const char* containerName = scene ? "Scene" : "Prefab";
        const auto container = rootFields.find(containerName);
        if (container == rootFields.end() || rootFields.contains(scene ? "Prefab" : "Scene"))
            return Result::UnsupportedDocument;
        const auto* body = container->second.get_if<ReferenceJson::object_t>();
        if (!body) return Result::InvalidMappings;
        const auto entitiesField = body->find("Entities");
        const auto* entities = entitiesField == body->end() ? nullptr :
            entitiesField->second.get_if<ReferenceJson::array_t>();
        if (!entities) return Result::InvalidMappings;

        ResourcePathMigrationPlan candidate;
        std::vector<std::pair<size_t, std::string>> insertions;
        using PathStep = std::variant<std::string, size_t>;
        struct InsertedHandle { size_t EntityIndex; size_t ComponentIndex; std::vector<PathStep> Path; std::string Id; };
        std::vector<InsertedHandle> insertedHandles;
        std::set<std::uint64_t> entityIds;
        bool unresolved = false;
        auto* const resolver = Engine::GetAssetIdResolver();
        for (size_t entityIndex = 0; entityIndex < entities->size(); ++entityIndex)
        {
            const auto* entity = (*entities)[entityIndex].get_if<ReferenceJson::object_t>();
            if (!entity) return Result::InvalidMappings;
            const auto idField = entity->find("Id");
            const auto* entityId = idField == entity->end() ? nullptr : idField->second.get_if<std::uint64_t>();
            const auto componentsField = entity->find("Components");
            const auto* components = componentsField == entity->end() ? nullptr :
                componentsField->second.get_if<ReferenceJson::array_t>();
            if (!entityId || *entityId == 0 || !entityIds.insert(*entityId).second || !components)
                return Result::InvalidMappings;
            std::set<std::string> componentTypes;
            for (size_t componentIndex = 0; componentIndex < components->size(); ++componentIndex)
            {
                const auto* component = (*components)[componentIndex].get_if<ReferenceJson::object_t>();
                if (!component) return Result::InvalidMappings;
                const auto typeField = component->find("Type");
                const auto* type = typeField == component->end() ? nullptr : typeField->second.get_if<std::string>();
                if (!type) return Result::InvalidMappings;
                if (!componentTypes.insert(*type).second) return Result::InvalidMappings;
                if (spriteOnly && *type != "Engine::SpriteRendererComponent") continue;
                const auto* entry = reflection.FindComponent(*type);
                if (!entry || !entry->ReflectionType) continue;
                bool componentEnabled = true;
                if (!archive_reflection::IsSerializationEnabled(entry->ReflectionType->Metadata, "Type", componentEnabled) ||
                    !componentEnabled)
                    return Result::InvalidMappings;
                const auto dataField = component->find("Data");
                const auto* data = dataField == component->end() ? nullptr :
                    dataField->second.get_if<ReferenceJson::object_t>();
                if (!data) return Result::InvalidMappings;
                const auto basePointer = "/" + std::string(containerName) + "/Entities/" +
                    std::to_string(entityIndex) + "/Components/" + std::to_string(componentIndex) + "/Data";
                const auto baseDisplay = "Entity[" + std::to_string(*entityId) + "]." + *type;
                std::vector<PathStep> pathTokens;
                std::set<std::type_index> activeTypes;

                const auto processHandle = [&](const std::type_index valueType,
                    const ReferenceJson::object_t* fields,
                    const std::string& pointer,
                    const std::string& displayPath,
                    const std::vector<PathStep>& tokens) -> Result
                {
                    if (!reflection.GetPropertyCodecs().HasCodec(valueType))
                        return Result::UnsupportedDocument;
                    const auto nullField = fields->find("Null");
                    if (nullField != fields->end())
                    {
                        const auto* isNull = nullField->second.get_if<bool>();
                        if (!isNull) return Result::InvalidMappings;
                        if (*isNull) return Result::NoChanges;
                    }
                    const auto readString = [&](const char* name, std::string& value)
                    {
                        const auto valueField = fields->find(name);
                        if (valueField == fields->end()) return true;
                        const auto* text = valueField->second.get_if<std::string>();
                        if (!text) return false;
                        value = *text;
                        return true;
                    };
                    std::string key, assetPath;
                    if (!readString("AssetKey", key) || !readString("AssetPath", assetPath))
                        return Result::InvalidMappings;
                    if (key.empty() && assetPath.empty())
                    {
                        if (nullField == fields->end() && !fields->contains("AssetId")) return Result::NoChanges;
                        return Result::InvalidMappings;
                    }
                    AssetReferenceMigrationItem item;
                    item.SourceFile = Path::ToProjectRelative(source);
                    item.PropertyName = displayPath;
                    item.TargetReference = assetPath.empty() ? key : assetPath;
                    item.Kind = EAssetReferenceMigrationKind::Handle;
                    const auto id = fields->find("AssetId");
                    if (id != fields->end())
                    {
                        const auto* idText = id->second.get_if<std::string>();
                        Engine::AssetId assetId;
                        if (!idText || !Engine::AssetId::TryParse(*idText, assetId))
                            item.Status = Status::InvalidSerializedAssetId;
                        else if (!key.empty() && !assetPath.empty() && key != assetPath)
                        {
                            item.AssetId = assetId.ToString();
                            item.Status = Status::UnverifiedHandleBinding;
                        }
                        else
                            ClassifyExistingReference(item, assetId, root, resolver);
                        if (item.Status != Status::Ready)
                        {
                            unresolved = true;
                            candidate.ExistingReferenceIssues.push_back(std::move(item));
                        }
                        return Result::NoChanges;
                    }
                    if (!key.empty() && !assetPath.empty() && key != assetPath)
                        item.Status = Status::UnverifiedHandleBinding;
                    else if (IsBuiltinResourceIdentifier(item.TargetReference))
                        return Result::NoChanges;
                    else
                        ClassifyLegacyReference(item, ReferenceKind::Handle, root, resolver);
                    if (item.Status != Status::Ready)
                        unresolved = true;
                    else
                    {
                        const auto position = locator.ObjectEnd(pointer);
                        if (position == std::string_view::npos) return Result::AmbiguousJson;
                        std::string serialized;
                        if (glz::write_json(item.AssetId, serialized)) return Result::SerializationFailed;
                        insertions.emplace_back(position, ",\"AssetId\":" + serialized);
                        insertedHandles.push_back({ entityIndex, componentIndex, tokens, item.AssetId });
                    }
                    candidate.References.push_back(std::move(item));
                    return Result::Planned;
                };

                const std::function<Result(const reflection::TypeInfo*, const ReferenceJson::object_t*,
                    const std::string&, const std::string&, size_t)> walkType =
                    [&](const reflection::TypeInfo* typeInfo, const ReferenceJson::object_t* objectData,
                        const std::string& jsonPrefix, const std::string& displayPrefix, size_t depth) -> Result
                {
                    if (!typeInfo || !objectData) return Result::NoChanges;
                    if (depth > 16) return Result::UnsupportedDocument;
                    const auto cppType = typeInfo->GetCppType();
                    if (!activeTypes.insert(cppType).second) return Result::NoChanges;
                    struct TypeScope { std::set<std::type_index>& Set; std::type_index Key; ~TypeScope() { Set.erase(Key); } } scope{ activeTypes, cppType };

                    for (const auto& base : typeInfo->Bases)
                    {
                        const auto* baseType = reflection.GetRegistry().FindType(base.GetBaseCppType());
                        if (!baseType) continue;
                        const auto baseResult = walkType(baseType, objectData, jsonPrefix, displayPrefix, depth + 1);
                        if (baseResult != Result::Planned && baseResult != Result::NoChanges)
                            return baseResult;
                    }

                    for (const auto& propertyInfo : typeInfo->Properties)
                    {
                        const auto valueType = propertyInfo.GetValueCppType();
                        bool enabled = true;
                        if (!archive_reflection::IsSerializationEnabled(propertyInfo.Metadata, propertyInfo.Name, enabled))
                            return Result::InvalidMappings;
                        if (!enabled) continue;
                        const auto& property = propertyInfo.Name;
                        const auto field = objectData->find(property);
                        if (field == objectData->end()) continue;
                        const auto propPointer = jsonPrefix + "/" + MigrationJsonLocator::PointerToken(property);
                        const auto propDisplay = displayPrefix + "." + property;

                        if (reflection.IsResourceHandleType(valueType))
                        {
                            const auto* fields = field->second.get_if<ReferenceJson::object_t>();
                            if (!fields) return Result::InvalidMappings;
                            pathTokens.push_back(property);
                            const auto handleResult = processHandle(valueType, fields, propPointer, propDisplay, pathTokens);
                            pathTokens.pop_back();
                            if (handleResult != Result::Planned && handleResult != Result::NoChanges)
                                return handleResult;
                        }
                        else if (const auto* nestedType = reflection.GetRegistry().FindType(valueType))
                        {
                            if (const auto* nestedObj = field->second.get_if<ReferenceJson::object_t>())
                            {
                                pathTokens.push_back(property);
                                const auto nestedResult = walkType(nestedType, nestedObj, propPointer, propDisplay, depth + 1);
                                pathTokens.pop_back();
                                if (nestedResult != Result::Planned && nestedResult != Result::NoChanges)
                                    return nestedResult;
                            }
                        }
                        else if (propertyInfo.GetValueKind() == reflection::PropertyValueKind::Vector ||
                            propertyInfo.GetValueKind() == reflection::PropertyValueKind::Array)
                        {
                            const auto* arr = field->second.get_if<ReferenceJson::array_t>();
                            if (!arr) continue;
                            const auto elemType = propertyInfo.GetElementCppType();
                            const bool isHandleElem = reflection.IsResourceHandleType(elemType);
                            const auto* elemReflectedType = isHandleElem ? nullptr : reflection.GetRegistry().FindType(elemType);
                            if (!isHandleElem && !elemReflectedType) continue;

                            pathTokens.push_back(property);
                            for (size_t elemIndex = 0; elemIndex < arr->size(); ++elemIndex)
                            {
                                const auto* elemObj = (*arr)[elemIndex].get_if<ReferenceJson::object_t>();
                                if (!elemObj)
                                {
                                    pathTokens.pop_back();
                                    return Result::InvalidMappings;
                                }
                                const auto elemPointer = propPointer + "/" + std::to_string(elemIndex);
                                const auto elemDisplay = propDisplay + "[" + std::to_string(elemIndex) + "]";
                                pathTokens.push_back(elemIndex);
                                const auto elemResult = isHandleElem
                                    ? processHandle(elemType, elemObj, elemPointer, elemDisplay, pathTokens)
                                    : walkType(elemReflectedType, elemObj, elemPointer, elemDisplay, depth + 1);
                                pathTokens.pop_back();
                                if (elemResult != Result::Planned && elemResult != Result::NoChanges)
                                {
                                    pathTokens.pop_back();
                                    return elemResult;
                                }
                            }
                            pathTokens.pop_back();
                        }
                    }
                    return Result::NoChanges;
                };

                const auto walkResult = walkType(entry->ReflectionType, data, basePointer, baseDisplay, 0);
                if (walkResult != Result::Planned && walkResult != Result::NoChanges)
                    return walkResult;
            }
        }
        if (unresolved)
        {
            plan = std::move(candidate);
            return Result::UnresolvedReferences;
        }
        if (insertions.empty()) return Result::NoChanges;
        std::sort(insertions.begin(), insertions.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        std::string after = before;
        for (const auto& [position, insertion] : insertions) after.insert(position, insertion);
        ReferenceJson checked;
        if (!ParseReferenceDocument(after, checked)) return Result::SerializationFailed;
        const auto& checkedBody = checked.get_object().at(containerName).get_object();
        const auto* checkedEntities = checkedBody.at("Entities").get_if<ReferenceJson::array_t>();
        if (!checkedEntities || checkedEntities->size() != entities->size()) return Result::SerializationFailed;
        for (const auto& inserted : insertedHandles)
        {
            const auto* entity = (*checkedEntities)[inserted.EntityIndex].get_if<ReferenceJson::object_t>();
            if (!entity) return Result::SerializationFailed;
            const auto componentsField = entity->find("Components");
            const auto* components = componentsField == entity->end() ? nullptr :
                componentsField->second.get_if<ReferenceJson::array_t>();
            if (!components || inserted.ComponentIndex >= components->size()) return Result::SerializationFailed;
            const auto* component = (*components)[inserted.ComponentIndex].get_if<ReferenceJson::object_t>();
            if (!component) return Result::SerializationFailed;
            const auto dataField = component->find("Data");
            const auto* data = dataField == component->end() ? nullptr :
                dataField->second.get_if<ReferenceJson::object_t>();
            if (!data) return Result::SerializationFailed;
            const ReferenceJson* current = &dataField->second;
            for (const auto& step : inserted.Path)
            {
                if (const auto* key = std::get_if<std::string>(&step))
                {
                    const auto* obj = current->get_if<ReferenceJson::object_t>();
                    if (!obj) return Result::SerializationFailed;
                    const auto field = obj->find(*key);
                    if (field == obj->end()) return Result::SerializationFailed;
                    current = &field->second;
                }
                else
                {
                    const auto index = std::get<size_t>(step);
                    const auto* arr = current->get_if<ReferenceJson::array_t>();
                    if (!arr || index >= arr->size()) return Result::SerializationFailed;
                    current = &(*arr)[index];
                }
            }
            const auto* handle = current->get_if<ReferenceJson::object_t>();
            if (!handle) return Result::SerializationFailed;
            const auto id = handle->find("AssetId");
            const auto* text = id == handle->end() ? nullptr : id->second.get_if<std::string>();
            if (!text || *text != inserted.Id) return Result::SerializationFailed;
        }
        candidate.Edit = { source, source, before, std::move(after) };
        plan = std::move(candidate);
        return Result::Planned;
    }

    EResourcePathMigrationPlanResult AssetReferenceValidator::PlanSpriteRendererHandleMigration(
        const std::filesystem::path& path, ResourcePathMigrationPlan& plan)
    {
        plan = {};
        std::filesystem::path root, source;
        bool scene = false;
        std::string before;
        const auto inputResult = ReadSceneMigrationInput(path, root, source, scene, before);
        if (inputResult != EResourcePathMigrationPlanResult::Planned)
            return inputResult;
        return PlanSceneComponentHandleMigrationFromText(source, root, scene, before, plan, true);
    }

    EResourcePathMigrationPlanResult AssetReferenceValidator::PlanSceneDirectHandleMigration(
        const std::filesystem::path& path, ResourcePathMigrationPlan& plan)
    {
        plan = {};
        std::filesystem::path root, source;
        bool scene = false;
        std::string before;
        const auto inputResult = ReadSceneMigrationInput(path, root, source, scene, before);
        if (inputResult != EResourcePathMigrationPlanResult::Planned)
            return inputResult;
        return PlanSceneComponentHandleMigrationFromText(source, root, scene, before, plan, false);
    }

    EResourcePathMigrationPlanResult AssetReferenceValidator::PlanSceneMigration(
        const std::filesystem::path& path, ResourcePathMigrationPlan& plan)
    {
        using Result = EResourcePathMigrationPlanResult;
        plan = {};
        std::filesystem::path root, source;
        bool scene = false;
        std::string originalText;
        const auto inputResult = ReadSceneMigrationInput(path, root, source, scene, originalText);
        if (inputResult != Result::Planned)
            return inputResult;

        std::string currentText = originalText;
        ResourcePathMigrationPlan combined;
        bool unresolved = false;
        const auto mergeStep = [&](const auto& runStep) -> Result
        {
            ResourcePathMigrationPlan step;
            const auto result = runStep(currentText, step);
            if (result == Result::Planned)
            {
                currentText = std::move(step.Edit.AfterText);
                combined.References.insert(combined.References.end(),
                    std::make_move_iterator(step.References.begin()), std::make_move_iterator(step.References.end()));
                return Result::Planned;
            }
            if (result == Result::NoChanges)
                return Result::NoChanges;
            if (result == Result::UnresolvedReferences)
            {
                unresolved = true;
                combined.References.insert(combined.References.end(),
                    std::make_move_iterator(step.References.begin()), std::make_move_iterator(step.References.end()));
                combined.ExistingReferenceIssues.insert(combined.ExistingReferenceIssues.end(),
                    std::make_move_iterator(step.ExistingReferenceIssues.begin()),
                    std::make_move_iterator(step.ExistingReferenceIssues.end()));
                return Result::UnresolvedReferences;
            }
            return result;
        };

        const auto pathResult = mergeStep([&](const std::string& text, ResourcePathMigrationPlan& step)
            { return PlanScenePathMigrationFromText(source, root, scene, text, step); });
        if (pathResult != Result::Planned && pathResult != Result::NoChanges && pathResult != Result::UnresolvedReferences)
            return pathResult;

        const auto refListResult = mergeStep([&](const std::string& text, ResourcePathMigrationPlan& step)
            { return PlanSceneResourceReferencesMigrationFromText(source, root, scene, text, step); });
        if (refListResult != Result::Planned && refListResult != Result::NoChanges &&
            refListResult != Result::UnresolvedReferences)
            return refListResult;

        const auto handleResult = mergeStep([&](const std::string& text, ResourcePathMigrationPlan& step)
            { return PlanSceneComponentHandleMigrationFromText(source, root, scene, text, step, false); });
        if (handleResult != Result::Planned && handleResult != Result::NoChanges &&
            handleResult != Result::UnresolvedReferences)
            return handleResult;

        if (unresolved)
        {
            plan = std::move(combined);
            return Result::UnresolvedReferences;
        }
        if (combined.References.empty())
            return Result::NoChanges;

        combined.Edit = { source, source, std::move(originalText), std::move(currentText) };
        plan = std::move(combined);
        return Result::Planned;
    }

    ProjectReferenceMigrationPlan AssetReferenceValidator::PlanProjectReferenceMigration()
    {
        namespace fs = std::filesystem;
        using Path = Engine::PlatformPath;
        using Result = EResourcePathMigrationPlanResult;

        ProjectReferenceMigrationPlan projectPlan;
        std::error_code error;
        const auto root = fs::canonical(Path::GetProjectAssetRoot(), error);
        if (error || !fs::is_directory(root, error))
        {
            projectPlan.IsComplete = false;
            return projectPlan;
        }

        std::set<fs::path> visited{ root };
        std::vector<fs::path> pending{ root };
        std::vector<fs::path> documents;
        while (!pending.empty())
        {
            auto directory = std::move(pending.back());
            pending.pop_back();
            std::error_code iterationError;
            for (auto entry = fs::directory_iterator(directory, iterationError);
                !iterationError && entry != fs::directory_iterator{}; entry.increment(iterationError))
            {
                std::error_code entryError;
                const auto status = entry->symlink_status(entryError);
                if (entryError)
                {
                    projectPlan.IsComplete = false;
                    projectPlan.BlockedDocuments.push_back(Path::ToProjectRelative(entry->path()));
                    continue;
                }
                if (fs::is_symlink(status))
                    continue;
                if (fs::is_directory(status))
                {
                    const auto name = entry->path().filename().wstring();
                    if (name == L".git" || name == L"Temp" || name == L"Logs" || name == L"out")
                        continue;
                    if (visited.insert(entry->path()).second)
                        pending.push_back(entry->path());
                    continue;
                }
                if (!fs::is_regular_file(status))
                    continue;
                const auto& filePath = entry->path();
                if (IsBeveReferenceDocumentPath(filePath))
                {
                    // BEVE documents are not yet supported for in-place migration writes.
                    projectPlan.IsComplete = false;
                    projectPlan.BlockedDocuments.push_back(Path::ToProjectRelative(filePath));
                    continue;
                }
                if (IsReferenceDocumentPath(filePath))
                    documents.push_back(filePath);
            }
            if (iterationError)
                projectPlan.IsComplete = false;
        }

        std::ranges::sort(documents);
        for (const auto& doc : documents)
        {
            const auto filename = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(doc.filename().wstring()));
            const bool isSceneOrPrefab = filename.ends_with(".bamscene.json") || filename.ends_with(".bamprefab.json");
            ResourcePathMigrationPlan docPlan;
            const auto result = isSceneOrPrefab ?
                PlanSceneMigration(doc, docPlan) :
                PlanResourcePathMigration(doc, docPlan);

            switch (result)
            {
            case Result::Planned:
                projectPlan.Edits.push_back(std::move(docPlan.Edit));
                projectPlan.PlannedReferences.insert(projectPlan.PlannedReferences.end(),
                    std::make_move_iterator(docPlan.References.begin()),
                    std::make_move_iterator(docPlan.References.end()));
                break;
            case Result::NoChanges:
                break;
            case Result::UnsupportedDocument:
                if (isSceneOrPrefab)
                {
                    projectPlan.IsComplete = false;
                    projectPlan.BlockedDocuments.push_back(Path::ToProjectRelative(doc));
                }
                break;
            case Result::UnresolvedReferences:
                projectPlan.IsComplete = false;
                for (auto& item : docPlan.References)
                    if (item.Status != EAssetReferenceMigrationStatus::Ready)
                        projectPlan.UnresolvedReferences.push_back(std::move(item));
                projectPlan.UnresolvedReferences.insert(projectPlan.UnresolvedReferences.end(),
                    std::make_move_iterator(docPlan.ExistingReferenceIssues.begin()),
                    std::make_move_iterator(docPlan.ExistingReferenceIssues.end()));
                break;
            default:
                projectPlan.IsComplete = false;
                projectPlan.BlockedDocuments.push_back(Path::ToProjectRelative(doc));
                break;
            }
        }
        const auto hooks = Engine::GetAssetIdentityRuntimeHooks();
        if (hooks.SetMigrationVerified)
        {
            const bool clean = projectPlan.IsComplete && projectPlan.Edits.empty() &&
                projectPlan.UnresolvedReferences.empty() && projectPlan.BlockedDocuments.empty();
            hooks.SetMigrationVerified(root, clean);
        }
        return projectPlan;
    }

    AssetReferenceIdIssueReport AssetReferenceValidator::IssueMissingAssetIdsForMigration(
        std::span<const AssetReferenceMigrationItem> items, bool rebuildIndex)
    {
        namespace fs = std::filesystem;
        using Path = Engine::PlatformPath;
        AssetReferenceIdIssueReport report;

        std::error_code error;
        const auto root = fs::canonical(Path::GetProjectAssetRoot(), error);
        if (error || !fs::is_directory(root, error))
            return report;

        std::set<fs::path> targets;
        for (const auto& item : items)
        {
            if (item.Status != EAssetReferenceMigrationStatus::MissingAssetId || item.ResolvedTarget.empty())
                continue;
            const auto target = fs::canonical(item.ResolvedTarget, error);
            if (error || !fs::is_regular_file(target, error) ||
                !IsMountedReference(target) || !IsInAssetTree(target, root) ||
                IsAssetIdMetadataFile(target))
            {
                ++report.Failed;
                continue;
            }
            targets.insert(target);
        }

        const auto hooks = Engine::GetAssetIdentityRuntimeHooks();
        for (const auto& target : targets)
        {
            bool created = false;
            if (!hooks.EnsureMetadata || !hooks.EnsureMetadata(root, target, created))
            {
                ++report.Failed;
                continue;
            }
            if (created)
                ++report.Issued;
            else
                ++report.Existing;
        }

        if (rebuildIndex && report.Issued > 0 && hooks.RebuildIndex)
            hooks.RebuildIndex(root);
        return report;
    }

    bool AssetReferenceValidator::RebuildIdentityIndex()
    {
        std::error_code error;
        const auto root = std::filesystem::canonical(Engine::PlatformPath::GetProjectAssetRoot(), error);
        if (error || !std::filesystem::is_directory(root, error))
            return false;
        const auto hooks = Engine::GetAssetIdentityRuntimeHooks();
        return hooks.RebuildIndex && hooks.RebuildIndex(root);
    }

    void AssetReferenceValidator::SetIdentityRuntimeHooks(const AssetIdentityRuntimeHooks* hooks)
    {
        Engine::SetAssetIdentityRuntimeHooks(hooks);
    }

    bool AssetReferenceValidator::CanSkipMoveReferenceScan(const std::vector<AssetPathMove>& moves)
    {
        namespace fs = std::filesystem;
        using Path = Engine::PlatformPath;
        if (moves.empty())
            return false;

        std::error_code error;
        const auto root = fs::canonical(Path::GetProjectAssetRoot(), error);
        if (error || !fs::is_directory(root, error))
            return false;

        const auto hooks = Engine::GetAssetIdentityRuntimeHooks();
        if (!hooks.IsIndexCleanFor || !hooks.IsIndexCleanFor(root))
            return false;

        auto* const resolver = Engine::GetAssetIdResolver();
        if (!resolver)
            return false;

        const auto hasValidId = [&](const fs::path& filePath)
        {
            if (IsAssetIdMetadataFile(filePath))
                return true;
            const auto uri = Path::ToVirtualUri(filePath);
            if (!Path::IsProjectUri(uri))
                return false;
            Engine::AssetId id;
            if (resolver->LookupId(uri, id) != Engine::AssetIdLookup::Found || !id.IsValid())
                return false;
            std::wstring indexedUri;
            return resolver->FindPath(id, indexedUri) == Engine::AssetIdLookup::Found;
        };

        for (const auto& move : moves)
        {
            const auto before = fs::canonical(move.Before, error);
            if (error || !IsInAssetTree(before, root))
                return false;
            const auto status = fs::symlink_status(before, error);
            if (error || fs::is_symlink(status))
                return false;
            if (fs::is_regular_file(status))
            {
                if (!hasValidId(before))
                    return false;
                continue;
            }
            if (!fs::is_directory(status))
                return false;
            std::error_code iterError;
            for (auto entry = fs::recursive_directory_iterator(
                before, fs::directory_options::skip_permission_denied, iterError);
                !iterError && entry != fs::recursive_directory_iterator{}; entry.increment(iterError))
            {
                const auto entryStatus = entry->symlink_status(error);
                if (error || fs::is_symlink(entryStatus))
                    return false;
                if (fs::is_regular_file(entryStatus) && !hasValidId(entry->path()))
                    return false;
            }
            if (iterError)
                return false;
        }
        return true;
    }

    bool AssetReferenceValidator::RefreshProjectDocuments(const AssetReferenceScanIndex& index,
        std::span<const std::filesystem::path> paths, AssetReferenceScan& scan, AssetReferenceScanDelta& delta,
        AssetReferenceScanTiming* timing)
    {
        namespace fs = std::filesystem;
        using Path = Engine::PlatformPath;
        using Clock = std::chrono::steady_clock;
        using Milliseconds = std::chrono::duration<double, std::milli>;
        const auto started = timing ? Clock::now() : Clock::time_point{};
        if (timing) *timing = {};

        if (paths.empty() || index.Root.empty() || index.ProjectRoot != Path::GetProjectRoot() ||
            index.EngineRoot != Path::GetEngineResourceRoot() || index.EditorRoot != Path::GetVirtualSchemeRoot(L"Editor"))
            return false;

        std::error_code error;
        const auto root = fs::canonical(Path::GetProjectAssetRoot(), error);
        if (error || root != index.Root) return false;

        std::unordered_set<fs::path> sources, relativeSources;
        for (const auto& path : paths)
        {
            if (!IsReferenceDocumentPath(path) || !fs::is_regular_file(fs::symlink_status(path, error)) || error)
                return false;
            auto source = fs::canonical(path, error);
            if (error || !index.Documents.contains(source)) return false;
            relativeSources.insert(Path::ToProjectRelative(source));
            sources.insert(std::move(source));
        }
        if (timing) timing->TraversalMs = Milliseconds(Clock::now() - started).count();

        AssetReferenceScan refreshed;
        for (const auto& source : sources)
            InspectProjectDocument(source, refreshed, timing);

        const auto mergeStarted = timing ? Clock::now() : Clock::time_point{};
        delta = {};
        scan.Issues.reserve(scan.Issues.size() + refreshed.Issues.size());
        scan.References.reserve(scan.References.size() + refreshed.References.size());

        size_t keptIssues = 0;
        for (size_t index = 0; index < scan.Issues.size(); ++index)
        {
            auto& issue = scan.Issues[index];
            if (relativeSources.contains(issue.SourceFile))
            {
                delta.RemovedIssues.push_back({ index, issue.IssueType, issue.CanAutoFix });
                continue;
            }
            if (keptIssues != index)
                scan.Issues[keptIssues] = std::move(issue);
            ++keptIssues;
        }
        scan.Issues.resize(keptIssues);
        delta.FirstAddedIssue = keptIssues;
        scan.Issues.insert(scan.Issues.end(), std::make_move_iterator(refreshed.Issues.begin()),
            std::make_move_iterator(refreshed.Issues.end()));

        std::vector<AssetReferenceLink> previousLinks;
        std::erase_if(scan.References, [&](const AssetReferenceLink& link)
        {
            if (!sources.contains(link.Source))
                return false;
            previousLinks.push_back(link);
            return true;
        });
        const auto byEndpoints = [](const AssetReferenceLink& left, const AssetReferenceLink& right)
        {
            return std::tie(left.Source, left.Target) < std::tie(right.Source, right.Target);
        };
        std::ranges::sort(previousLinks, byEndpoints);
        std::ranges::sort(refreshed.References, byEndpoints);
        std::ranges::set_difference(previousLinks, refreshed.References,
            std::back_inserter(delta.RemovedReferences), byEndpoints);
        std::ranges::set_difference(refreshed.References, previousLinks,
            std::back_inserter(delta.AddedReferences), byEndpoints);
        scan.References.insert(scan.References.end(), std::make_move_iterator(refreshed.References.begin()),
            std::make_move_iterator(refreshed.References.end()));

        if (timing)
        {
            timing->RefreshViewMs = Milliseconds(Clock::now() - mergeStarted).count();
            timing->References = scan.References.size();
            timing->Issues = scan.Issues.size();
        }
        return true;
    }

    static AssetReferenceImpact AnalyzeFileChange(const std::vector<std::filesystem::path>& targets, bool includeInternal)
    {
        AssetReferenceImpact impact;
        std::vector<std::filesystem::path> affected;
        affected.reserve(targets.size());
        for (const auto& target : targets)
        {
            std::error_code error;
            auto resolved = std::filesystem::canonical(target, error);
            if (error)
                impact.IsComplete = false;
            else
                affected.push_back(std::move(resolved));
        }
        if (affected.empty())
            return impact;
        if (includeInternal && impact.IsComplete &&
            std::ranges::all_of(affected, IsEmptyDirectory))
            return impact;

        auto scan = AssetReferenceValidator::ScanProject();
        impact.IsComplete = impact.IsComplete && std::ranges::none_of(scan.Issues, [](const auto& issue)
        {
            return IsIncompleteReferenceScanIssue(issue.IssueType);
        });

        const auto isAffected = [&affected](const auto& path)
        {
            return std::ranges::any_of(affected, [&path](const auto& root) { return IsInAssetTree(path, root); });
        };
        for (auto& link : scan.References)
        {
            if (isAffected(link.Target) && (includeInternal || !isAffected(link.Source)))
                impact.References.push_back(std::move(link));
        }
        std::ranges::sort(impact.References, [](const auto& lhs, const auto& rhs)
        {
            return std::tie(lhs.Source, lhs.Target) < std::tie(rhs.Source, rhs.Target);
        });
        return impact;
    }

    AssetReferenceImpact AssetReferenceValidator::AnalyzeDeletion(const std::vector<std::filesystem::path>& targets)
    {
        return AnalyzeFileChange(targets, false);
    }

    AssetReferenceImpact AssetReferenceValidator::AnalyzeMove(const std::vector<std::filesystem::path>& targets)
    {
        return AnalyzeFileChange(targets, true);
    }

    AssetReferenceImpact AssetReferenceValidator::AnalyzeBundleMove(const std::vector<AssetPathMove>& moves)
    {
        namespace fs = std::filesystem;
        using Path = Engine::PlatformPath;
        AssetReferenceImpact impact;
        std::error_code error;
        const auto root = fs::canonical(Path::GetProjectAssetRoot(), error);
        if (error || !fs::is_directory(root, error) || moves.empty())
        {
            BAM_LOG(Warn, "Editor", "Asset", "Bundle move analysis could not resolve the project root or move list.");
            return { {}, false };
        }

        std::vector<AssetPathMove> canonicalMoves;
        for (const auto& move : moves)
        {
            const DWORD attributes = GetFileAttributesW(move.Before.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
            {
                BAM_LOG(Warn, "Editor", "Asset", "Bundle move analysis rejected an unreadable or redirected source: {}",
                    Engine::Unicode::WideToUtf8(move.Before.wstring()));
                return { {}, false };
            }
            const auto before = fs::canonical(move.Before, error);
            const auto after = Path::Normalize(move.After);
            if (error || !IsInAssetTree(before, root) || !IsInAssetTree(after, root))
            {
                BAM_LOG(Warn, "Editor", "Asset", "Bundle move analysis rejected a move path.");
                return { {}, false };
            }
            canonicalMoves.push_back({ before, after });
        }

        if (std::ranges::all_of(canonicalMoves, [](const auto& move) { return IsEmptyDirectory(move.Before); }))
            return impact;

        const auto hasExternalScope = [&](const fs::path& input)
        {
            if (input.empty()) return false;
            std::error_code scopeError;
            const auto scope = fs::weakly_canonical(input, scopeError);
            return scopeError || (!Path::IsSamePath(scope, root) &&
                Engine::GetResourceBundleRootDepth(scope, root / "__bundle_scope_probe").has_value());
        };
        if (hasExternalScope(Path::GetEngineResourceRoot()) ||
            std::ranges::any_of(Path::GetContentMounts(),
                [&](const auto& mount) { return hasExternalScope(mount.RootPath); }))
        {
            BAM_LOG(Warn, "Editor", "Asset", "Bundle move analysis cannot inspect an external root containing the project assets.");
            return { {}, false };
        }

        for (auto entry = fs::recursive_directory_iterator(root, error);
            !error && entry != fs::recursive_directory_iterator{}; entry.increment(error))
        {
            std::error_code entryError;
            const auto status = entry->symlink_status(entryError);
            const DWORD attributes = GetFileAttributesW(entry->path().c_str());
            if (entryError || fs::is_symlink(status) || attributes == INVALID_FILE_ATTRIBUTES ||
                (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
            {
                entry.disable_recursion_pending();
                BAM_LOG(Warn, "Editor", "Asset", "Bundle move analysis cannot inspect: {}",
                    Engine::Unicode::WideToUtf8(entry->path().wstring()));
                impact.IsComplete = false;
                continue;
            }
            if (!fs::is_regular_file(status) ||
                (!IsReferenceDocumentPath(entry->path()) && !IsBeveReferenceDocumentPath(entry->path())))
                continue;

            ReferenceJson document;
            if (!ReadReferenceDocument(entry->path(), document))
            {
                BAM_LOG(Warn, "Editor", "Asset", "Bundle move analysis cannot read document: {}",
                    Engine::Unicode::WideToUtf8(entry->path().wstring()));
                impact.IsComplete = false;
                continue;
            }
            std::vector<BundleDependency> dependencies;
            CollectBundleDependencies(document, entry->path(), dependencies);
            for (const auto& dependency : dependencies)
            {
                if (!dependency.Error.empty())
                {
                    BAM_LOG(Warn, "Editor", "Asset", "Bundle move analysis rejected reference in {}: {}",
                        Engine::Unicode::WideToUtf8(entry->path().wstring()), dependency.Error);
                    impact.IsComplete = false;
                    continue;
                }
                const auto survives = Engine::DoesResourceBundleReferenceSurviveMove(root, entry->path(),
                    dependency.Reference.RootDepth, dependency.Reference.RelativePath, canonicalMoves);
                if (!survives)
                {
                    BAM_LOG(Warn, "Editor", "Asset", "Bundle move analysis rejected reference path in {}: code={}",
                        Engine::Unicode::WideToUtf8(entry->path().wstring()), static_cast<int>(survives.error()));
                    impact.IsComplete = false;
                }
                else if (!*survives)
                    impact.References.push_back({ entry->path(), dependency.Target });
            }
        }
        if (error)
        {
            BAM_LOG(Warn, "Editor", "Asset", "Bundle move analysis traversal failed: {}", error.message());
            impact.IsComplete = false;
        }
        std::ranges::sort(impact.References, [](const auto& lhs, const auto& rhs)
        {
            return std::tie(lhs.Source, lhs.Target) < std::tie(rhs.Source, rhs.Target);
        });
        return impact;
    }

    bool AssetReferenceValidator::PrepareMoveReferences(const std::vector<AssetPathMove>& moves,
        std::vector<AssetReferenceEdit>& edits, AssetReferenceImpact* impact)
    {
        namespace fs = std::filesystem;
        using Path = Engine::PlatformPath;
        edits.clear();
        if (impact) *impact = { {}, false };
        try
        {
            std::vector<AssetPathMove> canonicalMoves;
            const auto remap = [&canonicalMoves](const fs::path& path)
            {
                return Path::RemapFilePath(path, canonicalMoves);
            };

            for (const auto& move : moves)
            {
                const auto before = fs::canonical(move.Before);
                const auto after = Path::Normalize(move.After);
                if (!Path::IsProjectUri(Path::ToVirtualUri(before)) || Path::IsReadOnlyTarget(before) ||
                    !Path::IsProjectUri(Path::ToVirtualUri(after)) || Path::IsReadOnlyTarget(after))
                    return false;
                canonicalMoves.push_back({ before, after });
            }
            const bool movesOnlyEmptyDirectories = !canonicalMoves.empty() &&
                std::ranges::all_of(canonicalMoves, [](const auto& move) { return IsEmptyDirectory(move.Before); });
            if (movesOnlyEmptyDirectories)
            {
                if (impact) impact->IsComplete = true;
                return true;
            }

            // Resolve casing and relative paths once, before using component-wise prefix matching.
            auto scan = ScanProject();
            const bool complete = std::ranges::none_of(scan.Issues, [](const auto& issue)
            {
                return IsIncompleteReferenceScanIssue(issue.IssueType);
            });

            std::set<fs::path> documents;
            for (auto& link : scan.References)
            {
                if (remap(link.Target) == link.Target) continue;
                documents.insert(link.Source);
                if (impact) impact->References.push_back(std::move(link));
            }
            if (impact)
            {
                impact->IsComplete = complete;
                std::ranges::sort(impact->References, [](const auto& lhs, const auto& rhs)
                {
                    return std::tie(lhs.Source, lhs.Target) < std::tie(rhs.Source, rhs.Target);
                });
            }
            if (!complete) return false;
            std::vector<AssetReferenceEdit> prepared;
            for (const auto& source : documents)
            {
                AssetReferenceEdit edit{ source, remap(source), {}, {} };
                if (Path::IsReadOnlyTarget(source) || !ReadTextFile(source, edit.BeforeText))
                    return false;
                const bool bom = edit.BeforeText.starts_with("\xEF\xBB\xBF");
                ReferenceJson document;
                if (!ParseReferenceDocument(edit.BeforeText, document))
                    return false;
                ReferenceIds referenceIds;
                std::vector<SerializedReferenceIdIssue> idIssues;
                CollectSerializedReferenceIds(document, referenceIds, idIssues);
                bool changed = false;
                VisitDocumentReferences(document, [&](auto& fields, const char* key, ReferenceKind kind)
                {
                    const auto reference = fields.at(key).get_string();
                    const auto id = referenceIds.find({ reference, kind });
                    if (id != referenceIds.end() && id->second.IsValid && !id->second.IsConflicting)
                        return;
                    const auto raw = Engine::Utf8ToPath(fields.at(key).get_string());
                    std::error_code error;
                    const auto resolved = fs::canonical(ResolveDocumentReference(raw, kind), error);
                    if (error)
                        return;
                    const auto target = remap(resolved);
                    if (target == resolved)
                        return;
                    const auto uri = Engine::Unicode::WideToUtf8(Path::ToVirtualUri(target));
                    fields.at(key) = uri;
                    if (kind == ReferenceKind::Handle)
                    {
                        // Keep the serialized handle's fallback path consistent with its preferred key.
                        for (const char* alias : { "AssetKey", "AssetPath" })
                        {
                            const auto field = fields.find(alias);
                            if (field != fields.end() && field->second.template get_if<std::string>())
                                field->second = uri;
                        }
                    }
                    changed = true;
                });
                if (changed)
                {
                    if (glz::write_json(document, edit.AfterText))
                        return false;
                    if (bom)
                        edit.AfterText.insert(0, "\xEF\xBB\xBF");
                    prepared.push_back(std::move(edit));
                }
            }
            edits = std::move(prepared);
            return true;
        }
        catch (const std::exception& error)
        {
            BAM_LOG(Warn, "Editor", "Asset", "Could not prepare moved references: {}", error.what());
            return false;
        }
    }

    std::vector<AssetReferenceIssue> AssetReferenceValidator::ValidateAllResources()
    {
        return ScanProject().Issues;
    }

    bool AssetReferenceValidator::FixIssue(const AssetReferenceIssue& issue)
    {
        return FixAllSafeIssues({ issue }) != 0;
    }

    size_t AssetReferenceValidator::FixAllSafeIssues(const std::vector<AssetReferenceIssue>& issues)
    {
        namespace fs = std::filesystem;
        using Path = Engine::PlatformPath;
        try
        {
            const auto root = Path::Normalize(Path::GetProjectAssetRoot());
            std::map<fs::path, RepairRequests> documents;
            for (const auto& issue : issues)
            {
                if (!issue.CanAutoFix || issue.SuggestedFix.empty())
                    continue;

                const auto source = Path::Normalize(Path::GetProjectRoot() / issue.SourceFile);
                if (IsInAssetTree(source, root) && !Path::IsReadOnlyTarget(source))
                    documents[source].try_emplace(issue.TargetReference, &issue);
            }

            size_t count = 0;
            std::vector<AssetReferenceEdit> edits;
            for (const auto& [source, requests] : documents)
            {
                AssetReferenceEdit edit{ source, source, {}, {} };
                if (const auto fixed = PrepareReferenceRepair(edit, requests); fixed != 0)
                {
                    count += fixed;
                    edits.push_back(std::move(edit));
                }
            }
            return ApplyReferenceRepairs(edits) ? count : 0;
        }
        catch (const std::exception& error)
        {
            BAM_LOG(Warn, "Editor", "Asset", "Could not prepare reference repairs: {}", error.what());
            return 0;
        }
    }
}
