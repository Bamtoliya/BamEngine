#pragma once

#include "EditorDocumentManager.h"
#include <functional>
#include <optional>

namespace Editor
{
    enum class EDocumentSaveStatus
    {
        Saved,
        NotSelected,
        Unavailable,
        Failed
    };

    enum class EDocumentActionChoice
    {
        Save,
        Discard,
        Cancel
    };

    struct EditorDocumentSaveResult
    {
        EditorDocumentId Id = InvalidEditorDocumentId;
        EDocumentSaveStatus Status = EDocumentSaveStatus::Unavailable;
    };

    class EditorDocumentController final
    {
    public:
        explicit EditorDocumentController(EditorDocumentManager& documents) : m_Documents(documents) {}

        std::optional<EditorDocumentSaveResult> ProcessPendingSave();

    public:
        using GuardedAction = std::function<Engine::EResult(const std::vector<EditorDocumentId>&)>;

        // 리소스 문서는 문서 목록 밖에 있다. 확인을 마칠 때까지 후속 작업 하나만 보관한다.
        bool RequestResourceConfirmation(std::function<void()> onApproved);
        bool HasResourceConfirmation() const { return static_cast<bool>(m_OnResourcesApproved); }
        void ResolveResourceConfirmation(bool approved);

        bool RequestAction(std::vector<EditorDocumentId> documents, GuardedAction action);
        std::optional<Engine::EResult> ProcessPendingAction();
        EditorDocumentId GetConfirmationDocumentId() const;
        bool ResolveConfirmation(EDocumentActionChoice choice);
        void NotifySaveResult(const EditorDocumentSaveResult& result);

        bool HasPendingAction() const { return m_PendingAction.has_value(); }
        bool IsBusy() const { return HasResourceConfirmation() || HasPendingAction() || m_PendingSave.has_value(); }
        bool RequestSave(EditorDocumentId id, bool saveAs = false);
        void CancelForDocument(EditorDocumentId id);

        bool IsSavePendingFor(EditorDocumentId id) const
        {
            return m_PendingSave && m_PendingSave->Id == id;
        }
    private:
        void CancelAction();

    private:
        struct SaveRequest
        {
            EditorDocumentId Id;
            bool SaveAs;
        };
        EditorDocumentManager& m_Documents;
        std::function<void()> m_OnResourcesApproved;
        std::optional<SaveRequest> m_PendingSave;
    private:
        struct PendingAction
        {
            std::vector<EditorDocumentId> Documents;
            std::vector<EditorDocumentId> Discarded;
            GuardedAction Execute;
            std::size_t Cursor = 0;
            bool Started = false;
            bool WaitingSave = false;
        };
        std::optional<PendingAction> m_PendingAction;
    };
}
