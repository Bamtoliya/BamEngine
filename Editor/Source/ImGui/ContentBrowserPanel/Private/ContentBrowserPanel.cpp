#include "ContentBrowserPanelInternal.h"

#pragma region ContentBrowserFileListner
void ContentBrowserFileListener::Subscribe(std::atomic<bool>* refreshFlag)
{
	std::lock_guard lock(m_SubscribersMutex);
	m_Subscribers.push_back(refreshFlag);
}

void ContentBrowserFileListener::Unsubscribe(std::atomic<bool>* refreshFlag)
{
	std::lock_guard lock(m_SubscribersMutex);
	std::erase(m_Subscribers, refreshFlag);
}

void ContentBrowserFileListener::NotifyRefresh()
{
	std::lock_guard lock(m_SubscribersMutex);
	for (auto* flag : m_Subscribers)
		flag->store(true);
}

void ContentBrowserFileListener::QueueReferenceChanges(AssetReferenceChanges changes)
{
	if (changes.Empty()) return;
	std::lock_guard lock(m_ReferenceChangesMutex);
	m_ReferenceChanges.Merge(std::move(changes));
	m_HasReferenceChanges.store(true);
}

AssetReferenceChanges ContentBrowserFileListener::TakeReferenceChanges()
{
	std::lock_guard lock(m_ReferenceChangesMutex);
	m_HasReferenceChanges.store(false);
	return std::exchange(m_ReferenceChanges, {});
}

void ContentBrowserFileListener::handleFileAction(efsw::WatchID watchid, const std::string& dir,
	const std::string& filename, efsw::Action action, std::string oldFilename)
{
	if (action != efsw::Action::Modified && action != efsw::Action::Add &&
		action != efsw::Action::Delete && action != efsw::Action::Moved)
	{
		return;
	}

	if (action != efsw::Action::Modified)
		Editor::Detail::InvalidatePickerAssetCatalog();

	try
	{
		// C++20 표준 방식: reinterpret_cast<const char8_t*>를 사용해 UTF-8 문자열임을 명시하여 path 생성
		const filesystem::path directory(reinterpret_cast<const char8_t*>(dir.c_str()));
		auto& cache = AssetCache::Get();

		const filesystem::path filePath = directory / reinterpret_cast<const char8_t*>(filename.c_str());
		const bool projectWatch = watchid == m_ProjectWatchId;
		AssetReferenceChanges changes;
		changes.ObserveFile(filePath, projectWatch, action != efsw::Action::Modified);
		cache.RequestInvalidate(filePath);

		if (action == efsw::Action::Moved)
		{
			if (oldFilename.empty())
				changes.RequireFullScan();
			else
			{
				const filesystem::path oldFilePath = directory / reinterpret_cast<const char8_t*>(oldFilename.c_str());
				changes.ObserveFile(oldFilePath, projectWatch, true);
				cache.RequestInvalidate(oldFilePath);
			}
		}

		QueueReferenceChanges(std::move(changes));
		NotifyRefresh();
	}
	catch (const std::exception&)
	{
		QueueReferenceChanges({ true, {} });
		NotifyRefresh();
	}
}
#pragma endregion

