#include "ContentBrowserPanelInternal.h"

bool ContentBrowserPanel::CanStoreSelectedFiles(bool cut) const
{
	return m_CurrentDirectory == m_LastWatchedDirectory && CanStoreFiles(GetSelectedFilePaths(), cut);
}

void ContentBrowserPanel::StoreSelectedFiles(bool cut)
{
	auto paths = GetSelectedFilePaths();
	if (m_CurrentDirectory == m_LastWatchedDirectory && CanStoreFiles(paths, cut))
	{
		m_FileClipboardPaths = std::move(paths);
		m_FileClipboardCut = cut;
	}
}

static void CheckContentBrowserEntry(const filesystem::path& path)
{
	const auto nativePath = filesystem::path(path).make_preferred();
	const DWORD attributes = GetFileAttributesW(nativePath.c_str());
	if (attributes == INVALID_FILE_ATTRIBUTES)
	{
		throw filesystem::filesystem_error("GetFileAttributesW", path,
			{ static_cast<int>(GetLastError()), std::system_category() });
	}
	if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
	{
		throw filesystem::filesystem_error("Reparse point", path,
			std::make_error_code(std::errc::operation_not_supported));
	}
}

void Editor::ContentBrowserPanelDetail::CheckContentBrowserPath(const filesystem::path& path, const filesystem::path& root)
{
	for (auto current = path; ContentBrowserPathWithin(current, root); current = current.parent_path())
	{
		CheckContentBrowserEntry(current);
		if (ContentBrowserPathWithin(root, current))
			break;
	}
}

static bool IsBrowserCaseOnlyRename(const filesystem::path& source, const filesystem::path& target)
{
	return source.native() != target.native() &&
		CompareStringOrdinal(source.c_str(), -1, target.c_str(), -1, TRUE) == CSTR_EQUAL;
}

static void MoveContentBrowserPath(const filesystem::path& source, const filesystem::path& target,
	bool* historyInvalid = nullptr)
{
	const auto nativeSource = filesystem::path(source).make_preferred();
	const auto nativeTarget = filesystem::path(target).make_preferred();
	if (IsBrowserCaseOnlyRename(nativeSource, nativeTarget))
	{
		const auto prefix = L".bam-rename-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
			std::to_wstring(GetTickCount64()) + L"-";
		for (size_t index = 0; index < 128; ++index)
		{
			const auto staging = nativeSource.parent_path() / (prefix + std::to_wstring(index));
			if (!MoveFileExW(nativeSource.c_str(), staging.c_str(), 0))
			{
				const DWORD error = GetLastError();
				if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS)
					continue;
				throw filesystem::filesystem_error("Stage case rename", source, staging,
					{ static_cast<int>(error), std::system_category() });
			}
			if (MoveFileExW(staging.c_str(), nativeTarget.c_str(), 0))
				return;
			const DWORD error = GetLastError();
			if (!MoveFileExW(staging.c_str(), nativeSource.c_str(), 0))
			{
				if (historyInvalid)
					*historyInvalid = true;
				EDITOR_LOG_ERROR("Case rename rollback failed. Original asset remains at {}",
					Engine::Unicode::WideToUtf8(staging.wstring()));
			}
			throw filesystem::filesystem_error("Complete case rename", staging, target,
				{ static_cast<int>(error), std::system_category() });
		}
		throw filesystem::filesystem_error("No staging path for case rename", source,
			std::make_error_code(std::errc::file_exists));
	}
	if (!MoveFileExW(nativeSource.c_str(), nativeTarget.c_str(), 0))
	{
		throw filesystem::filesystem_error("MoveFileExW", source, target,
			{ static_cast<int>(GetLastError()), std::system_category() });
	}
}

// 파일을 옮길 때 ID 메타데이터를 함께 옮기고, 하나라도 실패하면 원래 위치로 되돌린다.
static void MoveContentBrowserEntry(const filesystem::path& source, const filesystem::path& target,
	bool* historyInvalid = nullptr)
{
	const auto sourceMetadata = Editor::GetAssetIdentityMetadataPath(source);
	const auto targetMetadata = Editor::GetAssetIdentityMetadataPath(target);
	std::error_code error;
	const bool carryMetadata = sourceMetadata && targetMetadata &&
		filesystem::is_regular_file(filesystem::symlink_status(source, error)) &&
		filesystem::exists(filesystem::symlink_status(*sourceMetadata, error));
	if (!carryMetadata)
	{
		MoveContentBrowserPath(source, target, historyInvalid);
		return;
	}

	CheckContentBrowserEntry(*sourceMetadata);
	if (filesystem::exists(filesystem::symlink_status(*targetMetadata, error)) &&
		!IsBrowserCaseOnlyRename(*sourceMetadata, *targetMetadata))
	{
		throw filesystem::filesystem_error("Asset identity metadata target exists", *sourceMetadata, *targetMetadata,
			std::make_error_code(std::errc::file_exists));
	}

	MoveContentBrowserPath(source, target, historyInvalid);
	try
	{
		MoveContentBrowserPath(*sourceMetadata, *targetMetadata, historyInvalid);
	}
	catch (...)
	{
		try
		{
			MoveContentBrowserPath(target, source, historyInvalid);
		}
		catch (const filesystem::filesystem_error& rollbackError)
		{
			if (historyInvalid)
				*historyInvalid = true;
			EDITOR_LOG_ERROR("Asset identity metadata move rollback failed: {}", rollbackError.what());
		}
		throw;
	}
}

