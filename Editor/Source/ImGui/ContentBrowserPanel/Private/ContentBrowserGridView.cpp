#include "ContentBrowserPanelInternal.h"

#pragma region GridView
void ContentBrowserPanel::DrawDirectoryGrid()
{
	BackButton();
	EditorUI::SameLineIfFits(EditorUI::GetIconButtonSize(ICON_FA_ARROW_ROTATE_RIGHT).x);
	RefreshButton();
	EditorUI::SameLineIfFits(ImGui::GetFontSize() * 15.0f);
	const float rowWidth = ImGui::GetContentRegionAvail().x;
	const float filterWidth = std::min(ImGui::GetFontSize() * 9.0f, rowWidth * 0.45f);
	AddressBar(std::max(1.0f, rowWidth - filterWidth - ImGui::GetStyle().ItemSpacing.x));
	ImGui::SameLine();
	ContentFilter();
	bool enterPressed = SearchBar();
	ImGui::Separator();

	if (IsExternalUnregisteredDirectory(m_CurrentDirectory))
	{
		DrawExternalFolderNoticeBar();
	}

	if (ImGui::BeginChild("GridArea", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoMove))
	{
		if (ImGui::IsWindowHovered() && InputManager::Get().IsCtrlPressed())
		{
			float wheel = InputManager::Get().GetMouseScrollDeltaY();
			if (wheel != 0.0f)
			{
				m_ThumbnailSize += wheel * 10.0f; // 스크롤 민감도

				// 크기 한계 지정
				if (m_ThumbnailSize < 32.0f) m_ThumbnailSize = 32.0f;
				if (m_ThumbnailSize > 256.0f) m_ThumbnailSize = 256.0f;
			}
		}

		if (m_LastWatchedDirectory != m_CurrentDirectory)
			RefreshCacheIfNeeded();

		DrawGrid(enterPressed);
		GridViewContextMenu(m_CurrentDirectory);
	}
	ImGui::EndChild();
}

void ContentBrowserPanel::DrawExternalFolderNoticeBar()
{
	const float verticalPadding = 4.0f;
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ImGui::GetStyle().WindowPadding.x, verticalPadding));
	ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.22f, 0.24f, 0.30f, 0.6f));
	const float barHeight = ImGui::GetFrameHeight() + verticalPadding * 2.0f;
	if (ImGui::BeginChild("##ExternalNoticeBar", ImVec2(0.0f, barHeight), ImGuiChildFlags_Borders,
		ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
	{
		ImGui::AlignTextToFramePadding();
		ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.4f, 1.0f), ICON_FA_CIRCLE_INFO " %s",
			LOCAL_CSTR("ContentBrowser.ExternalReadOnlyNotice"));
		ImGui::SameLine();
		EditorUI::TextButtonOptions mountOptions;
		mountOptions.Icon = ICON_FA_LINK;
		mountOptions.TooltipKey = "ContentBrowser.MountAsExternalHint";
		if (EditorUI::TextButton("MountAsExternal", "ContentBrowser.MountAsExternal", mountOptions))
		{
			OpenMountAddModal(m_CurrentDirectory);
		}
	}
	ImGui::EndChild();
	ImGui::PopStyleColor();
	ImGui::PopStyleVar();
}

