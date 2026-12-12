#include "ImGuiManager.h"
#include "Application.h"
#include "AssetPathRelocation.h"
#include "EditorDocumentManager.h"
#include "EntityClipboard.h"
#include "GraphSystem.h"
#include "LocalizationManager.h"
#include "NotificationManager.h"
#include "PIEManager.h"
#include "PlatformPath.h"
#include "PluginPanel.h"
#include "PrefabModeManager.h"
#include "ResourceEditorInterface.h"
#include "Scene.h"
#include "SceneDocument.h"
#include "SystemManager.h"
#include "Unicode.h"
#include <archive/JsonArchive.h>
#include <algorithm>
#include <cctype>
#include <utility>

bool ImGuiManager::CanRepairAssetReferenceSource(const std::filesystem::path& sourceFile) const
{
	if (!PIEManager::Get().IsEditing() || m_DocumentController->IsBusy() || IsSceneLoading() ||
		(PrefabModeManager::IsCreated() && PrefabModeManager::Get().IsInPrefabMode()))
		return false;

	using Path = Engine::PlatformPath;
	const auto source = Path::Normalize(Path::GetProjectRoot() / sourceFile);
	const auto retainsSource = [&source](const std::filesystem::path& path)
	{
		if (path.empty())
			return false;

		const auto resolved = Path::ResolveUri(path);
		std::error_code error;
		return Path::IsSamePath(source, resolved) || std::filesystem::equivalent(source, resolved, error);
	};

	auto& documents = Application::Get().GetDocuments();
	for (const auto id : documents.GetDocumentIds())
	{
		const auto* document = documents.Find(id);
		if (document && retainsSource(document->GetPath()))
			return false;
	}
	for (const auto* panel : m_ImGuiPanels)
	{
		const auto* editor = dynamic_cast<const ResourceEditorInterface*>(panel);
		if (editor && std::ranges::any_of(editor->GetRetainedResourcePaths(), retainsSource))
			return false;
	}
	return true;
}

namespace
{
	bool ContainsCaseInsensitive(std::string_view haystack, std::string_view needle)
	{
		if (needle.empty()) return false;
		const auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
			[](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
		return it != haystack.end();
	}

	bool SceneReferencesAnyAsset(Engine::Scene* scene, const AssetPathRelocation& relocation)
	{
		if (!scene) return true;
		if (relocation.Changes().empty()) return false;
		archive::JsonArchive writer;
		std::string json;
		if (!scene->WriteArchive(writer) || !writer.ToJson(json))
			return true;

		for (const auto& change : relocation.Changes())
		{
			const std::string virtualUri = Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(change.Before));
			if (ContainsCaseInsensitive(json, virtualUri))
				return true;
			const std::string genericPath = change.Before.lexically_normal().generic_string();
			if (ContainsCaseInsensitive(json, genericPath))
				return true;
		}
		return false;
	}
}

bool ImGuiManager::PrepareAssetFileChanges(AssetPathRelocation& relocation, AssetMoveBlock* outBlock) const
{
	if (outBlock) *outBlock = {};
	const auto block = [outBlock](EAssetMoveBlockReason reason, std::string subject = {})
	{
		if (outBlock) *outBlock = { reason, std::move(subject) };
		return false;
	};
	const auto documentName = [](const IEditorDocument& document)
	{
		const auto& path = document.GetPath();
		return path.empty() ? LOCAL("EditorDocument.Untitled") : Engine::Unicode::WideToUtf8(path.filename().wstring());
	};

	if (!PIEManager::Get().IsEditing())
		return block(EAssetMoveBlockReason::NotEditing);
	if (m_DocumentController->IsBusy())
		return block(EAssetMoveBlockReason::DocumentBusy);
	if (IsSceneLoading())
		return block(EAssetMoveBlockReason::SceneLoading);
	if (const auto editors = CollectUnsavedResourceEditors(); !editors.empty())
	{
		std::string names;
		for (const auto* editor : editors)
			names += (names.empty() ? "" : ", ") + editor->GetDisplayName();
		return block(EAssetMoveBlockReason::UnsavedResourceEditor, names);
	}
	if (PrefabModeManager::IsCreated() && PrefabModeManager::Get().IsInPrefabMode())
		return block(EAssetMoveBlockReason::PrefabMode);
	auto& documents = Application::Get().GetDocuments();
	for (const auto id : documents.GetDocumentIds())
	{
		auto* document = documents.Find(id);
		if (!document) continue;
		if (document->HasUnsavedChanges())
		{
			auto* sceneDocument = dynamic_cast<SceneDocument*>(document);
			if (!sceneDocument || relocation.Affects(document->GetPath()) || relocation.Rewrites(document->GetPath()) ||
				SceneReferencesAnyAsset(sceneDocument->GetScene(), relocation))
			{
				return block(EAssetMoveBlockReason::UnsavedDocument, documentName(*document));
			}
			continue;
		}
		if (!document->PrepareAssetPathRelocation(relocation))
			return block(EAssetMoveBlockReason::DocumentRejected, documentName(*document));
		if (dynamic_cast<SceneDocument*>(document) && relocation.Affects(document->GetPath()))
		{
			relocation.AfterCommit([document]() { Application::Get().RememberEditedScene(document->GetPath()); });
		}
	}
	// Closed panels also retain editing state; each owner must opt in to safe synchronization.
	for (auto* panel : m_ImGuiPanels)
	{
		auto* editor = dynamic_cast<ResourceEditorInterface*>(panel);
		if (editor && !editor->PrepareAssetPathRelocation(relocation))
			return block(EAssetMoveBlockReason::EditorRetainsPath, editor->GetDisplayName());
		if (auto* plugin = dynamic_cast<PluginPanel*>(panel))
			plugin->PrepareAssetPathRelocation(relocation);
	}
	if (Engine::SystemManager::IsCreated())
	{
		if (auto* graphSystem = Engine::SystemManager::Get().GetSystem<Engine::GraphSystem>())
		{
			const auto affects = [&relocation](const std::filesystem::path& path) { return relocation.Affects(path); };
			relocation.AfterCommit([graphSystem, affects]() { graphSystem->InvalidateGraphCache(affects); });
		}
	}
	if (EntityClipboard::HasData())
	{
		relocation.AfterCommit([]()
		{
			EntityClipboard::Clear();
			NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
				LOCAL("ContentBrowser.MoveEntityClipboardCleared"), ELogLevel::Info);
		});
	}
	return true;
}