EResult ContentBrowserPanel::OnInitialize(void* arg)
{
	m_InstanceIndex = arg ? *static_cast<int32*>(arg) : 0;
	m_Name = m_InstanceIndex == 0 ? L"Content Browser" : L"Content Browser " + std::to_wstring(m_InstanceIndex + 1);
	m_DisplayNameKey = "ContentBrowser.Title";
	m_WindowIdSuffix = m_InstanceIndex == 0 ? "" : "_" + std::to_string(m_InstanceIndex);
	const auto projectRoot = EditorSettingsService::IsCreated() ? EditorSettingsService::Get().GetProjectRoot() : Engine::PlatformPath::GetExecutableDirectory();
	m_RootPath = Engine::PlatformPath::GetProjectAssetRoot();
	if (m_RootPath.empty())
		m_RootPath = projectRoot / "Resources";
	m_EngineRootPath = Engine::PlatformPath::GetEngineResourceRoot();
	if (m_EngineRootPath.empty())
		m_EngineRootPath = m_RootPath;
	m_EditorRootPath = Engine::PlatformPath::GetVirtualSchemeRoot(L"Editor");
	m_ShowEngineContent = true;
	m_CurrentDirectory = m_RootPath;
	m_LastDirectory = m_CurrentDirectory;
	m_NeedToExpandTree = true;
	memset(m_SearchBuffer, 0, sizeof(m_SearchBuffer));
	std::error_code ec;
	m_HasEngineRootDir = !m_EngineRootPath.empty() && m_EngineRootPath != m_RootPath && std::filesystem::is_directory(m_EngineRootPath, ec);
	m_HasEditorRootDir = !m_EditorRootPath.empty() && m_EditorRootPath != m_RootPath && m_EditorRootPath != m_EngineRootPath && std::filesystem::is_directory(m_EditorRootPath, ec);
	if (!s_FileWatcher)
	{
		s_FileWatcher = new efsw::FileWatcher();
		s_FileListener = new ContentBrowserFileListener();
		s_WatchID = s_FileWatcher->addWatch(m_RootPath.string(), s_FileListener, true);
		s_WatchedProjectRoot = m_RootPath;
		s_FileListener->SetProjectWatchId(s_WatchID);
		if (m_HasEngineRootDir)
			s_EngineWatchID = s_FileWatcher->addWatch(m_EngineRootPath.string(), s_FileListener, true);
		if (m_HasEditorRootDir)
			s_EditorWatchID = s_FileWatcher->addWatch(m_EditorRootPath.string(), s_FileListener, true);
		s_FileWatcher->watch();
	}
	++s_WatcherUsers;
	m_FileListener = s_FileListener;
	m_FileListener->Subscribe(&m_NeedsCacheRefresh);
	m_AsyncCompletionHandle = AssetManager::Get().OnAsyncCompleted().AddLambda([this]()
		{
			RequestRefresh();
		});
	m_ImportPreviewWidget.Initialize(L"ImportModalPreview" + Engine::Unicode::Utf8ToWide(m_WindowIdSuffix), 380, 380, true);
	if (m_InstanceIndex == 0)
	{
		auto& manager = AssetManager::Get();
		if (!manager.IsAssetIdentityIndexReadyFor(m_RootPath))
			manager.RebuildAssetIdentityIndex(m_RootPath);
		ReportAssetIdentityIssues(m_RootPath);
	}
	return EResult::Success;
}

void ContentBrowserPanel::RebindProjectRoot(const filesystem::path& newAssetRoot)
{
	if (newAssetRoot.empty())
		return;
	m_RootPath = newAssetRoot;
	// 감시자는 인스턴스가 공유하므로 처음 호출한 인스턴스만 프로젝트 루트 감시를 다시 건다.
	if (s_FileWatcher && s_FileListener && s_WatchedProjectRoot != m_RootPath)
	{
		s_FileWatcher->removeWatch(s_WatchID);
		s_WatchID = s_FileWatcher->addWatch(m_RootPath.string(), s_FileListener, true);
		s_WatchedProjectRoot = m_RootPath;
		s_FileListener->SetProjectWatchId(s_WatchID);
	}
	m_CachedSubdirectories.clear();
	m_ReadOnlyCache.clear();
	m_CurrentDirectory = m_RootPath;
	m_LastDirectory = m_CurrentDirectory;
	m_NeedToExpandTree = true;
	if (m_InstanceIndex == 0)
		ReportAssetIdentityIssues(m_RootPath);
	RequestRefresh();
}

void ContentBrowserPanel::SetShowEngineContent(bool show)
{
	if (m_ShowEngineContent == show)
		return;
	m_ShowEngineContent = show;
	m_CachedSubdirectories.clear();
	m_ReadOnlyCache.clear();
	if (!m_ShowEngineContent && Engine::PlatformPath::IsReadOnlyTarget(m_CurrentDirectory))
	{
		m_CurrentDirectory = m_RootPath;
		m_NeedToExpandTree = true;
	}
	RequestRefresh();
}