BY_HANDLE_FILE_INFORMATION Editor::ContentBrowserPanelDetail::ReadBrowserFileIdentity(const filesystem::path& path)
{
	const auto native = filesystem::path(path).make_preferred();
	const HANDLE handle = CreateFileW(native.c_str(), FILE_READ_ATTRIBUTES,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
		FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
	if (handle == INVALID_HANDLE_VALUE)
		throw filesystem::filesystem_error("Open file for history", path,
			{ static_cast<int>(GetLastError()), std::system_category() });

	BY_HANDLE_FILE_INFORMATION result{};
	const BOOL read = GetFileInformationByHandle(handle, &result);
	const DWORD error = read ? ERROR_SUCCESS : GetLastError();
	CloseHandle(handle);
	if (!read)
		throw filesystem::filesystem_error("Read file identity", path, { static_cast<int>(error), std::system_category() });

	if ((result.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
		throw filesystem::filesystem_error("Reparse point", path, std::make_error_code(std::errc::operation_not_supported));
	return result;
}

static bool SameBrowserFile(const BY_HANDLE_FILE_INFORMATION& lhs, const BY_HANDLE_FILE_INFORMATION& rhs)
{
	return lhs.dwVolumeSerialNumber == rhs.dwVolumeSerialNumber &&
		lhs.nFileIndexHigh == rhs.nFileIndexHigh && lhs.nFileIndexLow == rhs.nFileIndexLow;
}

bool Editor::ContentBrowserPanelDetail::BrowserPathHasSelectedParent(const filesystem::path& source, const vector<filesystem::path>& paths)
{
	return std::ranges::any_of(paths, [&source](const auto& candidate)
	{
		const auto parent = candidate.lexically_normal();
		return ContentBrowserPathWithin(source, parent) && !ContentBrowserPathWithin(parent, source);
	});
}

static void CheckBrowserTransferTree(const filesystem::path& source, const filesystem::path& target, bool move)
{
	const auto check = [move](const auto& from, const auto& to)
	{
		CheckContentBrowserEntry(from);
		if (Engine::PlatformPath::IsReadOnlyTarget(to) || (move && Engine::PlatformPath::IsReadOnlyTarget(from)))
			throw filesystem::filesystem_error("Read-only asset", from, to,
				std::make_error_code(std::errc::permission_denied));
	};

	check(source, target);
	if (filesystem::is_directory(source))
	{
		for (const auto& entry : filesystem::recursive_directory_iterator(source))
			check(entry.path(), target / entry.path().lexically_relative(source));
	}
}

static BY_HANDLE_FILE_INFORMATION CopyContentBrowserEntry(const filesystem::path& source, const filesystem::path& target)
{
	filesystem::path staging;
	for (int index = 0; index < 128; ++index)
	{
		const auto candidate = target.parent_path() / (L".bam-copy-tmp-" + std::to_wstring(index));
		std::error_code error;
		if (filesystem::create_directory(candidate, error))
		{
			staging = candidate;
			break;
		}
		if (error && error != std::errc::file_exists)
			throw filesystem::filesystem_error("Create copy staging directory", candidate, error);
	}
	if (staging.empty())
	{
		throw filesystem::filesystem_error("Reserve copy staging directory", target,
			std::make_error_code(std::errc::file_exists));
	}

	const auto cleanup = [&staging]()
		{
			std::error_code error;
			filesystem::remove_all(staging, error);
			if (error)
				EDITOR_LOG_WARN("Copy staging cleanup failed: {}", Engine::Unicode::WideToUtf8(staging.wstring()));
		};

	BY_HANDLE_FILE_INFORMATION identity{};
	try
	{
		const auto stagedEntry = staging / L"entry";
		filesystem::copy(source, stagedEntry, filesystem::copy_options::recursive);
		// 복사본은 새 에셋이므로 원본의 ID 메타데이터를 가져오지 않는다.
		if (filesystem::is_directory(stagedEntry))
		{
			std::vector<filesystem::path> copiedMetadata;
			for (const auto& entry : filesystem::recursive_directory_iterator(stagedEntry))
			{
				if (Editor::IsAssetIdentityMetadataPath(entry.path()) && entry.is_regular_file())
					copiedMetadata.push_back(entry.path());
			}
			for (const auto& metadata : copiedMetadata)
				filesystem::remove(metadata);
		}
		identity = ReadBrowserFileIdentity(stagedEntry);
		MoveContentBrowserEntry(stagedEntry, target);
	}
	catch (...)
	{
		cleanup();
		throw;
	}
	cleanup();
	return identity;
}

bool ContentBrowserPanel::CanTransferTo(const filesystem::path& directory) const
{
	return CanUseFileCommands() &&
		ContentBrowserPathWithin(directory.lexically_normal(), m_RootPath.lexically_normal()) &&
		!Engine::PlatformPath::IsReadOnlyTarget(directory);
}

bool ContentBrowserPanel::CanPasteFiles(const filesystem::path& directory) const
{
	return !m_FileClipboardPaths.empty() && CanTransferTo(directory);
}

void ContentBrowserPanel::PasteFiles(const filesystem::path& directory)
{
	if (!CanPasteFiles(directory))
		return;

	if (m_FileClipboardCut)
		QueueFileMove(m_FileClipboardPaths, directory, true);
	else
		TransferFiles(m_FileClipboardPaths, directory);
}

void ContentBrowserPanel::QueueFileMove(const vector<filesystem::path>& paths, const filesystem::path& directory,
	bool fromClipboard)
{
	if (paths.empty() || !m_PendingFileMove.empty() || !m_PendingFileDeletion.empty() ||
		m_DeletionPreparationPending)
		return;
	vector<AssetPathMove> moves;
	for (const auto& path : paths)
	{
		const auto source = path.lexically_normal();
		if (!BrowserPathHasSelectedParent(source, paths))
			moves.push_back({ source, directory.lexically_normal() / source.filename() });
	}
	QueueAssetPathChanges(moves, fromClipboard, false);
	if (!m_PendingFileMove.empty())
		m_MoveSourcePaths = paths;
}

void ContentBrowserPanel::QueueAssetPathChanges(const vector<AssetPathMove>& paths, bool fromClipboard, bool rename)
{
	if (paths.empty() || !m_PendingFileMove.empty() || !m_PendingFileDeletion.empty() ||
		m_MovePreparationPending || m_MovePreparation.valid() || m_DeletionPreparationPending)
		return;
	try
	{
		const auto destination = paths.front().After.parent_path().lexically_normal();
		if (!CanTransferTo(destination))
			return;
		CheckContentBrowserPath(destination, m_RootPath.lexically_normal());
		if (!filesystem::is_directory(destination))
			throw filesystem::filesystem_error("Move destination is not a directory", destination,
				std::make_error_code(std::errc::not_a_directory));
		const auto destinationIdentity = ReadBrowserFileIdentity(destination);
		vector<FileMove> moves;
		vector<filesystem::path> sources;
		const bool onlyEmptyDirectories = std::ranges::all_of(paths, [](const auto& change)
		{
			std::error_code error;
			if (!filesystem::is_directory(change.Before, error) || error)
				return false;
			const filesystem::directory_iterator entries(change.Before, error);
			return !error && entries == filesystem::directory_iterator{};
		});
		for (const auto& change : paths)
		{
			const auto source = change.Before.lexically_normal();
			const auto target = change.After.lexically_normal();
			if (!CanTransferTo(source.parent_path()) || target.parent_path() != destination ||
				ContentBrowserPathWithin(destination, source))
				throw filesystem::filesystem_error("Invalid move source or destination", source, target,
					std::make_error_code(std::errc::invalid_argument));
			CheckContentBrowserPath(source, m_RootPath.lexically_normal());
			moves.push_back({ source, target, ReadBrowserFileIdentity(source) });
			sources.push_back(source);
		}
		m_MoveSourcePaths = std::move(sources);
		m_MoveDestination = destination;
		m_MoveDestinationIdentity = destinationIdentity;
		m_MoveFromClipboard = fromClipboard;
		m_PendingRename = rename;
		m_PendingFileMove = std::move(moves);
		m_MoveImpact = {};
		m_MoveReferences.clear();
		m_MoveReferencesReady = false;
		m_MoveIdentityMode = false;
		m_MoveDocumentsAvailable = false;
		m_MoveBlock = {};
		m_MovePreparationCancelled = false;

		if (!onlyEmptyDirectories)
		{
			std::error_code idError;
			const auto assetRoot = filesystem::canonical(Engine::PlatformPath::GetProjectAssetRoot(), idError);
			if (!idError && filesystem::is_directory(assetRoot, idError))
			{
				bool issuedAny = false;
				const auto ensureIdForFile = [&](const filesystem::path& filePath)
				{
					if (IsAssetIdentityMetadataPath(filePath))
						return;
					Engine::AssetId id;
					bool created = false;
					std::error_code ensureError;
					if (EnsureAssetIdentityMetadataFile(assetRoot, filePath, id, created, ensureError) ==
						AssetIdentityMetadataResult::Success && created)
					{
						issuedAny = true;
					}
				};
				for (const auto& change : paths)
				{
					const auto before = filesystem::canonical(change.Before, idError);
					if (idError)
						continue;
					const auto status = filesystem::symlink_status(before, idError);
					if (idError || filesystem::is_symlink(status))
						continue;
					if (filesystem::is_regular_file(status))
						ensureIdForFile(before);
					else if (filesystem::is_directory(status))
					{
						std::error_code iterError;
						for (auto entry = filesystem::recursive_directory_iterator(
							before, filesystem::directory_options::skip_permission_denied, iterError);
							!iterError && entry != filesystem::recursive_directory_iterator{}; entry.increment(iterError))
						{
							const auto entryStatus = entry->symlink_status(idError);
							if (!idError && !filesystem::is_symlink(entryStatus) &&
								filesystem::is_regular_file(entryStatus))
								ensureIdForFile(entry->path());
						}
					}
				}
				if (issuedAny)
					AssetManager::Get().RebuildAssetIdentityIndex(assetRoot);
			}
		}

		const bool identityReady = !onlyEmptyDirectories && AssetReferenceValidator::CanSkipMoveReferenceScan(paths);
		if (onlyEmptyDirectories || identityReady)
		{
			m_MoveIdentityMode = identityReady;
			if (identityReady)
			{
				m_MoveReferencesReady = true;
				m_MoveImpact = { {}, true };
			}
			else
			{
				const auto referenceStart = std::chrono::steady_clock::now();
				m_MoveReferencesReady = AssetReferenceValidator::PrepareMoveReferences(paths, m_MoveReferences, &m_MoveImpact);
				AssetManager::Get().RecordAssetReferenceTiming(
					AssetReferenceTimingKind::MovePreparation, ImGui::GetFrameCount(), referenceStart);
			}
			m_MoveDocumentsAvailable = m_MoveReferencesReady &&
				CanApplyAssetMove(m_PendingFileMove, m_MoveReferences, &m_MoveBlock);
			if (m_MoveReferencesReady && m_MoveDocumentsAvailable &&
				(identityReady || (rename && m_MoveImpact.References.empty())))
				ConfirmFileMove();
			return;
		}

		// Resolve lazy path roots on the editor thread before using them on a worker.
		PrimeAssetReferencePathRoots();
		m_MovePreparationPending = true;
		m_MovePreparation = std::async(std::launch::async, [paths]
		{
			MovePreparationResult result;
			const auto started = std::chrono::steady_clock::now();
			result.ReferencesReady = AssetReferenceValidator::PrepareMoveReferences(
				paths, result.References, &result.Impact);
			result.ElapsedMs = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - started).count();
			return result;
		});
	}
	catch (const filesystem::filesystem_error& error)
	{
		EDITOR_LOG_WARN("Could not prepare file move: {}", error.what());
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL("ContentBrowser.FileHistoryFailed"), ELogLevel::Warn);
	}
	catch (const std::exception& error)
	{
		m_MovePreparationPending = false;
		m_MoveReferencesReady = false;
		m_MoveImpact.IsComplete = false;
		m_MoveDocumentsAvailable = false;
		EDITOR_LOG_WARN("Could not start asset move preparation: {}", error.what());
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL("ContentBrowser.MoveReferenceScanFailed"), ELogLevel::Warn);
	}
}

