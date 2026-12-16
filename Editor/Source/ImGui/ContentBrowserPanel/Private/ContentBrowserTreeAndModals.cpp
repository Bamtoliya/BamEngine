#include "ContentBrowserPanel.h"
#include "ContentBrowserTreeItem.h"
#include "EditorUI.h"
#include "FileDialogs.h"
#include "LocalizationManager.h"
#include "Model.h"
#include "NotificationManager.h"
#include "ProjectSessionManager.h"
#include "ResourceManager.h"
#include "SpriteSheetBaker.h"
#include "ThumbnailRenderer.h"
#include "Renderer.h"
#include "RHI.h"
#include "RHITexture.h"
#include <algorithm>
#include <cstring>

using namespace std;

namespace
{
	bool CaptureThumbnailFrameRGBA(
		Engine::Model* model,
		std::vector<uint8>& outRgbaPixels,
		int32& outWidth,
		int32& outHeight,
		std::string* outError = nullptr,
		f32 yawDegrees = 0.0f)
	{
		outRgbaPixels.clear();
		outWidth = 0;
		outHeight = 0;

		if (!model)
		{
			if (outError) *outError = "Model pointer is null.";
			return false;
		}

		if (!ThumbnailRenderer::IsCreated())
		{
			if (outError) *outError = "ThumbnailRenderer is not initialized.";
			return false;
		}

		auto* rhi = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHI() : nullptr;
		if (!rhi)
		{
			if (outError) *outError = "Renderer RHI is not available.";
			return false;
		}

		auto& thumbRenderer = ThumbnailRenderer::Get();
		if (!thumbRenderer.SubmitModel(model, yawDegrees))
		{
			if (outError) *outError = "ThumbnailRenderer::SubmitModel failed.";
			return false;
		}

		Engine::RHITexture* snapshotTex = thumbRenderer.CreateThumbnailTexture();
		if (!snapshotTex)
		{
			if (outError) *outError = "ThumbnailRenderer::CreateThumbnailTexture returned null.";
			return false;
		}

		const uint32 texW = snapshotTex->GetWidth();
		const uint32 texH = snapshotTex->GetHeight();
		if (texW == 0 || texH == 0)
		{
			Engine::Safe_Release(snapshotTex);
			if (outError) *outError = "Captured thumbnail texture has zero dimensions.";
			return false;
		}

		std::vector<uint8> pixels(static_cast<size_t>(texW) * static_cast<size_t>(texH) * 4);
		const Engine::EResult readResult = rhi->ReadTexturePixels(
			snapshotTex, pixels.data(), static_cast<uint32>(pixels.size()));
		Engine::Safe_Release(snapshotTex);

		if (Engine::IsFailure(readResult))
		{
			if (outError) *outError = "RHI::ReadTexturePixels failed for captured thumbnail.";
			return false;
		}

		outRgbaPixels = std::move(pixels);
		outWidth = static_cast<int32>(texW);
		outHeight = static_cast<int32>(texH);
		return true;
	}
}