void ContentBrowserPanel::GridViewContextMenu(const filesystem::path& path)
{
	if (ImGui::BeginPopupContextWindow("GridContextMenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
	{
		DrawFileClipboardMenu({}, path);
		ACTION_MENU_ITEM((ICON_FA_ROTATE_LEFT " " + LOCAL_LABEL("EditorCommon.Undo")).c_str(), "ContentBrowser.UndoFiles");
		ACTION_MENU_ITEM((ICON_FA_ROTATE_RIGHT " " + LOCAL_LABEL("EditorCommon.Redo")).c_str(), "ContentBrowser.RedoFiles");
		ImGui::Separator();

		if (IsExternalUnregisteredDirectory(m_CurrentDirectory))
		{
			if (ImGui::MenuItem((ICON_FA_LINK " " + LOCAL_LABEL("ContentBrowser.MountAsExternal")).c_str()))
			{
				OpenMountAddModal(m_CurrentDirectory);
			}
			ImGui::Separator();
		}

		DrawCreateMenu(path);

		ImGui::Separator();

		if (ImGui::MenuItem((ICON_FA_FOLDER_OPEN " " + LOCAL_LABEL("EditorCommon.ShowInExplorer")).c_str()))
		{
			ShellExecuteW(NULL, L"open", path.wstring().c_str(), NULL, NULL, SW_SHOWNORMAL);
		}
		if (ImGui::MenuItem((ICON_FA_TERMINAL " " + LOCAL_LABEL("Terminal.OpenHere")).c_str()))
		{
			if (auto* terminal = dynamic_cast<TerminalPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Terminal")))
			{
				terminal->OpenNewTab(path);
				terminal->Focus();
			}
		}

		ImGui::EndPopup();
	}
}

void ContentBrowserPanel::DrawGridItem(const filesystem::directory_entry& directoryEntry, GridSelectionItem& item, ImDrawListSplitter* splitter)
{
	const auto& path = directoryEntry.path();

	ContentBrowserGridItem::TileRenderContext ctx;
	ctx.Visual = &item.Visual;
	ctx.IsReadOnly = item.IsReadOnly;
	ctx.ImGuiId = item.ImGuiIdStr.empty() ? nullptr : item.ImGuiIdStr.c_str();
	ctx.SequenceKey = item.SequenceKey.empty() ? nullptr : &item.SequenceKey;
	ctx.IsCollapsedSequence = item.SequenceCount > 1;
	ctx.CachedTruncatedName = &item.TruncatedName;
	ctx.CachedTruncatedKey = &item.TruncatedKey;
	ctx.Splitter = splitter;

	if (path != m_RenamingPath && path != m_QueuedRenamePath &&
		ImGui::IsRectVisible(ImVec2(m_ThumbnailSize, m_ThumbnailSize)) && !item.IsDirectory)
	{
		const auto view = AssetCache::Get().GetThumbnailView(item.CacheKey, path);
		ctx.ThumbnailTexID = ImGuiManager::Get().GetImGuiTextureID(view.Texture);
		ctx.UV0 = view.UV0;
		ctx.UV1 = view.UV1;
		ctx.SpriteHandle = view.SpriteHandle;
	}

	const bool keepAlive = ContentBrowserGridItem::Draw(*this, directoryEntry, ctx,
		m_ThumbnailSize, item.Id, m_SelectedGridIds.contains(item.Id));

	if (keepAlive)
		m_InteractionPaths.push_back(path);
}

vector<filesystem::path> ContentBrowserPanel::GetInteractionPaths(ImGuiSelectionUserData itemId,
	const filesystem::path& path) const
{
	return m_SelectedGridIds.contains(itemId) ? GetSelectedFilePaths() : vector<filesystem::path>{ path };
}

vector<filesystem::path> ContentBrowserPanel::GetSelectedFilePaths() const
{
	vector<filesystem::path> paths;
	paths.reserve(m_SelectedGridIds.size());
	for (const auto& item : m_GridSelectionItems)
	{
		if (m_SelectedGridIds.contains(item.Id))
			paths.push_back(item.Path);
	}
	return paths;
}

bool ContentBrowserPanel::CanStoreFiles(const vector<filesystem::path>& paths, bool cut) const
{
	return m_Open && m_RenamingPath.empty() && PIEManager::Get().IsEditing() && !paths.empty() &&
		(!cut || std::ranges::none_of(paths, [](const auto& path)
			{ return Engine::PlatformPath::IsReadOnlyTarget(path); }));
}


namespace
{
	bool IsSequenceGroupableExtension(const std::string& lowerExt)
	{
		return lowerExt == ".png" || lowerExt == ".jpg" || lowerExt == ".jpeg" ||
			lowerExt == ".tga" || lowerExt == ".bmp" || lowerExt == ".dds" ||
			lowerExt == ".hdr" || lowerExt == ".bamtex" || lowerExt == ".bamsprite" ||
			lowerExt == ".bamtex.json" || lowerExt == ".bamtex.bin" ||
			lowerExt == ".bamsprite.json" || lowerExt == ".bamsprite.bin";
	}

	bool TryBuildTextureSequenceKey(const filesystem::path& path, std::string& outKey, std::string& outPrefix)
	{
		std::string filename = Engine::Unicode::WideToUtf8(path.filename().wstring());
		std::string lowerName = filename;
		std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });

		std::string lowerExt;
		std::string stem;
		const char* compoundExts[] = { ".bamsprite.json", ".bamsprite.bin", ".bamtex.json", ".bamtex.bin" };
		for (const char* ext : compoundExts)
		{
			const size_t extLen = std::strlen(ext);
			if (lowerName.size() > extLen && lowerName.compare(lowerName.size() - extLen, extLen, ext) == 0)
			{
				lowerExt = ext;
				stem = filename.substr(0, filename.size() - extLen);
				break;
			}
		}

		if (lowerExt.empty())
		{
			lowerExt = Engine::Unicode::WideToUtf8(path.extension().wstring());
			std::transform(lowerExt.begin(), lowerExt.end(), lowerExt.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
			if (!IsSequenceGroupableExtension(lowerExt))
				return false;
			stem = Engine::Unicode::WideToUtf8(path.stem().wstring());
		}

		size_t digitStart = stem.size();
		while (digitStart > 0 && std::isdigit(static_cast<unsigned char>(stem[digitStart - 1])))
			--digitStart;

		if (digitStart == stem.size())
			return false;

		outPrefix = stem.substr(0, digitStart);
		const std::string parentDir = Engine::Unicode::WideToUtf8(path.parent_path().lexically_normal().wstring());
		outKey = parentDir + "|" + outPrefix + "|" + lowerExt;
		return true;
	}
}

void ContentBrowserPanel::ToggleSequenceExpanded(const std::string& sequenceKey)
{
	if (sequenceKey.empty())
		return;

	if (!m_ExpandedSequenceKeys.erase(sequenceKey))
		m_ExpandedSequenceKeys.insert(sequenceKey);
	m_GridItemsDirty = true;
}

void ContentBrowserPanel::DrawSequenceContextMenuItem(ImGuiSelectionUserData itemId)
{
	const auto it = m_GridSelectionIndices.find(itemId);
	if (it == m_GridSelectionIndices.end())
		return;

	const auto& item = m_GridSelectionItems[it->second];
	if (item.SequenceKey.empty())
		return;

	const bool isCollapsed = item.SequenceCount > 1;
	const char* labelKey = isCollapsed ? "ContentBrowser.ExpandSequence" : "ContentBrowser.CollapseSequence";
	if (ImGui::MenuItem((ICON_FA_LAYER_GROUP " " + LOCAL_LABEL(labelKey)).c_str()))
		ToggleSequenceExpanded(item.SequenceKey);
}

void ContentBrowserPanel::RebuildGridItems(const vector<filesystem::directory_entry>& source)
{
	std::unordered_map<filesystem::path, ImGuiSelectionUserData> previousIds;
	previousIds.reserve(m_GridSelectionItems.size());
	for (auto& item : m_GridSelectionItems)
		previousIds.emplace(std::move(item.Path), item.Id);

	m_GridSelectionItems.clear();
	m_GridSelectionItems.reserve(source.size());
	m_GridSelectionIndices.clear();

	const auto& activeRoot = GetActiveRootForPath(m_CurrentDirectory);
	const bool hideEngineContent = !m_ShowEngineContent &&
		activeRoot != m_EngineRootPath && activeRoot != m_EditorRootPath;
	const bool isExternalDir = IsExternalUnregisteredDirectory(m_CurrentDirectory);

	struct SequenceGroupInfo
	{
		size_t Count = 0;
		std::string Prefix;
		size_t RepresentativeGridIndex = SIZE_MAX;
	};
	std::unordered_map<std::string, SequenceGroupInfo> sequenceGroups;

	for (size_t index = 0; index < source.size(); ++index)
	{
		const auto& entry = source[index];
		const auto& path = entry.path();

		auto readOnlyIt = m_ReadOnlyCache.find(path.native());
		if (readOnlyIt == m_ReadOnlyCache.end())
			readOnlyIt = m_ReadOnlyCache.emplace(path.native(), Engine::PlatformPath::IsReadOnlyTarget(path)).first;
		const bool isReadOnly = readOnlyIt->second || isExternalDir;

		if ((!isExternalDir && hideEngineContent && readOnlyIt->second) || !PassesFilter(entry, m_FilterMask))
			continue;

		const bool isDir = entry.is_directory();
		std::string sequenceKey;
		std::string sequencePrefix;
		if (m_GroupSequences && !isDir && TryBuildTextureSequenceKey(path, sequenceKey, sequencePrefix))
		{
			auto& group = sequenceGroups[sequenceKey];
			++group.Count;
			if (group.Prefix.empty())
				group.Prefix = sequencePrefix;

			const bool isExpanded = m_ExpandedSequenceKeys.contains(sequenceKey);
			if (!isExpanded && group.RepresentativeGridIndex != SIZE_MAX)
			{
				auto& rep = m_GridSelectionItems[group.RepresentativeGridIndex];
				rep.SequenceCount = group.Count;
				rep.Visual.CleanName = group.Prefix + "* (" + std::to_string(group.Count) + ")";
				rep.Visual.BadgeText = "x" + std::to_string(group.Count);
				rep.TruncatedKey = -1.0f;
				continue;
			}
		}

		const auto previous = previousIds.find(path);
		const auto id = previous != previousIds.end() ? previous->second : m_NextGridSelectionId++;

		GridSelectionItem item{};
		item.Path = path;
		item.Id = id;
		item.SourceIndex = index;
		item.IsDirectory = isDir;
		item.IsReadOnly = isReadOnly;
		item.CacheKey = isDir ? std::string{} : AssetCache::BuildCacheKey(path);
		item.ImGuiIdStr = Engine::Unicode::WideToUtf8(path.wstring());
		item.Visual = ContentBrowserGridItem::DescribeAssetVisual(path, isDir);
		item.SequenceKey = sequenceKey;

		if (!sequenceKey.empty())
		{
			auto& group = sequenceGroups[sequenceKey];
			if (group.RepresentativeGridIndex == SIZE_MAX)
			{
				group.RepresentativeGridIndex = m_GridSelectionItems.size();
				item.SequenceCount = 1;
			}
		}

		m_GridSelectionIndices.emplace(id, static_cast<int>(m_GridSelectionItems.size()));
		m_GridSelectionItems.push_back(std::move(item));
	}

	std::erase_if(m_SelectedGridIds, [this](ImGuiSelectionUserData id)
		{
			return !m_GridSelectionIndices.contains(id);
		});
}

void ContentBrowserPanel::ApplyGridSelectionRequests(const ImGuiMultiSelectIO& selection)
{
	for (const auto& request : selection.Requests)
	{
		if (request.Type == ImGuiSelectionRequestType_SetAll)
		{
			m_SelectedGridIds.clear();
			if (request.Selected)
			{
				for (const auto& item : m_GridSelectionItems)
					m_SelectedGridIds.insert(item.Id);
			}
			continue;
		}

		if (request.Type != ImGuiSelectionRequestType_SetRange)
			continue;

		const auto first = m_GridSelectionIndices.find(request.RangeFirstItem);
		const auto last = m_GridSelectionIndices.find(request.RangeLastItem);
		if (first == m_GridSelectionIndices.end() && last == m_GridSelectionIndices.end())
			continue;

		// Shift 기준이 사라진 프레임에는 남아 있는 끝점만 처리한다.
		const int firstIndex = first != m_GridSelectionIndices.end() ? first->second : last->second;
		const int lastIndex = last != m_GridSelectionIndices.end() ? last->second : firstIndex;
		const auto [begin, end] = std::minmax(firstIndex, lastIndex);
		for (int index = begin; index <= end; ++index)
		{
			const auto id = m_GridSelectionItems[index].Id;
			if (request.Selected)
				m_SelectedGridIds.insert(id);
			else
				m_SelectedGridIds.erase(id);
		}
	}
}

void ContentBrowserPanel::DrawGrid(bool enterPressed)
{
	std::vector<filesystem::path> interactionPaths;
	interactionPaths.swap(m_InteractionPaths);
	const string searchStr = enterPressed || m_SearchBuffer[0] == '\0' ? string(m_SearchBuffer) : m_LastSearchString;
	const bool isSearching = !searchStr.empty();
	const bool searchCleared = !isSearching && !m_LastSearchString.empty();

	if (enterPressed || (isSearching && m_GridItemsDirty))
	{
		m_LastSearchString = searchStr;
		m_SearchResults.clear();

		std::wstring searchQuery;
		try
		{
			searchQuery = Engine::Unicode::Utf8ToWide(searchStr);
		}
		catch (const std::filesystem::filesystem_error&)
		{
			EDITOR_LOG_WARN("Content Browser search query could not be decoded as UTF-8.");
		}

		if (!searchQuery.empty())
		{
			if (m_SearchAllFolders)
			{
				// 전체 리소스 폴더 재귀 검색
				std::error_code searchEc;
				for (const auto& entry : filesystem::recursive_directory_iterator(
					m_RootPath, filesystem::directory_options::skip_permission_denied, searchEc))
				{
					if (!m_ShowEngineContent && Engine::PlatformPath::IsReadOnlyTarget(entry.path()))
						continue;
					if (StringContainsCaseInsensitive(entry.path().filename().wstring(), searchQuery))
						m_SearchResults.push_back(entry);
				}

				if (!m_EngineRootPath.empty() && m_EngineRootPath != m_RootPath &&
					std::filesystem::is_directory(m_EngineRootPath, searchEc))
				{
					for (const auto& entry : filesystem::recursive_directory_iterator(
						m_EngineRootPath, filesystem::directory_options::skip_permission_denied, searchEc))
					{
						if (StringContainsCaseInsensitive(entry.path().filename().wstring(), searchQuery))
							m_SearchResults.push_back(entry);
					}
				}

				if (!m_EditorRootPath.empty() && m_EditorRootPath != m_RootPath && m_EditorRootPath != m_EngineRootPath &&
					std::filesystem::is_directory(m_EditorRootPath, searchEc))
				{
					for (const auto& entry : filesystem::recursive_directory_iterator(
						m_EditorRootPath, filesystem::directory_options::skip_permission_denied, searchEc))
					{
						if (StringContainsCaseInsensitive(entry.path().filename().wstring(), searchQuery))
							m_SearchResults.push_back(entry);
					}
				}
			}
			else
			{
				// 현재 디렉토리 내부만 검색
				for (const auto& entry : filesystem::directory_iterator(
					m_CurrentDirectory, filesystem::directory_options::skip_permission_denied))
				{
					if (!m_ShowEngineContent && Engine::PlatformPath::IsReadOnlyTarget(entry.path()))
						continue;
					if (StringContainsCaseInsensitive(entry.path().filename().wstring(), searchQuery))
						m_SearchResults.push_back(entry);
				}
			}
		}
		std::erase_if(m_SearchResults, [](const auto& entry) { return Editor::IsAssetIdentityMetadataPath(entry.path()); });
	}

	if (!isSearching)
	{
		m_LastSearchString.clear();
		m_SearchResults.clear();
	}

	if (enterPressed || searchCleared)
		ImGui::SetScrollY(0.0f);

	// 파일 항목을 복사하지 않고 이번 프레임에 사용할 참조 목록을 만듭니다.
	const auto& source = isSearching ? m_SearchResults : m_CachedEntries;

	if (m_GridItemsDirty || enterPressed || m_GridUsesSearch != isSearching ||
		m_GridFilterMask != m_FilterMask || m_GridShowsEngineContent != m_ShowEngineContent ||
		m_GridGroupSequences != m_GroupSequences || m_CurrentDirectory != m_LastWatchedDirectory)
	{
		RebuildGridItems(source);
		m_GridUsesSearch = isSearching;
		m_GridFilterMask = m_FilterMask;
		m_GridShowsEngineContent = m_ShowEngineContent;
		m_GridGroupSequences = m_GroupSequences;
		m_GridItemsDirty = false;
	}

	const int itemCount = static_cast<int>(m_GridSelectionItems.size());
	int revealIndex = -1;
	if (m_RevealScrollPending)
	{
		for (int index = 0; index < itemCount; ++index)
		{
			if (m_GridSelectionItems[index].Path.lexically_normal() == m_RevealedAssetPath)
			{
				revealIndex = index;
				m_SelectedGridIds.clear();
				m_SelectedGridIds.insert(m_GridSelectionItems[index].Id);
				break;
			}
		}

		if (revealIndex < 0)
			m_RevealScrollPending = false;
	}

	// 타일은 마우스를 뗄 때 선택하여 타일에서 시작하는 기존 드롭과 구분한다.
	const ImGuiMultiSelectFlags selectionFlags = ImGuiMultiSelectFlags_ScopeWindow | ImGuiMultiSelectFlags_BoxSelect2d |
		ImGuiMultiSelectFlags_ClearOnClickVoid | ImGuiMultiSelectFlags_SelectOnClickRelease |
		ImGuiMultiSelectFlags_NoSelectAll | ImGuiMultiSelectFlags_NoSelectOnRightClick;
	const auto* selection = ImGui::BeginMultiSelect(selectionFlags, static_cast<int>(m_SelectedGridIds.size()), itemCount);
	ApplyGridSelectionRequests(*selection);
	const auto rangeSource = m_GridSelectionIndices.find(selection->RangeSrcItem);

	if (itemCount == 0)
	{
		if (isSearching)
		{
			ImGui::TextDisabled("%s: \"%s\"", LOCAL_CSTR("ContentBrowser.NoSearchResults"), searchStr.c_str());
			ImGui::SameLine();
			if (ImGui::SmallButton(LOCAL_CSTR("ContentBrowser.ClearSearch")))
			{
				m_SearchBuffer[0] = '\0';
				m_SearchResults.clear();
				m_LastSearchString.clear();
			}
		}
		else
		{
			EditorUI::EmptyState("ContentBrowser.EmptyFolder");
		}
		ApplyGridSelectionRequests(*ImGui::EndMultiSelect());
		return;
	}

	const float cellSize = m_ThumbnailSize + m_Padding;
	const float panelWidth = ImGui::GetContentRegionAvail().x;
	const int columnCount = std::clamp(static_cast<int>(panelWidth / cellSize), 1, 64);
	const int rowCount = (itemCount + columnCount - 1) / columnCount;

	// 이름 변경 입력창도 같은 행 높이 안에 들어가도록 최소 높이를 확보합니다.
	const float nameHeight = ContentBrowserGridItem::GetNameBoxHeight();
	const float rowHeight = std::ceil(m_ThumbnailSize + nameHeight + m_Padding);
	const ImVec2 gridStartScreen = ImGui::GetCursorScreenPos();
	const float startX = gridStartScreen.x + m_Padding * 0.5f;

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	ImDrawListSplitter splitter;
	splitter.Split(drawList, 3);

	ImGuiListClipper clipper;
	clipper.Begin(rowCount, rowHeight);
	if (rangeSource != m_GridSelectionIndices.end())
		clipper.IncludeItemByIndex(rangeSource->second / columnCount);
	if (revealIndex >= 0)
		clipper.IncludeItemByIndex(revealIndex / columnCount);

	if (!m_RenamingPath.empty() || !interactionPaths.empty())
	{
		for (int index = 0; index < itemCount; ++index)
		{
			const auto& path = m_GridSelectionItems[index].Path;
			const bool interacting = std::find(interactionPaths.begin(), interactionPaths.end(), path)
				!= interactionPaths.end();

			if (path == m_RenamingPath || interacting)
				clipper.IncludeItemByIndex(index / columnCount);
		}
	}

	while (clipper.Step())
	{
		for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
		{
			const float rowStartY = gridStartScreen.y + static_cast<float>(row) * rowHeight;

			for (int column = 0; column < columnCount; ++column)
			{
				const int index = row * columnCount + column;
				if (index >= itemCount)
					break;

				const ImVec2 tileMin(startX + static_cast<float>(column) * cellSize, rowStartY + m_Padding * 0.5f);
				ImGui::SetCursorScreenPos(tileMin);

				auto& item = m_GridSelectionItems[index];
				DrawGridItem(source[item.SourceIndex], item, &splitter);

				if (!m_RevealedAssetPath.empty() && item.Path.lexically_normal() == m_RevealedAssetPath)
				{
					splitter.SetCurrentChannel(drawList, 2);
					const ImVec2 tileMax(tileMin.x + m_ThumbnailSize, tileMin.y + m_ThumbnailSize);
					drawList->AddRect(tileMin, tileMax, ImGui::GetColorU32(ImGuiCol_CheckMark), 4.0f);
					splitter.SetCurrentChannel(drawList, 0);

					if (index == revealIndex)
					{
						ImGui::SetScrollHereY(0.5f);
						m_RevealScrollPending = false;
					}
				}
			}
		}
	}

	splitter.Merge(drawList);
	ApplyGridSelectionRequests(*ImGui::EndMultiSelect());
}

void ContentBrowserPanel::FileConfilictPopup()
{
	LocalizationManager& localizationManager = LocalizationManager::Get();
	const string popupTitle = LOCAL_LABEL("ContentBrowser.FileConflictPopup");
	if(m_OpenConflictPopup)
	{
		ImGui::OpenPopup(popupTitle.c_str());
		m_OpenConflictPopup = false;
	}

	if (ImGui::BeginPopupModal(popupTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		if (m_PendingConflicts.empty())
		{
			ImGui::CloseCurrentPopup();
		}
		else
		{
			auto& conflict = m_PendingConflicts.front();
			
			ImGui::Text("%s", localizationManager.GetText("ContentBrowser.FileConflictMessage").c_str());
			ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.2f, 1.0f), "%s", Engine::Unicode::WideToUtf8(conflict.Dest.filename().wstring()).c_str());
			ImGui::Separator();
			if (m_PendingConflicts.size() > 1)
			{
				ImGui::Checkbox(localizationManager.GetText("ContentBrowser.ApplyToAll").c_str(), &m_ApplyToAllConflicts);
			}

			auto processConflict = [&](int32 action)
				{
					if(m_ApplyToAllConflicts)
					{
						for (const auto& conflict : m_PendingConflicts)
						{
							ResolveConflict(conflict, action);
						}
						m_PendingConflicts.clear();
					}
					else
					{
						const auto& conflict = m_PendingConflicts.front();
						ResolveConflict(conflict, action);
						m_PendingConflicts.erase(m_PendingConflicts.begin());
						m_NeedsCacheRefresh = true;
					}

					if (m_PendingConflicts.empty())
					{
						m_ApplyToAllConflicts = false;
						ImGui::CloseCurrentPopup();
					}
				};

			const EditorUI::DialogAction actions[] = {
				{ "ContentBrowser.Skip" }, { "ContentBrowser.Overwrite", true, true }, { "ContentBrowser.CreateCopy" }
			};
			const int action = EditorUI::DialogButtonBar("FileConflictActions", actions, IM_ARRAYSIZE(actions));
			if (action == 1)
				processConflict(1);
			else if (action == 2)
				processConflict(2);
			else if (action == 0)
				ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
}
#pragma endregion

#pragma region Helper
bool ContentBrowserPanel::RequestRevealAsset(const filesystem::path& resourcePath)
{
	if (resourcePath.empty())
		return false;

	auto absolutePath = Engine::PlatformPath::ResolveUri(resourcePath);
	std::error_code error;
	if (!filesystem::is_regular_file(absolutePath, error) && !filesystem::is_directory(absolutePath, error))
	{
		const auto resolved = ImGuiManager::Get().ResolveResourceEditorTarget(resourcePath);
		if (!resolved.empty() && filesystem::is_regular_file(resolved, error))
			absolutePath = resolved;
		else
			return false;
	}

	if (Engine::PlatformPath::IsReadOnlyTarget(absolutePath) && !m_ShowEngineContent)
		SetShowEngineContent(true);

	const auto& activeRoot = GetActiveRootForPath(absolutePath);
	const auto relativePath = filesystem::relative(absolutePath, activeRoot, error);
	if (error || relativePath.empty() || relativePath.has_root_path() || *relativePath.begin() == L"..")
		return false;

	m_RevealedAssetPath = (activeRoot / relativePath).lexically_normal();
	NavigateTo(m_RevealedAssetPath.parent_path());
	m_RevealScrollPending = true;
	m_NeedToExpandTree = true;

	m_SearchBuffer[0] = '\0';
	m_LastSearchString.clear();
	m_SearchResults.clear();
	m_AddressBarEditing = false;
	m_AddressBarInputBuffer[0] = '\0';
	m_FilterMask = 0;

	RequestRefresh();
	Focus();
	return true;
}
void ContentBrowserPanel::RefreshCacheIfNeeded()
{
	const bool fileSystemChanged = m_NeedsCacheRefresh.exchange(false);
	const bool directoryChanged = (m_LastWatchedDirectory != m_CurrentDirectory);

	if (fileSystemChanged)
	{
		m_CachedSubdirectories.clear();
		m_ReadOnlyCache.clear();
	}

	if (!fileSystemChanged && !directoryChanged)
	{
		return;
	}

	m_LastWatchedDirectory = m_CurrentDirectory;
	m_GridItemsDirty = true;
	m_CachedEntries.clear();

	std::error_code ec;
	if (std::filesystem::exists(m_CurrentDirectory, ec))
	{
		for (auto& directoryEntry : filesystem::directory_iterator(m_CurrentDirectory, ec))
		{
			if (Editor::IsAssetIdentityMetadataPath(directoryEntry.path()))
				continue;
			m_CachedEntries.push_back(directoryEntry);
		}

		// 폴더 우선 및 자연 정렬(Natural Sort, StrCmpLogicalW)을 적용하여 1, 2, 10 순으로 정렬
		std::sort(m_CachedEntries.begin(), m_CachedEntries.end(), [](const filesystem::directory_entry& a, const filesystem::directory_entry& b) {
			const bool aIsDir = a.is_directory();
			const bool bIsDir = b.is_directory();
			if (aIsDir != bIsDir) return aIsDir > bIsDir;
			return StrCmpLogicalW(a.path().filename().c_str(), b.path().filename().c_str()) < 0;
		});
	}
	else
	{
		// 현재 디렉토리가 외부에서 통째로 날아갔다면 루트 에셋 폴더로 강제 복귀
		m_CurrentDirectory = m_RootPath;
		m_LastWatchedDirectory.clear();
		m_CachedSubdirectories.clear();
		m_ReadOnlyCache.clear();
	}
}
void ContentBrowserPanel::OnExteranalDropped(const vector<string>& droppedFiles)
{
	if (IsExternalUnregisteredDirectory(m_CurrentDirectory))
	{
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL("ContentBrowser.ReadOnlyProtected"), ELogLevel::Warn, 3.0f);
		return;
	}
	// 읽기 전용 폴더에는 텍스처만 프로젝트 애셋 아래 재현 경로로 돌려 임포트한다. 모델은 임포트 창이 같은 규칙으로 돌린다.
	bool redirected = false;
	const filesystem::path importDirectory = Editor::ResolveReadOnlyOutputDirectory(m_CurrentDirectory, L"Texture", &redirected);
	bool skippedReadOnly = false;
	bool importedRedirected = false;

	for (const string& filepathStr : droppedFiles)
	{
		filesystem::path sourcePath(reinterpret_cast<const char8_t*>(filepathStr.c_str()));

		if (filesystem::exists(sourcePath))
		{
			std::string extension = sourcePath.extension().string();
			for (char& character : extension)
				character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));

			const bool isModel = extension == ".fbx" || extension == ".obj" || extension == ".gltf" || extension == ".glb" || extension == ".vrm";
			const bool isTexture = extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
				extension == ".tga" || extension == ".bmp";
			if (isModel)
			{
				if (auto* modal = ModelImportModal::Get())
					modal->Open(sourcePath, m_CurrentDirectory);
				continue;
			}
			if (redirected && !isTexture)
			{
				skippedReadOnly = true;
				continue;
			}
			importedRedirected |= redirected;
			filesystem::path destinationPath = importDirectory / sourcePath.filename();

			std::error_code ec;
			if (filesystem::exists(destinationPath, ec) && filesystem::equivalent(sourcePath, destinationPath, ec))
			{
				AssetManager::Get().ImportAsync(sourcePath, destinationPath);
				continue;
			}

			bool isConflict = false;
			std::string srcStem = sourcePath.stem().string();
			std::string srcExt = sourcePath.extension().string();
			for (auto& c : srcStem) c = tolower(c);
			for (auto& c : srcExt) c = tolower(c);

			if (filesystem::exists(importDirectory, ec))
			{
				for (const auto& entry : filesystem::directory_iterator(importDirectory, ec))
				{
					std::string existingStem = entry.path().stem().string();
					std::string existingExt = entry.path().extension().string();
					for (auto& c : existingStem) c = tolower(c);
					for (auto& c : existingExt) c = tolower(c);

					if (srcStem == existingStem && srcExt == existingExt)
					{
						isConflict = true;
						destinationPath = entry.path();
						break;
					}
				}
			}

			if (isConflict)
			{
				FileDropConflict conflict{ sourcePath, destinationPath };
				m_PendingConflicts.push_back(conflict);
				m_OpenConflictPopup = true;
			}
			else
			{
				if (isTexture)
					AssetManager::Get().ImportAsync(sourcePath, destinationPath);
				else
					AssetManager::Get().Import(sourcePath, destinationPath);
			}
		}
	}
	if (skippedReadOnly)
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"), LOCAL("ContentBrowser.ReadOnlyProtected"), ELogLevel::Warn, 3.0f);
	if (importedRedirected)
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"), LOCAL_FMT("ContentBrowser.ImportRedirected",
			Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(importDirectory))), ELogLevel::Warn);
}
void ContentBrowserPanel::CreateFolder(const filesystem::path& directory)
{
	if (!CanTransferTo(directory))
		return;
	try
	{
		CheckContentBrowserPath(directory, m_RootPath.lexically_normal());
		const auto path = GenerateUniqueAssetPath(directory, L"NewFolder", L"");
		if (filesystem::create_directory(path))
			QueueCreatedAssetRename(path);
	}
	catch (const filesystem::filesystem_error& error)
	{
		EDITOR_LOG_WARN("Folder creation failed: {}", error.what());
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL("ContentBrowser.FileHistoryFailed"), ELogLevel::Warn);
	}
}

