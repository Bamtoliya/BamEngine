#pragma once

#include "SceneEditHistory.h"
#include "PropertyDiffTransaction.h"
#include <array>
#include <string>
#include <string_view>

namespace Editor
{
    enum class EEditorTransactionDomain : uint8
    {
        Scene = 0,
        Prefab,
        Material,
        Timeline,
        Terrain,
        Count
    };

    struct IEditorTransactionTarget
    {
        virtual ~IEditorTransactionTarget() = default;
        virtual bool Undo() = 0;
        virtual bool Redo() = 0;
        virtual bool CanUndo() const = 0;
        virtual bool CanRedo() const = 0;
        virtual std::string UndoLabel() const = 0;
        virtual std::string RedoLabel() const = 0;
        virtual void Flush() {}
    };

    class SceneTransactionTarget final : public IEditorTransactionTarget
    {
    public:
        explicit SceneTransactionTarget(SceneEditHistory& history) : m_History(history) {}
        bool Undo() override { return m_History.Undo(); }
        bool Redo() override { return m_History.Redo(); }
        bool CanUndo() const override { return m_History.CanUndo(); }
        bool CanRedo() const override { return m_History.CanRedo(); }
        std::string UndoLabel() const override { return m_History.Commands().UndoLabel(); }
        std::string RedoLabel() const override { return m_History.Commands().RedoLabel(); }
        void Flush() override { m_History.Flush(); }
    private:
        SceneEditHistory& m_History;
    };

    // Unified Undo/Redo facade across Scene, Prefab, Material, Timeline, and Terrain editors.
    class EditorTransactionManager final
    {
    public:
        void RegisterDomain(EEditorTransactionDomain domain, IEditorTransactionTarget* target)
        {
            const std::size_t idx = static_cast<std::size_t>(domain);
            if (idx < m_Domains.size()) m_Domains[idx] = target;
        }

        void UnregisterDomain(EEditorTransactionDomain domain, const IEditorTransactionTarget* expected = nullptr)
        {
            const std::size_t idx = static_cast<std::size_t>(domain);
            if (idx >= m_Domains.size()) return;
            if (!expected || m_Domains[idx] == expected) m_Domains[idx] = nullptr;
        }

        void SetActiveDomain(EEditorTransactionDomain domain) { m_ActiveDomain = domain; }
        EEditorTransactionDomain GetActiveDomain() const { return m_ActiveDomain; }

        IEditorTransactionTarget* GetTarget(EEditorTransactionDomain domain) const
        {
            const std::size_t idx = static_cast<std::size_t>(domain);
            return idx < m_Domains.size() ? m_Domains[idx] : nullptr;
        }

        bool CanUndo() const { return CanUndo(m_ActiveDomain); }
        bool CanRedo() const { return CanRedo(m_ActiveDomain); }
        bool Undo() { return Undo(m_ActiveDomain); }
        bool Redo() { return Redo(m_ActiveDomain); }

        bool CanUndo(EEditorTransactionDomain domain) const
        {
            auto* target = GetTarget(domain);
            return target && target->CanUndo();
        }

        bool CanRedo(EEditorTransactionDomain domain) const
        {
            auto* target = GetTarget(domain);
            return target && target->CanRedo();
        }

        bool Undo(EEditorTransactionDomain domain)
        {
            auto* target = GetTarget(domain);
            return target && target->Undo();
        }

        bool Redo(EEditorTransactionDomain domain)
        {
            auto* target = GetTarget(domain);
            return target && target->Redo();
        }

        std::string UndoLabel(EEditorTransactionDomain domain) const
        {
            auto* target = GetTarget(domain);
            return target ? target->UndoLabel() : std::string{};
        }

        std::string RedoLabel(EEditorTransactionDomain domain) const
        {
            auto* target = GetTarget(domain);
            return target ? target->RedoLabel() : std::string{};
        }

        void FlushAll()
        {
            for (auto* target : m_Domains)
            {
                if (target) target->Flush();
            }
        }

    private:
        std::array<IEditorTransactionTarget*, static_cast<std::size_t>(EEditorTransactionDomain::Count)> m_Domains{};
        EEditorTransactionDomain m_ActiveDomain = EEditorTransactionDomain::Scene;
    };
}
