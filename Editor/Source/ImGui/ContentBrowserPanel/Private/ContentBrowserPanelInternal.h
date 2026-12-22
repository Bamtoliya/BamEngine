#pragma once
#include "InputManager.h"
#include "EditorAssetFactory.h"
#include "EditorUI.h"
#include "BaseViewportPanel.h"
#include "ContentBrowserPanel.h"
#include "PickerAssetCatalog.h"
#include "AssetPathRelocation.h"
#include "PluginPanel.h"
#include "PhysicsMaterial.h"
#include "ParticleEffect.h"
#include "ResourceManager.h"
#include "ActionTimelineAsset.h"
#include "ContentBrowserGridItem.h"
#include "ContentBrowserTreeItem.h"
#include "ContentBrowserDragPayload.h"
#include "ContentBrowserRename.h"
#include "ImGuiManager.h"
#include "TerminalPanel.h"
#include "PIEManager.h"
#include "Editor_Macros.h"
#include "EditorSettings.h"
#include "ImGuiSplitter.h"
#include <stb_image.h>
#include "LocalizationManager.h"
#include "AssetManager.h"
#include "AssetIdentityMetadata.h"
#include "ImGuiManager.h"
#include "EditorSettingsService.h"
#include "ShortcutManager.h"
#include "MaterialInstance.h"
#include "ModelImportModal.h"
#include "AssetOutputRedirect.h"
#include "NotificationManager.h"
#include "ProjectSessionManager.h"
#include "FileDialogs.h"
#include "Model.h"
#include <shlwapi.h>
#pragma comment(lib, "shlwapi.lib")
#include <algorithm>
#include <chrono>
#include <string_view>
#include <utility>

using namespace std;


namespace Editor::ContentBrowserPanelDetail
{
inline bool ContentBrowserPathWithin(const filesystem::path& path, const filesystem::path& root)
{
	if (root.empty())
		return false;

	const auto sameComponent = [](const auto& lhs, const auto& rhs)
		{
			return CompareStringOrdinal(lhs.c_str(), -1, rhs.c_str(), -1, TRUE) == CSTR_EQUAL;
		};
	return std::mismatch(path.begin(), path.end(), root.begin(), root.end(), sameComponent).second == root.end();
}

inline bool StringContainsCaseInsensitive(std::wstring_view filename, std::wstring_view query)
{
	if (query.empty()) return true;

	const auto length = static_cast<int>(query.size());
	for (size_t offset = 0; offset + query.size() <= filename.size(); ++offset)
	{
		if (CompareStringOrdinal(filename.data() + offset, length, query.data(), length, TRUE) == CSTR_EQUAL)
			return true;
	}
	return false;
}

inline bool PassesFilter(const filesystem::directory_entry& entry, uint32 filterMask)
{
	if (filterMask == 0) return true; // 아무것도 선택하지 않거나 "All"인 경우 모두 표시
	if (entry.is_directory()) return true; // 폴더는 무조건 표시
	const auto filename = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(entry.path().filename().wstring()));
	const auto ext = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(entry.path().extension().wstring()));
	const bool isTexture = (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" ||
		ext == ".bmp" || ext == ".dds" || ext == ".hdr" || ext == ".bamtex" || ext == ".bamsprite" ||
		ext == ".bamspriteanim" || ext == ".spriteanim" ||
		filename.ends_with(".bamtex.json") || filename.ends_with(".bamsprite.json") ||
		filename.ends_with(".bamspriteanim.json") || filename.ends_with(".spriteanim.json"));
	const bool isModel = (ext == ".fbx" || ext == ".obj" || ext == ".gltf" || ext == ".glb" || ext == ".vrm" ||
		ext == ".blend" || ext == ".bammodel" || ext == ".bammesh" || ext == ".bamanim" || ext == ".anim" ||
		ext == ".bamskel" || ext == ".bamanimator" || ext == ".animator" || ext == ".bamavatar2d" ||
		filename.ends_with(".bammodel.json") || filename.ends_with(".bammesh.json") ||
		filename.ends_with(".bamanim.json") || filename.ends_with(".anim.json") ||
		filename.ends_with(".bamskel.json") || filename.ends_with(".bamanimator.json") || filename.ends_with(".animator.json") ||
		filename.ends_with(".bamavatar2d.json") || filename.ends_with(".avatar2d.json"));
	const bool isMaterial = (ext == ".mat" || ext == ".bammat" || ext == ".bammatinst" || ext == ".materialinstance" ||
		filename.ends_with(".bammat.json") || filename.ends_with(".bammatinst.json"));
	const bool isShader = (ext == ".hlsl" || ext == ".hlsli" || ext == ".glsl" ||
		ext == ".vert" || ext == ".frag" || ext == ".comp" || ext == ".cso" || ext == ".spv" ||
		ext == ".bamshader" || filename.ends_with(".bamshader.json"));
	const bool isData = (ext == ".csv" || ext == ".beve" || ext == ".ini" || ext == ".cfg" ||
		ext == ".config" || ext == ".toml" || ext == ".yaml" || ext == ".yml" || ext == ".xml" ||
		ext == ".bamscript" || ext == ".bamgraph" || ext == ".bamprefab" || ext == ".prefab" || ext == ".bamscene" ||
		ext == ".onnx" || ext == ".bampolicy" || ext == ".bamrigopt" || ext == ".bamvrmspring" ||
		(ext == ".json" && !isTexture && !isModel && !isMaterial && !isShader));
	if ((filterMask & (1 << 0)) && isTexture)  return true; // Texture / Sprite / SpriteAnim
	if ((filterMask & (1 << 1)) && isModel)    return true; // Model / Mesh / Anim / Animator
	if ((filterMask & (1 << 2)) && isMaterial) return true; // Material / MaterialInstance
	if ((filterMask & (1 << 3)) && isShader)   return true; // Shader
	if ((filterMask & (1 << 4)) && isData)     return true; // Data / Scene / Prefab / Script / Config
	return false;
}