void ContentBrowserPanel::ClearPendingFileMove()
{
	if (m_MovePreparationPending)
		m_MovePreparationCancelled = true;
	m_PendingFileMove.clear();
	m_MoveSourcePaths.clear();
	m_MoveDestination.clear();
	m_MoveDestinationIdentity = {};
	m_MoveFromClipboard = false;
	m_PendingRename = false;
	m_MoveImpact = {};
	m_MoveReferences.clear();
	m_MoveReferencesReady = false;
	m_MoveDocumentsAvailable = false;
	m_MoveBlock = {};
}

void ContentBrowserPanel::ConfirmFileMove()
{
	try
	{
		if (m_MovePreparationPending)
			return;
		CheckContentBrowserPath(m_MoveDestination, m_RootPath.lexically_normal());
		if (!SameBrowserFile(ReadBrowserFileIdentity(m_MoveDestination), m_MoveDestinationIdentity))
			throw filesystem::filesystem_error("Move destination changed after confirmation", m_MoveDestination,
				std::make_error_code(std::errc::state_not_recoverable));

		if (!m_MoveReferencesReady)
			throw filesystem::filesystem_error("Move reference preparation failed", m_MoveDestination,
				std::make_error_code(std::errc::state_not_recoverable));
		auto batch = std::make_shared<AssetMoveBatch>();
		batch->Moves = m_PendingFileMove;
		batch->References = m_MoveReferences;
		batch->SkipReferenceScan = m_MoveIdentityMode;
		if (!batch->References.empty())
			batch->RecoveryDirectory = CreateFileHistoryBatch();
		const bool clearClipboard = m_MoveFromClipboard && m_FileClipboardCut && m_FileClipboardPaths == m_MoveSourcePaths;
		const char* label = m_PendingRename ? "ContentBrowser.FileRename" : "ContentBrowser.FileMove";
		auto command = std::make_unique<CallbackEditorCommand>(label,
			[this, batch]() { return ReplayAssetMove(*batch, true); },
			[this, batch]() { return ReplayAssetMove(*batch, false); });
		const bool succeeded = m_FileHistory.Execute(std::move(command));
		FinishFileHistoryOperation();
		if (succeeded && clearClipboard)
		{
			m_FileClipboardPaths.clear();
		}
		if (succeeded)
			NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
				LOCAL_FMT(m_PendingRename ? "ContentBrowser.RenameFilesResult" : "ContentBrowser.MoveFilesResult",
					batch->Moves.size(), batch->References.size()), ELogLevel::Info);
	}
	catch (const filesystem::filesystem_error& error)
	{
		EDITOR_LOG_WARN("Could not confirm file move: {}", error.what());
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL("ContentBrowser.FileHistoryFailed"), ELogLevel::Warn);
	}
	ClearPendingFileMove();
}