#pragma region TreeView
void ContentBrowserPanel::DrawDirectoryTree(const filesystem::path& path, const filesystem::path& rootPath)
{
	auto it = m_CachedSubdirectories.find(path);
	if (it == m_CachedSubdirectories.end())
	{
		vector<filesystem::path> subDirs;
		std::error_code ec;
		const bool isInsideEngineOrEditor = (rootPath == m_EngineRootPath || rootPath == m_EditorRootPath);
		for (const auto& directoryEntry : filesystem::directory_iterator(path, ec))
		{
			if (!ec && directoryEntry.is_directory(ec))
			{
				if (!m_ShowEngineContent && !isInsideEngineOrEditor && Engine::PlatformPath::IsReadOnlyTarget(directoryEntry.path()))
					continue;
				subDirs.push_back(directoryEntry.path());
			}
		}
		it = m_CachedSubdirectories.emplace(path, std::move(subDirs)).first;
	}
	const vector<filesystem::path>& childDirectories = it->second;
	const bool hasChildDirectory = !childDirectories.empty();
	const bool isSelected = (m_CurrentDirectory == path);
	auto readOnlyIt = m_ReadOnlyCache.find(path.native());
	if (readOnlyIt == m_ReadOnlyCache.end())
		readOnlyIt = m_ReadOnlyCache.emplace(path.native(), Engine::PlatformPath::IsReadOnlyTarget(path)).first;
	const bool isRoot = (path.native() == rootPath.native());
	const bool isEngineRoot = isRoot && rootPath.native() == m_EngineRootPath.native();
	const bool isEditorRoot = isRoot && rootPath.native() == m_EditorRootPath.native();
	bool shouldDrawChildren = ContentBrowserTreeItem::DrawNode(*this, path, rootPath, hasChildDirectory, isSelected, m_NeedToExpandTree,
		readOnlyIt->second, isEngineRoot, isEditorRoot);
	if (shouldDrawChildren)
	{
		for (const auto& childPath : childDirectories)
			DrawDirectoryTree(childPath, rootPath);

		if (isRoot && rootPath.native() == m_RootPath.native())
		{
			const auto contentMounts = Engine::PlatformPath::GetContentMounts();
			for (const auto& mount : contentMounts)
			{
				if (!mount.ShowUnderAssets || mount.RootPath.empty())
					continue;
				std::error_code mountEc;
				if (!filesystem::is_directory(mount.RootPath, mountEc))
					continue;

				const bool mountSelected = Engine::PlatformPath::IsSamePath(m_CurrentDirectory, mount.RootPath);
				ImGuiTreeNodeFlags linkFlags = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
				if (mountSelected)
					linkFlags |= ImGuiTreeNodeFlags_Selected;

				const std::string linkLabel = std::string(ICON_FA_LINK " ") + mount.Name + " " + LOCAL("ContentBrowser.MountLinkBadge") + "##MountAssetLink_" + mount.Name;
				ImGui::TreeNodeEx(linkLabel.c_str(), linkFlags);
				if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
					NavigateTo(mount.RootPath);
			}
		}

		ImGui::TreePop();
	}
}

