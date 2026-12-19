#include "DialogueRuntime.h"

#include <archive/ArchiveInterface.h>
#include <archive/JsonArchive.h>

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace Engine
{
	namespace DialogueDetail
	{
		static archive::ArchiveResult ReadOptionalString(const archive::IArchive& ar, std::string_view key, std::string& outValue)
		{
			bool exists = false;
			if (const auto res = ar.HasField(key, exists); !res) return res;
			if (!exists)
			{
				outValue.clear();
				return {};
			}
			return ar.Read(key, outValue);
		}

		static archive::ArchiveResult ReadOptionalBool(const archive::IArchive& ar, std::string_view key, bool& outValue)
		{
			bool exists = false;
			if (const auto res = ar.HasField(key, exists); !res) return res;
			if (!exists)
			{
				outValue = false;
				return {};
			}
			return ar.Read(key, outValue);
		}

		static archive::ArchiveResult ReadOptionalStringArray(const archive::IArchive& ar, std::string_view key, std::vector<std::string>& outValues)
		{
			bool exists = false;
			if (const auto res = ar.HasField(key, exists); !res) return res;
			if (!exists)
			{
				outValues.clear();
				return {};
			}
			return ar.ReadArray(key, outValues);
		}

		template<typename Map>
		static archive::ArchiveResult ReadOptionalMap(const archive::IArchive& ar, std::string_view key, Map& outMap)
		{
			bool exists = false;
			if (const auto res = ar.HasField(key, exists); !res) return res;
			if (!exists)
			{
				outMap.clear();
				return {};
			}
			return ar.ReadMap(key, outMap);
		}

		static std::vector<std::string> ExtractTagNames(const GameplayTagContainer& container)
		{
			const auto tags = container.GetTags();
			std::vector<std::string> names;
			names.reserve(tags.size());
			for (const GameplayTag& tag : tags)
			{
				if (tag.IsValid()) names.push_back(tag.ToString());
			}
			return names;
		}

		static archive::ArchiveResult ReadTagContainer(const archive::IArchive& ar, std::string_view key, GameplayTagContainer& outContainer)
		{
			std::vector<std::string> names;
			if (const auto res = ReadOptionalStringArray(ar, key, names); !res) return res;

			GameplayTagContainer candidate;
			auto& registry = GameplayTagRegistry::Get();
			for (const std::string& name : names)
			{
				const GameplayTag tag = registry.RegisterTag(name);
				if (!tag.IsValid()) return { archive::ArchiveErrorCode::InvalidValue, std::string(key) };
				candidate.AddTag(tag);
			}

			outContainer = std::move(candidate);
			return {};
		}

		static archive::ArchiveResult WriteTagQuery(archive::IArchive& ar, const GameplayTagQuery& query)
		{
			if (const auto res = ar.WriteArray("allTags", ExtractTagNames(query.AllTags)); !res) return res;
			if (const auto res = ar.WriteArray("anyTags", ExtractTagNames(query.AnyTags)); !res) return res;
			if (const auto res = ar.WriteArray("noneTags", ExtractTagNames(query.NoneTags)); !res) return res;
			return ar.Write("exactMatch", query.ExactMatch);
		}

		static archive::ArchiveResult ReadTagQuery(const archive::IArchive& ar, GameplayTagQuery& outQuery)
		{
			GameplayTagQuery candidate{};
			if (const auto res = ReadTagContainer(ar, "allTags", candidate.AllTags); !res) return res;
			if (const auto res = ReadTagContainer(ar, "anyTags", candidate.AnyTags); !res) return res;
			if (const auto res = ReadTagContainer(ar, "noneTags", candidate.NoneTags); !res) return res;
			if (const auto res = ReadOptionalBool(ar, "exactMatch", candidate.ExactMatch); !res) return res;
			outQuery = std::move(candidate);
			return {};
		}

		static archive::ArchiveResult WriteCommand(archive::IArchive& ar, const DialogueCommandInvocation& cmd)
		{
			if (const auto res = ar.Write("commandName", cmd.commandName); !res) return res;
			return ar.WriteArray("arguments", cmd.arguments);
		}

		static archive::ArchiveResult ReadCommand(const archive::IArchive& ar, DialogueCommandInvocation& outCmd)
		{
			DialogueCommandInvocation candidate{};
			if (const auto res = ar.Read("commandName", candidate.commandName); !res) return res;
			if (candidate.commandName.empty()) return { archive::ArchiveErrorCode::InvalidValue, "commandName" };
			if (const auto res = ReadOptionalStringArray(ar, "arguments", candidate.arguments); !res) return res;
			outCmd = std::move(candidate);
			return {};
		}

		static archive::ArchiveResult WriteChoice(archive::IArchive& ar, const DialogueChoice& choice)
		{
			if (const auto res = ar.Write("choiceId", choice.choiceId); !res) return res;
			if (const auto res = ar.Write("textLocaleKey", choice.textLocaleKey); !res) return res;
			if (const auto res = ar.Write("targetNodeId", choice.targetNodeId); !res) return res;
			if (const auto res = ar.Write("conditionKey", choice.conditionKey); !res) return res;
			return ar.WriteObject("requiredTags", choice.requiredTags, WriteTagQuery);
		}

		static archive::ArchiveResult ReadChoice(const archive::IArchive& ar, DialogueChoice& outChoice)
		{
			DialogueChoice candidate{};
			if (const auto res = ReadOptionalString(ar, "choiceId", candidate.choiceId); !res) return res;
			if (const auto res = ReadOptionalString(ar, "textLocaleKey", candidate.textLocaleKey); !res) return res;
			if (const auto res = ReadOptionalString(ar, "targetNodeId", candidate.targetNodeId); !res) return res;
			if (const auto res = ReadOptionalString(ar, "conditionKey", candidate.conditionKey); !res) return res;

			bool hasTags = false;
			if (const auto res = ar.HasField("requiredTags", hasTags); !res) return res;
			if (hasTags)
			{
				if (const auto res = ar.ReadObject("requiredTags", candidate.requiredTags, ReadTagQuery); !res) return res;
			}

			outChoice = std::move(candidate);
			return {};
		}

		static archive::ArchiveResult WriteNode(archive::IArchive& ar, const DialogueNode& node)
		{
			if (const auto res = ar.Write("nodeId", node.nodeId); !res) return res;
			if (const auto res = ar.Write("speakerKey", node.speakerKey); !res) return res;
			if (const auto res = ar.Write("textLocaleKey", node.textLocaleKey); !res) return res;
			if (const auto res = ar.WriteObjectArray("choices", node.choices, WriteChoice); !res) return res;
			if (const auto res = ar.WriteObjectArray("onEnterCommands", node.onEnterCommands, WriteCommand); !res) return res;
			if (const auto res = ar.Write("nextNodeId", node.nextNodeId); !res) return res;
			return ar.Write("isEndNode", node.isEndNode);
		}

		static archive::ArchiveResult ReadNode(const archive::IArchive& ar, DialogueNode& outNode)
		{
			DialogueNode candidate{};
			if (const auto res = ar.Read("nodeId", candidate.nodeId); !res) return res;
			if (candidate.nodeId.empty()) return { archive::ArchiveErrorCode::InvalidValue, "nodeId" };
			if (const auto res = ReadOptionalString(ar, "speakerKey", candidate.speakerKey); !res) return res;
			if (const auto res = ReadOptionalString(ar, "textLocaleKey", candidate.textLocaleKey); !res) return res;

			bool hasChoices = false;
			if (const auto res = ar.HasField("choices", hasChoices); !res) return res;
			if (hasChoices)
			{
				if (const auto res = ar.ReadObjectArray("choices", candidate.choices, ReadChoice); !res) return res;
			}

			bool hasCommands = false;
			if (const auto res = ar.HasField("onEnterCommands", hasCommands); !res) return res;
			if (hasCommands)
			{
				if (const auto res = ar.ReadObjectArray("onEnterCommands", candidate.onEnterCommands, ReadCommand); !res) return res;
			}

			if (const auto res = ReadOptionalString(ar, "nextNodeId", candidate.nextNodeId); !res) return res;
			if (const auto res = ReadOptionalBool(ar, "isEndNode", candidate.isEndNode); !res) return res;

			outNode = std::move(candidate);
			return {};
		}

		static bool ValidateUniqueNodeIds(const std::vector<DialogueNode>& nodes)
		{
			std::unordered_set<std::string_view> seen;
			seen.reserve(nodes.size());
			for (const DialogueNode& node : nodes)
			{
				if (node.nodeId.empty()) return false;
				if (!seen.insert(node.nodeId).second) return false;
			}
			return true;
		}
	}

	// ── DialogueGraphAsset ──

	const DialogueNode* DialogueGraphAsset::FindNode(std::string_view nodeId) const noexcept
	{
		if (nodeId.empty()) return nullptr;
		for (const DialogueNode& node : nodes)
		{
			if (node.nodeId == nodeId) return &node;
		}
		return nullptr;
	}

	bool DialogueGraphAsset::SaveToJson(std::string& outJson) const
	{
		if (!DialogueDetail::ValidateUniqueNodeIds(nodes)) return false;

		archive::JsonArchive writer;
		if (!writer.Write("graphId", graphId)) return false;
		if (!writer.Write("entryNodeId", entryNodeId)) return false;
		if (!writer.WriteObjectArray("nodes", nodes, DialogueDetail::WriteNode)) return false;
		return static_cast<bool>(writer.ToJson(outJson));
	}

	bool DialogueGraphAsset::LoadFromJson(std::string_view json)
	{
		archive::JsonArchive reader;
		if (!reader.Parse(json)) return false;

		DialogueGraphAsset candidate{};
		if (!reader.Read("graphId", candidate.graphId)) return false;
		if (!DialogueDetail::ReadOptionalString(reader, "entryNodeId", candidate.entryNodeId)) return false;

		bool hasNodes = false;
		if (!reader.HasField("nodes", hasNodes)) return false;
		if (hasNodes)
		{
			if (!reader.ReadObjectArray("nodes", candidate.nodes, DialogueDetail::ReadNode)) return false;
		}

		if (!DialogueDetail::ValidateUniqueNodeIds(candidate.nodes)) return false;
		*this = std::move(candidate);
		return true;
	}

	// ── DialogueSession ──

	bool DialogueSession::RegisterCondition(std::string key, DialogueConditionCallback callback)
	{
		if (key.empty() || !callback) return false;
		m_Conditions[std::move(key)] = std::move(callback);
		return true;
	}

	bool DialogueSession::RegisterCommand(std::string name, DialogueCommandCallback callback)
	{
		if (name.empty() || !callback) return false;
		m_Commands[std::move(name)] = std::move(callback);
		return true;
	}

	bool DialogueSession::Start(const DialogueGraphAsset& graph, std::string_view startNodeId, DialogueContext& context)
	{
		const std::string_view resolvedStartId = startNodeId.empty() ? std::string_view(graph.entryNodeId) : startNodeId;
		const DialogueNode* startNode = graph.FindNode(resolvedStartId);
		if (!startNode) return false;

		m_Graph = &graph;
		m_VisitedNodeIds.clear();
		m_RejectedCommands.clear();
		m_Active = true;
		EnterNode(*startNode, context);
		return true;
	}

	const DialogueNode* DialogueSession::GetCurrentNode() const noexcept
	{
		if (!m_Active || !m_Graph || m_CurrentNodeId.empty()) return nullptr;
		return m_Graph->FindNode(m_CurrentNodeId);
	}

	bool DialogueSession::IsWaitingForChoice() const noexcept
	{
		const DialogueNode* current = GetCurrentNode();
		return current != nullptr && !current->isEndNode && !current->choices.empty();
	}

	std::vector<DialogueChoice> DialogueSession::GetAvailableChoices(const DialogueContext& context) const
	{
		std::vector<DialogueChoice> available;
		const DialogueNode* current = GetCurrentNode();
		if (!current || current->isEndNode) return available;

		available.reserve(current->choices.size());
		for (const DialogueChoice& choice : current->choices)
		{
			if (!EvaluateChoiceCondition(choice, context)) continue;
			if (!choice.requiredTags.Matches(context.speakerTags)) continue;
			available.push_back(choice);
		}
		return available;
	}

	bool DialogueSession::SelectChoice(std::size_t choiceIndex, DialogueContext& context)
	{
		const DialogueNode* current = GetCurrentNode();
		if (!current || current->isEndNode) return false;

		const auto available = GetAvailableChoices(context);
		if (choiceIndex >= available.size()) return false;

		const DialogueChoice& selected = available[choiceIndex];
		if (selected.targetNodeId.empty())
		{
			EndSession();
			return true;
		}

		const DialogueNode* target = m_Graph->FindNode(selected.targetNodeId);
		if (!target) return false;

		EnterNode(*target, context);
		return true;
	}

	bool DialogueSession::Advance(DialogueContext& context)
	{
		const DialogueNode* current = GetCurrentNode();
		if (!current) return false;

		if (current->isEndNode)
		{
			EndSession();
			return true;
		}

		if (!current->choices.empty())
		{
			// 선택 가능한 분기가 남아 있으면 반드시 SelectChoice로 진행해야 한다.
			if (!GetAvailableChoices(context).empty()) return false;
		}

		if (current->nextNodeId.empty())
		{
			EndSession();
			return true;
		}

		const DialogueNode* next = m_Graph->FindNode(current->nextNodeId);
		if (!next) return false;

		EnterNode(*next, context);
		return true;
	}

	bool DialogueSession::SaveStateToJson(const DialogueContext& context, std::string& outJson) const
	{
		if (!IsActive() || m_CurrentNodeId.empty()) return false;

		archive::JsonArchive writer;
		if (!writer.Write("graphId", m_Graph->graphId)) return false;
		if (!writer.Write("currentNodeId", m_CurrentNodeId)) return false;
		if (!writer.WriteArray("visitedNodeIds", m_VisitedNodeIds)) return false;
		if (!writer.WriteMap("intVars", context.intVars)) return false;
		if (!writer.WriteMap("boolVars", context.boolVars)) return false;
		if (!writer.WriteMap("stringVars", context.stringVars)) return false;
		return static_cast<bool>(writer.ToJson(outJson));
	}

	bool DialogueSession::LoadStateFromJson(const DialogueGraphAsset& graph, std::string_view json, DialogueContext& context)
	{
		archive::JsonArchive reader;
		if (!reader.Parse(json)) return false;

		std::string candidateGraphId;
		std::string candidateNodeId;
		std::vector<std::string> candidateVisited;
		std::map<std::string, int32> candidateIntVars;
		std::map<std::string, bool> candidateBoolVars;
		std::map<std::string, std::string> candidateStringVars;

		if (!reader.Read("graphId", candidateGraphId)) return false;
		if (candidateGraphId != graph.graphId) return false;

		if (!reader.Read("currentNodeId", candidateNodeId)) return false;
		if (candidateNodeId.empty() || !graph.FindNode(candidateNodeId)) return false;

		if (!DialogueDetail::ReadOptionalStringArray(reader, "visitedNodeIds", candidateVisited)) return false;
		if (!DialogueDetail::ReadOptionalMap(reader, "intVars", candidateIntVars)) return false;
		if (!DialogueDetail::ReadOptionalMap(reader, "boolVars", candidateBoolVars)) return false;
		if (!DialogueDetail::ReadOptionalMap(reader, "stringVars", candidateStringVars)) return false;

		// 모든 검증을 통과한 뒤에만 세션 상태와 컨텍스트 변수를 갱신한다.
		m_Graph = &graph;
		m_CurrentNodeId = std::move(candidateNodeId);
		m_VisitedNodeIds = std::move(candidateVisited);
		m_RejectedCommands.clear();
		m_Active = true;

		context.intVars = std::move(candidateIntVars);
		context.boolVars = std::move(candidateBoolVars);
		context.stringVars = std::move(candidateStringVars);
		return true;
	}

	void DialogueSession::EnterNode(const DialogueNode& node, DialogueContext& context)
	{
		m_CurrentNodeId = node.nodeId;
		RecordVisitedNode(node.nodeId);

		for (const DialogueCommandInvocation& cmd : node.onEnterCommands)
		{
			const auto it = m_Commands.find(cmd.commandName);
			if (it == m_Commands.end())
			{
				m_RejectedCommands.push_back(DialogueRejectedCommand{ node.nodeId, cmd.commandName, cmd.arguments });
				continue;
			}
			it->second(cmd, context);
		}
	}

	void DialogueSession::RecordVisitedNode(std::string_view nodeId)
	{
		const auto it = std::find(m_VisitedNodeIds.begin(), m_VisitedNodeIds.end(), nodeId);
		if (it == m_VisitedNodeIds.end())
		{
			m_VisitedNodeIds.emplace_back(nodeId);
		}
	}

	void DialogueSession::EndSession() noexcept
	{
		m_Active = false;
		m_CurrentNodeId.clear();
	}

	bool DialogueSession::EvaluateChoiceCondition(const DialogueChoice& choice, const DialogueContext& context) const
	{
		if (choice.conditionKey.empty()) return true;

		const auto it = m_Conditions.find(choice.conditionKey);
		if (it == m_Conditions.end()) return false;
		return it->second(context);
	}
}