void ContentBrowserPanel::DrawFileMoveConfirmation()
{
	if (m_PendingFileMove.empty())
		return;

	const char* titleKey = m_PendingRename ? "ContentBrowser.RenameFilesTitle" : "ContentBrowser.MoveFilesTitle";
	const auto title = LOCAL_LABEL(titleKey);
	if (!ImGui::IsPopupOpen(title.c_str()))
		ImGui::OpenPopup(title.c_str());
	if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		return;

	ImGui::TextUnformatted(LOCAL_FMT(m_PendingRename ? "ContentBrowser.RenameFilesConfirm" : "ContentBrowser.MoveFilesConfirm",
		m_PendingFileMove.size()).c_str());
	DrawFileMovePaths();
	if (m_MovePreparationPending)
		ImGui::TextWrapped("%s", LOCAL_CSTR("ContentBrowser.MoveReferenceScanPending"));
	else
	{
		if (!m_MoveReferences.empty())
			ImGui::TextWrapped("%s", LOCAL_CSTR("ContentBrowser.MoveReferencesNotice"));
		DrawFileReferenceImpact(m_MoveImpact,
			m_PendingRename ? "ContentBrowser.RenameImpactCount" : "ContentBrowser.MoveImpactCount");
	}
	const bool documentsAvailable = m_MoveDocumentsAvailable;
	if (!m_MovePreparationPending && !m_MoveReferencesReady)
		ImGui::TextWrapped("%s", LOCAL_CSTR("ContentBrowser.MoveReferenceScanFailed"));
	if (!m_MovePreparationPending && !documentsAvailable)
		DrawFileMoveBlockReason();
	const EditorUI::DialogAction actions[] = {
		{ "EditorCommon.Cancel" },
		{ titleKey, !m_MovePreparationPending && CanTransferTo(m_MoveDestination) &&
			m_MoveReferencesReady && documentsAvailable }
	};
	const int action = EditorUI::DialogButtonBar("ContentBrowserMoveActions", actions, IM_ARRAYSIZE(actions));
	if (action >= 0)
	{
		ImGui::CloseCurrentPopup();
		if (action == 1)
			ConfirmFileMove();
		else
			ClearPendingFileMove();
	}
	ImGui::EndPopup();
}

