#pragma once

#include "GraphAnnotations.h"
#include "GraphSystem.h"
#include "Scene.h"
#include "GraphGameplayApi.h"
#include "ComponentEnable.h"
#if !defined(__EMSCRIPTEN__)
#include "NetworkSystem.h"
#endif
#include <cstdint>
#include <string>

namespace Engine::GraphGameplay
{
	// ── 네트워크 RPC & 상태 노드 (Network) ──
	FUNCTION(GRAPH_CALLABLE("Net.SendServerRpc"), DISPLAY_NAME("NODE_NET_SEND_SERVER_RPC"), CATEGORY("CATEGORY_NETWORK"),
		GRAPH_PIN_DEFAULT("netId", 0), GRAPH_PIN_DEFAULT("rpcName", ""), GRAPH_PIN_DEFAULT("payloadText", ""),
		GRAPH_PIN_NAME("netId", "PIN_NET_ID"), GRAPH_PIN_NAME("rpcName", "PIN_RPC_NAME"),
		GRAPH_PIN_NAME("payloadText", "PIN_PAYLOAD_TEXT"))
	inline bool SendServerRpc(std::int64_t netId, std::string rpcName, std::string payloadText)
	{
		return GraphGameplayLibrary::SendServerRpc(netId, rpcName, payloadText);
	}

	FUNCTION(GRAPH_CALLABLE("Net.SendMulticastRpc"), DISPLAY_NAME("NODE_NET_SEND_MULTICAST_RPC"),
		CATEGORY("CATEGORY_NETWORK"),
		GRAPH_PIN_DEFAULT("netId", 0), GRAPH_PIN_DEFAULT("rpcName", ""), GRAPH_PIN_DEFAULT("payloadText", ""),
		GRAPH_PIN_NAME("netId", "PIN_NET_ID"), GRAPH_PIN_NAME("rpcName", "PIN_RPC_NAME"),
		GRAPH_PIN_NAME("payloadText", "PIN_PAYLOAD_TEXT"))
	inline bool SendMulticastRpc(std::int64_t netId, std::string rpcName, std::string payloadText)
	{
		return GraphGameplayLibrary::SendMulticastRpc(netId, rpcName, payloadText);
	}

	FUNCTION(GRAPH_PURE("Net.IsServer"), DISPLAY_NAME("NODE_NET_IS_SERVER"), CATEGORY("CATEGORY_NETWORK"))
	inline bool IsNetworkServer()
	{
		return GraphGameplayLibrary::IsNetworkServer();
	}

	FUNCTION(GRAPH_PURE("Net.IsClient"), DISPLAY_NAME("NODE_NET_IS_CLIENT"), CATEGORY("CATEGORY_NETWORK"))
	inline bool IsNetworkClient()
	{
		return GraphGameplayLibrary::IsNetworkClient();
	}

	FUNCTION(GRAPH_PURE("Net.GetSimulatedLatency"), DISPLAY_NAME("NODE_NET_GET_SIMULATED_LATENCY"),
		CATEGORY("CATEGORY_NETWORK"))
	inline float GetSimulatedLatency()
	{
		return GraphGameplayLibrary::GetNetworkSimulatedLatencyMs();
	}

	// ── 네트워크 노드 보강 (Network) ──
	FUNCTION(GRAPH_PURE("Net.IsLocallyControlled"), DISPLAY_NAME("NODE_NET_IS_LOCALLY_CONTROLLED"), CATEGORY("CATEGORY_NETWORK"))
	inline bool IsNetworkLocallyControlled()
	{
#if !defined(__EMSCRIPTEN__)
		const auto* net = NetworkSystem::GetActive();
		if (!net || net->GetDriver().GetNetworkMode() == Network::ENetworkMode::Standalone)
			return true;

		Scene* scene = GraphSystem::GetCurrentScene();
		const entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null || !scene->GetRegistry().valid(entity))
			return false;

		const auto* netId = TryGetEnabledComponent<NetworkIdentityComponent>(scene->GetRegistry(), entity);
		if (!netId)
			return true;

		return netId->IsLocallyControlled(net->GetDriver().GetLocalClientId());
#else
		return true;
#endif
	}
}