filesystem::path ContentBrowserPanel::GenerateUniqueAssetPath(const filesystem::path& directory, const wstring& baseStem, const wstring& extension)
{
	return Editor::AssetFactory::GenerateUniquePath(directory, baseStem, extension);
}

void ContentBrowserPanel::DrawCreateMenu(const filesystem::path& directory)
{
	ImGui::BeginDisabled(!CanTransferTo(directory));
	if (ImGui::BeginMenu((ICON_FA_PLUS " " + LOCAL_LABEL("EditorCommon.Create")).c_str()))
	{
		using namespace Editor::AssetFactory;
		const auto createAsset = [this, &directory](auto&& factory)
		{
			try
			{
				CheckContentBrowserPath(directory, m_RootPath.lexically_normal());
				if (const auto path = factory())
				{
					if (Editor::IssueAssetIdentities(m_RootPath, *path).Failed != 0)
						EDITOR_LOG_WARN("Asset ID issue failed: {}", path->string());
					QueueCreatedAssetRename(*path);
					return;
				}
			}
			catch (const filesystem::filesystem_error& error)
			{
				EDITOR_LOG_WARN("Asset creation failed: {}", error.what());
			}
			NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
				LOCAL_FMT("ContentBrowser.AssetCreateFailed", Engine::Unicode::WideToUtf8(directory.wstring())), ELogLevel::Error);
		};
		const auto create = [&](const std::string& label, auto&& factory)
		{
			if (ImGui::MenuItem(label.c_str())) createAsset(factory);
		};

		if (ImGui::MenuItem((ICON_FA_FOLDER " " + LOCAL_LABEL("EditorCommon.NewFolder")).c_str()))
			CreateFolder(directory);
		ImGui::Separator();

		create(ICON_FA_GLOBE " " + LOCAL_LABEL("ContentBrowser.CreateEmptyMaterial"), [&] { return CreateMaterialFile(directory); });
		create(ICON_FA_CLONE " " + LOCAL_LABEL("ContentBrowser.CreateMaterialInstance"), [&] { return CreateMaterialInstanceFile(directory); });
		create(ICON_FA_CIRCLE_NODES " " + LOCAL_LABEL("ContentBrowser.CreateShaderGraph"), [&] { return CreateShaderGraphFile(directory); });
		create(ICON_FA_WAND_MAGIC_SPARKLES " " + LOCAL_LABEL("ContentBrowser.CreatePostProcessPreset"), [&]() -> std::optional<filesystem::path>
		{
			auto* view = dynamic_cast<BaseViewportPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Scene View"));
			const auto* chain = view ? view->GetPostProcessChain() : nullptr;
			return chain ? CreatePostProcessPresetFile(directory, chain->GetPipeline()) : std::nullopt;
		});
		ImGui::Separator();

		create(ICON_FA_CLAPPERBOARD " " + LOCAL_LABEL("ContentBrowser.CreateScene"), [&] { return CreateSceneFile(directory); });
		create(ICON_FA_BOX " " + LOCAL_LABEL("ContentBrowser.CreatePrefab"), [&] { return CreatePrefabFile(directory); });
		create(ICON_FA_LAYER_GROUP " " + LOCAL_LABEL("ContentBrowser.CreateTerrainLayer"), [&] { return CreateTerrainLayerFile(directory); });
		create(ICON_FA_WEIGHT_HANGING " " + LOCAL_LABEL("ContentBrowser.CreatePhysicsMaterial"), [&] { return CreatePhysicsMaterialFile(directory); });
		ImGui::Separator();

		create(ICON_FA_BOLT " " + LOCAL_LABEL("ContentBrowser.CreateGraph"), [&] { return CreateLogicGraphFile(directory); });
		create(ICON_FA_DIAGRAM_PROJECT " " + LOCAL_LABEL("ContentBrowser.CreateAnimatorController"), [&] { return CreateAnimatorControllerFile(directory); });
		create(ICON_FA_STOPWATCH " " + LOCAL_LABEL("ContentBrowser.CreateTimeline"), [&] { return CreateTimelineFile(directory); });
		ImGui::Separator();

		const auto createFromSource = [&](const std::string& label, const char* filterKey, const wchar_t* pattern, auto&& factory)
		{
			if (!ImGui::MenuItem(label.c_str())) return;
			std::wstring source;
			const std::vector<FileDialogFilter> filters{ { Engine::Unicode::Utf8ToWide(LOCAL(filterKey)), pattern } };
			if (!FileDialogs::OpenFileDialog(source, filters, directory.wstring())) return;
			createAsset([&] { return factory(filesystem::path(source)); });
		};
		createFromSource(ICON_FA_IMAGES " " + LOCAL_LABEL("ContentBrowser.CreateSprite"), "FileDialog.ImageFiles",
			L"*.png;*.jpg;*.jpeg;*.bmp;*.tga;*.dds;*.hdr;*.bamtex;*.bamtex.json",
			[&](const filesystem::path& source) { return CreateSpriteFile(directory, source); });
		createFromSource(ICON_FA_FILM " " + LOCAL_LABEL("ContentBrowser.CreateSpriteAnimation"), "ContentBrowser.SpriteSourceFiles",
			L"*.bamsprite;*.bamsprite.json", [&](const filesystem::path& source) { return CreateSpriteAnimationFile(directory, source); });
		create(ICON_FA_FIRE " " + LOCAL_LABEL("ContentBrowser.CreateEffect"), [&] { return CreateParticleEffectFile(directory); });
		create(ICON_FA_BURST " " + LOCAL_LABEL("ContentBrowser.CreateCompositeEffect"), [&] { return CreateCompositeEffectFile(directory); });
		ImGui::Separator();

		create(ICON_FA_TABLE " " + LOCAL_LABEL("ContentBrowser.CreateDataTable"), [&] { return CreateDataTableFile(directory); });
		if (ImGui::BeginMenu((ICON_FA_FILE_LINES " " + LOCAL_LABEL("ContentBrowser.CreateDataFile")).c_str()))
		{
			struct DataTemplate { const char* LabelKey; const wchar_t* Extension; std::string_view Content; };
			constexpr DataTemplate templates[]{
				{ "ContentBrowser.CreateJsonFile", L".json", "{}\n" },
				{ "ContentBrowser.CreateIniFile", L".ini", "; Configuration\n" },
				{ "ContentBrowser.CreateCfgFile", L".cfg", "" },
				{ "ContentBrowser.CreateTomlFile", L".toml", "# Configuration\n" },
				{ "ContentBrowser.CreateYamlFile", L".yaml", "{}\n" },
				{ "ContentBrowser.CreateXmlFile", L".xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<root />\n" },
			};
			for (const auto& entry : templates)
				create(LOCAL_LABEL(entry.LabelKey), [&] { return CreateTextDataFile(directory, entry.Extension, entry.Content); });
			ImGui::EndMenu();
		}
		ImGui::EndMenu();
	}
	ImGui::EndDisabled();
}
#pragma endregion