void ContentBrowserPanel::DrawExternalMountsTree()
{
	ImGui::TextDisabled("%s", LOCAL_CSTR("ContentBrowser.ExternalMounts"));
	if (ImGui::SmallButton(LOCAL_LABEL("ContentBrowser.MountExternalFolder").c_str()))
		OpenMountAddModal();

	const auto contentMounts = Engine::PlatformPath::GetContentMounts();
	for (const auto& mount : contentMounts)
	{
		ImGui::PushID(mount.Name.c_str());
		std::error_code ec;
		const bool exists = !mount.RootPath.empty() && filesystem::is_directory(mount.RootPath, ec);
		const std::string headerLabel = std::string(ICON_FA_LINK " ") + mount.Name +
			(mount.ReadOnly ? " [" + LOCAL("ContentBrowser.MountReadOnly") + "]" : "") + "##ExternalMountNode";

		const bool selected = exists && Engine::PlatformPath::IsSamePath(m_CurrentDirectory, mount.RootPath);
		ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
		if (!exists)
			flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
		if (selected)
			flags |= ImGuiTreeNodeFlags_Selected;

		const bool opened = ImGui::TreeNodeEx(headerLabel.c_str(), flags);
		if (exists && ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
			NavigateTo(mount.RootPath);

		if (ImGui::BeginPopupContextItem("ExternalMountContextMenu"))
		{
			if (!ProjectSessionManager::IsCreated())
				ProjectSessionManager::Create();

			bool readOnly = mount.ReadOnly;
			if (ImGui::MenuItem(LOCAL_LABEL("ContentBrowser.MountReadOnly").c_str(), nullptr, &readOnly))
			{
				ProjectSessionManager::Get().SetContentMountFlags(mount.Name, readOnly, mount.ShowUnderAssets);
				m_ReadOnlyCache.clear();
				m_CachedSubdirectories.clear();
				RequestRefresh();
			}

			bool showUnderAssets = mount.ShowUnderAssets;
			if (ImGui::MenuItem(LOCAL_LABEL("ContentBrowser.MountShowUnderAssets").c_str(), nullptr, &showUnderAssets))
			{
				ProjectSessionManager::Get().SetContentMountFlags(mount.Name, mount.ReadOnly, showUnderAssets);
				RequestRefresh();
			}

			ImGui::Separator();
			if (ImGui::MenuItem(LOCAL_LABEL("ContentBrowser.Unmount").c_str()))
			{
				const bool insideMount = exists && !m_CurrentDirectory.empty() &&
					!Engine::PlatformPath::Normalize(m_CurrentDirectory).lexically_relative(Engine::PlatformPath::Normalize(mount.RootPath)).native().starts_with(L"..");
				ProjectSessionManager::Get().RemoveContentMount(mount.Name);
				if (insideMount)
					NavigateTo(m_RootPath);
				m_ReadOnlyCache.clear();
				m_CachedSubdirectories.clear();
				RequestRefresh();
			}
			ImGui::EndPopup();
		}

		if (exists && opened)
		{
			std::error_code subEc;
			for (const auto& entry : filesystem::directory_iterator(mount.RootPath, subEc))
			{
				if (!subEc && entry.is_directory(subEc))
					DrawDirectoryTree(entry.path(), mount.RootPath);
			}
			ImGui::TreePop();
		}
		ImGui::PopID();
	}
}

void ContentBrowserPanel::OpenMountAddModal(const filesystem::path& initialPath)
{
	m_OpenMountAddModal = true;
	memset(m_MountNameBuffer, 0, sizeof(m_MountNameBuffer));
	memset(m_MountPathBuffer, 0, sizeof(m_MountPathBuffer));
	m_MountReadOnly = true;
	m_MountShowUnderAssets = false;
	m_MountError.clear();

	if (!initialPath.empty())
	{
		const std::string utf8Path = Engine::Unicode::WideToUtf8(initialPath.lexically_normal().wstring());
		const size_t copyPathLen = std::min(utf8Path.size(), sizeof(m_MountPathBuffer) - 1);
		memcpy(m_MountPathBuffer, utf8Path.data(), copyPathLen);
		m_MountPathBuffer[copyPathLen] = '\0';

		const auto fn = initialPath.filename().wstring();
		const std::wstring folderName = fn.empty() ? initialPath.wstring() : fn;
		const std::string utf8Name = Engine::Unicode::WideToUtf8(folderName);
		const size_t copyNameLen = std::min(utf8Name.size(), sizeof(m_MountNameBuffer) - 1);
		memcpy(m_MountNameBuffer, utf8Name.data(), copyNameLen);
		m_MountNameBuffer[copyNameLen] = '\0';
	}
}

void ContentBrowserPanel::DrawMountAddModal()
{
	constexpr const char* kPopupId = "MountExternalFolderPopup";
	const std::string modalTitle = LOCAL("ContentBrowser.MountAddTitle") + "###" + kPopupId;
	if (m_OpenMountAddModal)
	{
		ImGui::OpenPopup(modalTitle.c_str());
		m_OpenMountAddModal = false;
	}

	const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
	ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(540.0f, 0.0f), ImGuiCond_Appearing);
	ImGui::SetNextWindowSizeConstraints(ImVec2(540.0f, 0.0f), ImVec2(540.0f, FLT_MAX));

	bool open = true;
	ImVec4 modalBg = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
	modalBg.w = 1.0f;
	ImGui::PushStyleColor(ImGuiCol_PopupBg, modalBg);
	if (!ImGui::BeginPopupModal(modalTitle.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize))
	{
		ImGui::PopStyleColor();
		return;
	}

	if (EditorUI::BeginPropertyTable("MountAddTable"))
	{
		EditorUI::PropertyRow("ContentBrowser.MountName");
		ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::InputText("##MountNameInput", m_MountNameBuffer, sizeof(m_MountNameBuffer));

		EditorUI::PropertyRow("ContentBrowser.MountFolder");
		const EditorUI::TextButtonOptions browseOptions{ .TooltipKey = "ContentBrowser.MountFolder", .SameLine = true };
		const float browseWidth = EditorUI::GetTextButtonSize("...", browseOptions).x;
		ImGui::SetNextItemWidth(EditorUI::GetLeadingItemWidth(browseWidth + ImGui::GetStyle().ItemSpacing.x));
		ImGui::InputText("##MountPathInput", m_MountPathBuffer, sizeof(m_MountPathBuffer));
		if (EditorUI::TextButtonRaw("BrowseMountFolder", "...", browseOptions))
		{
			std::wstring selectedFolder;
			if (FileDialogs::OpenFolderDialog(selectedFolder, Engine::Unicode::Utf8ToWide(m_MountPathBuffer), "ContentBrowser.MountFolder") && !selectedFolder.empty())
			{
				const std::string utf8 = Engine::Unicode::WideToUtf8(selectedFolder);
				const size_t copyLen = std::min(utf8.size(), sizeof(m_MountPathBuffer) - 1);
				memcpy(m_MountPathBuffer, utf8.data(), copyLen);
				m_MountPathBuffer[copyLen] = '\0';
				if (m_MountNameBuffer[0] == '\0')
				{
					const std::string folderName = Engine::Unicode::WideToUtf8(filesystem::path(selectedFolder).filename().wstring());
					const size_t nameLen = std::min(folderName.size(), sizeof(m_MountNameBuffer) - 1);
					memcpy(m_MountNameBuffer, folderName.data(), nameLen);
					m_MountNameBuffer[nameLen] = '\0';
				}
			}
		}

		EditorUI::PropertyRow("ContentBrowser.MountReadOnly");
		ImGui::Checkbox("##MountReadOnlyCheckbox", &m_MountReadOnly);

		EditorUI::PropertyRow("ContentBrowser.MountShowUnderAssets");
		ImGui::Checkbox("##MountShowUnderAssetsCheckbox", &m_MountShowUnderAssets);

		EditorUI::EndPropertyTable();
	}

	if (!m_MountError.empty())
	{
		ImGui::Spacing();
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.35f, 0.35f, 1.0f));
		ImGui::TextWrapped("%s", m_MountError.c_str());
		ImGui::PopStyleColor();
	}

	ImGui::Spacing();
	ImGui::Separator();
	const EditorUI::DialogAction actions[] = {
		{ "ContentBrowser.Cancel", true, false },
		{ "ContentBrowser.MountAddConfirm", true, false }
	};
	const int clicked = EditorUI::DialogButtonBar("MountAddFooter", actions, 2);
	if (clicked == 0)
	{
		m_MountError.clear();
		ImGui::CloseCurrentPopup();
	}
	else if (clicked == 1)
	{
		const std::string mountName(m_MountNameBuffer);
		const std::string mountPathUtf8(m_MountPathBuffer);
		if (mountName.empty() || mountPathUtf8.empty())
		{
			m_MountError = LOCAL("ContentBrowser.MountInvalidInput");
		}
		else
		{
			if (!ProjectSessionManager::IsCreated())
				ProjectSessionManager::Create();
			std::string error;
			if (ProjectSessionManager::Get().AddContentMount(mountName, filesystem::path(Engine::Unicode::Utf8ToWide(mountPathUtf8)),
				m_MountReadOnly, m_MountShowUnderAssets, &error))
			{
				m_MountError.clear();
				m_ReadOnlyCache.clear();
				m_CachedSubdirectories.clear();
				RequestRefresh();
				ImGui::CloseCurrentPopup();
			}
			else
			{
				m_MountError = !error.empty() ? error : LOCAL("ContentBrowser.MountFailed");
			}
		}
	}

	ImGui::EndPopup();
	ImGui::PopStyleColor();
}
#pragma endregion

