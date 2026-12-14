#include "ContentBrowserPanel.h"
#include "EditorUI.h"
#include "InputManager.h"
#include "LocalizationManager.h"
#include "NotificationManager.h"
#include "PickerAssetCatalog.h"
#include <algorithm>
#include <cstring>

using namespace std;

namespace
{
	bool IsPathWithinMountRoot(const filesystem::path& path, const filesystem::path& root)
	{
		if (root.empty())
			return false;

		const auto sameComponent = [](const auto& lhs, const auto& rhs)
			{
				return CompareStringOrdinal(lhs.c_str(), -1, rhs.c_str(), -1, TRUE) == CSTR_EQUAL;
			};
		return std::mismatch(path.begin(), path.end(), root.begin(), root.end(), sameComponent).second == root.end();
	}
}

#pragma region Header Bar
void ContentBrowserPanel::BackButton()
{
	const auto& activeRoot = GetActiveRootForPath(m_CurrentDirectory);
	bool isRoot = (m_CurrentDirectory == activeRoot);
	if (!isRoot)
	{
		const auto parent = m_CurrentDirectory.parent_path();
		if (parent.empty() || parent == m_CurrentDirectory)
			isRoot = true;
	}

	EditorUI::IconButtonOptions options;
	options.Enabled = !isRoot;
	if (EditorUI::IconButton("ContentBack", ICON_FA_ARROW_UP, "ContentBrowser.ParentFolder", options))
	{
		if (!isRoot)
		{
			NavigateTo(m_CurrentDirectory.parent_path());
		}
	}
}

void ContentBrowserPanel::ApplyDirectory(const filesystem::path& directory)
{
	m_CurrentDirectory = directory;
	m_SearchBuffer[0] = '\0';
	m_NeedToExpandTree = true;
}

void ContentBrowserPanel::NavigateTo(const filesystem::path& directory)
{
	const auto next = directory.lexically_normal();
	if (next == m_CurrentDirectory)
		return;

	std::error_code error;
	if (!filesystem::is_directory(next, error))
		return;

	m_BackFolders.push_back(m_CurrentDirectory);
	m_ForwardFolders.clear();
	ApplyDirectory(next);
}

void ContentBrowserPanel::StepFolderHistory(bool forward)
{
	auto& from = forward ? m_ForwardFolders : m_BackFolders;
	auto& to = forward ? m_BackFolders : m_ForwardFolders;
	while (!from.empty())
	{
		const auto next = std::move(from.back());
		from.pop_back();

		std::error_code error;
		if (next == m_CurrentDirectory || !filesystem::is_directory(next, error))
			continue;
		if (!m_ShowEngineContent && Engine::PlatformPath::IsReadOnlyTarget(next))
			continue;

		to.push_back(m_CurrentDirectory);
		ApplyDirectory(next);
		return;
	}
}

void ContentBrowserPanel::RefreshButton()
{
	if (EditorUI::IconButton("ContentRefresh", ICON_FA_ARROW_ROTATE_RIGHT, "EditorCommon.Refresh"))
	{
		Editor::Detail::InvalidatePickerAssetCatalog();
		RequestRefresh();
	}
}

void ContentBrowserPanel::StartAddressBarEdit()
{
	m_AddressBarEditing = true;
	m_AddressBarSetFocus = true;
	const std::string utf8Path = Engine::Unicode::WideToUtf8(m_CurrentDirectory.lexically_normal().wstring());
	const size_t copyLen = std::min(utf8Path.size(), sizeof(m_AddressBarInputBuffer) - 1);
	memcpy(m_AddressBarInputBuffer, utf8Path.data(), copyLen);
	m_AddressBarInputBuffer[copyLen] = '\0';
}

void ContentBrowserPanel::NavigateToAddress(const char* inputBuffer)
{
	if (!inputBuffer)
		return;

	std::string rawInput = inputBuffer;
	const size_t start = rawInput.find_first_not_of(" \t\r\n");
	if (start == std::string::npos)
		return;
	const size_t end = rawInput.find_last_not_of(" \t\r\n");
	std::string trimmed = rawInput.substr(start, end - start + 1);

	if (trimmed.size() >= 2 && ((trimmed.front() == '"' && trimmed.back() == '"') ||
		(trimmed.front() == '\'' && trimmed.back() == '\'')))
	{
		trimmed = trimmed.substr(1, trimmed.size() - 2);
	}

	if (trimmed.empty())
		return;

	const std::wstring wideInput = Engine::Unicode::Utf8ToWide(trimmed);
	filesystem::path targetPath;

	if (Engine::PlatformPath::IsVirtualUri(wideInput))
	{
		targetPath = Engine::PlatformPath::ResolveUri(wideInput);
	}
	else
	{
		filesystem::path rawPath(wideInput);
		std::error_code ec;
		if (rawPath.is_relative())
		{
			if (filesystem::exists(m_CurrentDirectory / rawPath, ec))
				targetPath = m_CurrentDirectory / rawPath;
			else if (filesystem::exists(m_RootPath / rawPath, ec))
				targetPath = m_RootPath / rawPath;
			else
				targetPath = rawPath;
		}
		else
		{
			targetPath = rawPath;
		}
	}

	if (targetPath.has_root_name() && !targetPath.has_root_directory() && targetPath.relative_path().empty())
	{
		targetPath += L"\\";
	}

	targetPath = targetPath.lexically_normal();

	std::error_code ec;
	if (filesystem::is_directory(targetPath, ec))
	{
		NavigateTo(targetPath);
	}
	else if (filesystem::is_regular_file(targetPath, ec))
	{
		NavigateTo(targetPath.parent_path());
		m_RevealedAssetPath = targetPath;
		m_RevealScrollPending = true;
	}
	else
	{
		NotificationManager::Get().AddNotification(
			LOCAL("ContentBrowser.Title"),
			LOCAL("ContentBrowser.MountInvalidInput"),
			ELogLevel::Warn, 3.0f);
	}
}