#pragma region Workspace Settings
void ContentBrowserPanel::CaptureState(EditorWorkspace& workspace) const
{
	IImGui::CaptureState(workspace);

	// 추가 인스턴스는 이름과 접미사로 구분한 키에 저장한다. 기본 인스턴스의 기존 키는 그대로 유지한다.
	if (m_InstanceIndex == 0)
	{
		workspace.ContentBrowserDirectory = GetRelativeDirectory();
		workspace.ContentBrowserThumbnailSize = GetThumbnailSize();
	}
	else
	{
		workspace.ContentBrowserDirectories[GetName()] = GetRelativeDirectory();
		workspace.SetSplitter("ContentBrowser.ThumbnailSize" + m_WindowIdSuffix, GetThumbnailSize());
	}
	workspace.SetSplitter("ContentBrowser.ShowEngineContent" + m_WindowIdSuffix, m_ShowEngineContent ? 1.0f : 0.0f);
	workspace.SetSplitter("ContentBrowser.FolderTreeWidth" + m_WindowIdSuffix, m_FolderTreeWidth);
}

void ContentBrowserPanel::RestoreState(const EditorWorkspace& workspace)
{
	IImGui::RestoreState(workspace);
	m_ShowEngineContent = workspace.GetSplitter("ContentBrowser.ShowEngineContent" + m_WindowIdSuffix, 1.0f) > 0.5f;
	m_FolderTreeWidth = workspace.GetSplitter("ContentBrowser.FolderTreeWidth" + m_WindowIdSuffix, 250.0f);
	if (m_InstanceIndex == 0)
	{
		RestoreViewState(workspace.ContentBrowserDirectory, workspace.ContentBrowserThumbnailSize);
		return;
	}

	const auto directory = workspace.ContentBrowserDirectories.find(GetName());
	RestoreViewState(directory != workspace.ContentBrowserDirectories.end() ? directory->second : std::string{},
		workspace.GetSplitter("ContentBrowser.ThumbnailSize" + m_WindowIdSuffix, 64.0f));
}
#pragma endregion


