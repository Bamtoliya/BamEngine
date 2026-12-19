#pragma once

#include "Editor_Includes.h"
#include "ImGuiInterface.h"
#include <efsw/efsw.hpp>
#include <atomic>
#include <exception>
#include <future>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <optional>
#include "ModelImporter.h"
#include "ContentBrowserViewModel.h"
#include "PreviewViewportWidget.h"
#include "CommandHistory.h"
#include "AssetReferenceValidator.h"
#include "AssetPathRelocation.h"
#include "ContentBrowserGridItem.h"
#include "TextureMapRole.h"

BEGIN(Editor)

class ContentBrowserFileListener : public efsw::FileWatchListener
{
public:
	// 모든 콘텐츠 브라우저 인스턴스가 감시자 하나를 공유하므로, 변경 알림을 받을 인스턴스의 새로고침 플래그를 등록한다.
	void Subscribe(std::atomic<bool>* refreshFlag);
	void Unsubscribe(std::atomic<bool>* refreshFlag);
	bool HasReferenceChanges() const { return m_HasReferenceChanges.load(); }
	AssetReferenceChanges TakeReferenceChanges();
	void SetProjectWatchId(efsw::WatchID watchId) { m_ProjectWatchId = watchId; }
	void handleFileAction(efsw::WatchID watchid, const std::string& dir, const std::string& filename, efsw::Action action, std::string oldFilename) override;

private:
	void NotifyRefresh();
	std::mutex m_SubscribersMutex;
	std::vector<std::atomic<bool>*> m_Subscribers;
	void QueueReferenceChanges(AssetReferenceChanges changes);
	std::mutex m_ReferenceChangesMutex;
	AssetReferenceChanges m_ReferenceChanges;
	std::atomic<bool> m_HasReferenceChanges{ false };
	efsw::WatchID m_ProjectWatchId = 0;
};

struct FileDropConflict
{
	filesystem::path Source;
	filesystem::path Dest;
};

