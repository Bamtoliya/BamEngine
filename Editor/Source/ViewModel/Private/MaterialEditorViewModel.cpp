#include "MaterialEditorViewModel.h"
#include <algorithm>

namespace Editor
{
    void MaterialEditorViewModel::PushUndoSnapshot()
    {
        if (m_UndoStack.size() >= m_HistoryLimit)
            m_UndoStack.erase(m_UndoStack.begin());
        m_UndoStack.push_back(m_State);
        m_RedoStack.clear();
    }

    void MaterialEditorViewModel::MarkEdited()
    {
        m_Dirty = true;
        m_NeedsCompile = true;
    }

    std::uint64_t MaterialEditorViewModel::AddNode(std::string type, std::string title, float posX, float posY)
    {
        PushUndoSnapshot();
        const std::uint64_t id = m_State.NextNodeId++;
        m_State.Nodes.push_back({ id, std::move(type), std::move(title), posX, posY, false });
        MarkEdited();
        return id;
    }

    bool MaterialEditorViewModel::RemoveNode(std::uint64_t nodeId)
    {
        const auto it = std::find_if(m_State.Nodes.begin(), m_State.Nodes.end(),
            [nodeId](const MaterialNodeModel& n) { return n.Id == nodeId; });
        if (it == m_State.Nodes.end()) return false;

        PushUndoSnapshot();
        m_State.Nodes.erase(it);
        std::erase_if(m_State.Links, [nodeId](const MaterialLinkModel& l)
        {
            return l.FromNode == nodeId || l.ToNode == nodeId;
        });
        MarkEdited();
        return true;
    }

    bool MaterialEditorViewModel::MoveNode(std::uint64_t nodeId, float posX, float posY, bool pushHistory)
    {
        for (auto& node : m_State.Nodes)
        {
            if (node.Id != nodeId) continue;
            if (pushHistory) PushUndoSnapshot();
            node.PosX = posX;
            node.PosY = posY;
            m_Dirty = true;
            return true;
        }
        return false;
    }

    const MaterialNodeModel* MaterialEditorViewModel::FindNode(std::uint64_t nodeId) const
    {
        for (const auto& node : m_State.Nodes)
            if (node.Id == nodeId) return &node;
        return nullptr;
    }

    std::uint64_t MaterialEditorViewModel::Connect(
        std::uint64_t fromNode, std::string fromPin, std::uint64_t toNode, std::string toPin)
    {
        if (fromNode == 0 || toNode == 0 || fromNode == toNode) return 0;
        if (!FindNode(fromNode) || !FindNode(toNode)) return 0;

        for (const auto& link : m_State.Links)
        {
            if (link.FromNode == fromNode && link.FromPin == fromPin &&
                link.ToNode == toNode && link.ToPin == toPin)
            {
                return link.Id;
            }
        }

        PushUndoSnapshot();
        const std::uint64_t id = m_State.NextLinkId++;
        m_State.Links.push_back({ id, fromNode, std::move(fromPin), toNode, std::move(toPin) });
        MarkEdited();
        return id;
    }

    bool MaterialEditorViewModel::Disconnect(std::uint64_t linkId)
    {
        const auto it = std::find_if(m_State.Links.begin(), m_State.Links.end(),
            [linkId](const MaterialLinkModel& l) { return l.Id == linkId; });
        if (it == m_State.Links.end()) return false;

        PushUndoSnapshot();
        m_State.Links.erase(it);
        MarkEdited();
        return true;
    }

    void MaterialEditorViewModel::SelectNode(std::uint64_t nodeId, bool clearOthers)
    {
        for (auto& node : m_State.Nodes)
        {
            if (node.Id == nodeId) node.Selected = true;
            else if (clearOthers) node.Selected = false;
        }
    }

    void MaterialEditorViewModel::ClearSelection()
    {
        for (auto& node : m_State.Nodes)
            node.Selected = false;
    }

    std::vector<std::uint64_t> MaterialEditorViewModel::GetSelectedNodeIds() const
    {
        std::vector<std::uint64_t> ids;
        for (const auto& node : m_State.Nodes)
            if (node.Selected) ids.push_back(node.Id);
        return ids;
    }

    void MaterialEditorViewModel::SetParameter(std::string name, std::string type, std::string valueJson, bool exposed)
    {
        if (name.empty()) return;
        PushUndoSnapshot();
        for (auto& param : m_State.Parameters)
        {
            if (param.Name == name)
            {
                param.Type = std::move(type);
                param.ValueJson = std::move(valueJson);
                param.Exposed = exposed;
                MarkEdited();
                return;
            }
        }
        m_State.Parameters.push_back({ std::move(name), std::move(type), std::move(valueJson), exposed });
        MarkEdited();
    }

    bool MaterialEditorViewModel::RemoveParameter(std::string_view name)
    {
        const auto it = std::find_if(m_State.Parameters.begin(), m_State.Parameters.end(),
            [name](const MaterialParameterModel& p) { return p.Name == name; });
        if (it == m_State.Parameters.end()) return false;

        PushUndoSnapshot();
        m_State.Parameters.erase(it);
        MarkEdited();
        return true;
    }

    const MaterialParameterModel* MaterialEditorViewModel::FindParameter(std::string_view name) const
    {
        for (const auto& param : m_State.Parameters)
            if (param.Name == name) return &param;
        return nullptr;
    }

    void MaterialEditorViewModel::MarkClean() { m_Dirty = false; }

    void MaterialEditorViewModel::MarkCompiled()
    {
        m_NeedsCompile = false;
        m_CompileError.clear();
    }

    void MaterialEditorViewModel::SetCompileError(std::string error)
    {
        m_CompileError = std::move(error);
        m_NeedsCompile = true;
    }

    bool MaterialEditorViewModel::Undo()
    {
        if (!CanUndo()) return false;
        m_RedoStack.push_back(m_State);
        m_State = std::move(m_UndoStack.back());
        m_UndoStack.pop_back();
        MarkEdited();
        return true;
    }

    bool MaterialEditorViewModel::Redo()
    {
        if (!CanRedo()) return false;
        m_UndoStack.push_back(m_State);
        m_State = std::move(m_RedoStack.back());
        m_RedoStack.pop_back();
        MarkEdited();
        return true;
    }

    void MaterialEditorViewModel::Reset()
    {
        m_State = {};
        m_UndoStack.clear();
        m_RedoStack.clear();
        m_Dirty = false;
        m_NeedsCompile = false;
        m_CompileError.clear();
    }
}
