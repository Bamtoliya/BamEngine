#pragma once

#include "Engine_API.h"
#include "GameplayTag.h"
#include "Types.h"

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Engine
{
	// 노드에 진입할 때 화이트리스트 검증을 거쳐 실행하는 커맨드 호출 정보.
	struct DialogueCommandInvocation
	{
		std::string commandName{};
		std::vector<std::string> arguments{};
	};

	// 분기 선택지 데이터. textLocaleKey로 표시 문구를 식별하며 조건 키와 태그 쿼리로 노출 여부를 필터링한다.
	struct DialogueChoice
	{
		std::string choiceId{};
		std::string textLocaleKey{};
		std::string targetNodeId{};
		std::string conditionKey{};
		GameplayTagQuery requiredTags{};
	};

	// 대화 그래프의 단일 노드 데이터.
	// choices가 비어 있지 않고 isEndNode가 false면 선택 대기(yield) 상태가 되며,
	// choices가 비어 있으면 nextNodeId로 선형 진행하거나 종료한다.
	struct DialogueNode
	{
		std::string nodeId{};
		std::string speakerKey{};
		std::string textLocaleKey{};
		std::vector<DialogueChoice> choices{};
		std::vector<DialogueCommandInvocation> onEnterCommands{};
		std::string nextNodeId{};
		bool isEndNode = false;
	};

	// 직렬화 가능한 대화 그래프 에셋 데이터.
	struct DialogueGraphAsset
	{
		std::string graphId{};
		std::string entryNodeId{};
		std::vector<DialogueNode> nodes{};

		[[nodiscard]] ENGINE_API const DialogueNode* FindNode(std::string_view nodeId) const noexcept;
		[[nodiscard]] ENGINE_API bool SaveToJson(std::string& outJson) const;
		[[nodiscard]] ENGINE_API bool LoadFromJson(std::string_view json);
	};

	// 조건 평가와 커맨드 실행, 저장/복원에 사용하는 대화 변수 및 화자 태그 컨텍스트.
	// SaveStateToJson/LoadStateFromJson은 intVars, boolVars, stringVars만 직렬화하며 speakerTags는 호출자가 관리한다.
	struct DialogueContext
	{
		GameplayTagContainer speakerTags{};
		std::map<std::string, int32> intVars{};
		std::map<std::string, bool> boolVars{};
		std::map<std::string, std::string> stringVars{};
	};

	// 미등록 커맨드 차단 진단 정보.
	struct DialogueRejectedCommand
	{
		std::string nodeId{};
		std::string commandName{};
		std::vector<std::string> arguments{};
	};

	using DialogueConditionCallback = std::function<bool(const DialogueContext&)>;
	using DialogueCommandCallback = std::function<void(const DialogueCommandInvocation&, DialogueContext&)>;

	// DialogueGraphAsset을 실행하는 런타임 세션.
	// DialogueGraphAsset의 수명은 호출자가 소유하며, 활성 세션이 참조하는 동안 유효해야 한다.
	class DialogueSession final
	{
	public:
		DialogueSession() = default;

		// 빈 키 또는 빈 콜백은 거부하고 false를 반환한다.
		ENGINE_API bool RegisterCondition(std::string key, DialogueConditionCallback callback);
		ENGINE_API bool RegisterCommand(std::string name, DialogueCommandCallback callback);

		// startNodeId가 비어 있으면 graph.entryNodeId를 사용한다.
		// 시작 노드를 찾지 못하면 false를 반환하고 기존 세션 상태를 유지한다.
		ENGINE_API bool Start(const DialogueGraphAsset& graph, std::string_view startNodeId, DialogueContext& context);

		[[nodiscard]] ENGINE_API const DialogueNode* GetCurrentNode() const noexcept;
		[[nodiscard]] std::string_view GetCurrentNodeId() const noexcept { return m_CurrentNodeId; }
		[[nodiscard]] bool IsActive() const noexcept { return m_Active && m_Graph != nullptr; }
		[[nodiscard]] ENGINE_API bool IsWaitingForChoice() const noexcept;

		// conditionKey와 requiredTags를 모두 통과한 선택지 목록을 반환한다.
		// 비어 있지 않은 conditionKey가 미등록이면 fail-closed로 해당 선택지를 제외한다.
		[[nodiscard]] ENGINE_API std::vector<DialogueChoice> GetAvailableChoices(const DialogueContext& context) const;

		// choiceIndex는 GetAvailableChoices(context) 결과 기준 인덱스다.
		ENGINE_API bool SelectChoice(std::size_t choiceIndex, DialogueContext& context);

		// 선택지 대기 중이 아닌 현재 노드를 nextNodeId로 진행하거나 종료한다.
		// 종료 노드를 마쳐 세션이 비활성화되는 경우도 true를 반환하며 IsActive()가 false가 된다.
		ENGINE_API bool Advance(DialogueContext& context);

		[[nodiscard]] const std::vector<std::string>& GetVisitedNodeIds() const noexcept { return m_VisitedNodeIds; }
		[[nodiscard]] const std::vector<DialogueRejectedCommand>& GetRejectedCommands() const noexcept { return m_RejectedCommands; }
		void ClearRejectedCommands() noexcept { m_RejectedCommands.clear(); }

		// 활성 yield 상태의 graphId, currentNodeId, visitedNodeIds와 context 변수를 JSON으로 저장한다.
		[[nodiscard]] ENGINE_API bool SaveStateToJson(const DialogueContext& context, std::string& outJson) const;

		// JSON을 검증한 뒤에만 세션과 context 변수를 원자적으로 복원한다.
		// 재개 시 현재 노드의 onEnterCommands는 다시 실행하지 않는다.
		[[nodiscard]] ENGINE_API bool LoadStateFromJson(const DialogueGraphAsset& graph, std::string_view json, DialogueContext& context);

	private:
		void EnterNode(const DialogueNode& node, DialogueContext& context);
		void RecordVisitedNode(std::string_view nodeId);
		void EndSession() noexcept;
		[[nodiscard]] bool EvaluateChoiceCondition(const DialogueChoice& choice, const DialogueContext& context) const;

		const DialogueGraphAsset* m_Graph = nullptr;
		std::string m_CurrentNodeId{};
		std::vector<std::string> m_VisitedNodeIds{};
		std::vector<DialogueRejectedCommand> m_RejectedCommands{};
		std::unordered_map<std::string, DialogueConditionCallback> m_Conditions{};
		std::unordered_map<std::string, DialogueCommandCallback> m_Commands{};
		bool m_Active = false;
	};
}