class ContentBrowserPanel : public IImGui
{
	friend class ContentBrowserGridItem;

public:
	ContentBrowserPanel() = default;
	virtual ~ContentBrowserPanel() = default;
	virtual void Update(f32 dt) override;
	bool ShouldUpdateWhenClosed() const override
	{
		return m_MovePreparationPending || m_DeletionPreparationPending ||
			(m_FileListener && m_FileListener->HasReferenceChanges());
	}
	virtual void Draw() override;
	virtual void ProcessEvent(const SDL_Event* event) override;
	virtual void Free() override;
	virtual EShortcutContext GetShortcutContext() const override { return EShortcutContext::ContentBrowser; }
	void SetRenameTarget(const filesystem::path& path, bool inTree = false)
	{
		m_RenameTargetPath = path;
		m_RenameTargetInTree = inTree;
	}
	bool CanRenameTarget() const;
	void RenameTarget();
	// 복사·잘라내기 대기 중인 경로의 흐림 정도(0이면 대기 대상 아님). 잘라내기가 더 흐리다.
	static float GetClipboardFade(const filesystem::path& path);

#pragma region Request
public:
	void RequestRefresh() { m_NeedsCacheRefresh = true; }
	void RestoreViewState(const std::string& relativeDirectory, float thumbnailSize);
	std::string GetRelativeDirectory() const;
	float GetThumbnailSize() const { return m_ThumbnailSize; }
	bool RequestRevealAsset(const filesystem::path& resourcePath);
	bool IsShowingEngineContent() const { return m_ShowEngineContent; }
	void SetShowEngineContent(bool show);
	const filesystem::path& GetEngineRootPath() const { return m_EngineRootPath; }
	const filesystem::path& GetEditorRootPath() const { return m_EditorRootPath; }
	const filesystem::path& GetActiveRootForPath(const filesystem::path& path) const;
	bool IsExternalUnregisteredDirectory(const filesystem::path& path) const;
	void OpenMountAddModal(const filesystem::path& initialPath = {});
	// 텍스처 파일·폴더(직속 이미지)를 접미사로 묶어 머티리얼 인스턴스 생성 확인 창을 연다.
	void OpenTextureMaterialModal(const std::vector<filesystem::path>& paths);
	void ConvertTexturesToBamtex(const std::vector<filesystem::path>& paths);
	void OpenSpriteSheetBakeModal(const filesystem::path& modelPath);
	void ToggleSequenceExpanded(const std::string& sequenceKey);
	void DrawSequenceContextMenuItem(ImGuiSelectionUserData itemId);
	EPanelMenuCategory GetPanelMenuCategory() const override { return EPanelMenuCategory::Assets; }
	string GetDisplayName() const override;
	static constexpr int32 MaxInstances = 4;
	// 추가 콘텐츠 브라우저를 연다. 닫힌 추가 인스턴스가 있으면 재사용하고, 없으면 새로 만든다.
	static ContentBrowserPanel* OpenAdditional();
	// index(1~)번 추가 인스턴스를 만들어 워크스페이스 대상으로 등록한다. 이미 있으면 그대로 반환한다.
	static ContentBrowserPanel* CreateInstance(int32 index);
	int32 GetInstanceIndex() const { return m_InstanceIndex; }
	// 마지막으로 포커스된 브라우저. 없으면 기본 브라우저.
	static ContentBrowserPanel* GetActive();
#pragma endregion

private:
	EResult OnInitialize(void* arg) override;
	bool ResolveRenameTarget(filesystem::path& path, bool& inTree) const;
	void SetDragPaths(vector<filesystem::path> paths);
	void ApplyBrowserPathRemap(const vector<Engine::FilePathChange>& changes);
	void BeginRename(const filesystem::path& path, bool inTree);
	void DrawRenameEditor(const char* id, const filesystem::path& path);
	void QueueCreatedAssetRename(const filesystem::path& path);
	void ProcessQueuedRename();
	void CreateFolder(const filesystem::path& directory);

#pragma region File Actions
	friend class ContentBrowserTreeItem;

public:
	bool CanStoreSelectedFiles(bool cut) const;
	void StoreSelectedFiles(bool cut);
	bool CanPasteFiles(const filesystem::path& directory) const;
	void PasteFiles(const filesystem::path& directory);
	const filesystem::path& GetCurrentDirectory() const { return m_CurrentDirectory; }
	void NavigateTo(const filesystem::path& directory);
	// 프로젝트 전환 시 프로젝트 애셋 루트·파일 감시를 새 루트로 다시 묶는다.
	void RebindProjectRoot(const filesystem::path& newAssetRoot);
	bool CanDeleteSelectedFiles() const;
	void DeleteSelectedFiles();
	bool CanUndoFileEdit() const;
	bool CanRedoFileEdit() const;
	void UndoFileEdit();
	void RedoFileEdit();

private:
	vector<filesystem::path> GetSelectedFilePaths() const;
	bool CanStoreFiles(const vector<filesystem::path>& paths, bool cut) const;
	bool CanTransferTo(const filesystem::path& directory) const;
	void DrawFileClipboardMenu(const vector<filesystem::path>& paths, const filesystem::path& directory);
	void DrawPathCopyMenu(const vector<filesystem::path>& paths);
	void DrawFolderDropTarget(const filesystem::path& directory);
	void ApplyDirectory(const filesystem::path& directory);
	void StepFolderHistory(bool forward);

	struct FileMove
	{
		filesystem::path Before;
		filesystem::path After;
		BY_HANDLE_FILE_INFORMATION Identity;
	};