void ContentBrowserPanel::RestoreViewState(const std::string& relativeDirectory, float thumbnailSize)
{
	m_ThumbnailSize = std::isfinite(thumbnailSize) && thumbnailSize >= 32.0f && thumbnailSize <= 256.0f
		? thumbnailSize : 64.0f;

	m_BackFolders.clear();
	m_ForwardFolders.clear();
	m_CurrentDirectory = m_RootPath;
	m_LastDirectory.clear();
	m_LastWatchedDirectory.clear();
	m_NeedToExpandTree = true;
	RequestRefresh();

	m_SearchBuffer[0] = '\0';
	m_LastSearchString.clear();
	m_SearchResults.clear();
	m_AddressBarEditing = false;
	m_AddressBarInputBuffer[0] = '\0';

	if (relativeDirectory.empty())
		return;

	try
	{
		const auto relative = std::filesystem::u8path(relativeDirectory).lexically_normal();

		if (relative.has_root_path() || (!relative.empty() && *relative.begin() == ".."))
		{
			EDITOR_LOG_WARN("Content browser directory rejected: {}", relativeDirectory);
			return;
		}

		const auto directory = (m_RootPath / relative).lexically_normal();
		std::error_code error;

		if (!std::filesystem::is_directory(directory, error))
		{
			EDITOR_LOG_WARN("Content browser directory unavailable: path={}, filesystem={}",
				relativeDirectory, error.message());
			return;
		}

		m_CurrentDirectory = directory;
	}
	catch (const std::filesystem::filesystem_error& error)
	{
		EDITOR_LOG_WARN("Content browser directory restore failed: {}", error.what());
	}
}

