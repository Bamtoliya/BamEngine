#include "DialogueRuntime.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace
{
	int g_Failures = 0;

	void Check(bool condition, const char* message)
	{
		if (!condition)
		{
			std::cerr << "[FAIL] " << message << "\n";
			++g_Failures;
		}
	}

	Engine::DialogueGraphAsset BuildSampleGraph()
	{
		auto& registry = Engine::GameplayTagRegistry::Get();
		const auto merchantTag = registry.RegisterTag("Character.Role.Merchant");
		const auto silencedTag = registry.RegisterTag("State.Debuff.Silenced");
		const auto guardTag = registry.RegisterTag("Faction.Guard");
		const auto nobleTag = registry.RegisterTag("Faction.Noble");

		Engine::DialogueGraphAsset graph;
		graph.graphId = "quest.harbor.intro";
		graph.entryNodeId = "intro";

		Engine::DialogueNode intro;
		intro.nodeId = "intro";
		intro.speakerKey = "npc.harbor_master.name";
		intro.textLocaleKey = "dlg.harbor.intro_01";
		intro.nextNodeId = "intro_02";
		intro.onEnterCommands.push_back(Engine::DialogueCommandInvocation{ "add_gold", { "50" } });
		intro.onEnterCommands.push_back(Engine::DialogueCommandInvocation{ "exec_shell", { "unsafe_payload" } });

		Engine::DialogueNode intro2;
		intro2.nodeId = "intro_02";
		intro2.speakerKey = "npc.harbor_master.name";
		intro2.textLocaleKey = "dlg.harbor.intro_02";
		intro2.nextNodeId = "hub";

		Engine::DialogueNode hub;
		hub.nodeId = "hub";
		hub.speakerKey = "npc.harbor_master.name";
		hub.textLocaleKey = "dlg.harbor.hub_prompt";

		Engine::DialogueChoice tradeChoice;
		tradeChoice.choiceId = "choice_trade";
		tradeChoice.textLocaleKey = "dlg.harbor.choice_trade";
		tradeChoice.targetNodeId = "branch_trade";
		tradeChoice.conditionKey = "has_enough_gold";
		tradeChoice.requiredTags.RequireAll(merchantTag).RequireNone(silencedTag);

		Engine::DialogueChoice orderChoice;
		orderChoice.choiceId = "choice_order";
		orderChoice.textLocaleKey = "dlg.harbor.choice_order";
		orderChoice.targetNodeId = "branch_order";
		orderChoice.conditionKey = "has_seal";
		orderChoice.requiredTags.RequireAny(guardTag).RequireAny(nobleTag);

		Engine::DialogueChoice secretChoice;
		secretChoice.choiceId = "choice_unregistered_cond";
		secretChoice.textLocaleKey = "dlg.harbor.choice_secret";
		secretChoice.targetNodeId = "branch_trade";
		secretChoice.conditionKey = "unknown_condition";

		Engine::DialogueChoice leaveChoice;
		leaveChoice.choiceId = "choice_leave";
		leaveChoice.textLocaleKey = "dlg.harbor.choice_leave";
		leaveChoice.targetNodeId = "end_leave";

		hub.choices.push_back(tradeChoice);
		hub.choices.push_back(orderChoice);
		hub.choices.push_back(secretChoice);
		hub.choices.push_back(leaveChoice);

		Engine::DialogueNode branchTrade;
		branchTrade.nodeId = "branch_trade";
		branchTrade.speakerKey = "npc.harbor_master.name";
		branchTrade.textLocaleKey = "dlg.harbor.trade_done";
		branchTrade.onEnterCommands.push_back(Engine::DialogueCommandInvocation{ "set_flag", { "traded" } });
		branchTrade.isEndNode = true;

		Engine::DialogueNode branchOrder;
		branchOrder.nodeId = "branch_order";
		branchOrder.speakerKey = "npc.harbor_master.name";
		branchOrder.textLocaleKey = "dlg.harbor.order_done";
		branchOrder.onEnterCommands.push_back(Engine::DialogueCommandInvocation{ "set_flag", { "ordered" } });
		branchOrder.isEndNode = true;

		Engine::DialogueNode endLeave;
		endLeave.nodeId = "end_leave";
		endLeave.speakerKey = "npc.harbor_master.name";
		endLeave.textLocaleKey = "dlg.harbor.leave";
		endLeave.isEndNode = true;

		graph.nodes = { intro, intro2, hub, branchTrade, branchOrder, endLeave };
		return graph;
	}

	void ConfigureSession(Engine::DialogueSession& session)
	{
		Check(session.RegisterCondition("has_enough_gold", [](const Engine::DialogueContext& ctx)
		{
			const auto it = ctx.intVars.find("gold");
			return it != ctx.intVars.end() && it->second >= 50;
		}), "RegisterCondition has_enough_gold must succeed");

		Check(session.RegisterCondition("has_seal", [](const Engine::DialogueContext& ctx)
		{
			const auto it = ctx.boolVars.find("hasSeal");
			return it != ctx.boolVars.end() && it->second;
		}), "RegisterCondition has_seal must succeed");

		Check(!session.RegisterCondition("", [](const Engine::DialogueContext&) { return true; }),
			"Empty condition key must be rejected");
		Check(!session.RegisterCommand("", [](const Engine::DialogueCommandInvocation&, Engine::DialogueContext&) {}),
			"Empty command name must be rejected");

		Check(session.RegisterCommand("add_gold", [](const Engine::DialogueCommandInvocation& cmd, Engine::DialogueContext& ctx)
		{
			if (!cmd.arguments.empty()) ctx.intVars["gold"] += std::atoi(cmd.arguments[0].c_str());
		}), "RegisterCommand add_gold must succeed");

		Check(session.RegisterCommand("set_flag", [](const Engine::DialogueCommandInvocation& cmd, Engine::DialogueContext& ctx)
		{
			if (!cmd.arguments.empty()) ctx.boolVars[cmd.arguments[0]] = true;
		}), "RegisterCommand set_flag must succeed");
	}

	void TestGraphJsonRoundTripAndCorruption()
	{
		const Engine::DialogueGraphAsset original = BuildSampleGraph();
		std::string json;
		Check(original.SaveToJson(json), "DialogueGraphAsset::SaveToJson must succeed");
		Check(!json.empty(), "Serialized graph JSON must not be empty");

		Engine::DialogueGraphAsset loaded;
		Check(loaded.LoadFromJson(json), "DialogueGraphAsset::LoadFromJson must succeed");
		Check(loaded.graphId == original.graphId, "Loaded graphId must match");
		Check(loaded.entryNodeId == original.entryNodeId, "Loaded entryNodeId must match");
		Check(loaded.nodes.size() == original.nodes.size(), "Loaded node count must match");

		const Engine::DialogueNode* hub = loaded.FindNode("hub");
		Check(hub != nullptr && hub->choices.size() == 4, "Loaded hub node must preserve all choices");
		Check(hub != nullptr && hub->choices[0].textLocaleKey == "dlg.harbor.choice_trade",
			"Loaded choice locale key must match");
		Check(hub != nullptr && hub->choices[0].requiredTags.AllTags.HasTag("Character.Role.Merchant", true),
			"Loaded requiredTags AllTags must match");
		Check(hub != nullptr && hub->choices[0].requiredTags.NoneTags.HasTag("State.Debuff.Silenced", true),
			"Loaded requiredTags NoneTags must match");

		// 손상 JSON 로드 실패 시 기존 그래프 내용 보존
		Check(!loaded.LoadFromJson("{invalid_json"), "Malformed graph JSON must fail to load");
		Check(loaded.graphId == original.graphId && loaded.nodes.size() == original.nodes.size(),
			"Failed graph LoadFromJson must preserve existing graph");
	}

	void TestLinearProgressAndCommandWhitelist()
	{
		const Engine::DialogueGraphAsset graph = BuildSampleGraph();
		Engine::DialogueSession session;
		ConfigureSession(session);

		Engine::DialogueContext context;
		Check(session.Start(graph, "", context), "Session Start with empty startNodeId must use entryNodeId");
		Check(session.IsActive(), "Session must be active after Start");
		Check(!session.IsWaitingForChoice(), "Linear intro node must not wait for choice");
		Check(session.GetCurrentNode() != nullptr && session.GetCurrentNode()->textLocaleKey == "dlg.harbor.intro_01",
			"Entry node locale key must match intro_01");

		// 화이트리스트 커맨드는 실행되고 미등록 커맨드는 차단·기록되어야 한다.
		Check(context.intVars["gold"] == 50, "Whitelisted add_gold command must execute");
		const auto& rejected = session.GetRejectedCommands();
		Check(rejected.size() == 1, "Exactly one unregistered command must be rejected");
		Check(rejected[0].nodeId == "intro" && rejected[0].commandName == "exec_shell"
			&& rejected[0].arguments.size() == 1 && rejected[0].arguments[0] == "unsafe_payload",
			"Rejected command diagnostic must record nodeId, commandName, and arguments");

		// nextNodeId 선형 진행
		Check(session.Advance(context), "Advance from intro to intro_02 must succeed");
		Check(session.GetCurrentNode() != nullptr && session.GetCurrentNode()->textLocaleKey == "dlg.harbor.intro_02",
			"Current node must advance to intro_02");
		Check(session.Advance(context), "Advance from intro_02 to hub must succeed");
		Check(session.IsWaitingForChoice(), "Hub node with choices must wait for choice");
		Check(!session.Advance(context), "Advance must fail while waiting for available choices");

		const auto& visited = session.GetVisitedNodeIds();
		Check(visited.size() == 3 && visited[0] == "intro" && visited[1] == "intro_02" && visited[2] == "hub",
			"Visited node IDs must track entry order");
	}

	void TestConditionAndTagBranching()
	{
		const Engine::DialogueGraphAsset graph = BuildSampleGraph();
		auto& registry = Engine::GameplayTagRegistry::Get();
		const auto merchantTag = registry.RegisterTag("Character.Role.Merchant");
		const auto silencedTag = registry.RegisterTag("State.Debuff.Silenced");
		const auto guardCaptainTag = registry.RegisterTag("Faction.Guard.Captain");

		// 분기 경로 1: 상인 태그 + gold >= 50 -> choice_trade 노출 및 branch_trade 진입
		{
			Engine::DialogueSession session;
			ConfigureSession(session);
			Engine::DialogueContext context;
			context.speakerTags.AddTag(merchantTag);

			Check(session.Start(graph, "hub", context), "Start at hub for branch 1 must succeed");
			context.intVars["gold"] = 80;
			const auto choices = session.GetAvailableChoices(context);
			Check(choices.size() == 2 && choices[0].choiceId == "choice_trade" && choices[1].choiceId == "choice_leave",
				"Branch 1 must expose trade and leave choices only (unknown_condition fails closed)");

			Check(session.SelectChoice(0, context), "Selecting choice_trade must succeed");
			Check(session.GetCurrentNodeId() == "branch_trade", "Must enter branch_trade");
			Check(context.boolVars["traded"], "branch_trade command must set traded flag");
			Check(session.Advance(context) && !session.IsActive(), "Advancing end node must finish session");
		}

		// 분기 경로 2: Silenced로 trade 차단 + 하위 태그(Faction.Guard.Captain)와 hasSeal로 order 노출
		{
			Engine::DialogueSession session;
			ConfigureSession(session);
			Engine::DialogueContext context;
			context.speakerTags.AddTag(merchantTag);
			context.speakerTags.AddTag(silencedTag);
			context.speakerTags.AddTag(guardCaptainTag);
			context.intVars["gold"] = 80;
			context.boolVars["hasSeal"] = true;

			Check(session.Start(graph, "hub", context), "Start at hub for branch 2 must succeed");
			const auto choices = session.GetAvailableChoices(context);
			Check(choices.size() == 2 && choices[0].choiceId == "choice_order" && choices[1].choiceId == "choice_leave",
				"Branch 2 must block trade via NoneTags and allow order via hierarchical AnyTags match");

			Check(session.SelectChoice(0, context), "Selecting choice_order must succeed");
			Check(session.GetCurrentNodeId() == "branch_order", "Must enter branch_order");
			Check(context.boolVars["ordered"], "branch_order command must set ordered flag");
			Check(session.Advance(context) && !session.IsActive(), "Advancing branch_order end node must finish session");
		}
	}

	void TestSaveResumeAndInvalidStateRejection()
	{
		const Engine::DialogueGraphAsset graph = BuildSampleGraph();
		auto& registry = Engine::GameplayTagRegistry::Get();
		const auto merchantTag = registry.RegisterTag("Character.Role.Merchant");

		Engine::DialogueSession session;
		ConfigureSession(session);
		Engine::DialogueContext context;
		context.speakerTags.AddTag(merchantTag);
		context.stringVars["playerName"] = "Aria";

		Check(session.Start(graph, "", context), "Start before yield save must succeed");
		Check(session.Advance(context), "Advance to intro_02 must succeed");
		Check(session.Advance(context), "Advance to hub must succeed");
		Check(session.IsWaitingForChoice(), "Session must yield at hub");
		context.boolVars["savedAtHub"] = true;

		std::string savedJson;
		Check(session.SaveStateToJson(context, savedJson), "SaveStateToJson must succeed at yield state");

		// 새 세션으로 복원 후 남은 대화 완주
		Engine::DialogueSession resumed;
		ConfigureSession(resumed);
		Engine::DialogueContext resumedCtx;
		resumedCtx.speakerTags.AddTag(merchantTag);
		Check(resumed.LoadStateFromJson(graph, savedJson, resumedCtx), "LoadStateFromJson must succeed");
		Check(resumed.IsActive() && resumed.IsWaitingForChoice(), "Resumed session must remain yielded at hub");
		Check(resumed.GetCurrentNodeId() == "hub", "Resumed currentNodeId must be hub");
		Check(resumed.GetVisitedNodeIds().size() == 3, "Resumed visitedNodeIds must match saved count");
		Check(resumedCtx.intVars["gold"] == 50, "Resumed gold must match without re-running onEnterCommands");
		Check(resumedCtx.boolVars["savedAtHub"], "Resumed boolVars must match");
		Check(resumedCtx.stringVars["playerName"] == "Aria", "Resumed stringVars must match");

		// 손상 JSON, graphId 불일치, 존재하지 않는 nodeId, 타입 오류 거부 시 기존 상태 보존
		Engine::DialogueContext sentinel = resumedCtx;
		Check(!resumed.LoadStateFromJson(graph, "{broken_json", resumedCtx),
			"Corrupted state JSON must be rejected");
		Check(!resumed.LoadStateFromJson(graph,
			R"({"graphId":"other.graph","currentNodeId":"hub"})", resumedCtx),
			"Mismatched graphId must be rejected");
		Check(!resumed.LoadStateFromJson(graph,
			R"({"graphId":"quest.harbor.intro","currentNodeId":"missing_node"})", resumedCtx),
			"Non-existent currentNodeId must be rejected");
		Check(!resumed.LoadStateFromJson(graph,
			R"({"graphId":"quest.harbor.intro","currentNodeId":"intro","intVars":"not_a_map"})", resumedCtx),
			"Invalid intVars type must be rejected");

		Check(resumed.IsActive() && resumed.GetCurrentNodeId() == "hub" && resumed.GetVisitedNodeIds().size() == 3,
			"Failed LoadStateFromJson must preserve active session state");
		Check(resumedCtx.intVars == sentinel.intVars && resumedCtx.boolVars == sentinel.boolVars
			&& resumedCtx.stringVars == sentinel.stringVars,
			"Failed LoadStateFromJson must preserve context variables");

		// 재개된 세션으로 남은 선택 및 종료까지 완주
		Check(resumed.SelectChoice(0, resumedCtx), "Resumed session SelectChoice must succeed");
		Check(resumed.GetCurrentNodeId() == "branch_trade", "Resumed session must enter branch_trade");
		Check(resumedCtx.boolVars["traded"], "Resumed session must execute branch_trade command");
		Check(resumed.Advance(resumedCtx) && !resumed.IsActive(), "Resumed session must finish cleanly");
	}
}

int main()
{
	TestGraphJsonRoundTripAndCorruption();
	TestLinearProgressAndCommandWhitelist();
	TestConditionAndTagBranching();
	TestSaveResumeAndInvalidStateRejection();

	if (g_Failures > 0)
	{
		std::cerr << "DialogueRuntimeCheck failed with " << g_Failures << " failure(s).\n";
		return 1;
	}

	std::cout << "All DialogueRuntimeCheck tests passed.\n";
	return 0;
}