	vector<filesystem::path> TransferFiles(const vector<filesystem::path>& paths, const filesystem::path& directory);
	struct AssetMoveBatch
	{
		vector<FileMove> Moves;
		vector<AssetReferenceEdit> References;
		filesystem::path RecoveryDirectory;
		bool SkipReferenceScan = false;
	};
	struct MovePreparationResult
	{
		bool ReferencesReady = false;
		double ElapsedMs = 0.0;
		AssetReferenceImpact Impact;
		vector<AssetReferenceEdit> References;
	};
	struct DeletionPreparationResult
	{
		double ElapsedMs = 0.0;
		AssetReferenceImpact Impact;
		std::exception_ptr Error;
	};
	bool ReplayAssetMove(const AssetMoveBatch& batch, bool forward);
	bool CanApplyAssetMove(const vector<FileMove>& moves, const vector<AssetReferenceEdit>& references,
		AssetMoveBlock* outBlock = nullptr) const;
	bool PrepareAssetMove(const vector<FileMove>& moves, const vector<AssetReferenceEdit>& references,
		bool forward, AssetPathRelocation& relocation, AssetMoveBlock* outBlock = nullptr) const;
	void DrawFileMoveBlockReason() const;
	void QueueFileMove(const vector<filesystem::path>& paths, const filesystem::path& directory, bool fromClipboard);
	void QueueAssetPathChanges(const vector<AssetPathMove>& moves, bool fromClipboard, bool rename);
	void RemapBrowserPaths(const vector<FileMove>& moves, bool forward);
	void DrawFileMoveConfirmation();
	void DrawFileMovePaths() const;
	void ConfirmFileMove();
	void ClearPendingFileMove();
	void ProcessMovePreparation();
	bool CanUseFileCommands() const;
	bool CanDeleteFiles(const vector<filesystem::path>& paths) const;
	void DrawFileDeletionConfirmation();
	void DrawFileReferenceImpact(const AssetReferenceImpact& impact, const char* countKey) const;
	void QueueFileDeletion(const vector<filesystem::path>& paths);
	void ProcessDeletionPreparation();
	void DeleteFiles(vector<FileMove> moves);
	filesystem::path FileHistoryRoot() const;
	filesystem::path CreateFileHistoryBatch() const;
	bool ReplayFileMoves(const vector<FileMove>& moves, bool forward);
	void SubmitFileMoves(vector<FileMove> moves, const char* label, bool execute);
	void FinishFileHistoryOperation();

