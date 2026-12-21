#include "EditorBridgeAssetImport.h"
#include "EditorBridgeServiceInternal.h"

#include "AssetIdentityMetadata.h"
#include "AssetManager.h"
#include "ModelImporter.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace Editor
{
    namespace
    {
        using namespace EditorBridgeDetail;

        constexpr std::size_t kMaxStoredJobs = 32;
        constexpr std::size_t kMaxBatchItems = 256;
        constexpr std::size_t kMaxReportedCreatedAssets = 200;

        bool IsModelExtension(std::string_view extLower)
        {
            return extLower == ".gltf" || extLower == ".glb" || extLower == ".vrm" || extLower == ".fbx" || extLower == ".obj";
        }

        bool IsTextureExtension(std::string_view extLower)
        {
            return extLower == ".png" || extLower == ".jpg" || extLower == ".jpeg" ||
                extLower == ".tga" || extLower == ".bmp";
        }

        bool IsDirectCopyExtension(std::string_view extLower)
        {
            return extLower == ".hdr" || extLower == ".exr" || extLower == ".dds" ||
                extLower == ".ogg" || extLower == ".wav" || extLower == ".mp3" ||
                extLower == ".ttf" || extLower == ".otf" || extLower == ".json" || extLower == ".csv";
        }

        std::string DefaultSubdirForExtension(std::string_view extLower)
        {
            if (IsModelExtension(extLower)) return "Models";
            if (IsTextureExtension(extLower) || extLower == ".dds") return "Textures";
            if (extLower == ".hdr" || extLower == ".exr") return "Textures/HDRI";
            if (extLower == ".ogg" || extLower == ".wav" || extLower == ".mp3") return "Audio";
            if (extLower == ".ttf" || extLower == ".otf") return "Fonts";
            if (extLower == ".anim") return "Animations";
            if (extLower == ".hlsl" || extLower == ".spv") return "Shaders";
            if (extLower == ".bamtex") return "Sprites";
            return "";
        }

        bool ResolveSourceFilePath(std::string_view requestedPath, std::filesystem::path& outResolved)
        {
            std::string_view trimmed = Engine::TrimAscii(requestedPath);
            if (trimmed.empty()) return false;

            const std::string lower = Engine::ToLowerAscii(trimmed);
            if (lower.starts_with("project://") || lower.starts_with("assets/") || lower.starts_with("assets\\"))
                return ResolveAssetPathInsideAssets(trimmed, outResolved);

            std::filesystem::path rawPath(Engine::Unicode::Utf8ToWide(std::string(trimmed)));
            if (!rawPath.is_absolute())
            {
                const std::filesystem::path projectRoot = Engine::PlatformPath::GetProjectRoot();
                if (!projectRoot.empty())
                    rawPath = projectRoot / rawPath;
            }
            outResolved = Engine::PlatformPath::Normalize(rawPath);
            return !outResolved.empty();
        }

        bool ResolveDestDirInsideAssets(std::string_view requestedDir, std::filesystem::path& outResolved)
        {
            const std::filesystem::path assetRoot = Engine::PlatformPath::Normalize(Engine::PlatformPath::GetProjectAssetRoot());
            if (assetRoot.empty()) return false;

            std::string_view trimmed = Engine::TrimAscii(requestedDir);
            const std::string lower = Engine::ToLowerAscii(trimmed);
            constexpr std::string_view projectScheme = "project://";
            if (lower.starts_with(projectScheme))
            {
                trimmed.remove_prefix(projectScheme.size());
                while (!trimmed.empty() && (trimmed.front() == '/' || trimmed.front() == '\\'))
                    trimmed.remove_prefix(1);
            }
            else if (lower == "assets" || lower.starts_with("assets/") || lower.starts_with("assets\\"))
            {
                trimmed.remove_prefix(6);
                while (!trimmed.empty() && (trimmed.front() == '/' || trimmed.front() == '\\'))
                    trimmed.remove_prefix(1);
            }

            if (trimmed.empty() || trimmed == "." || trimmed == "/")
            {
                outResolved = assetRoot;
                return true;
            }

            return ResolveProjectSafePath(assetRoot, trimmed, outResolved);
        }

        std::string MakeProjectUriFromPath(const std::filesystem::path& fullPath)
        {
            const std::wstring virtualUri = Engine::PlatformPath::ToVirtualUri(fullPath);
            if (!virtualUri.empty())
                return NormalizeSlashes(Engine::Unicode::WideToUtf8(virtualUri));

            const std::filesystem::path assetRoot = Engine::PlatformPath::Normalize(Engine::PlatformPath::GetProjectAssetRoot());
            const std::filesystem::path norm = Engine::PlatformPath::Normalize(fullPath);
            std::error_code ec;
            const std::filesystem::path rel = std::filesystem::relative(norm, assetRoot, ec);
            if (!ec && !rel.empty() && rel != L".")
                return "Project://" + NormalizeSlashes(Engine::Unicode::WideToUtf8(rel.wstring()));
            return "Project://";
        }

        void ApplyDccPreset(ModelImportDesc& desc, EModelImportDccPreset preset)
        {
            desc.DccPreset = preset;
            switch (preset)
            {
            case EModelImportDccPreset::Blender:
            case EModelImportDccPreset::Unity:
                desc.UniformScale = 1.0f;
                desc.RotationOffset = { 0.0f, 0.0f, 0.0f };
                desc.FlipPitch = false;
                desc.FlipHeading = false;
                desc.PostProcessFlags |= (EModelPostProcessFlag::MakeLeftHanded | EModelPostProcessFlag::FlipUVs | EModelPostProcessFlag::FlipWindingOrder);
                break;
            case EModelImportDccPreset::Unreal:
                desc.UniformScale = 0.01f;
                desc.RotationOffset = { -90.0f, 0.0f, 0.0f };
                desc.FlipPitch = false;
                desc.FlipHeading = false;
                desc.PostProcessFlags |= (EModelPostProcessFlag::MakeLeftHanded | EModelPostProcessFlag::FlipUVs | EModelPostProcessFlag::FlipWindingOrder);
                break;
            case EModelImportDccPreset::Custom:
            default:
                break;
            }
        }

        bool ParseModelOptions(const BridgeJsonObject& obj, ModelImportDesc& outDesc, std::string& outError)
        {
            if (const auto presetText = BridgeJson::GetString(obj, "dccPreset"))
            {
                const std::string lower = Engine::ToLowerAscii(*presetText);
                if (lower == "blender") ApplyDccPreset(outDesc, EModelImportDccPreset::Blender);
                else if (lower == "unreal") ApplyDccPreset(outDesc, EModelImportDccPreset::Unreal);
                else if (lower == "unity") ApplyDccPreset(outDesc, EModelImportDccPreset::Unity);
                else if (lower == "custom") ApplyDccPreset(outDesc, EModelImportDccPreset::Custom);
                else
                {
                    outError = "Unsupported dccPreset '" + *presetText + "' (expected custom|blender|unreal|unity).";
                    return false;
                }
            }

            bool invalidNum = false;
            if (const auto scale = GetFiniteNumber(obj, "uniformScale", invalidNum))
            {
                if (*scale <= 0.0)
                {
                    outError = "uniformScale must be > 0.";
                    return false;
                }
                outDesc.UniformScale = static_cast<float>(*scale);
            }
            if (invalidNum)
            {
                outError = "uniformScale must be a finite number.";
                return false;
            }

            if (const auto rot = GetVec3(obj, "rotationOffset", invalidNum))
            {
                outDesc.RotationOffset = { rot->x, rot->y, rot->z };
            }
            else if (invalidNum)
            {
                outError = "rotationOffset must be a 3-element finite number array [x, y, z].";
                return false;
            }

            if (const auto v = BridgeJson::GetBool(obj, "flipPitch")) outDesc.FlipPitch = *v;
            if (const auto v = BridgeJson::GetBool(obj, "flipHeading")) outDesc.FlipHeading = *v;
            if (const auto v = BridgeJson::GetBool(obj, "overwrite")) outDesc.Overwrite = *v;
            if (const auto v = BridgeJson::GetBool(obj, "overwriteMaterials")) outDesc.OverwriteMaterials = *v;
            if (const auto v = BridgeJson::GetBool(obj, "bakeTexturesToDds")) outDesc.BakeTexturesToDDS = *v;
            if (const auto v = BridgeJson::GetBool(obj, "generateLods")) outDesc.GenerateLODs = *v;
            if (const auto v = BridgeJson::GetUint64(obj, "lodCount"))
                outDesc.LODCount = static_cast<Engine::uint32>(std::clamp<std::uint64_t>(*v, 1, 4));
            if (const auto v = BridgeJson::GetBool(obj, "createModelSubfolder")) outDesc.CreateModelSubfolder = *v;
            if (const auto v = BridgeJson::GetBool(obj, "copySourceToSubfolder")) outDesc.CopySourceToSubfolder = *v;
            if (const auto v = BridgeJson::GetBool(obj, "useMeshSubfolder")) outDesc.UseMeshSubfolder = *v;
            if (const auto v = BridgeJson::GetBool(obj, "useMaterialSubfolder")) outDesc.UseMaterialSubfolder = *v;
            if (const auto v = BridgeJson::GetBool(obj, "useTextureSubfolder")) outDesc.UseTextureSubfolder = *v;
            if (const auto v = BridgeJson::GetBool(obj, "useAnimationSubfolder")) outDesc.UseAnimationSubfolder = *v;

            const auto applyImportOption = [&](std::string_view key, EModelImportOption flag)
            {
                if (const auto enabled = BridgeJson::GetBool(obj, key))
                {
                    if (*enabled) outDesc.ImportOptions |= flag;
                    else outDesc.ImportOptions &= ~flag;
                }
            };
            applyImportOption("importMeshes", EModelImportOption::Meshes);
            applyImportOption("importSkeleton", EModelImportOption::Skeleton);
            applyImportOption("importAnimations", EModelImportOption::Animations);
            applyImportOption("importMaterials", EModelImportOption::Materials);

            return true;
        }

        std::unordered_map<std::wstring, std::filesystem::file_time_type> CaptureDirectorySnapshot(const std::filesystem::path& rootDir)
        {
            std::unordered_map<std::wstring, std::filesystem::file_time_type> snapshot;
            std::error_code ec;
            if (rootDir.empty() || !std::filesystem::exists(rootDir, ec) || ec)
                return snapshot;

            for (auto it = std::filesystem::recursive_directory_iterator(rootDir, std::filesystem::directory_options::skip_permission_denied, ec);
                 !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
            {
                std::error_code fileEc;
                if (!it->is_regular_file(fileEc) || fileEc) continue;
                const auto mtime = it->last_write_time(fileEc);
                if (fileEc) continue;
                snapshot[it->path().wstring()] = mtime;
            }
            return snapshot;
        }

        void CollectCreatedAssets(const std::filesystem::path& rootDir,
            const std::unordered_map<std::wstring, std::filesystem::file_time_type>& before,
            std::vector<std::string>& outAssets, std::size_t& outTotalCount)
        {
            outAssets.clear();
            outTotalCount = 0;

            std::error_code ec;
            if (rootDir.empty() || !std::filesystem::exists(rootDir, ec) || ec)
                return;

            std::vector<std::string> changed;
            for (auto it = std::filesystem::recursive_directory_iterator(rootDir, std::filesystem::directory_options::skip_permission_denied, ec);
                 !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
            {
                std::error_code fileEc;
                if (!it->is_regular_file(fileEc) || fileEc) continue;

                const std::wstring key = it->path().wstring();
                const auto mtime = it->last_write_time(fileEc);
                if (fileEc) continue;

                const auto prev = before.find(key);
                if (prev != before.end() && prev->second == mtime) continue;

                const std::string extLower = Engine::ToLowerAscii(Engine::Unicode::WideToUtf8(it->path().extension().wstring()));
                if (extLower == ".bamassetid" || extLower == ".tmp") continue;

                changed.push_back(MakeProjectUriFromPath(it->path()));
            }

            std::sort(changed.begin(), changed.end());
            outTotalCount = changed.size();
            if (changed.size() > kMaxReportedCreatedAssets)
                changed.resize(kMaxReportedCreatedAssets);
            outAssets = std::move(changed);
        }
    }

    EditorBridgeAssetImport::EditorBridgeAssetImport()
        : m_AliveToken(std::make_shared<bool>(true))
    {
    }

    EditorBridgeAssetImport::~EditorBridgeAssetImport()
    {
        Reset();
    }

    void EditorBridgeAssetImport::Reset()
    {
        if (m_AliveToken)
            *m_AliveToken = false;
        m_AliveToken = std::make_shared<bool>(true);
        m_HasActiveAsyncItem = false;
        m_WorkQueue.clear();
        m_Jobs.clear();
    }

    const char* EditorBridgeAssetImport::ItemStatusToString(ItemStatus status)
    {
        switch (status)
        {
        case ItemStatus::Queued: return "queued";
        case ItemStatus::Running: return "running";
        case ItemStatus::Succeeded: return "succeeded";
        case ItemStatus::Failed: return "failed";
        default: return "unknown";
        }
    }

    const char* EditorBridgeAssetImport::ItemKindToString(ItemKind kind)
    {
        switch (kind)
        {
        case ItemKind::Model: return "model";
        case ItemKind::Texture: return "texture";
        case ItemKind::Animation: return "animation";
        case ItemKind::Shader: return "shader";
        case ItemKind::Sprite: return "sprite";
        case ItemKind::DirectCopy: return "direct_copy";
        case ItemKind::Unsupported:
        default: return "unsupported";
        }
    }

    BridgeRpcResponse EditorBridgeAssetImport::HandleAssetsImport(const BridgeJsonObject& params)
    {
        if (!AssetManager::IsCreated())
            return BridgeRpcResponse::Fail("INVALID_STATE", "AssetManager is not initialized.");

        const std::filesystem::path assetRoot = Engine::PlatformPath::Normalize(Engine::PlatformPath::GetProjectAssetRoot());
        if (assetRoot.empty())
            return BridgeRpcResponse::Fail("INVALID_STATE", "Project asset root is not configured.");

        const std::string sharedDestDir = BridgeJson::GetString(params, "destDir").value_or("");
        const bool sharedOverwrite = BridgeJson::GetBool(params, "overwrite").value_or(true);
        const BridgeJsonObject* sharedModelOptionsObj = nullptr;
        if (const BridgeJsonValue* moVal = BridgeJson::Find(params, "modelOptions"))
        {
            if (!moVal->is_object())
                return BridgeRpcResponse::Fail("INVALID_VALUE", "assets.import 'modelOptions' must be a JSON object.");
            sharedModelOptionsObj = &moVal->get_object();
        }

        struct RawItemInput
        {
            std::string SourcePath;
            std::string DestDir;
            bool Overwrite = true;
            const BridgeJsonObject* ModelOptionsObj = nullptr;
        };

        std::vector<RawItemInput> rawInputs;

        if (const BridgeJsonValue* itemsVal = BridgeJson::Find(params, "items"))
        {
            if (!itemsVal->is_array())
                return BridgeRpcResponse::Fail("INVALID_VALUE", "assets.import 'items' must be an array.");

            const auto& arr = itemsVal->get_array();
            if (arr.empty())
                return BridgeRpcResponse::Fail("INVALID_VALUE", "assets.import 'items' array must not be empty.");
            if (arr.size() > kMaxBatchItems)
                return BridgeRpcResponse::Fail("TOO_MANY_ITEMS", "assets.import supports at most 256 items per batch.");

            rawInputs.reserve(arr.size());
            for (std::size_t i = 0; i < arr.size(); ++i)
            {
                if (!arr[i].is_object())
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Each item in 'items' must be a JSON object.");
                const auto& itemObj = arr[i].get_object();
                const auto src = BridgeJson::GetString(itemObj, "sourcePath");
                if (!src || src->empty())
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "Each item requires non-empty string 'sourcePath'.");

                const BridgeJsonObject* itemModelOpts = sharedModelOptionsObj;
                if (const BridgeJsonValue* itemMoVal = BridgeJson::Find(itemObj, "modelOptions"))
                {
                    if (!itemMoVal->is_object())
                        return BridgeRpcResponse::Fail("INVALID_VALUE", "Item 'modelOptions' must be a JSON object.");
                    itemModelOpts = &itemMoVal->get_object();
                }

                RawItemInput input;
                input.SourcePath = *src;
                input.DestDir = BridgeJson::GetString(itemObj, "destDir").value_or(sharedDestDir);
                input.Overwrite = BridgeJson::GetBool(itemObj, "overwrite").value_or(sharedOverwrite);
                input.ModelOptionsObj = itemModelOpts;
                rawInputs.push_back(std::move(input));
            }
        }
        else if (const BridgeJsonValue* pathsVal = BridgeJson::Find(params, "sourcePaths"))
        {
            if (!pathsVal->is_array())
                return BridgeRpcResponse::Fail("INVALID_VALUE", "assets.import 'sourcePaths' must be an array of strings.");

            const auto& arr = pathsVal->get_array();
            if (arr.empty())
                return BridgeRpcResponse::Fail("INVALID_VALUE", "assets.import 'sourcePaths' must not be empty.");
            if (arr.size() > kMaxBatchItems)
                return BridgeRpcResponse::Fail("TOO_MANY_ITEMS", "assets.import supports at most 256 items per batch.");

            rawInputs.reserve(arr.size());
            for (const auto& entry : arr)
            {
                const auto* str = entry.get_if<std::string>();
                if (!str || str->empty())
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Every entry in 'sourcePaths' must be a non-empty string.");
                rawInputs.push_back(RawItemInput{ *str, sharedDestDir, sharedOverwrite, sharedModelOptionsObj });
            }
        }
        else if (const auto singleSrc = BridgeJson::GetString(params, "sourcePath"); singleSrc && !singleSrc->empty())
        {
            rawInputs.push_back(RawItemInput{ *singleSrc, sharedDestDir, sharedOverwrite, sharedModelOptionsObj });
        }
        else
        {
            return BridgeRpcResponse::Fail("MISSING_FIELD",
                "assets.import requires 'sourcePath', 'sourcePaths', or 'items'.");
        }

        auto job = std::make_shared<ImportJobState>();
        job->JobId = "import-" + std::to_string(m_NextJobId++);
        job->CreatedAtUtc = FormatTimestampIso8601(std::chrono::system_clock::now());
        job->Items.reserve(rawInputs.size());

        std::vector<std::size_t> asyncIndices;

        for (std::size_t i = 0; i < rawInputs.size(); ++i)
        {
            const RawItemInput& input = rawInputs[i];
            ImportItemState item;
            item.SourcePathUtf8 = input.SourcePath;
            item.Overwrite = input.Overwrite;

            std::filesystem::path resolvedSource;
            if (!ResolveSourceFilePath(input.SourcePath, resolvedSource))
            {
                item.Status = ItemStatus::Failed;
                item.ErrorCode = "INVALID_SOURCE_PATH";
                item.ErrorMessage = "Could not resolve source file path.";
                job->Items.push_back(std::move(item));
                continue;
            }

            std::error_code ec;
            if (!std::filesystem::is_regular_file(resolvedSource, ec) || ec)
            {
                item.SourcePath = resolvedSource;
                item.SourcePathUtf8 = Engine::Unicode::WideToUtf8(resolvedSource.wstring());
                item.Status = ItemStatus::Failed;
                item.ErrorCode = "SOURCE_NOT_FOUND";
                item.ErrorMessage = "Source file does not exist: " + item.SourcePathUtf8;
                job->Items.push_back(std::move(item));
                continue;
            }

            item.SourcePath = resolvedSource;
            item.SourcePathUtf8 = Engine::Unicode::WideToUtf8(resolvedSource.wstring());

            const std::string extLower = Engine::ToLowerAscii(Engine::Unicode::WideToUtf8(resolvedSource.extension().wstring()));
            if (IsModelExtension(extLower)) item.Kind = ItemKind::Model;
            else if (IsTextureExtension(extLower)) item.Kind = ItemKind::Texture;
            else if (extLower == ".anim") item.Kind = ItemKind::Animation;
            else if (extLower == ".hlsl" || extLower == ".spv") item.Kind = ItemKind::Shader;
            else if (extLower == ".bamtex") item.Kind = ItemKind::Sprite;
            else if (IsDirectCopyExtension(extLower)) item.Kind = ItemKind::DirectCopy;
            else
            {
                item.Kind = ItemKind::Unsupported;
                item.Status = ItemStatus::Failed;
                item.ErrorCode = "UNSUPPORTED_EXTENSION";
                item.ErrorMessage = "Unsupported source asset extension: " + extLower;
                job->Items.push_back(std::move(item));
                continue;
            }

            const std::string effectiveDestStr = input.DestDir.empty() ? DefaultSubdirForExtension(extLower) : input.DestDir;
            std::filesystem::path resolvedDestDir;
            if (!ResolveDestDirInsideAssets(effectiveDestStr, resolvedDestDir))
            {
                item.Status = ItemStatus::Failed;
                item.ErrorCode = "PATH_OUTSIDE_PROJECT";
                item.ErrorMessage = "Destination directory must stay inside project Assets/: " + effectiveDestStr;
                job->Items.push_back(std::move(item));
                continue;
            }

            item.DestDir = resolvedDestDir;
            item.DestDirUri = MakeProjectUriFromPath(resolvedDestDir);

            std::filesystem::create_directories(resolvedDestDir, ec);
            if (ec)
            {
                item.Status = ItemStatus::Failed;
                item.ErrorCode = "DEST_DIR_CREATE_FAILED";
                item.ErrorMessage = "Failed to create destination directory: " + ec.message();
                job->Items.push_back(std::move(item));
                continue;
            }

            if (item.Kind == ItemKind::Model)
            {
                auto desc = std::make_shared<ModelImportDesc>();
                desc->Overwrite = input.Overwrite;
                if (input.ModelOptionsObj)
                {
                    std::string optError;
                    if (!ParseModelOptions(*input.ModelOptionsObj, *desc, optError))
                    {
                        item.Status = ItemStatus::Failed;
                        item.ErrorCode = "INVALID_MODEL_OPTIONS";
                        item.ErrorMessage = optError;
                        job->Items.push_back(std::move(item));
                        continue;
                    }
                    item.HasCustomModelOptions = true;
                }
                item.ModelOptions = std::move(desc);
                item.SnapshotRoot = item.ModelOptions->CreateModelSubfolder
                    ? (resolvedDestDir / resolvedSource.stem())
                    : resolvedDestDir;
            }
            else
            {
                item.SnapshotRoot = resolvedDestDir;
            }

            if (item.Kind == ItemKind::DirectCopy)
            {
                const auto startTime = std::chrono::steady_clock::now();
                const std::filesystem::path targetFile = resolvedDestDir / resolvedSource.filename();
                const auto copyOpts = item.Overwrite
                    ? std::filesystem::copy_options::overwrite_existing
                    : std::filesystem::copy_options::none;

                bool copied = false;
                if (std::filesystem::exists(targetFile, ec) && !ec && std::filesystem::equivalent(resolvedSource, targetFile, ec) && !ec)
                {
                    copied = true;
                }
                else
                {
                    ec.clear();
                    copied = std::filesystem::copy_file(resolvedSource, targetFile, copyOpts, ec) && !ec;
                }

                item.DurationMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startTime).count();
                if (copied)
                {
                    Editor::IssueAssetIdentities(assetRoot, targetFile);
                    item.Status = ItemStatus::Succeeded;
                    item.ResultText = "Success";
                    item.CreatedAssetCount = 1;
                    item.CreatedAssets.push_back(MakeProjectUriFromPath(targetFile));
                }
                else
                {
                    item.Status = ItemStatus::Failed;
                    item.ErrorCode = "COPY_FAILED";
                    item.ErrorMessage = ec ? ec.message() : "Failed to copy file into Assets.";
                }
                job->Items.push_back(std::move(item));
                continue;
            }

            item.Status = ItemStatus::Queued;
            asyncIndices.push_back(job->Items.size());
            job->Items.push_back(std::move(item));
        }

        m_Jobs.push_back(job);
        PruneOldJobs();

        for (const std::size_t idx : asyncIndices)
            m_WorkQueue.push_back(QueuedWorkItem{ job, idx });

        DispatchNext();

        BridgeJsonObject result = BuildJobJson(*job, true);
        result["ok"] = BridgeJson::Bool(true);
        result["activeEditorTasks"] = BridgeJson::Uint(AssetManager::Get().GetActiveTaskCount());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeAssetImport::HandleAssetsImportStatus(const BridgeJsonObject& params) const
    {
        const std::uint64_t activeTasks = AssetManager::IsCreated() ? AssetManager::Get().GetActiveTaskCount() : 0;

        if (const auto jobId = BridgeJson::GetString(params, "jobId"); jobId && !jobId->empty())
        {
            for (const auto& job : m_Jobs)
            {
                if (job && job->JobId == *jobId)
                {
                    BridgeJsonObject result = BuildJobJson(*job, true);
                    result["ok"] = BridgeJson::Bool(true);
                    result["activeEditorTasks"] = BridgeJson::Uint(activeTasks);
                    return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
                }
            }
            return BridgeRpcResponse::Fail("JOB_NOT_FOUND", "Import job not found: " + *jobId);
        }

        BridgeJsonArray jobsArr;
        for (const auto& job : m_Jobs)
        {
            if (job)
                jobsArr.push_back(BridgeJson::Object(BuildJobJson(*job, false)));
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["activeEditorTasks"] = BridgeJson::Uint(activeTasks);
        result["jobCount"] = BridgeJson::Uint(jobsArr.size());
        result["jobs"] = BridgeJson::Array(std::move(jobsArr));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeAssetImport::HandleReimportModel(const std::filesystem::path& sourcePath)
    {
        if (!AssetManager::IsCreated())
            return BridgeRpcResponse::Fail("INVALID_STATE", "AssetManager is not initialized.");

        const std::filesystem::path targetDir = ModelImporter::ResolveWritableDestinationDirectory(sourcePath, sourcePath.parent_path());

        BridgeJsonObject importParams;
        importParams["sourcePath"] = BridgeJson::String(Engine::Unicode::WideToUtf8(sourcePath.wstring()));
        if (!targetDir.empty())
            importParams["destDir"] = BridgeJson::String(MakeProjectUriFromPath(Engine::PlatformPath::ResolveProjectRelative(targetDir)));

        return HandleAssetsImport(importParams);
    }

    void EditorBridgeAssetImport::DispatchNext()
    {
        if (m_HasActiveAsyncItem || !AssetManager::IsCreated())
            return;

        while (!m_WorkQueue.empty())
        {
            const QueuedWorkItem work = m_WorkQueue.front();
            m_WorkQueue.pop_front();

            auto job = work.Job.lock();
            if (!job || work.ItemIndex >= job->Items.size())
                continue;

            auto& item = job->Items[work.ItemIndex];
            if (item.Status != ItemStatus::Queued)
                continue;

            item.Status = ItemStatus::Running;
            item.StartedAt = std::chrono::steady_clock::now();
            item.PreImportSnapshot = CaptureDirectorySnapshot(item.SnapshotRoot);
            m_HasActiveAsyncItem = true;

            void* importArg = nullptr;
            ModelImportDesc modelDescCopy;
            if (item.Kind == ItemKind::Model && item.ModelOptions)
            {
                modelDescCopy = *item.ModelOptions;
                importArg = &modelDescCopy;
            }

            std::weak_ptr<bool> weakAlive = m_AliveToken;
            std::weak_ptr<ImportJobState> weakJob = job;
            const std::size_t itemIndex = work.ItemIndex;

            AssetManager::Get().ImportAsync(item.SourcePath, item.DestDir, importArg,
                [this, weakAlive, weakJob, itemIndex](EResult result)
                {
                    const auto alive = weakAlive.lock();
                    if (!alive || !*alive) return;

                    if (const auto lockedJob = weakJob.lock(); lockedJob && itemIndex < lockedJob->Items.size())
                    {
                        auto& finishedItem = lockedJob->Items[itemIndex];
                        finishedItem.DurationMs = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - finishedItem.StartedAt).count();
                        finishedItem.ResultText = Engine::ResultToString(result);

                        if (result == EResult::Success)
                        {
                            finishedItem.Status = ItemStatus::Succeeded;
                            CollectCreatedAssets(finishedItem.SnapshotRoot, finishedItem.PreImportSnapshot,
                                finishedItem.CreatedAssets, finishedItem.CreatedAssetCount);
                        }
                        else
                        {
                            finishedItem.Status = ItemStatus::Failed;
                            finishedItem.ErrorCode = "IMPORT_FAILED";
                            finishedItem.ErrorMessage = std::string("AssetManager::ImportAsync failed: ") + finishedItem.ResultText;
                        }
                        finishedItem.PreImportSnapshot.clear();
                    }

                    m_HasActiveAsyncItem = false;
                    DispatchNext();
                });

            return;
        }
    }

    void EditorBridgeAssetImport::PruneOldJobs()
    {
        while (m_Jobs.size() > kMaxStoredJobs)
        {
            auto it = std::find_if(m_Jobs.begin(), m_Jobs.end(), [](const std::shared_ptr<ImportJobState>& job)
            {
                if (!job) return true;
                for (const auto& item : job->Items)
                {
                    if (item.Status == ItemStatus::Queued || item.Status == ItemStatus::Running)
                        return false;
                }
                return true;
            });
            if (it == m_Jobs.end()) break;
            m_Jobs.erase(it);
        }
    }

    BridgeJsonObject EditorBridgeAssetImport::BuildJobJson(const ImportJobState& job, bool includeItems)
    {
        std::size_t queued = 0;
        std::size_t running = 0;
        std::size_t succeeded = 0;
        std::size_t failed = 0;

        BridgeJsonArray itemsJson;
        if (includeItems) itemsJson.reserve(job.Items.size());

        for (const auto& item : job.Items)
        {
            switch (item.Status)
            {
            case ItemStatus::Queued: ++queued; break;
            case ItemStatus::Running: ++running; break;
            case ItemStatus::Succeeded: ++succeeded; break;
            case ItemStatus::Failed: ++failed; break;
            }

            if (includeItems)
            {
                BridgeJsonObject obj;
                obj["sourcePath"] = BridgeJson::String(item.SourcePathUtf8);
                obj["destDir"] = BridgeJson::String(item.DestDirUri);
                obj["kind"] = BridgeJson::String(ItemKindToString(item.Kind));
                obj["status"] = BridgeJson::String(ItemStatusToString(item.Status));
                if (!item.ResultText.empty())
                    obj["result"] = BridgeJson::String(item.ResultText);
                if (!item.ErrorCode.empty())
                    obj["errorCode"] = BridgeJson::String(item.ErrorCode);
                if (!item.ErrorMessage.empty())
                    obj["errorMessage"] = BridgeJson::String(item.ErrorMessage);
                if (item.Status == ItemStatus::Succeeded || item.Status == ItemStatus::Failed)
                    obj["durationMs"] = MakeDouble(std::round(item.DurationMs * 100.0) / 100.0);
                if (item.CreatedAssetCount > 0)
                {
                    obj["createdAssetCount"] = BridgeJson::Uint(item.CreatedAssetCount);
                    BridgeJsonArray createdArr;
                    createdArr.reserve(item.CreatedAssets.size());
                    for (const auto& uri : item.CreatedAssets)
                        createdArr.push_back(BridgeJson::String(uri));
                    obj["createdAssets"] = BridgeJson::Array(std::move(createdArr));
                }
                itemsJson.push_back(BridgeJson::Object(std::move(obj)));
            }
        }

        const char* jobStatus = "completed";
        if (running > 0 || queued > 0) jobStatus = "running";
        else if (failed > 0 && succeeded == 0) jobStatus = "failed";
        else if (failed > 0) jobStatus = "partial";

        BridgeJsonObject obj;
        obj["jobId"] = BridgeJson::String(job.JobId);
        obj["createdAtUtc"] = BridgeJson::String(job.CreatedAtUtc);
        obj["status"] = BridgeJson::String(jobStatus);
        obj["total"] = BridgeJson::Uint(job.Items.size());
        obj["queued"] = BridgeJson::Uint(queued);
        obj["running"] = BridgeJson::Uint(running);
        obj["succeeded"] = BridgeJson::Uint(succeeded);
        obj["failed"] = BridgeJson::Uint(failed);
        if (includeItems)
            obj["items"] = BridgeJson::Array(std::move(itemsJson));
        return obj;
    }
}
