#include "EditorDocumentManager.h"
#include "AssetPathRelocation.h"
#include "SceneDocument.h"
#include "SceneManager.h"
#include <stdexcept>

namespace Editor
{
    bool IEditorDocument::PrepareAssetPathRelocation(AssetPathRelocation& relocation)
    {
        return !HasUnsavedChanges() && !relocation.Affects(GetPath());
    }

    EditorDocumentId EditorDocumentManager::Add(std::unique_ptr<IEditorDocument> document)
    {
        if (!document || m_NextId == InvalidEditorDocumentId)
            return InvalidEditorDocumentId;

        const auto id = m_NextId;
        m_Documents.emplace(id, std::move(document));
        ++m_NextId;

        if (m_ActiveId == InvalidEditorDocumentId)
            m_ActiveId = id;

        return id;
    }

    IEditorDocument* EditorDocumentManager::Find(EditorDocumentId id)
    {
        const auto found = m_Documents.find(id);
        return found == m_Documents.end() ? nullptr : found->second.get();
    }

    const IEditorDocument* EditorDocumentManager::Find(EditorDocumentId id) const
    {
        const auto found = m_Documents.find(id);
        return found == m_Documents.end() ? nullptr : found->second.get();
    }

    SceneDocument* EditorDocumentManager::GetSceneDocument()
    {
        return dynamic_cast<SceneDocument*>(Find(m_SceneDocumentId));
    }

    void EditorDocumentManager::AdoptCurrentScene(Engine::SceneManager& scenes, SceneEditHistory& history,
        const std::filesystem::path& path)
    {
        auto* scene = scenes.GetCurrentScene();
        auto nextId = InvalidEditorDocumentId;
        if (scene)
        {
            auto document = std::make_unique<SceneDocument>(scenes, history, path);
            document->SetReadOnly(false);
            nextId = Add(std::move(document));
            if (nextId == InvalidEditorDocumentId)
                throw std::runtime_error("Scene document registration failed");
        }

        Remove(m_SceneDocumentId);
        m_SceneDocumentId = nextId;
        history.ResetDocument(scene, true);
        if (nextId != InvalidEditorDocumentId)
            SetActive(nextId);
    }

    bool EditorDocumentManager::SetActive(EditorDocumentId id)
    {
        if (id != InvalidEditorDocumentId && !Find(id))
            return false;

        m_ActiveId = id;
        return true;
    }

    std::vector<EditorDocumentId> EditorDocumentManager::GetDocumentIds() const
    {
        std::vector<EditorDocumentId> ids;
        ids.reserve(m_Documents.size());

        for (const auto& [id, document] : m_Documents)
            ids.push_back(id);

        return ids;
    }

    std::vector<EditorDocumentId> EditorDocumentManager::GetModifiedDocumentIds() const
    {
        std::vector<EditorDocumentId> ids;

        for (const auto& [id, document] : m_Documents)
        {
            if (document->HasUnsavedChanges())
                ids.push_back(id);
        }

        return ids;
    }

    bool EditorDocumentManager::Remove(EditorDocumentId id)
    {
        const auto found = m_Documents.find(id);
        if (found == m_Documents.end())
            return false;

        if (m_ActiveId == id)
            m_ActiveId = InvalidEditorDocumentId;
        if (m_SceneDocumentId == id)
            m_SceneDocumentId = InvalidEditorDocumentId;

        m_Documents.erase(found);
        return true;
    }

    void EditorDocumentManager::Clear()
    {
        m_ActiveId = InvalidEditorDocumentId;
        m_SceneDocumentId = InvalidEditorDocumentId;
        m_Documents.clear();
    }
}