	CommandHistory m_FileHistory;
	bool m_FileHistoryInvalid = false;
	vector<FileMove> m_PendingFileDeletion;
	AssetReferenceImpact m_DeletionImpact;
	std::future<DeletionPreparationResult> m_DeletionPreparation;
	std::jthread m_DeletionPreparationWorker;
	bool m_DeletionPreparationPending = false;
	bool m_DeletionPreparationCancelled = false;
	vector<FileMove> m_PendingFileMove;
	vector<filesystem::path> m_MoveSourcePaths;
	filesystem::path m_MoveDestination;
	BY_HANDLE_FILE_INFORMATION m_MoveDestinationIdentity{};
	bool m_MoveFromClipboard = false;
	bool m_PendingRename = false;
	AssetReferenceImpact m_MoveImpact;
	vector<AssetReferenceEdit> m_MoveReferences;
	bool m_MoveReferencesReady = false;
	bool m_MoveIdentityMode = false;
	bool m_MoveDocumentsAvailable = false;
	AssetMoveBlock m_MoveBlock;
	std::future<MovePreparationResult> m_MovePreparation;
	bool m_MovePreparationPending = false;
	bool m_MovePreparationCancelled = false;
	vector<filesystem::path> m_BackFolders;
	vector<filesystem::path> m_ForwardFolders;
	// 복사·잘라내기 클립보드와 드래그 대상은 인스턴스 사이에서 공유한다(창 사이 붙여넣기·드래그 이동).
	static inline vector<filesystem::path> m_FileClipboardPaths;
	static inline bool m_FileClipboardCut = false;
	static inline vector<filesystem::path> m_DragPaths;
	filesystem::path m_PendingFileDropDirectory;
#pragma endregion

#pragma region TreeView
private:
	void DrawDirectoryTree(const filesystem::path& path, const filesystem::path& rootPath);
	void DrawExternalMountsTree();
	void DrawMountAddModal();
	void DrawTextureMaterialModal();
	void CreateTextureMaterials();
#pragma endregion

#pragma region GridView
private:
	void DrawGrid(bool enterPressed);
private:
	void BackButton();
	void RefreshButton();
	void DrawDirectoryGrid();
	void GridViewContextMenu(const filesystem::path& path);
	void AddressBar(float width);
	void StartAddressBarEdit();
	void NavigateToAddress(const char* inputBuffer);
	void DrawExternalFolderNoticeBar();
private:
	bool SearchBar();
private:
	void ContentFilter();
private:
	struct GridSelectionItem
	{
		filesystem::path Path;
		ImGuiSelectionUserData Id = 0;
		size_t SourceIndex = 0;
		bool IsDirectory = false;
		bool IsReadOnly = false;
		std::string CacheKey;
		std::string ImGuiIdStr;
		ContentBrowserGridItem::AssetVisualDesc Visual;
		std::string SequenceKey;
		size_t SequenceCount = 0;
		std::string TruncatedName;
		float TruncatedKey = -1.0f;
	};
	void DrawGridItem(const filesystem::directory_entry& directoryEntry, GridSelectionItem& item, ImDrawListSplitter* splitter = nullptr);
	vector<filesystem::path> GetInteractionPaths(ImGuiSelectionUserData itemId, const filesystem::path& path) const;
	void RebuildGridItems(const vector<filesystem::directory_entry>& source);
	void ApplyGridSelectionRequests(const ImGuiMultiSelectIO& selection);
private:
	void FileConfilictPopup();
#pragma endregion

#pragma region Helper Functions
private:
	void RefreshCacheIfNeeded();
	void OnExteranalDropped(const vector<string>& droppedFiles);
private:
	filesystem::path GenerateUniqueAssetPath(const filesystem::path& directory, const wstring& baseStem, const wstring& extension);
	void DrawCreateMenu(const filesystem::path& directory);
#pragma endregion

#pragma region Workspace Settings
public:
	void CaptureState(EditorWorkspace& workspace) const override;
	void RestoreState(const EditorWorkspace& workspace) override;
#pragma endregion

#pragma region Member Variable
private:
	static inline ContentBrowserPanel* s_LastFocused = nullptr;
	int32 m_InstanceIndex = 0;
	string m_WindowIdSuffix;
	filesystem::path m_RootPath;
	filesystem::path m_EngineRootPath;
	filesystem::path m_EditorRootPath;
	bool m_HasEngineRootDir = false;
	bool m_HasEditorRootDir = false;
	filesystem::path m_CurrentDirectory;
	filesystem::path m_LastDirectory;
	bool m_NeedToExpandTree = false;
	bool m_ShowEngineContent = true;
	bool m_GroupSequences = true;
	bool m_GridGroupSequences = true;
	std::unordered_set<std::string> m_ExpandedSequenceKeys;
	float m_FolderTreeWidth = 250.0f;
private:
	filesystem::path m_RenameTargetPath;
	filesystem::path m_RenamingPath;
	filesystem::path m_QueuedRenamePath;
	std::optional<AssetPathMove> m_SubmittedRename;
	bool m_RenameTargetInTree = false;
	bool m_RenameInTree = false;
	bool m_RenameFocusRequested = false;
	vector<filesystem::path> m_InteractionPaths;
	vector<filesystem::path> m_ContextMenuPaths;
	static inline wstring m_DragPayload;
	static inline size_t m_DragAssetCount = 0;
	char m_RenameBuffer[256];
private:
	bool m_GridItemsDirty = true;
	bool m_GridUsesSearch = false;
	bool m_GridShowsEngineContent = true;
	uint32 m_GridFilterMask = 0;
	vector<GridSelectionItem> m_GridSelectionItems;
	std::unordered_map<ImGuiSelectionUserData, int> m_GridSelectionIndices;
	std::unordered_set<ImGuiSelectionUserData> m_SelectedGridIds;
	ImGuiSelectionUserData m_NextGridSelectionId = 0;
private:
	f32 m_ThumbnailSize = 64.0f;
	f32 m_Padding = 16.0f;
private:
	char m_SearchBuffer[256];
	uint32 m_FilterMask = 0;
	string m_LastSearchString;
	bool m_SearchAllFolders = false;
	vector<filesystem::directory_entry> m_SearchResults;
private:
	Engine::DelegateHandle m_AsyncCompletionHandle = 0;
	map<filesystem::path, vector<filesystem::path>> m_CachedSubdirectories;
	vector<filesystem::directory_entry> m_CachedEntries;
	filesystem::path m_LastWatchedDirectory;
	// 파일 감시자는 모든 인스턴스가 공유한다. 마지막 인스턴스가 해제될 때 삭제한다.
	static inline efsw::FileWatcher* s_FileWatcher = nullptr;
	static inline class ContentBrowserFileListener* s_FileListener = nullptr;
	static inline efsw::WatchID s_WatchID = 0;
	static inline efsw::WatchID s_EngineWatchID = 0;
	static inline efsw::WatchID s_EditorWatchID = 0;
	static inline filesystem::path s_WatchedProjectRoot;
	static inline int32 s_WatcherUsers = 0;
	class ContentBrowserFileListener* m_FileListener = nullptr;
	atomic<bool> m_NeedsCacheRefresh = { false };
private:
	bool m_OpenConflictPopup = false;
	bool m_ApplyToAllConflicts = false;
	vector<FileDropConflict> m_PendingConflicts;
private:
	// 모델 임포트 옵션 모달 상태
	bool m_OpenModelImportModal = false;
	filesystem::path m_PendingModelImportPath;
	filesystem::path m_PendingModelDestDir;
	ModelImportDesc m_CurrentModelImportDesc;
	// 모델 임포트 옵션 모달 및 3D 프리뷰어
	bool m_IsImportModalActive = false;
	PreviewViewportWidget m_ImportPreviewWidget;
	Engine::Entity m_ImportPreviewEntity{};
private:
	filesystem::path m_RevealedAssetPath;
	bool m_RevealScrollPending = false;
private:
	// 폴더 트리 노드별 읽기 전용 여부 캐시 (경로 정규화 비용을 프레임마다 반복하지 않기 위함)
	std::unordered_map<std::wstring, bool> m_ReadOnlyCache;
private:
	bool m_AddressBarEditing = false;
	bool m_AddressBarSetFocus = false;
	char m_AddressBarInputBuffer[1024] = {};
private:
	bool m_OpenMountAddModal = false;
	char m_MountNameBuffer[128] = {};
	char m_MountPathBuffer[512] = {};
	bool m_MountReadOnly = true;
	bool m_MountShowUnderAssets = false;
	std::string m_MountError;
	bool m_OpenTextureMaterialModal = false;
	bool m_TextureMaterialUseParallax = true;
	TextureMapGrouping m_TextureMaterialGrouping;
private:
	void DrawSpriteSheetBakeModal();
	bool m_OpenSpriteSheetBakeModal = false;
	filesystem::path m_SpriteBakeModelPath;
	int32 m_SpriteBakeFrameWidth = 64;
	int32 m_SpriteBakeFrameHeight = 64;
	int32 m_SpriteBakeDirections = 8;
	int32 m_SpriteBakeFramesPerDirection = 1;
	int32 m_SpriteBakeColumns = 8;
	int32 m_SpriteBakePadding = 2;
	vec2 m_SpriteBakePivot = { 0.5f, 0.5f };
	char m_SpriteBakeOutputPngBuffer[512] = {};
	std::string m_SpriteBakeError;
	ContentBrowserViewModel m_ViewModel;
#pragma endregion
};
END
