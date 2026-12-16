#pragma once

#include "GraphAnnotations.h"
#include "GraphSystem.h"
#include "Scene.h"
#include "ComponentEnable.h"
#include "CharacterControllerComponent.h"
#ifndef BAM_WITH_GAMEPLAY_PACK
#define BAM_WITH_GAMEPLAY_PACK 1
#endif
#if BAM_WITH_GAMEPLAY_PACK
#include "ThirdPersonControllerComponent.h"
#endif
#include "SpringArmComponent.h"
#include "InputManager.h"
#include <array>
#include <cstdint>
#include <glm/gtx/norm.hpp>

namespace Engine::GraphGameplay
{
	// ── 캐릭터 컨트롤러 노드 (CharacterController) ──
	FUNCTION(GRAPH_CALLABLE("CharacterController.Move"), DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_MOVE"),
		CATEGORY("CATEGORY_CHARACTER_CONTROLLER"),
		GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f),
		GRAPH_PIN_DEFAULT("run", false), GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"),
		GRAPH_PIN_NAME("z", "PIN_Z"), GRAPH_PIN_NAME("run", "PIN_RUN"))
		inline void CharacterMove(float x, float y, float z, bool run)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;
		auto& reg = scene->GetRegistry();
		auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		if (!kcc) return;
		kcc->Move(glm::vec3(x, y, z), run);
	}
	FUNCTION(GRAPH_CALLABLE("CharacterController.Jump"), DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_JUMP"),
		CATEGORY("CATEGORY_CHARACTER_CONTROLLER"))
		inline void CharacterJump()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;
		auto& reg = scene->GetRegistry();
		auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		if (!kcc) return;
		kcc->Jump();
	}
	FUNCTION(GRAPH_PURE("CharacterController.IsGrounded"), DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_IS_GROUNDED"),
		CATEGORY("CATEGORY_CHARACTER_CONTROLLER"))
		inline bool CharacterIsGrounded()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return false;
		auto& reg = scene->GetRegistry();
		const auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		return kcc ? kcc->IsGrounded : false;
	}
	FUNCTION(GRAPH_PURE("CharacterController.GetVelocity"), DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_GET_VELOCITY"),
		CATEGORY("CATEGORY_CHARACTER_CONTROLLER"))
		inline std::array<float, 3> CharacterGetVelocity()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return { 0.0f, 0.0f, 0.0f };
		auto& reg = scene->GetRegistry();
		const auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		if (!kcc) return { 0.0f, 0.0f, 0.0f };
		return { kcc->Velocity.x, kcc->Velocity.y, kcc->Velocity.z };
	}
	FUNCTION(GRAPH_CALLABLE("CharacterController.SetVelocity"), DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_SET_VELOCITY"),
		CATEGORY("CATEGORY_CHARACTER_CONTROLLER"),
		GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"))
		inline void CharacterSetVelocity(float x, float y, float z)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;
		auto& reg = scene->GetRegistry();
		auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		if (!kcc) return;
		kcc->SetVelocity(glm::vec3(x, y, z));
	}
	FUNCTION(GRAPH_PURE("CharacterController.GetGroundNormal"),
		DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_GET_GROUND_NORMAL"), CATEGORY("CATEGORY_CHARACTER_CONTROLLER"))
		inline std::array<float, 3> CharacterGetGroundNormal()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return { 0.0f, 1.0f, 0.0f };
		auto& reg = scene->GetRegistry();
		const auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		if (!kcc) return { 0.0f, 1.0f, 0.0f };
		return { kcc->GroundNormal.x, kcc->GroundNormal.y, kcc->GroundNormal.z };
	}
	FUNCTION(GRAPH_PURE("CharacterController.GetGroundAngle"), DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_GET_GROUND_ANGLE"),
		CATEGORY("CATEGORY_CHARACTER_CONTROLLER"))
		inline float CharacterGetGroundAngle()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return 0.0f;
		auto& reg = scene->GetRegistry();
		const auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		return kcc ? kcc->GroundAngle : 0.0f;
	}

#if BAM_WITH_GAMEPLAY_PACK
	inline ThirdPersonControllerComponent* FindGraphMoveController()
	{
		auto* scene = GraphSystem::GetCurrentScene();
		const auto entity = GraphSystem::GetCurrentEntity();
		if (!scene) return nullptr;
		auto& world = scene->GetRegistry();
		if (!world.valid(entity) || !TryGetEnabledComponent<CharacterControllerComponent>(world, entity)) return nullptr;

		auto* ctrl = TryGetEnabledComponent<ThirdPersonControllerComponent>(world, entity);
		return ctrl && ctrl->InputEnabled && ctrl->UseGraphMoveInput ? ctrl : nullptr;
	}