void ContentBrowserPanel::DrawFileMovePaths() const
{
	const float width = std::min(ImGui::GetFontSize() * 42.0f, ImGui::GetMainViewport()->WorkSize.x * 0.85f);
	const float height = static_cast<float>(std::min<size_t>(m_PendingFileMove.size(), 4) + 1) *
		ImGui::GetFrameHeightWithSpacing();
	const auto flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame;
	if (!ImGui::BeginTable("MoveFilePaths", 2, flags, ImVec2(width, height)))
		return;

	ImGui::TableSetupColumn(LOCAL_LABEL("ContentBrowser.MoveSource").c_str());
	ImGui::TableSetupColumn(LOCAL_LABEL("ContentBrowser.MoveDestination").c_str());
	ImGui::TableHeadersRow();
	ImGuiListClipper clipper;
	clipper.Begin(static_cast<int>(m_PendingFileMove.size()));
	while (clipper.Step())
	{
		for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			const auto source = Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(m_PendingFileMove[index].Before));
			EditorUI::TextEllipsis(source.c_str());
			ImGui::TableSetColumnIndex(1);
			const auto target = Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(m_PendingFileMove[index].After));
			EditorUI::TextEllipsis(target.c_str());
		}
	}
	ImGui::EndTable();
}

vector<filesystem::path> ContentBrowserPanel::TransferFiles(const vector<filesystem::path>& paths,
	const filesystem::path& directory)
{
	const auto destination = directory.lexically_normal();
	vector<filesystem::path> failed;
	vector<FileMove> changes;
	changes.reserve(paths.size());
	filesystem::path copyBatch;
	size_t copySlot = 0;

	for (const auto& path : paths)
	{
		const auto source = path.lexically_normal();
		if (BrowserPathHasSelectedParent(source, paths))
			continue;

		try
		{
			const auto root = GetActiveRootForPath(source).lexically_normal();
			if (!CanTransferTo(destination) || !ContentBrowserPathWithin(source, root) ||
				ContentBrowserPathWithin(root, source) || ContentBrowserPathWithin(destination, source))
			{
				throw filesystem::filesystem_error("Invalid source or destination", source, destination,
					std::make_error_code(std::errc::invalid_argument));
			}

			CheckContentBrowserPath(source, root);
			CheckContentBrowserPath(destination, m_RootPath.lexically_normal());

			const bool isDirectory = filesystem::is_directory(source);
			auto target = destination / source.filename();
			if (ContentBrowserPathWithin(destination, source.parent_path()) &&
				ContentBrowserPathWithin(source.parent_path(), destination))
			{
				auto stem = isDirectory ? source.filename() : source.stem();
				auto extension = isDirectory ? wstring{} : source.extension().wstring();
				if (extension == L".json" && stem.has_extension())
				{
					extension = stem.extension().wstring() + extension;
					stem = stem.stem();
				}
				target = GenerateUniqueAssetPath(destination, stem.wstring(), extension);
			}

			CheckBrowserTransferTree(source, target, false);
			if (copyBatch.empty())
				copyBatch = CreateFileHistoryBatch();
			if (ReadBrowserFileIdentity(copyBatch).dwVolumeSerialNumber !=
				ReadBrowserFileIdentity(destination).dwVolumeSerialNumber)
			{
				throw filesystem::filesystem_error("File history on another volume", destination,
					std::make_error_code(std::errc::cross_device_link));
			}

			const auto slot = copyBatch / std::to_wstring(copySlot++);
			filesystem::create_directory(slot);
			FileMove entry{ slot / target.filename(), target, {} };
			entry.Identity = CopyContentBrowserEntry(source, target);
			changes.push_back(std::move(entry));
		}
		catch (const filesystem::filesystem_error& error)
		{
			failed.push_back(path);
			EDITOR_LOG_WARN("Asset transfer failed for {}: {}", Engine::Unicode::WideToUtf8(source.wstring()),
				error.code().message());
		}
	}

	const size_t succeeded = changes.size();
	if (succeeded > 0)
	{
		RequestRefresh();
		SubmitFileMoves(std::move(changes), "ContentBrowser.FileCopy", false);
	}

	const char* resultKey = "ContentBrowser.CopyFilesResult";
	NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
		LOCAL_FMT(resultKey, succeeded, failed.size()),
		failed.empty() ? ELogLevel::Info : ELogLevel::Warn, 5.0f);
	return failed;
}

