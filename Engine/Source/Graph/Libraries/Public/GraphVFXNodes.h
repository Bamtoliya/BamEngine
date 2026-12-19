#pragma once

#include "GraphAnnotations.h"
#include "GraphSystem.h"
#include "Scene.h"
#include "GraphGameplayTarget.h"
#include "ActionTimelineComponent.h"
#include "FlagComponent.h"
#include "CompositeVFXComponent.h"
#include "CompositeEffect.h"
#include "ParticleEffect.h"
#include "ParticleEffectComponent.h"
#include "ResourceManager.h"
#include "ResourceHandle.h"
#include "TransformComponent.h"
#include "WorldTransformComponent.h"
#include "TransformSystem.h"
#include "NameComponent.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <entt/entity/registry.hpp>

namespace Engine::GraphGameplay
{
	// ── VFX 노드 (복합 VFX·파티클 이펙트) ──
	// 생성 노드는 엔티티 번호(32비트)를 돌려준다. 실패하면 -1이다. 다른 VFX 노드는 이 번호를 받는다.
	namespace Detail
	{
		inline entt::entity CreateVFXEntity(Scene& scene, const wchar_t* name, const glm::vec3& position)
		{
			const Entity newEntity = scene.CreateEntity();
			const entt::entity vfxEntity = newEntity.GetEntityHandle();
			auto& world = scene.GetRegistry();
			world.get_or_emplace<NameComponent>(vfxEntity).name = name;

			auto& trans = world.get_or_emplace<TransformComponent>(vfxEntity);
			(void)trans.SetLocalPosition(position);
			auto& worldTrans = world.get_or_emplace<WorldTransformComponent>(vfxEntity);
			TransformSystem::UpdateRootWorld(trans, worldTrans);

			auto& flag = world.get_or_emplace<FlagComponent>(vfxEntity);
			flag.flags = EEntityFlag::Active | EEntityFlag::Visible;
			flag.effectiveFlags = flag.flags;
			return vfxEntity;
		}