namespace
{
	bool ResizeRGBA8Bilinear(const std::vector<uint8>& src, int32 srcW, int32 srcH, int32 dstW, int32 dstH, std::vector<uint8>& outDst)
	{
		if (srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0)
			return false;
		if (src.size() < static_cast<size_t>(srcW) * static_cast<size_t>(srcH) * 4)
			return false;

		outDst.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4);
		const float scaleX = static_cast<float>(srcW) / static_cast<float>(dstW);
		const float scaleY = static_cast<float>(srcH) / static_cast<float>(dstH);

		for (int32 y = 0; y < dstH; ++y)
		{
			const float fy = std::clamp((static_cast<float>(y) + 0.5f) * scaleY - 0.5f, 0.0f, static_cast<float>(srcH - 1));
			const int32 y0 = static_cast<int32>(fy);
			const int32 y1 = std::min(y0 + 1, srcH - 1);
			const float wy = fy - static_cast<float>(y0);

			for (int32 x = 0; x < dstW; ++x)
			{
				const float fx = std::clamp((static_cast<float>(x) + 0.5f) * scaleX - 0.5f, 0.0f, static_cast<float>(srcW - 1));
				const int32 x0 = static_cast<int32>(fx);
				const int32 x1 = std::min(x0 + 1, srcW - 1);
				const float wx = fx - static_cast<float>(x0);

				const size_t i00 = (static_cast<size_t>(y0) * srcW + x0) * 4;
				const size_t i10 = (static_cast<size_t>(y0) * srcW + x1) * 4;
				const size_t i01 = (static_cast<size_t>(y1) * srcW + x0) * 4;
				const size_t i11 = (static_cast<size_t>(y1) * srcW + x1) * 4;
				const size_t dstIdx = (static_cast<size_t>(y) * dstW + x) * 4;

				for (int c = 0; c < 4; ++c)
				{
					const float top = static_cast<float>(src[i00 + c]) * (1.0f - wx) + static_cast<float>(src[i10 + c]) * wx;
					const float bot = static_cast<float>(src[i01 + c]) * (1.0f - wx) + static_cast<float>(src[i11 + c]) * wx;
					outDst[dstIdx + c] = static_cast<uint8>(std::clamp(top * (1.0f - wy) + bot * wy + 0.5f, 0.0f, 255.0f));
				}
			}
		}
		return true;
	}
}