filesystem::path ContentBrowserPanel::FileHistoryRoot() const
{
	return (Engine::PlatformPath::GetProjectRoot() / L".bam" / L"content-browser-history").lexically_normal();
}

filesystem::path ContentBrowserPanel::CreateFileHistoryBatch() const
{
	const auto project = Engine::PlatformPath::GetProjectRoot().lexically_normal();
	const auto root = FileHistoryRoot();
	if (ContentBrowserPathWithin(root, m_RootPath.lexically_normal()))
		throw filesystem::filesystem_error("History inside asset root", root, std::make_error_code(std::errc::invalid_argument));

	CheckContentBrowserEntry(project);
	filesystem::create_directory(root.parent_path());
	CheckContentBrowserEntry(root.parent_path());
	filesystem::create_directory(root);
	CheckContentBrowserEntry(root);

	const auto prefix = std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
	for (size_t index = 0;; ++index)
	{
		const auto batch = root / (prefix + L"-" + std::to_wstring(index));
		if (filesystem::create_directory(batch))
			return batch;
	}
}

bool ContentBrowserPanel::CanApplyAssetMove(const vector<FileMove>& moves,
	const vector<AssetReferenceEdit>& references, AssetMoveBlock* outBlock) const
{
	AssetPathRelocation relocation;
	return PrepareAssetMove(moves, references, true, relocation, outBlock);
}

void ContentBrowserPanel::DrawFileMoveBlockReason() const
{
	// 참조 스캔이 실패한 경우에는 MoveReferenceScanFailed 문구가 이미 원인을 설명한다.
	if (!m_MoveBlock)
	{
		if (m_MoveReferencesReady)
			ImGui::TextWrapped("%s", LOCAL_CSTR("ContentBrowser.MoveDocumentConflict"));
		return;
	}

	const char* key = "ContentBrowser.MoveDocumentConflict";
	switch (m_MoveBlock.Reason)
	{
	case EAssetMoveBlockReason::NotEditing: key = "ContentBrowser.MoveBlockedNotEditing"; break;
	case EAssetMoveBlockReason::DocumentBusy: key = "ContentBrowser.MoveBlockedDocumentBusy"; break;
	case EAssetMoveBlockReason::SceneLoading: key = "ContentBrowser.MoveBlockedSceneLoading"; break;
	case EAssetMoveBlockReason::PrefabMode: key = "ContentBrowser.MoveBlockedPrefabMode"; break;
	case EAssetMoveBlockReason::UnsavedResourceEditor: key = "ContentBrowser.MoveBlockedUnsavedEditor"; break;
	case EAssetMoveBlockReason::UnsavedDocument: key = "ContentBrowser.MoveBlockedUnsavedDocument"; break;
	case EAssetMoveBlockReason::DocumentRejected: key = "ContentBrowser.MoveBlockedDocumentRejected"; break;
	case EAssetMoveBlockReason::EditorRetainsPath: key = "ContentBrowser.MoveBlockedEditorRetainsPath"; break;
	case EAssetMoveBlockReason::ActiveImport: key = "ContentBrowser.MoveBlockedActiveImport"; break;
	case EAssetMoveBlockReason::None: break;
	}

	// 대상 이름이 없는 문구에도 같은 인자를 넘긴다. fmt는 사용하지 않은 추가 인자를 무시한다.
	ImGui::TextWrapped("%s", LOCAL_FMT(key, m_MoveBlock.Subject).c_str());
}

bool ContentBrowserPanel::PrepareAssetMove(const vector<FileMove>& moves, const vector<AssetReferenceEdit>& references,
	bool forward, AssetPathRelocation& relocation, AssetMoveBlock* outBlock) const
{
	vector<Engine::FilePathChange> changes;
	vector<filesystem::path> documents;
	for (const auto& move : moves)
		changes.push_back({ forward ? move.Before : move.After, forward ? move.After : move.Before });
	for (const auto& reference : references)
	{
		documents.push_back(reference.BeforePath);
		documents.push_back(reference.AfterPath);
	}
	relocation = AssetPathRelocation(std::move(changes), std::move(documents));
	return ImGuiManager::Get().PrepareAssetFileChanges(relocation, outBlock);
}

void ContentBrowserPanel::RemapBrowserPaths(const vector<FileMove>& moves, bool forward)
{
	vector<Engine::FilePathChange> changes;
	for (const auto& move : moves)
		changes.push_back({ forward ? move.Before : move.After, forward ? move.After : move.Before });
	// 공유 클립보드는 한 번만 재매핑하고, 이동·이름 변경은 모든 브라우저 인스턴스의 경로에 반영한다.
	for (auto& path : m_FileClipboardPaths)
		path = Engine::PlatformPath::RemapFilePath(path, changes);
	for (auto* panel : ImGuiManager::Get().GetImGuiPanels())
	{
		if (auto* browser = dynamic_cast<ContentBrowserPanel*>(panel))
			browser->ApplyBrowserPathRemap(changes);
	}
	if (moves.size() == 1)
	{
		const auto& target = forward ? moves.front().After : moves.front().Before;
		if (m_CurrentDirectory == target.parent_path())
		{
			m_RevealedAssetPath = target;
			m_RevealScrollPending = true;
		}
	}
}

