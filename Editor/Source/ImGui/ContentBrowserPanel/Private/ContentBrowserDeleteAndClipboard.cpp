#include "ContentBrowserPanelInternal.h"

bool ContentBrowserPanel::CanDeleteFiles(const vector<filesystem::path>& paths) const
{
	return !paths.empty() && std::ranges::all_of(paths, [this](const auto& path)
	{
		return CanTransferTo(path.parent_path()) && !Engine::PlatformPath::IsReadOnlyTarget(path);
	});
}

bool ContentBrowserPanel::CanDeleteSelectedFiles() const
{
	return m_CurrentDirectory == m_LastWatchedDirectory && CanDeleteFiles(GetSelectedFilePaths());
}

void ContentBrowserPanel::DeleteSelectedFiles()
{
	if (m_CurrentDirectory == m_LastWatchedDirectory)
		QueueFileDeletion(GetSelectedFilePaths());
}

void ContentBrowserPanel::QueueFileDeletion(const vector<filesystem::path>& paths)
{
	if (!CanDeleteFiles(paths) || m_DeletionPreparationPending || m_DeletionPreparation.valid())
		return;

	const auto resetPreparation = [this]
	{
		m_DeletionPreparationPending = false;
		m_DeletionPreparationCancelled = false;
		m_DeletionPreparation = {};
		m_PendingFileDeletion.clear();
		m_DeletionImpact = {};
	};
	try
	{
		vector<FileMove> moves;
		moves.reserve(paths.size());
		for (const auto& path : paths)
		{
			const auto source = path.lexically_normal();
			if (BrowserPathHasSelectedParent(source, paths))
				continue;

			CheckContentBrowserPath(source, m_RootPath.lexically_normal());
			moves.push_back({ source, {}, ReadBrowserFileIdentity(source) });
		}
		if (moves.empty())
			return;

		DeleteFiles(std::move(moves));
		return;
	}
	catch (const filesystem::filesystem_error& error)
	{
		resetPreparation();
		EDITOR_LOG_WARN("Could not capture file deletion targets: {}", error.what());
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL("ContentBrowser.FileHistoryFailed"), ELogLevel::Warn);
	}
	catch (const std::exception& error)
	{
		resetPreparation();
		EDITOR_LOG_WARN("Could not start file deletion impact analysis: {}", error.what());
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL("ContentBrowser.DeleteImpactScanFailed"), ELogLevel::Warn);
	}
}

void ContentBrowserPanel::ProcessDeletionPreparation()
{
	if (!m_DeletionPreparationPending)
		return;
	if (!m_Open)
	{
		m_DeletionPreparationCancelled = true;
		m_PendingFileDeletion.clear();
		m_DeletionImpact = {};
	}
	if (!m_DeletionPreparation.valid() ||
		m_DeletionPreparation.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return;

	if (m_DeletionPreparationWorker.joinable())
		m_DeletionPreparationWorker.join();
	m_DeletionPreparationPending = false;
	try
	{
		auto result = m_DeletionPreparation.get();
		AssetManager::Get().RecordBackgroundAssetReferenceTiming(
			AssetReferenceTimingKind::DeleteImpact, result.ElapsedMs);
		const bool cancelled = std::exchange(m_DeletionPreparationCancelled, false);
		if (cancelled)
		{
			m_PendingFileDeletion.clear();
			m_DeletionImpact = {};
			return;
		}

		if (result.Error)
		{
			try
			{
				std::rethrow_exception(result.Error);
			}
			catch (const std::exception& error)
			{
				EDITOR_LOG_WARN("Could not analyze file deletion impact: {}", error.what());
			}
			catch (...)
			{
				EDITOR_LOG_WARN("Could not analyze file deletion impact: unknown worker exception");
			}
			m_PendingFileDeletion.clear();
			m_DeletionImpact = {};
			NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
				LOCAL("ContentBrowser.DeleteImpactScanFailed"), ELogLevel::Warn);
			return;
		}

		m_DeletionImpact = std::move(result.Impact);
	}
	catch (const std::exception& error)
	{
		m_DeletionPreparationCancelled = false;
		m_PendingFileDeletion.clear();
		m_DeletionImpact = {};
		EDITOR_LOG_WARN("Could not collect file deletion impact analysis: {}", error.what());
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL("ContentBrowser.DeleteImpactScanFailed"), ELogLevel::Warn);
	}
	catch (...)
	{
		m_DeletionPreparationCancelled = false;
		m_PendingFileDeletion.clear();
		m_DeletionImpact = {};
		EDITOR_LOG_WARN("Could not collect file deletion impact analysis: unknown worker exception");
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL("ContentBrowser.DeleteImpactScanFailed"), ELogLevel::Warn);
	}
}

void ContentBrowserPanel::DeleteFiles(vector<FileMove> moves)
{
	try
	{
		const auto batch = CreateFileHistoryBatch();
		for (size_t index = 0; index < moves.size(); ++index)
		{
			const auto slot = batch / std::to_wstring(index);
			filesystem::create_directory(slot);
			moves[index].After = slot / moves[index].Before.filename();
		}
		SubmitFileMoves(std::move(moves), "ContentBrowser.FileDelete", true);
	}
	catch (const filesystem::filesystem_error& error)
	{
		EDITOR_LOG_WARN("Could not prepare file deletion: {}", error.what());
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL("ContentBrowser.FileHistoryFailed"), ELogLevel::Warn);
	}
}