void ContentBrowserPanel::AddressBar(float width)
{
	if (m_AddressBarEditing)
	{
		ImGui::SetNextItemWidth(width);
		if (m_AddressBarSetFocus)
		{
			ImGui::SetKeyboardFocusHere();
			m_AddressBarSetFocus = false;
		}

		const bool enterPressed = ImGui::InputText("##AddressBarInput", m_AddressBarInputBuffer, sizeof(m_AddressBarInputBuffer),
			ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);

		if (enterPressed)
		{
			NavigateToAddress(m_AddressBarInputBuffer);
			m_AddressBarEditing = false;
		}
		else if (InputManager::Get().IsKeyButtonDown(EKeyCode::Escape))
		{
			m_AddressBarEditing = false;
		}
		else if (ImGui::IsItemDeactivated())
		{
			m_AddressBarEditing = false;
		}
		return;
	}

	const float editBtnWidth = ImGui::GetFrameHeight();
	const float barWidth = std::max(1.0f, width - editBtnWidth - ImGui::GetStyle().ItemSpacing.x);

	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 0.0f));
	ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
	ImGui::BeginChild("##AddressBarChild", ImVec2(barWidth, ImGui::GetFrameHeight()), ImGuiChildFlags_Borders,
		ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

	ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 0.0f));

	const auto& activeRoot = GetActiveRootForPath(m_CurrentDirectory);
	const bool isEngineRoot = (!m_EngineRootPath.empty() && m_EngineRootPath != m_RootPath && activeRoot == m_EngineRootPath);
	const bool isEditorRoot = (!m_EditorRootPath.empty() && activeRoot == m_EditorRootPath);

	std::filesystem::path effectiveRoot = activeRoot;
	std::string rootDisplayName;

	if (isEngineRoot)
	{
		rootDisplayName = LOCAL("ContentBrowser.EngineResources");
	}
	else if (isEditorRoot)
	{
		rootDisplayName = LOCAL("ContentBrowser.EditorResources");
	}
	else
	{
		bool isMount = false;
		const auto contentMounts = Engine::PlatformPath::GetContentMounts();
		for (const auto& mount : contentMounts)
		{
			if (mount.RootPath.empty()) continue;
			if (Engine::PlatformPath::IsSamePath(m_CurrentDirectory, mount.RootPath) ||
				IsPathWithinMountRoot(m_CurrentDirectory, mount.RootPath))
			{
				effectiveRoot = mount.RootPath;
				rootDisplayName = std::string(ICON_FA_LINK " ") + mount.Name;
				isMount = true;
				break;
			}
		}

		if (!isMount)
		{
			if (IsExternalUnregisteredDirectory(m_CurrentDirectory))
			{
				std::filesystem::path cur = m_CurrentDirectory;
				while (!cur.empty() && cur != cur.parent_path())
				{
					cur = cur.parent_path();
				}
				effectiveRoot = cur.empty() ? m_CurrentDirectory.root_path() : cur;
				rootDisplayName = Engine::Unicode::WideToUtf8(effectiveRoot.wstring());
				if (rootDisplayName.empty())
					rootDisplayName = Engine::Unicode::WideToUtf8(m_CurrentDirectory.root_name().wstring());
			}
			else
			{
				rootDisplayName = LOCAL("ContentBrowser.Assets");
			}
		}
	}

	std::vector<std::filesystem::path> nodes;
	std::filesystem::path current = m_CurrentDirectory;
	while (current != effectiveRoot && !current.empty() && current != current.parent_path())
	{
		nodes.push_back(current);
		current = current.parent_path();
	}
	nodes.push_back(effectiveRoot);
	std::reverse(nodes.begin(), nodes.end());

	for (size_t i = 0; i < nodes.size(); ++i)
	{
		std::string name;
		if (i == 0)
		{
			name = rootDisplayName;
		}
		else
		{
			const auto fn = nodes[i].filename().wstring();
			name = Engine::Unicode::WideToUtf8(fn.empty() ? nodes[i].wstring() : fn);
		}
		name += "###AddressNode_" + std::to_string(static_cast<int>(i));

		if (ImGui::Button(name.c_str()))
		{
			NavigateTo(nodes[i]);
		}

		if (i < nodes.size() - 1)
		{
			ImGui::SameLine();
			ImGui::TextUnformatted(">");
			ImGui::SameLine();
		}
	}

	ImGui::PopStyleVar();
	ImGui::PopStyleColor();

	const float remainingWidth = ImGui::GetContentRegionAvail().x;
	if (remainingWidth > 2.0f)
	{
		ImGui::SameLine();
		if (ImGui::InvisibleButton("##AddressBarEmptyArea", ImVec2(remainingWidth, ImGui::GetFrameHeight())))
		{
			StartAddressBarEdit();
		}
		if (ImGui::IsItemHovered())
		{
			ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
			ImGui::SetTooltip("%s", LOCAL_CSTR("ContentBrowser.AddressBarEditHint"));
		}
	}

	ImGui::EndChild();
	ImGui::PopStyleColor();
	ImGui::PopStyleVar();

	ImGui::SameLine();
	if (EditorUI::SmallIconButton("##AddressBarEditBtn", ICON_FA_PEN, "ContentBrowser.AddressBarEditHint"))
	{
		StartAddressBarEdit();
	}
}