void ContentBrowserPanel::OpenSpriteSheetBakeModal(const filesystem::path& modelPath)
{
	m_SpriteBakeModelPath = modelPath;
	m_SpriteBakeFrameWidth = 64;
	m_SpriteBakeFrameHeight = 64;
	m_SpriteBakeDirections = 8;
	m_SpriteBakeFramesPerDirection = 1;
	m_SpriteBakeColumns = 8;
	m_SpriteBakePadding = 2;
	m_SpriteBakePivot = { 0.5f, 0.5f };
	m_SpriteBakeError.clear();
	m_OpenSpriteSheetBakeModal = true;

	filesystem::path modelStem = modelPath.stem();
	const std::string lowerName = Engine::Unicode::WideToUtf8(modelPath.filename().wstring());
	if (lowerName.size() >= 14 && _stricmp(lowerName.c_str() + lowerName.size() - 14, ".bammodel.json") == 0)
		modelStem.replace_extension();

	const filesystem::path defaultPngPath = modelPath.parent_path() / (modelStem.wstring() + L"_Sheet.png");
	const std::string defaultPngUtf8 = Engine::Unicode::WideToUtf8(defaultPngPath.wstring());
	const size_t copyLen = std::min(defaultPngUtf8.size(), sizeof(m_SpriteBakeOutputPngBuffer) - 1);
	memcpy(m_SpriteBakeOutputPngBuffer, defaultPngUtf8.data(), copyLen);
	m_SpriteBakeOutputPngBuffer[copyLen] = '\0';
}