#endif

	FUNCTION(GRAPH_CALLABLE("ThirdPersonController.SetMoveInput"), DISPLAY_NAME("NODE_THIRD_PERSON_SET_MOVE_INPUT"),
		CATEGORY("CATEGORY_PHYSICS"),
		GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f), GRAPH_PIN_DEFAULT("run", false),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("z", "PIN_Z"), GRAPH_PIN_NAME("run", "PIN_RUN"))
		inline void SetThirdPersonMoveInput(float x, float z, bool run)
	{
#if BAM_WITH_GAMEPLAY_PACK
		if (auto* ctrl = FindGraphMoveController())
		{
			// 왼쪽 스틱을 더한다(위쪽이 -y이므로 전진은 부호를 뒤집는다). 그래프가 이동을 막으려면 이 노드를 부르지 않는다.
			const vec2 stick = InputManager::Get().GetActionMapGamepadStick("Gameplay", false);
			vec2 axis(x + stick.x, z - stick.y);
			if (glm::length2(axis) > 1.0f) axis = glm::normalize(axis);
			ctrl->GraphMoveAxis = axis;
			ctrl->GraphSprint = run;
		}
#else
		(void)x; (void)z; (void)run;
#endif
	}

	FUNCTION(GRAPH_CALLABLE("ThirdPersonController.RequestJump"), DISPLAY_NAME("NODE_THIRD_PERSON_REQUEST_JUMP"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline void RequestThirdPersonJump()
	{
#if BAM_WITH_GAMEPLAY_PACK
		if (auto* ctrl = FindGraphMoveController())
			ctrl->GraphJumpRequested = true;
#endif
	}

#if BAM_WITH_GAMEPLAY_PACK
	// 락온 노드는 그래프 이동 입력 사용 여부와 무관하게 현재 엔티티의 컨트롤러를 본다.
	inline ThirdPersonControllerComponent* FindLockOnController()
	{
		auto* scene = GraphSystem::GetCurrentScene();
		const auto entity = GraphSystem::GetCurrentEntity();
		if (!scene || !scene->GetRegistry().valid(entity)) return nullptr;
		return TryGetEnabledComponent<ThirdPersonControllerComponent>(scene->GetRegistry(), entity);
	}
#endif

	FUNCTION(GRAPH_PURE("ThirdPersonController.IsLockedOn"), DISPLAY_NAME("NODE_THIRD_PERSON_IS_LOCKED_ON"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline bool IsThirdPersonLockedOn()
	{
#if BAM_WITH_GAMEPLAY_PACK
		const auto* ctrl = FindLockOnController();
		return ctrl && ctrl->LockOnTarget != entt::null;
#else
		return false;
#endif
	}

	// 락온 대상이 없으면 -1 (AI.GetDetectedTarget과 같은 규칙)
	FUNCTION(GRAPH_PURE("ThirdPersonController.GetLockOnTarget"), DISPLAY_NAME("NODE_THIRD_PERSON_GET_LOCK_ON_TARGET"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline std::int64_t GetThirdPersonLockOnTarget()
	{
#if BAM_WITH_GAMEPLAY_PACK
		const auto* ctrl = FindLockOnController();
		if (!ctrl || ctrl->LockOnTarget == entt::null) return -1;
		return static_cast<std::int64_t>(static_cast<std::uint32_t>(ctrl->LockOnTarget));
#else
		return -1;
#endif
	}

	FUNCTION(GRAPH_CALLABLE("ThirdPersonController.ClearLockOn"), DISPLAY_NAME("NODE_THIRD_PERSON_CLEAR_LOCK_ON"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline void ClearThirdPersonLockOn()
	{
#if BAM_WITH_GAMEPLAY_PACK
		if (auto* ctrl = FindLockOnController())
			ctrl->LockOnTarget = entt::null;
#endif
	}

	// ── 스프링 암 노드 (SpringArm) ──
	FUNCTION(GRAPH_CALLABLE("SpringArm.AddPitch"), DISPLAY_NAME("NODE_SPRING_ARM_ADD_PITCH"), CATEGORY("CATEGORY_CAMERA"),
		GRAPH_PIN_DEFAULT("delta", 0.0f), GRAPH_PIN_NAME("delta", "PIN_DELTA"))
		inline void SpringArmAddPitch(float delta)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;

		auto& reg = scene->GetRegistry();
		auto* arm = TryGetEnabledComponent<SpringArmComponent>(reg, entity);
		if (arm) arm->AddPitch(delta);
	}

	FUNCTION(GRAPH_CALLABLE("SpringArm.AddYaw"), DISPLAY_NAME("NODE_SPRING_ARM_ADD_YAW"), CATEGORY("CATEGORY_CAMERA"),
		GRAPH_PIN_DEFAULT("delta", 0.0f), GRAPH_PIN_NAME("delta", "PIN_DELTA"))
		inline void SpringArmAddYaw(float delta)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;

		auto& reg = scene->GetRegistry();
		auto* arm = TryGetEnabledComponent<SpringArmComponent>(reg, entity);
		if (arm) arm->AddYaw(delta);
	}

	FUNCTION(GRAPH_CALLABLE("SpringArm.SetArmLength"), DISPLAY_NAME("NODE_SPRING_ARM_SET_ARM_LENGTH"),
		CATEGORY("CATEGORY_CAMERA"),
		GRAPH_PIN_DEFAULT("length", 4.0f), GRAPH_PIN_NAME("length", "PIN_LENGTH"))
		inline void SpringArmSetArmLength(float length)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;

		auto& reg = scene->GetRegistry();
		auto* arm = TryGetEnabledComponent<SpringArmComponent>(reg, entity);
		if (arm) arm->TargetArmLength = length;
	}

	FUNCTION(GRAPH_PURE("SpringArm.GetArmLength"), DISPLAY_NAME("NODE_SPRING_ARM_GET_ARM_LENGTH"),
		CATEGORY("CATEGORY_CAMERA"))
		inline float SpringArmGetArmLength()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return 4.0f;

		auto& reg = scene->GetRegistry();
		const auto* arm = TryGetEnabledComponent<SpringArmComponent>(reg, entity);
		return arm ? arm->CurrentArmLength : 4.0f;
	}
}