		// 생성 노드가 돌려준 번호를 VFX 엔티티로 바꾼다. 음수·범위 밖·지워진 엔티티는 null이다.
		inline entt::entity ResolveVFXEntity(const entt::registry& reg, std::int64_t vfxEntityId)
		{
			if (vfxEntityId < 0 || vfxEntityId > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max())) return entt::null;
			const entt::entity entity = static_cast<entt::entity>(static_cast<std::uint32_t>(vfxEntityId));
			return reg.valid(entity) ? entity : entt::null;
		}
	}

	FUNCTION(GRAPH_CALLABLE("VFX.SpawnCompositeVFX"), DISPLAY_NAME("NODE_VFX_SPAWN_COMPOSITE_VFX"),
		CATEGORY("CATEGORY_VFX"),
		META("Graph.PinAsset.vfxPath", "CompositeEffect"),
		GRAPH_PIN_DEFAULT("vfxPath", ""), GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f),
		GRAPH_PIN_DEFAULT("z", 0.0f), GRAPH_PIN_DEFAULT("playRate", 1.0f), GRAPH_PIN_NAME("vfxPath", "PIN_VFX_PATH"),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"),
		GRAPH_PIN_NAME("playRate", "PIN_PLAY_RATE"))
		inline std::int64_t SpawnCompositeVFX(std::string vfxPath, float x, float y, float z, float playRate)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene || vfxPath.empty() || !ResourceManager::IsCreated()) return -1;

		ResourceHandle<CompositeEffect> effectHandle(ResourceManager::Get().LoadFile(vfxPath));
		if (!effectHandle.Get()) return -1;

		const entt::entity vfxEntity = Detail::CreateVFXEntity(*scene, L"Spawned_CompositeVFX", glm::vec3(x, y, z));
		auto& world = scene->GetRegistry();
		auto& vfxComp = world.get_or_emplace<CompositeVFXComponent>(vfxEntity);
		vfxComp.effectHandle = std::move(effectHandle);
		vfxComp.isPlaying = true;
		vfxComp.isLooping = false;
		vfxComp.playOnce = true;
		vfxComp.playRate = playRate > 0.0f ? playRate : 1.0f;
		vfxComp.Restart();

		world.get_or_emplace<ActionVFXLifecycleComponent>(vfxEntity).autoDestroy = true;
		return static_cast<std::int64_t>(static_cast<std::uint32_t>(vfxEntity));
	}

	// 단일 파티클 이펙트(.bameffect). 재생 길이가 있으면 끝나고 입자가 사라진 뒤 지워지고, 길이가 0(무한 반복)이면 Stop VFX로 멈춰야 한다.
	FUNCTION(GRAPH_CALLABLE("VFX.SpawnParticleEffect"), DISPLAY_NAME("NODE_VFX_SPAWN_PARTICLE_EFFECT"),
		CATEGORY("CATEGORY_VFX"),
		META("Graph.PinAsset.effectPath", "ParticleEffect"),
		GRAPH_PIN_DEFAULT("effectPath", ""), GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f),
		GRAPH_PIN_DEFAULT("z", 0.0f), GRAPH_PIN_DEFAULT("playRate", 1.0f), GRAPH_PIN_NAME("effectPath", "PIN_EFFECT_PATH"),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"),
		GRAPH_PIN_NAME("playRate", "PIN_PLAY_RATE"))
		inline std::int64_t SpawnParticleEffect(std::string effectPath, float x, float y, float z, float playRate)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene || effectPath.empty() || !ResourceManager::IsCreated()) return -1;

		ResourceHandle<ParticleEffect> effectHandle(ResourceManager::Get().LoadFile(effectPath));
		const auto* effect = effectHandle.Get();
		if (!effect || effect->GetEmitters().empty()) return -1;

		const entt::entity vfxEntity = Detail::CreateVFXEntity(*scene, L"Spawned_ParticleEffect", glm::vec3(x, y, z));
		auto& world = scene->GetRegistry();
		auto& particle = world.emplace<ParticleEffectComponent>(vfxEntity);
		particle.effectHandle = std::move(effectHandle);
		particle.playRate = playRate > 0.0f ? playRate : 1.0f;
		if (particle.effectHandle->GetPlaybackDuration() > 0.0f)
			world.emplace<ActionVFXLifecycleComponent>(vfxEntity);
		return static_cast<std::int64_t>(static_cast<std::uint32_t>(vfxEntity));
	}

	// 타임라인 노티파이의 소켓 부착과 같은 컴포넌트를 쓴다. 위치는 다음 액션 타임라인 갱신부터 따라가고, 대상이 죽으면 VFX도 지워진다.
	// 히트스톱은 부착 대상의 배율을 따른다. targetEntityId가 -1이면 이 그래프의 엔티티, boneName이 비면 대상 원점이다.
	FUNCTION(GRAPH_CALLABLE("VFX.AttachToSocket"), DISPLAY_NAME("NODE_VFX_ATTACH_TO_SOCKET"), CATEGORY("CATEGORY_VFX"),
		GRAPH_PIN_DEFAULT("vfxEntityId", -1), GRAPH_PIN_DEFAULT("targetEntityId", -1), GRAPH_PIN_DEFAULT("boneName", ""),
		GRAPH_PIN_DEFAULT("offsetX", 0.0f), GRAPH_PIN_DEFAULT("offsetY", 0.0f), GRAPH_PIN_DEFAULT("offsetZ", 0.0f),
		GRAPH_PIN_NAME("vfxEntityId", "PIN_VFX_ENTITY_ID"), GRAPH_PIN_NAME("targetEntityId", "PIN_TARGET_ENTITY_ID"),
		GRAPH_PIN_NAME("boneName", "PIN_BONE_NAME"), GRAPH_PIN_NAME("offsetX", "PIN_OFFSET_X"),
		GRAPH_PIN_NAME("offsetY", "PIN_OFFSET_Y"), GRAPH_PIN_NAME("offsetZ", "PIN_OFFSET_Z"))
		inline bool AttachVFXToSocket(std::int64_t vfxEntityId, std::int64_t targetEntityId, std::string boneName, float offsetX, float offsetY, float offsetZ)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return false;
		auto& world = scene->GetRegistry();
		const entt::entity vfxEntity = Detail::ResolveVFXEntity(world, vfxEntityId);
		const entt::entity target = Detail::ResolveGameplayTargetEntity(world, targetEntityId);
		if (vfxEntity == entt::null || target == entt::null || vfxEntity == target) return false;

		auto& attach = world.get_or_emplace<SocketAttachmentComponent>(vfxEntity);
		attach.targetEntity = target;
		attach.boneName = std::move(boneName);
		attach.offsetPosition = glm::vec3(offsetX, offsetY, offsetZ);
		return true;
	}

	// immediate가 false면 새 방출만 멈추고 남은 입자가 사라진 뒤 엔티티를 지운다. true면 바로 지운다.
	FUNCTION(GRAPH_CALLABLE("VFX.StopVFX"), DISPLAY_NAME("NODE_VFX_STOP_VFX"), CATEGORY("CATEGORY_VFX"),
		GRAPH_PIN_DEFAULT("vfxEntityId", -1), GRAPH_PIN_DEFAULT("immediate", false),
		GRAPH_PIN_NAME("vfxEntityId", "PIN_VFX_ENTITY_ID"), GRAPH_PIN_NAME("immediate", "PIN_IMMEDIATE"))
		inline bool StopVFX(std::int64_t vfxEntityId, bool immediate)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return false;
		auto& world = scene->GetRegistry();
		const entt::entity vfxEntity = Detail::ResolveVFXEntity(world, vfxEntityId);
		if (vfxEntity == entt::null) return false;
		auto* composite = world.try_get<CompositeVFXComponent>(vfxEntity);
		auto* particle = world.try_get<ParticleEffectComponent>(vfxEntity);
		if (!composite && !particle) return false;

		if (immediate)
		{
			const Entity entity = scene->FindEntity(vfxEntity);
			return entity && scene->DestroyEntity(entity);
		}
		if (composite)
		{
			composite->isLooping = false;
			composite->Release();
		}
		if (particle) particle->stopEmission = true;
		world.get_or_emplace<ActionVFXLifecycleComponent>(vfxEntity).autoDestroy = true;
		return true;
	}

	FUNCTION(GRAPH_CALLABLE("VFX.SetPlayRate"), DISPLAY_NAME("NODE_VFX_SET_PLAY_RATE"), CATEGORY("CATEGORY_VFX"),
		GRAPH_PIN_DEFAULT("vfxEntityId", -1), GRAPH_PIN_DEFAULT("playRate", 1.0f),
		GRAPH_PIN_NAME("vfxEntityId", "PIN_VFX_ENTITY_ID"), GRAPH_PIN_NAME("playRate", "PIN_PLAY_RATE"))
		inline bool SetVFXPlayRate(std::int64_t vfxEntityId, float playRate)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return false;
		auto& world = scene->GetRegistry();
		const entt::entity vfxEntity = Detail::ResolveVFXEntity(world, vfxEntityId);
		if (vfxEntity == entt::null) return false;
		const float rate = std::max(0.0f, playRate);
		bool applied = false;
		if (auto* composite = world.try_get<CompositeVFXComponent>(vfxEntity)) { composite->playRate = rate; applied = true; }
		if (auto* particle = world.try_get<ParticleEffectComponent>(vfxEntity)) { particle->playRate = rate; applied = true; }
		return applied;
	}

	// 같은 에셋을 상황마다 다르게 쓰는 인스턴스 배율. emissionScale은 0~1(에셋 방출량이 최대), 색은 수명 색에, 크기는 수명 크기에 곱한다.
	FUNCTION(GRAPH_CALLABLE("VFX.SetParameters"), DISPLAY_NAME("NODE_VFX_SET_PARAMETERS"), CATEGORY("CATEGORY_VFX"),
		GRAPH_PIN_DEFAULT("vfxEntityId", -1), GRAPH_PIN_DEFAULT("emissionScale", 1.0f), GRAPH_PIN_DEFAULT("r", 1.0f),
		GRAPH_PIN_DEFAULT("g", 1.0f), GRAPH_PIN_DEFAULT("b", 1.0f), GRAPH_PIN_DEFAULT("a", 1.0f),
		GRAPH_PIN_DEFAULT("sizeScale", 1.0f), GRAPH_PIN_NAME("vfxEntityId", "PIN_VFX_ENTITY_ID"),
		GRAPH_PIN_NAME("emissionScale", "PIN_EMISSION_SCALE"), GRAPH_PIN_NAME("r", "PIN_R"), GRAPH_PIN_NAME("g", "PIN_G"),
		GRAPH_PIN_NAME("b", "PIN_B"), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("sizeScale", "PIN_SIZE_SCALE"))
		inline bool SetVFXParameters(std::int64_t vfxEntityId, float emissionScale, float r, float g, float b, float a, float sizeScale)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return false;
		auto& world = scene->GetRegistry();
		const entt::entity vfxEntity = Detail::ResolveVFXEntity(world, vfxEntityId);
		if (vfxEntity == entt::null) return false;
		const float emission = std::clamp(emissionScale, 0.0f, 1.0f);
		const glm::vec4 color = glm::max(glm::vec4(r, g, b, a), glm::vec4(0.0f));
		const float size = std::max(0.0f, sizeScale);
		bool applied = false;
		if (auto* composite = world.try_get<CompositeVFXComponent>(vfxEntity))
		{
			composite->emissionScale = emission;
			composite->colorScale = color;
			composite->sizeScale = size;
			applied = true;
		}
		if (auto* particle = world.try_get<ParticleEffectComponent>(vfxEntity))
		{
			particle->emissionScale = emission;
			particle->colorScale = color;
			particle->sizeScale = size;
			applied = true;
		}
		return applied;
	}
}