void ContentBrowserPanel::DrawSpriteSheetBakeModal()
{
	constexpr const char* kPopupId = "BakeSpriteSheetPopup";
	const std::string modalTitle = LOCAL("ContentBrowser.BakeSpriteSheetTitle") + "###" + kPopupId;
	if (m_OpenSpriteSheetBakeModal)
	{
		ImGui::OpenPopup(modalTitle.c_str());
		m_OpenSpriteSheetBakeModal = false;
	}

	const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
	ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(540.0f, 0.0f), ImGuiCond_Appearing);
	ImGui::SetNextWindowSizeConstraints(ImVec2(540.0f, 0.0f), ImVec2(540.0f, FLT_MAX));

	bool open = true;
	ImVec4 modalBg = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
	modalBg.w = 1.0f;
	ImGui::PushStyleColor(ImGuiCol_PopupBg, modalBg);
	if (!ImGui::BeginPopupModal(modalTitle.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize))
	{
		ImGui::PopStyleColor();
		return;
	}

	if (EditorUI::BeginPropertyTable("SpriteSheetBakeTable"))
	{
		EditorUI::PropertyRow("ContentBrowser.BakeSpriteSheetFrameSize");
		int frameSize[2] = { m_SpriteBakeFrameWidth, m_SpriteBakeFrameHeight };
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputInt2("##SpriteBakeFrameSize", frameSize))
		{
			m_SpriteBakeFrameWidth = std::clamp(frameSize[0], 1, 4096);
			m_SpriteBakeFrameHeight = std::clamp(frameSize[1], 1, 4096);
		}

		EditorUI::PropertyRow("ContentBrowser.BakeSpriteSheetDirections");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputInt("##SpriteBakeDirections", &m_SpriteBakeDirections))
			m_SpriteBakeDirections = std::clamp(m_SpriteBakeDirections, 1, 64);

		EditorUI::PropertyRow("ContentBrowser.BakeSpriteSheetFramesPerDir");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputInt("##SpriteBakeFramesPerDir", &m_SpriteBakeFramesPerDirection))
			m_SpriteBakeFramesPerDirection = std::clamp(m_SpriteBakeFramesPerDirection, 1, 256);

		EditorUI::PropertyRow("ContentBrowser.BakeSpriteSheetColumns");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputInt("##SpriteBakeColumns", &m_SpriteBakeColumns))
			m_SpriteBakeColumns = std::clamp(m_SpriteBakeColumns, 0, 256);

		EditorUI::PropertyRow("ContentBrowser.BakeSpriteSheetPadding");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputInt("##SpriteBakePadding", &m_SpriteBakePadding))
			m_SpriteBakePadding = std::clamp(m_SpriteBakePadding, 0, 128);

		EditorUI::PropertyRow("ContentBrowser.BakeSpriteSheetPivot");
		ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::DragFloat2("##SpriteBakePivot", &m_SpriteBakePivot.x, 0.01f, 0.0f, 1.0f, "%.2f");

		EditorUI::PropertyRow("ContentBrowser.BakeSpriteSheetOutputPng");
		const EditorUI::TextButtonOptions browseOptions{ .TooltipKey = "ContentBrowser.BakeSpriteSheetOutputPng", .SameLine = true };
		const float browseWidth = EditorUI::GetTextButtonSize("...", browseOptions).x;
		ImGui::SetNextItemWidth(EditorUI::GetLeadingItemWidth(browseWidth + ImGui::GetStyle().ItemSpacing.x));
		ImGui::InputText("##SpriteBakeOutputPng", m_SpriteBakeOutputPngBuffer, sizeof(m_SpriteBakeOutputPngBuffer));
		if (EditorUI::TextButtonRaw("BrowseSpriteBakeOutput", "...", browseOptions))
		{
			const filesystem::path currentOut = Engine::Unicode::Utf8ToWide(m_SpriteBakeOutputPngBuffer);
			std::wstring selectedPath;
			const std::vector<FileDialogFilter> filters = { { L"PNG Image (*.png)", L"*.png" } };
			if (FileDialogs::SaveFileDialog(selectedPath, filters,
				currentOut.filename().wstring(), L"png",
				currentOut.parent_path().wstring(), EFileDialogContext::General) && !selectedPath.empty())
			{
				const std::string utf8 = Engine::Unicode::WideToUtf8(selectedPath);
				const size_t copyLen = std::min(utf8.size(), sizeof(m_SpriteBakeOutputPngBuffer) - 1);
				memcpy(m_SpriteBakeOutputPngBuffer, utf8.data(), copyLen);
				m_SpriteBakeOutputPngBuffer[copyLen] = '\0';
			}
		}

		EditorUI::EndPropertyTable();
	}

	if (!m_SpriteBakeError.empty())
	{
		ImGui::Spacing();
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.35f, 0.35f, 1.0f));
		ImGui::TextWrapped("%s", m_SpriteBakeError.c_str());
		ImGui::PopStyleColor();
	}

	ImGui::Spacing();
	ImGui::Separator();
	const EditorUI::DialogAction actions[] = {
		{ "ContentBrowser.Cancel", true, false },
		{ "ContentBrowser.BakeSpriteSheetConfirm", true, false }
	};
	const int clicked = EditorUI::DialogButtonBar("SpriteSheetBakeFooter", actions, 2);
	if (clicked == 0)
	{
		m_SpriteBakeError.clear();
		ImGui::CloseCurrentPopup();
	}
	else if (clicked == 1)
	{
		const std::string outputPngUtf8(m_SpriteBakeOutputPngBuffer);
		if (outputPngUtf8.empty())
		{
			m_SpriteBakeError = LOCAL("ContentBrowser.BakeSpriteSheetInvalidPath");
		}
		else
		{
			auto& rm = Engine::ResourceManager::Get();
			Engine::Handle modelHandle = rm.FindHandleByFilePath(m_SpriteBakeModelPath);
			if (!modelHandle.IsValid())
				modelHandle = rm.LoadFile(m_SpriteBakeModelPath.wstring());
			auto* model = modelHandle.IsValid() ? dynamic_cast<Engine::Model*>(rm.GetResource(modelHandle)) : nullptr;

			if (!model)
			{
				m_SpriteBakeError = LOCAL("ContentBrowser.BakeSpriteSheetModelLoadFailed");
				NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
					m_SpriteBakeError, ELogLevel::Error, 4.0f);
			}
			else
			{
				SpriteSheetBakeConfig config;
				config.frameWidth = m_SpriteBakeFrameWidth;
				config.frameHeight = m_SpriteBakeFrameHeight;
				config.directions = m_SpriteBakeDirections;
				config.framesPerDirection = m_SpriteBakeFramesPerDirection;
				config.columns = m_SpriteBakeColumns;
				config.padding = m_SpriteBakePadding;
				config.pivot = m_SpriteBakePivot;
				config.outputPngPath = filesystem::path(Engine::Unicode::Utf8ToWide(outputPngUtf8));
				config.outputSpriteMetaPath = config.outputPngPath;
				config.outputSpriteMetaPath.replace_extension(L".bamsprite.json");

				std::string captureError;
				const SpriteSheetBakeResult result = SpriteSheetBaker::BakeTurntableFromCapture(
					config,
					[model, &config, &captureError](int32, float yawDegrees, int32, int32, std::vector<uint8>& outRgbaFrame) -> bool
					{
						std::vector<uint8> captured;
						int32 srcW = 0;
						int32 srcH = 0;
						if (!CaptureThumbnailFrameRGBA(model, captured, srcW, srcH, &captureError, yawDegrees))
							return false;
						if (srcW == config.frameWidth && srcH == config.frameHeight)
						{
							outRgbaFrame = std::move(captured);
							return true;
						}
						if (!ResizeRGBA8Bilinear(captured, srcW, srcH, config.frameWidth, config.frameHeight, outRgbaFrame))
						{
							captureError = "Failed to resize captured thumbnail frame.";
							return false;
						}
						return true;
					});

				if (result.succeeded)
				{
					m_SpriteBakeError.clear();
					NotificationManager::Get().AddNotification(
						LOCAL("ContentBrowser.Title"),
						LOCAL_FMT("ContentBrowser.BakeSpriteSheetSuccess",
							Engine::Unicode::WideToUtf8(result.outputPngPath.filename().wstring()),
							result.atlasWidth, result.atlasHeight, result.totalFrames),
						ELogLevel::Info, 4.0f);
					RequestRefresh();
					ImGui::CloseCurrentPopup();
				}
				else
				{
					const std::string errDetail = !result.errorMessage.empty() ? result.errorMessage : captureError;
					m_SpriteBakeError = LOCAL_FMT("ContentBrowser.BakeSpriteSheetFailed", errDetail);
					NotificationManager::Get().AddNotification(
						LOCAL("ContentBrowser.Title"),
						m_SpriteBakeError, ELogLevel::Error, 4.0f);
				}
			}
		}
	}

	ImGui::EndPopup();
	ImGui::PopStyleColor();
}