inline void ResolveConflict(const FileDropConflict& conflict, int action)
{
	try {
		if (action == 1) // 덮어쓰기
		{
			AssetManager::Get().ImportAsync(conflict.Source, conflict.Dest);
		}
		else if (action == 2) // 복사본 생성 (Rename)
		{
			std::string stem = conflict.Dest.stem().string();
			std::string ext = conflict.Dest.extension().string();
			std::filesystem::path newDest;
			int suffix = 1;

			// filename_copy1, filename_copy2 형식으로 중복 안 될 때까지 탐색
			do {
				newDest = conflict.Dest.parent_path() / (stem + "_copy" + std::to_string(suffix++) + ext);
			} while (std::filesystem::exists(newDest));

			AssetManager::Get().ImportAsync(conflict.Source, newDest);
		}
		// action == 3 (건너뛰기) 일 경우 아무 작업도 하지 않음
	}
	catch (...) {}
}

	inline void ReportAssetIdentityIssues(const filesystem::path& root)
	{
		auto& manager = AssetManager::Get();
		if (!manager.IsAssetIdentityIndexReadyFor(root))
			return;
		const auto duplicates = manager.GetAssetIdentityIndex().DuplicateCount();
		const auto issues = manager.GetAssetIdentityIssues().size();
		if (duplicates == 0 && issues == 0)
			return;
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL_FMT("ContentBrowser.AssetIdentityProblems", duplicates, issues), ELogLevel::Warn);
	}

	inline void RequestAssetReferenceScanRefresh(AssetReferenceChanges changes = { true, {} })
	{
		auto* panel = ImGuiManager::Get().GetImGuiPanel(L"AssetReferenceChecker");
		if (auto* plugin = dynamic_cast<PluginPanel*>(panel))
			plugin->Command(PanelCommandV2::RefreshReferenceScan, changes.Documents, changes.RequiresFullScan ? PanelCommandFullScanV2 : 0);
	}

	inline void PrimeAssetReferencePathRoots()
	{
		static_cast<void>(Engine::PlatformPath::GetProjectRoot());
		static_cast<void>(Engine::PlatformPath::GetProjectAssetRoot());
		static_cast<void>(Engine::PlatformPath::GetEngineResourceRoot());
		static_cast<void>(Engine::PlatformPath::GetVirtualSchemeRoot(L"Editor"));
	}

	void CheckContentBrowserPath(const filesystem::path& path, const filesystem::path& root);
	BY_HANDLE_FILE_INFORMATION ReadBrowserFileIdentity(const filesystem::path& path);
	bool BrowserPathHasSelectedParent(const filesystem::path& source, const vector<filesystem::path>& paths);

}
using Editor::ContentBrowserPanelDetail::ContentBrowserPathWithin;
using Editor::ContentBrowserPanelDetail::StringContainsCaseInsensitive;
using Editor::ContentBrowserPanelDetail::PassesFilter;
using Editor::ContentBrowserPanelDetail::ResolveConflict;
using Editor::ContentBrowserPanelDetail::ReportAssetIdentityIssues;
using Editor::ContentBrowserPanelDetail::RequestAssetReferenceScanRefresh;
using Editor::ContentBrowserPanelDetail::PrimeAssetReferencePathRoots;
using Editor::ContentBrowserPanelDetail::CheckContentBrowserPath;
using Editor::ContentBrowserPanelDetail::ReadBrowserFileIdentity;
using Editor::ContentBrowserPanelDetail::BrowserPathHasSelectedParent;