bool ContentBrowserPanel::SearchBar()
{
	const char* scopeKey = m_SearchAllFolders ? "ContentBrowser.ScopeAll" : "ContentBrowser.ScopeCurrent";
	const EditorUI::TextButtonOptions scopeOptions{
		.TooltipKey = m_SearchAllFolders ? "ContentBrowser.ScopeAllHint" : "ContentBrowser.ScopeCurrentHint",
		.SameLine = true
	};
	const float scopeWidth = EditorUI::GetTextButtonSize(LOCAL_CSTR(scopeKey), scopeOptions).x;
	EditorUI::SearchBarOptions searchOptions;
	searchOptions.Width = EditorUI::GetLeadingItemWidth(scopeWidth + ImGui::GetStyle().ItemSpacing.x);
	const auto search = EditorUI::DrawSearchBar("ContentSearch", m_SearchBuffer, sizeof(m_SearchBuffer),
		"EditorCommon.Search", searchOptions);
	bool enter = search.Submitted || search.Cleared;

	if (EditorUI::TextButton("ContentSearchScope", scopeKey, scopeOptions))
	{
		m_SearchAllFolders = !m_SearchAllFolders;
		enter = true; // 검색 범위 전환 시 즉시 재검색 실행
	}
	return enter;
}

void ContentBrowserPanel::ContentFilter()
{
	const char* filterKeys[] = { "ResourceType.Texture", "ResourceType.Model", "ResourceType.Material",
		"ResourceType.Shader", "ContentBrowser.Data" };
	int filterCount = IM_ARRAYSIZE(filterKeys);

	// 콤보박스 타이틀 설정 로직
	std::string previewText = LOCAL("EditorCommon.All");
	if (m_FilterMask != 0)
	{
		int activeCount = 0;
		std::string activeNames = "";
		for (int i = 0; i < filterCount; ++i)
		{
			if (m_FilterMask & (1 << i))
			{
				if (activeCount > 0) activeNames += ", ";
				activeNames += LOCAL(filterKeys[i]);
				activeCount++;
			}
		}

		if (activeCount == 1)
			previewText = activeNames;
		else if (activeCount > 1)
			previewText = LOCAL_FMT("ContentBrowser.Multiple", activeCount);
	}

	ImGui::SetNextItemWidth(-FLT_MIN);
	if (ImGui::BeginCombo("##Filter", previewText.c_str()))
	{
		// "All" 항목 (마스크 초기화)
		bool allSelected = (m_FilterMask == 0);
		if (ImGui::Selectable(LOCAL_LABEL("EditorCommon.All").c_str(), allSelected))
		{
			m_FilterMask = 0;
		}
		ImGui::Separator();

		// 각 필터별 체크박스
		for (int i = 0; i < filterCount; ++i)
		{
			bool isSelected = (m_FilterMask & (1 << i)) != 0;
			if (ImGui::Checkbox(LOCAL_LABEL(filterKeys[i]).c_str(), &isSelected))
			{
				if (isSelected)
					m_FilterMask |= (1 << i);
				else
					m_FilterMask &= ~(1 << i);
			}
		}

		ImGui::Separator();
		bool showEngine = m_ShowEngineContent;
		if (ImGui::Checkbox((ICON_FA_GEARS " " + LOCAL_LABEL("ContentBrowser.ShowEngineContent")).c_str(), &showEngine))
		{
			SetShowEngineContent(showEngine);
		}
		if (ImGui::Checkbox((ICON_FA_LAYER_GROUP " " + LOCAL_LABEL("ContentBrowser.GroupSequences")).c_str(), &m_GroupSequences))
		{
			if (m_GroupSequences)
				m_ExpandedSequenceKeys.clear();
			m_GridItemsDirty = true;
		}
		ImGui::EndCombo();
	}
}
#pragma endregion