std::string ContentBrowserPanel::GetRelativeDirectory() const
{
	try
	{
		const auto relative = m_CurrentDirectory.lexically_relative(m_RootPath);

		if (relative.empty() || relative.has_root_path() || *relative.begin() == "..")
			return {};

		const auto utf8 = relative.generic_u8string();
		return std::string(utf8.begin(), utf8.end());
	}
	catch (const std::filesystem::filesystem_error& error)
	{
		EDITOR_LOG_WARN("Content browser directory capture failed: {}", error.what());
		return {};
	}
}

void ContentBrowserPanel::DrawPathCopyMenu(const vector<filesystem::path>& paths)
{
	string pathText;
	string uriText;
	bool canCopyPath = !paths.empty();
	bool canCopyUri = !paths.empty();

	for (const auto& path : paths)
	{
		std::error_code error;
		auto absolutePath = filesystem::absolute(path, error);
		if (error)
		{
			canCopyPath = false;
			canCopyUri = false;
			break;
		}

		absolutePath = absolutePath.lexically_normal();
		const auto uri = Engine::PlatformPath::ToVirtualUri(absolutePath);
		canCopyUri = canCopyUri && Engine::PlatformPath::IsVirtualUri(uri);

		if (!pathText.empty())
		{
			pathText += '\n';
			uriText += '\n';
		}

		pathText += Engine::Unicode::WideToUtf8(absolutePath.make_preferred().wstring());
		uriText += Engine::Unicode::WideToUtf8(uri);
	}

	if (ImGui::MenuItem((ICON_FA_COPY " " + LOCAL_LABEL("EditorCommon.CopyPath")).c_str(),
		nullptr, false, canCopyPath))
	{
		ImGui::SetClipboardText(pathText.c_str());
	}

	if (ImGui::MenuItem((ICON_FA_LINK " " + LOCAL_LABEL("EditorCommon.CopyUri")).c_str(),
		nullptr, false, canCopyUri))
	{
		ImGui::SetClipboardText(uriText.c_str());
	}
}