const filesystem::path& ContentBrowserPanel::GetActiveRootForPath(const filesystem::path& path) const
{
	const auto normPath = Engine::PlatformPath::Normalize(path);
	if (!m_EditorRootPath.empty() && m_EditorRootPath != m_RootPath)
	{
		const auto normEditor = Engine::PlatformPath::Normalize(m_EditorRootPath);
		if (normPath == normEditor)
			return m_EditorRootPath;
		const auto rel = normPath.lexically_relative(normEditor);
		if (!rel.empty() && !rel.is_absolute() && !rel.native().starts_with(L".."))
			return m_EditorRootPath;
	}
	if (!m_EngineRootPath.empty() && m_EngineRootPath != m_RootPath)
	{
		const auto normEngine = Engine::PlatformPath::Normalize(m_EngineRootPath);
		if (normPath == normEngine)
			return m_EngineRootPath;
		const auto rel = normPath.lexically_relative(normEngine);
		if (!rel.empty() && !rel.is_absolute() && !rel.native().starts_with(L".."))
			return m_EngineRootPath;
	}
	return m_RootPath;
}

bool ContentBrowserPanel::IsExternalUnregisteredDirectory(const filesystem::path& path) const
{
	if (path.empty())
		return false;

	const auto normPath = Engine::PlatformPath::Normalize(path);

	if (!m_RootPath.empty())
	{
		const auto normRoot = Engine::PlatformPath::Normalize(m_RootPath);
		if (normPath == normRoot)
			return false;
		const auto rel = normPath.lexically_relative(normRoot);
		if (!rel.empty() && !rel.is_absolute() && !rel.native().starts_with(L".."))
			return false;
	}

	if (!m_EngineRootPath.empty())
	{
		const auto normEngine = Engine::PlatformPath::Normalize(m_EngineRootPath);
		if (normPath == normEngine)
			return false;
		const auto rel = normPath.lexically_relative(normEngine);
		if (!rel.empty() && !rel.is_absolute() && !rel.native().starts_with(L".."))
			return false;
	}

	if (!m_EditorRootPath.empty())
	{
		const auto normEditor = Engine::PlatformPath::Normalize(m_EditorRootPath);
		if (normPath == normEditor)
			return false;
		const auto rel = normPath.lexically_relative(normEditor);
		if (!rel.empty() && !rel.is_absolute() && !rel.native().starts_with(L".."))
			return false;
	}

	const auto contentMounts = Engine::PlatformPath::GetContentMounts();
	for (const auto& mount : contentMounts)
	{
		if (mount.RootPath.empty())
			continue;
		const auto normMount = Engine::PlatformPath::Normalize(mount.RootPath);
		if (normPath == normMount)
			return false;
		const auto rel = normPath.lexically_relative(normMount);
		if (!rel.empty() && !rel.is_absolute() && !rel.native().starts_with(L".."))
			return false;
	}

	return true;
}

static void RequestAssetReferenceScanRefresh(AssetReferenceChanges changes = { true, {} })
{
	auto* panel = ImGuiManager::Get().GetImGuiPanel(L"AssetReferenceChecker");
	if (auto* plugin = dynamic_cast<PluginPanel*>(panel))
		plugin->Command(PanelCommandV2::RefreshReferenceScan, changes.Documents, changes.RequiresFullScan ? PanelCommandFullScanV2 : 0);
}

static void PrimeAssetReferencePathRoots()
{
	static_cast<void>(Engine::PlatformPath::GetProjectRoot());
	static_cast<void>(Engine::PlatformPath::GetProjectAssetRoot());
	static_cast<void>(Engine::PlatformPath::GetEngineResourceRoot());
	static_cast<void>(Engine::PlatformPath::GetVirtualSchemeRoot(L"Editor"));
}