void ContentBrowserPanel::DrawFileDeletionConfirmation()
{
	if (m_PendingFileDeletion.empty())
		return;

	const auto title = LOCAL_LABEL("EditorCommon.Delete");
	if (!ImGui::IsPopupOpen(title.c_str()))
		ImGui::OpenPopup(title.c_str());
	if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		return;

	ImGui::TextUnformatted(LOCAL_FMT("ContentBrowser.DeleteFilesConfirm", m_PendingFileDeletion.size()).c_str());
	if (m_DeletionPreparationPending)
		ImGui::TextWrapped("%s", LOCAL_CSTR("ContentBrowser.DeleteReferenceScanPending"));
	else
		DrawFileReferenceImpact(m_DeletionImpact, "ContentBrowser.DeleteImpactCount");
	const EditorUI::DialogAction actions[] = {
		{ "EditorCommon.Cancel" }, { "EditorCommon.Delete", CanUseFileCommands(), true }
	};
	const int action = EditorUI::DialogButtonBar("ContentBrowserDeleteActions", actions, IM_ARRAYSIZE(actions));
	if (action >= 0)
	{
		auto moves = std::exchange(m_PendingFileDeletion, vector<FileMove>{});
		m_DeletionImpact = {};
		ImGui::CloseCurrentPopup();
		if (action == 1)
			DeleteFiles(std::move(moves));
		else
			m_DeletionPreparationCancelled = m_DeletionPreparationPending;
	}
	ImGui::EndPopup();
}

void ContentBrowserPanel::DrawFileReferenceImpact(const AssetReferenceImpact& impact, const char* countKey) const
{
	if (!impact.IsComplete)
		ImGui::TextWrapped("%s", LOCAL_CSTR("ContentBrowser.DeleteImpactIncomplete"));

	const auto& references = impact.References;
	if (references.empty())
	{
		if (impact.IsComplete)
			ImGui::TextWrapped("%s", LOCAL_CSTR("ContentBrowser.DeleteImpactNone"));
		return;
	}

	ImGui::TextUnformatted(LOCAL_FMT(countKey, references.size()).c_str());
	const float width = std::min(ImGui::GetFontSize() * 42.0f, ImGui::GetMainViewport()->WorkSize.x * 0.85f);
	const float height = static_cast<float>(std::min<size_t>(references.size(), 6) + 1) * ImGui::GetFrameHeightWithSpacing();
	const auto flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame;
	if (!ImGui::BeginTable("DeletionImpactReferences", 2, flags, ImVec2(width, height)))
		return;

	ImGui::TableSetupColumn(LOCAL_LABEL("AssetRef.SourceAsset").c_str());
	ImGui::TableSetupColumn(LOCAL_LABEL("AssetRef.TargetReference").c_str());
	ImGui::TableHeadersRow();

	const auto drawPath = [](const filesystem::path& path)
	{
		const auto display = Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(path));
		EditorUI::TextEllipsis(display.c_str());
	};
	ImGuiListClipper clipper;
	clipper.Begin(static_cast<int>(references.size()));
	while (clipper.Step())
	{
		for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			drawPath(references[index].Source);
			ImGui::TableSetColumnIndex(1);
			drawPath(references[index].Target);
		}
	}
	ImGui::EndTable();
}

void ContentBrowserPanel::DrawFileClipboardMenu(const vector<filesystem::path>& paths,
	const filesystem::path& directory)
{
	auto& shortcuts = ShortcutManager::Get();
	if (!paths.empty())
	{
		if (ImGui::MenuItem((ICON_FA_COPY " " + LOCAL_LABEL("EditorCommon.Copy")).c_str(),
			shortcuts.GetShortcutHint("ContentBrowser.CopyFiles"), false, CanStoreFiles(paths, false)))
		{
			m_FileClipboardPaths = paths;
			m_FileClipboardCut = false;
		}

		if (ImGui::MenuItem((ICON_FA_SCISSORS " " + LOCAL_LABEL("EditorCommon.Cut")).c_str(),
			shortcuts.GetShortcutHint("ContentBrowser.CutFiles"), false, CanStoreFiles(paths, true)))
		{
			m_FileClipboardPaths = paths;
			m_FileClipboardCut = true;
		}

		if (ImGui::MenuItem((ICON_FA_TRASH " " + LOCAL_LABEL("EditorCommon.Delete")).c_str(),
			shortcuts.GetShortcutHint("ContentBrowser.DeleteFiles"), false, CanDeleteFiles(paths)))
		{
			QueueFileDeletion(paths);
		}

		if (ImGui::MenuItem((ICON_FA_FINGERPRINT " " + LOCAL_LABEL("ContentBrowser.IssueAssetId")).c_str()))
		{
			Editor::AssetIdentityIssueSummary total;
			for (const auto& path : paths)
			{
				const auto summary = Editor::IssueAssetIdentities(GetActiveRootForPath(path), path);
				total.Issued += summary.Issued;
				total.Existing += summary.Existing;
				total.Failed += summary.Failed;
			}
			NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
				LOCAL_FMT("ContentBrowser.IssueAssetIdResult", total.Issued, total.Existing, total.Failed),
				total.Failed ? ELogLevel::Warn : ELogLevel::Info);
		}
	}

	if (ImGui::MenuItem((ICON_FA_PASTE " " + LOCAL_LABEL("EditorCommon.Paste")).c_str(),
		shortcuts.GetShortcutHint("ContentBrowser.PasteFiles"), false, CanPasteFiles(directory)))
	{
		PasteFiles(directory);
	}
}

