#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Editor
{
    struct MaterialNodeModel
    {
        std::uint64_t Id = 0;
        std::string Type;
        std::string Title;
        float PosX = 0.0f;
        float PosY = 0.0f;
        bool Selected = false;
    };

    struct MaterialLinkModel
    {
        std::uint64_t Id = 0;
        std::uint64_t FromNode = 0;
        std::string FromPin;
        std::uint64_t ToNode = 0;
        std::string ToPin;
    };

    struct MaterialParameterModel
    {
        std::string Name;
        std::string Type;
        std::string ValueJson;
        bool Exposed = true;
    };

    struct MaterialGraphSnapshot
    {
        std::vector<MaterialNodeModel> Nodes;
        std::vector<MaterialLinkModel> Links;
        std::vector<MaterialParameterModel> Parameters;
        std::uint64_t NextNodeId = 1;
        std::uint64_t NextLinkId = 1;
    };

    // Pure C++ ViewModel for MaterialEditor (zero ImGui dependency).
    class MaterialEditorViewModel final
    {
    public:
        std::uint64_t AddNode(std::string type, std::string title, float posX = 0.0f, float posY = 0.0f);
        bool RemoveNode(std::uint64_t nodeId);
        bool MoveNode(std::uint64_t nodeId, float posX, float posY, bool pushHistory = false);
        const MaterialNodeModel* FindNode(std::uint64_t nodeId) const;
        const std::vector<MaterialNodeModel>& GetNodes() const { return m_State.Nodes; }

        std::uint64_t Connect(std::uint64_t fromNode, std::string fromPin, std::uint64_t toNode, std::string toPin);
        bool Disconnect(std::uint64_t linkId);
        const std::vector<MaterialLinkModel>& GetLinks() const { return m_State.Links; }

        void SelectNode(std::uint64_t nodeId, bool clearOthers = true);
        void ClearSelection();
        std::vector<std::uint64_t> GetSelectedNodeIds() const;

        void SetParameter(std::string name, std::string type, std::string valueJson, bool exposed = true);
        bool RemoveParameter(std::string_view name);
        const MaterialParameterModel* FindParameter(std::string_view name) const;
        const std::vector<MaterialParameterModel>& GetParameters() const { return m_State.Parameters; }

        bool IsDirty() const { return m_Dirty; }
        bool NeedsCompile() const { return m_NeedsCompile; }
        void MarkClean();
        void MarkCompiled();
        void SetCompileError(std::string error);
        const std::string& GetCompileError() const { return m_CompileError; }

        bool CanUndo() const { return !m_UndoStack.empty(); }
        bool CanRedo() const { return !m_RedoStack.empty(); }
        bool Undo();
        bool Redo();
        void Reset();

    private:
        void PushUndoSnapshot();
        void MarkEdited();

        MaterialGraphSnapshot m_State;
        std::vector<MaterialGraphSnapshot> m_UndoStack;
        std::vector<MaterialGraphSnapshot> m_RedoStack;
        std::size_t m_HistoryLimit = 64;
        bool m_Dirty = false;
        bool m_NeedsCompile = false;
        std::string m_CompileError;
    };
}
