#pragma once

// 노드 그래프 공용 단축키(NodeGraph 문맥 액션)가 호출하는 편집기 명령.
// 편집기는 포커스를 받은 프레임에 MarkActiveCanvas()를 불러 대상으로 등록한다.
namespace Editor::GraphCommon
{
	enum class EGraphCanvasCommand { Align, Duplicate, Delete, CreateComment, ResetView, FindNode };

	class GraphCanvasCommands
	{
	public:
		GraphCanvasCommands() = default;
		GraphCanvasCommands(const GraphCanvasCommands&) = delete;
		GraphCanvasCommands& operator=(const GraphCanvasCommands&) = delete;
		virtual ~GraphCanvasCommands() { if (s_Active == this) s_Active = nullptr; }

		// 마지막으로 포커스된 그래프 편집기. 편집기 안의 우클릭 메뉴(팝업)가 포커스를 가진 동안에도 같은 편집기를 가리킨다.
		static GraphCanvasCommands* GetActive() { return s_Active; }

		// 지원하지 않는 명령은 false를 돌려준다. 단축키는 소비되고 전역 액션으로 넘어가지 않는다.
		virtual bool CanRunCanvasCommand(EGraphCanvasCommand command) const = 0;
		virtual void AlignNodes(char direction) = 0;
		virtual void DeleteSelectedElements() = 0;
		virtual void ResetCanvasView() = 0;
		virtual void DuplicateSelectedNodes() {}
		virtual void CreateCommentBox() {}
		virtual void OpenFindNode() {}

	protected:
		void MarkActiveCanvas() { s_Active = this; }

	private:
		static inline GraphCanvasCommands* s_Active = nullptr;
	};
}