void ContentBrowserPanel::ApplyBrowserPathRemap(const vector<Engine::FilePathChange>& changes)
{
	const auto remap = [&changes](const filesystem::path& path)
	{
		return Engine::PlatformPath::RemapFilePath(path, changes);
	};
	m_CurrentDirectory = remap(m_CurrentDirectory);
	m_LastDirectory = remap(m_LastDirectory);
	m_RevealedAssetPath = remap(m_RevealedAssetPath);
	for (auto* paths : { &m_BackFolders, &m_ForwardFolders, &m_ContextMenuPaths })
	{
		for (auto& path : *paths)
			path = remap(path);
	}
	m_LastSearchString.clear();
	m_SearchResults.clear();
	m_NeedToExpandTree = true;
	RequestRefresh();
}

bool ContentBrowserPanel::ReplayAssetMove(const AssetMoveBatch& batch, bool forward)
{
	const auto fail = [this](const char* key)
	{
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"), LOCAL(key), ELogLevel::Warn);
		return false;
	};
	AssetPathRelocation relocation;
	if (!PrepareAssetMove(batch.Moves, batch.References, forward, relocation))
		return fail("ContentBrowser.MoveDocumentConflict");
	const auto bundleStart = std::chrono::steady_clock::now();
	const auto bundleImpact = AssetReferenceValidator::AnalyzeBundleMove(relocation.Changes());
	AssetManager::Get().RecordAssetReferenceTiming(
		AssetReferenceTimingKind::MoveRecheck, ImGui::GetFrameCount(), bundleStart);
	if (!bundleImpact.IsComplete)
		return fail("ContentBrowser.MoveBundleScanIncomplete");
	if (!bundleImpact.References.empty())
	{
		for (const auto& link : bundleImpact.References)
			EDITOR_LOG_WARN("Bundle reference would break: document=\"{}\", target=\"{}\"",
				Engine::Unicode::WideToUtf8(link.Source.wstring()), Engine::Unicode::WideToUtf8(link.Target.wstring()));
		return fail("ContentBrowser.MoveBundleReferenceBlocked");
	}
	if (!batch.SkipReferenceScan)
	{
		if (!AssetReferenceValidator::ValidateMoveReferences(batch.References, forward))
			return fail("ContentBrowser.MoveReferenceChanged");

		// Detect documents added since confirmation or the preceding Undo/Redo, before any file changes.
		vector<filesystem::path> sources;
		for (const auto& move : batch.Moves)
			sources.push_back(forward ? move.Before : move.After);
		const auto referenceStart = std::chrono::steady_clock::now();
		const auto impact = AssetReferenceValidator::AnalyzeMove(sources);
		AssetManager::Get().RecordAssetReferenceTiming(
			AssetReferenceTimingKind::MoveRecheck, ImGui::GetFrameCount(), referenceStart);
		if (!impact.IsComplete || std::ranges::any_of(impact.References, [&](const auto& link)
		{
			return std::ranges::none_of(batch.References, [&](const auto& edit)
			{
				std::error_code error;
				return filesystem::equivalent(link.Source, forward ? edit.BeforePath : edit.AfterPath, error) && !error;
			});
		}))
			return fail("ContentBrowser.MoveReferenceChanged");
	}

	bool attemptedFiles = false;
	const bool success = Engine::ResourceManager::Get().RelocateFileResources(relocation.Changes(), [&]()
	{
		// The ResourceManager lock is held here. Do not call resource APIs or apply editor callbacks.
		attemptedFiles = true;
		if (!ReplayFileMoves(batch.Moves, forward)) return false;
		if (batch.SkipReferenceScan && batch.References.empty())
			return true;
		const auto result = AssetReferenceValidator::ApplyMoveReferences(batch.References, forward, batch.RecoveryDirectory);
		if (result == EAssetReferenceWriteResult::Success) return true;
		const bool pathsRestored = ReplayFileMoves(batch.Moves, !forward);
		if (!pathsRestored || result == EAssetReferenceWriteResult::RollbackFailed)
		{
			m_FileHistoryInvalid = true;
			EDITOR_LOG_ERROR("Asset move rollback failed. Reference backups: {}",
				Engine::Unicode::WideToUtf8(batch.RecoveryDirectory.wstring()));
			return fail("ContentBrowser.FileHistoryRollbackFailed");
		}
		return fail("ContentBrowser.MoveReferenceChanged");
	});
	if (!success)
		return attemptedFiles ? false : fail("ContentBrowser.MoveLiveStateConflict");
	// Resource indices now refer to the new locations and their lock has been released.
	relocation.Apply();
	if (batch.SkipReferenceScan)
		AssetManager::Get().RemapAssetIdentityPaths(relocation.Changes());
	RemapBrowserPaths(batch.Moves, forward);
	return true;
}