void ContentBrowserPanel::Update(f32 dt)
{
	ProcessMovePreparation();
	ProcessDeletionPreparation();

	if (m_FileListener && m_FileListener->HasReferenceChanges())
		RequestAssetReferenceScanRefresh(m_FileListener->TakeReferenceChanges());

	if (m_Open && m_IsImportModalActive)
	{
		m_ImportPreviewWidget.BeginFrame(dt);
		m_ImportPreviewWidget.Submit(dt);
	}
}

void ContentBrowserPanel::ProcessMovePreparation()
{
	if (!m_MovePreparationPending)
		return;
	if (!m_Open)
		m_MovePreparationCancelled = true;
	if (!m_MovePreparation.valid() ||
		m_MovePreparation.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return;

	m_MovePreparationPending = false;
	try
	{
		auto result = m_MovePreparation.get();
		AssetManager::Get().RecordBackgroundAssetReferenceTiming(
			AssetReferenceTimingKind::MovePreparation, result.ElapsedMs);
		if (m_MovePreparationCancelled)
		{
			m_MovePreparationCancelled = false;
			ClearPendingFileMove();
			return;
		}

		m_MoveImpact = std::move(result.Impact);
		m_MoveReferences = std::move(result.References);
		m_MoveReferencesReady = result.ReferencesReady;
		m_MoveDocumentsAvailable = m_MoveReferencesReady &&
			CanApplyAssetMove(m_PendingFileMove, m_MoveReferences, &m_MoveBlock);
		if (m_MoveReferencesReady && m_MoveDocumentsAvailable && m_MoveImpact.References.empty())
			ConfirmFileMove();
	}
	catch (const std::exception& error)
	{
		if (m_MovePreparationCancelled)
		{
			m_MovePreparationCancelled = false;
			ClearPendingFileMove();
			return;
		}

		EDITOR_LOG_WARN("Could not prepare asset move references: {}", error.what());
		m_MoveReferencesReady = false;
		m_MoveImpact.IsComplete = false;
		m_MoveDocumentsAvailable = false;
	}
}

void ContentBrowserPanel::DrawFolderDropTarget(const filesystem::path& directory)
{
	if (m_DragPaths.empty() || !ImGui::BeginDragDropTarget())
		return;

	if (CanTransferTo(directory))
	{
		const auto* payload = ImGui::AcceptDragDropPayload(ContentBrowser::MultipleItemsPayload);
		if (!payload)
			payload = ImGui::AcceptDragDropPayload(ContentBrowser::SingleItemPayload);

		if (payload && payload->IsDelivery())
			m_PendingFileDropDirectory = directory;
	}

	ImGui::EndDragDropTarget();
}

void ContentBrowserPanel::Draw()
{
	m_Focused = false;
	m_Hovered = false;
	m_RenameTargetPath.clear();

	if (!m_Open)
		return;

	if (m_FocusRequested)
		ImGui::SetNextWindowFocus();

	const string windowTitle = GetDisplayName() + "###ContentBrowserPanel" + m_WindowIdSuffix;
	if (!BeginPanelWindow(windowTitle.c_str(), m_Open))
	{
		ImGui::End();
		return;
	}

	if (m_FocusRequested)
	{
		ImGui::SetWindowFocus();
		m_FocusRequested = false;
	}

	m_Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	m_Hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
	if (m_Focused)
		s_LastFocused = this;
	ProcessQueuedRename();

	if (m_Hovered && m_RenamingPath.empty() && !ImGui::GetIO().WantTextInput &&
		!ImGui::IsAnyItemActive() && !ImGui::GetDragDropPayload() &&
		!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
	{
		auto& input = InputManager::Get();
		if (input.IsMouseButtonDown(EMouseButton::X1))
			StepFolderHistory(false);
		else if (input.IsMouseButtonDown(EMouseButton::X2))
			StepFolderHistory(true);
	}

	FileConfilictPopup();
	DrawFileDeletionConfirmation();
	DrawFileMoveConfirmation();
	DrawMountAddModal();
	DrawTextureMaterialModal();
	DrawSpriteSheetBakeModal();

	if (m_CurrentDirectory != m_LastDirectory)
	{
		m_NeedToExpandTree = true;
		m_LastDirectory = m_CurrentDirectory;
	}
	RefreshCacheIfNeeded();
	const float fontSize = ImGui::GetFontSize();
	Editor::DrawSidebarLayout("TreeArea", "##ContentBrowserFolderSplitter", "ContentBrowserFilesArea",
		m_FolderTreeWidth, 0.0f, fontSize * 8.0f, fontSize * 14.0f,
		[this]
		{
			if (m_HasEngineRootDir)
			{
				DrawDirectoryTree(m_EngineRootPath, m_EngineRootPath);
				ImGui::Spacing();
				ImGui::Separator();
				ImGui::Spacing();
			}

			if (m_HasEditorRootDir)
			{
				DrawDirectoryTree(m_EditorRootPath, m_EditorRootPath);
				ImGui::Spacing();
				ImGui::Separator();
				ImGui::Spacing();
			}

			DrawDirectoryTree(m_RootPath, m_RootPath);
			ImGui::Spacing();
			ImGui::Separator();
			ImGui::Spacing();
			DrawExternalMountsTree();
		},
		[this] { DrawDirectoryGrid(); }, ImGuiWindowFlags_None, false);
	if (ImGui::IsWindowAppearing()) m_NeedToExpandTree = true;
	ImGui::End();
	m_NeedToExpandTree = false;
	if (m_SubmittedRename)
	{
		const auto rename = std::move(*m_SubmittedRename);
		m_SubmittedRename.reset();
		QueueAssetPathChanges({ rename }, false, true);
	}

	if (!m_PendingFileDropDirectory.empty())
	{
		const auto directory = std::exchange(m_PendingFileDropDirectory, filesystem::path{});
		QueueFileMove(m_DragPaths, directory, false);
	}
}
void ContentBrowserPanel::ProcessEvent(const SDL_Event* event)
{
	if (event->type == SDL_EVENT_DROP_FILE)
	{
		const char* droppedFile = event->drop.data;
		if (droppedFile)
		{
			vector<string> droppedFiles = { droppedFile };
			OnExteranalDropped(droppedFiles);
		}
	}
}
string ContentBrowserPanel::GetDisplayName() const
{
	return m_InstanceIndex == 0 ? IImGui::GetDisplayName() : IImGui::GetDisplayName() + " " + std::to_string(m_InstanceIndex + 1);
}

ContentBrowserPanel* ContentBrowserPanel::GetActive()
{
	if (s_LastFocused && s_LastFocused->IsOpen())
		return s_LastFocused;
	return dynamic_cast<ContentBrowserPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Content Browser"));
}

ContentBrowserPanel* ContentBrowserPanel::CreateInstance(int32 index)
{
	if (index < 1 || index >= MaxInstances)
		return nullptr;

	auto& gui = ImGuiManager::Get();
	const wstring name = L"Content Browser " + std::to_wstring(index + 1);
	if (auto* existing = dynamic_cast<ContentBrowserPanel*>(gui.FindRegisteredPanel(name)))
		return existing;

	auto* panel = new ContentBrowserPanel();
	int32 instanceIndex = index;
	if (panel->Initialize(&instanceIndex) != EResult::Success)
	{
		Safe_Release(panel);
		return nullptr;
	}
	gui.AddWorkspacePanel(panel);
	return panel;
}

ContentBrowserPanel* ContentBrowserPanel::OpenAdditional()
{
	auto& gui = ImGuiManager::Get();
	for (int32 index = 1; index < MaxInstances; ++index)
	{
		const auto* existing = gui.FindRegisteredPanel(L"Content Browser " + std::to_wstring(index + 1));
		if (existing && existing->IsOpen())
			continue;
		auto* panel = CreateInstance(index);
		if (panel)
			panel->Focus();
		return panel;
	}
	return nullptr;
}

void ContentBrowserPanel::Free()
{
	if (s_LastFocused == this)
		s_LastFocused = nullptr;
	m_DeletionPreparationCancelled = true;
	if (m_DeletionPreparation.valid())
	{
		m_DeletionPreparation.wait();
		if (m_DeletionPreparationWorker.joinable())
			m_DeletionPreparationWorker.join();
		try
		{
			auto result = m_DeletionPreparation.get();
			if (result.Error)
				std::rethrow_exception(result.Error);
		}
		catch (const std::exception& error)
		{
			EDITOR_LOG_WARN("Could not finish deletion impact analysis during shutdown: {}", error.what());
		}
		catch (...)
		{
			EDITOR_LOG_WARN("Could not finish deletion impact analysis during shutdown: unknown worker exception");
		}
	}
	else if (m_DeletionPreparationWorker.joinable())
		m_DeletionPreparationWorker.join();
	m_DeletionPreparationPending = false;
	m_DeletionPreparationCancelled = false;
	m_PendingFileDeletion.clear();
	m_DeletionImpact = {};

	m_MovePreparationCancelled = true;
	if (m_MovePreparation.valid())
	{
		m_MovePreparation.wait();
		try
		{
			m_MovePreparation.get();
		}
		catch (const std::exception& error)
		{
			EDITOR_LOG_WARN("Could not finish asset move preparation during shutdown: {}", error.what());
		}
	}
	m_MovePreparationPending = false;
	m_MovePreparationCancelled = false;
	ClearPendingFileMove();

	// 감시 스레드가 종료될 때까지 리스너와 패널 상태를 유지합니다.
	if (m_FileListener)
	{
		m_FileListener->Unsubscribe(&m_NeedsCacheRefresh);
		m_FileListener = nullptr;
		if (--s_WatcherUsers == 0)
		{
			Safe_Delete(s_FileWatcher);
			s_WatchID = 0;
			s_EngineWatchID = 0;
			s_EditorWatchID = 0;
			s_WatchedProjectRoot.clear();
			Safe_Delete(s_FileListener);
		}
	}

	if (m_AsyncCompletionHandle != 0 && AssetManager::IsCreated())
		AssetManager::Get().OnAsyncCompleted().Remove(m_AsyncCompletionHandle);

	m_AsyncCompletionHandle = 0;
	m_ImportPreviewWidget.Free();
}

// 컨텍스트 메뉴가 지정한 대상이 우선이다. 없으면 그리드에서 하나만 선택된 항목, 선택이 없으면 트리에서 선택된 현재 폴더.
bool ContentBrowserPanel::ResolveRenameTarget(filesystem::path& path, bool& inTree) const
{
	if (!m_RenameTargetPath.empty())
	{
		path = m_RenameTargetPath;
		inTree = m_RenameTargetInTree;
		return true;
	}

	const auto selected = GetSelectedFilePaths();
	if (selected.size() == 1)
	{
		path = selected.front();
		inTree = false;
		return true;
	}
	if (selected.empty() && !m_CurrentDirectory.empty())
	{
		path = m_CurrentDirectory;
		inTree = true;
		return true;
	}
	return false;
}

bool ContentBrowserPanel::CanRenameTarget() const
{
	if (!m_Open || !PIEManager::Get().IsEditing() || !m_RenamingPath.empty() ||
		!m_PendingFileMove.empty() || !m_PendingFileDeletion.empty() || m_MovePreparationPending ||
		m_DeletionPreparationPending)
		return false;

	filesystem::path target;
	bool inTree = false;
	if (!ResolveRenameTarget(target, inTree))
		return false;

	if (Engine::PlatformPath::IsReadOnlyTarget(target) || IsExternalUnregisteredDirectory(target))
		return false;

	const auto& activeRoot = GetActiveRootForPath(target);
	const auto relative = target.lexically_normal().lexically_relative(activeRoot.lexically_normal());
	if (relative.empty() || relative == "." || relative.is_absolute() || *relative.begin() == "..")
		return false;

	std::error_code error;
	if (!filesystem::exists(target, error) || error)
		return false;

	const auto filename = ContentBrowser::GetRenameBaseName(target, filesystem::is_directory(target, error));
	return !error && !filename.empty() && filename.size() < sizeof(m_RenameBuffer);
}

void ContentBrowserPanel::RenameTarget()
{
	if (!CanRenameTarget())
		return;

	filesystem::path target;
	bool inTree = false;
	if (ResolveRenameTarget(target, inTree))
		BeginRename(target, inTree);
}

float ContentBrowserPanel::GetClipboardFade(const filesystem::path& path)
{
	if (m_FileClipboardPaths.empty() || std::ranges::find(m_FileClipboardPaths, path) == m_FileClipboardPaths.end())
		return 0.0f;
	return m_FileClipboardCut ? 0.6f : 0.35f;
}

void ContentBrowserPanel::SetDragPaths(vector<filesystem::path> paths)
{
	m_DragPaths = std::move(paths);
	m_DragAssetCount = m_DragPaths.size();
	m_DragPayload.clear();
	for (const auto& selectedPath : m_DragPaths)
	{
		auto payloadPath = Engine::PlatformPath::ToProjectRelative(selectedPath);
		if (m_DragPaths.size() == 1)
		{
			const auto& root = GetActiveRootForPath(selectedPath);
			payloadPath = root.filename() / selectedPath.lexically_relative(root);
		}
		m_DragPayload += Engine::NormalizePath(payloadPath.wstring());
		m_DragPayload += L'\0';
	}
}

void ContentBrowserPanel::BeginRename(const filesystem::path& path, bool inTree)
{
	std::error_code error;
	const auto filename = ContentBrowser::GetRenameBaseName(path, filesystem::is_directory(path, error));
	if (error || filename.empty() || filename.size() >= sizeof(m_RenameBuffer))
		return;
	m_RenamingPath = path;
	m_RenameInTree = inTree;
	m_RenameFocusRequested = true;
	std::memcpy(m_RenameBuffer, filename.data(), filename.size());
	m_RenameBuffer[filename.size()] = '\0';
}

void ContentBrowserPanel::QueueCreatedAssetRename(const filesystem::path& path)
{
	m_QueuedRenamePath = path;
	RequestRefresh();
}

void ContentBrowserPanel::ProcessQueuedRename()
{
	if (m_QueuedRenamePath.empty() || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
		return;
	const auto path = std::exchange(m_QueuedRenamePath, filesystem::path{});
	if (RequestRevealAsset(path))
		BeginRename(path, false);
}

void ContentBrowserPanel::DrawRenameEditor(const char* id, const filesystem::path& path)
{
	const auto result = ContentBrowser::DrawRenameInput(id, m_RenameBuffer, sizeof(m_RenameBuffer), m_RenameFocusRequested);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("%s", LOCAL_CSTR("ContentBrowser.RenameInputHint"));
	if (result == ContentBrowser::ERenameInputResult::Cancel)
	{
		m_RenamingPath.clear();
		return;
	}
	if (result != ContentBrowser::ERenameInputResult::Submit)
		return;
	std::error_code error;
	filesystem::path target;
	if (!ContentBrowser::TryBuildRenamePath(path, filesystem::is_directory(path, error), m_RenameBuffer, target) || error)
	{
		m_RenameFocusRequested = true;
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL("ContentBrowser.RenameInvalidName"), ELogLevel::Warn);
		return;
	}
	const auto source = path;
	const bool sameSpelling = CompareStringOrdinal(source.c_str(), -1, target.c_str(), -1, TRUE) == CSTR_EQUAL;
	if (filesystem::exists(target, error) && !sameSpelling)
	{
		m_RenameFocusRequested = true;
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL("ContentBrowser.RenameNameExists"), ELogLevel::Warn);
		return;
	}
	m_RenamingPath.clear();
	if (source != target)
		m_SubmittedRename = AssetPathMove{ source, target };
}