bool ContentBrowserPanel::ReplayFileMoves(const vector<FileMove>& moves, bool forward)
{
	const auto assetRoot = m_RootPath.lexically_normal();
	const auto historyRoot = FileHistoryRoot();
	const auto endpoints = [forward](const FileMove& move)
	{
		using PathRef = const filesystem::path&;
		return std::pair<PathRef, PathRef>(forward ? move.Before : move.After, forward ? move.After : move.Before);
	};

	const auto validateParent = [&](const filesystem::path& path)
	{
		const auto parent = path.parent_path();
		if (ContentBrowserPathWithin(parent, assetRoot) && CanTransferTo(parent))
			CheckContentBrowserPath(parent, assetRoot);
		else if (ContentBrowserPathWithin(parent, historyRoot))
			CheckContentBrowserPath(parent, Engine::PlatformPath::GetProjectRoot().lexically_normal());
		else
			throw filesystem::filesystem_error("Invalid file history path", path,
				std::make_error_code(std::errc::permission_denied));
	};

	size_t applied = 0;
	try
	{
		for (const auto& move : moves)
		{
			const auto [source, target] = endpoints(move);
			validateParent(source);
			validateParent(target);
			CheckBrowserTransferTree(source, target, true);
			if (!SameBrowserFile(ReadBrowserFileIdentity(source), move.Identity))
				throw filesystem::filesystem_error("File history source was replaced", source,
					std::make_error_code(std::errc::state_not_recoverable));
			if (filesystem::exists(filesystem::symlink_status(target)) &&
				!(IsBrowserCaseOnlyRename(source, target) && SameBrowserFile(ReadBrowserFileIdentity(target), move.Identity)))
				throw filesystem::filesystem_error("File history target exists", target,
					std::make_error_code(std::errc::file_exists));
		}

		for (const auto& move : moves)
		{
			const auto [source, target] = endpoints(move);
			if (!SameBrowserFile(ReadBrowserFileIdentity(source), move.Identity))
				throw filesystem::filesystem_error("File history source was replaced", source,
					std::make_error_code(std::errc::state_not_recoverable));
			MoveContentBrowserEntry(source, target, &m_FileHistoryInvalid);
			++applied;
		}
	}
	catch (const filesystem::filesystem_error& error)
	{
		EDITOR_LOG_WARN("File history failed: {}", error.what());
		while (applied > 0)
		{
			const auto& move = moves[--applied];
			const auto [source, target] = endpoints(move);
			try
			{
				validateParent(source);
				validateParent(target);
				if (!SameBrowserFile(ReadBrowserFileIdentity(target), move.Identity))
					throw filesystem::filesystem_error("Rollback file was replaced", target,
						std::make_error_code(std::errc::state_not_recoverable));
				MoveContentBrowserEntry(target, source, &m_FileHistoryInvalid);
			}
			catch (const filesystem::filesystem_error& rollbackError)
			{
				m_FileHistoryInvalid = true;
				EDITOR_LOG_ERROR("File history rollback failed: {}", rollbackError.what());
			}
		}

		RequestRefresh();
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL(m_FileHistoryInvalid ? "ContentBrowser.FileHistoryRollbackFailed" : "ContentBrowser.FileHistoryFailed"),
			ELogLevel::Warn);
		return false;
	}

	RequestRefresh();
	return true;
}

void ContentBrowserPanel::FinishFileHistoryOperation()
{
	if (std::exchange(m_FileHistoryInvalid, false))
		m_FileHistory.Clear();
}

void ContentBrowserPanel::SubmitFileMoves(vector<FileMove> moves, const char* label, bool execute)
{
	if (moves.empty())
		return;

	const auto batch = std::make_shared<const vector<FileMove>>(std::move(moves));
	const auto notifyMovedDocuments = [batch](bool forward)
	{
		AssetReferenceChanges changes{ false, {} };
		for (const auto& move : *batch)
		{
			const auto& target = forward ? move.After : move.Before;
			if (AssetReferenceValidator::IsReferenceDocumentPath(target))
				changes.Documents.push_back(target);
		}
		if (!changes.Documents.empty())
			RequestAssetReferenceScanRefresh(std::move(changes));
	};
	const auto replay = [this, batch, notifyMovedDocuments](bool forward)
	{
		if (!ReplayFileMoves(*batch, forward))
			return false;
		notifyMovedDocuments(forward);
		return true;
	};
	auto command = std::make_unique<CallbackEditorCommand>(label,
		[replay]() { return replay(true); },
		[replay]() { return replay(false); });

	if (execute)
		m_FileHistory.Execute(std::move(command));
	else
	{
		m_FileHistory.Record(std::move(command));
		notifyMovedDocuments(true);
	}
	FinishFileHistoryOperation();
}

bool ContentBrowserPanel::CanUseFileCommands() const
{
	return m_Open && m_RenamingPath.empty() && !m_MovePreparationPending &&
		!m_DeletionPreparationPending && PIEManager::Get().IsEditing();
}

bool ContentBrowserPanel::CanUndoFileEdit() const
{
	return CanUseFileCommands() && m_FileHistory.CanUndo();
}

bool ContentBrowserPanel::CanRedoFileEdit() const
{
	return CanUseFileCommands() && m_FileHistory.CanRedo();
}

void ContentBrowserPanel::UndoFileEdit()
{
	if (CanUndoFileEdit())
		m_FileHistory.Undo();
	FinishFileHistoryOperation();
}

void ContentBrowserPanel::RedoFileEdit()
{
	if (CanRedoFileEdit())
		m_FileHistory.Redo();
	FinishFileHistoryOperation();
}

