#include "SaveGameManager.h"
#include "SaveGameTypes.h"
#include "EntityPool.h"
#include "Scene.h"
#include "UIProjection.h"
#include "UITween.h"
#include "InputManager.h"
#include "InputActionSettings.h"
#include "InputMap.h"
#include "SceneTransitionManager.h"
#include "ActionCombatHelpers.h"
#include "HierarchyComponent.h"
#include "Platformer2DHelpers.h"
#if BAM_WITH_NAVIGATION_MODULE
#include "NavGrid.h"
#endif
#include "DataTable.h"
#include "GraphGameplayApi.h"
#include "StrategyRpgHelpers.h"

#include <glm/gtc/matrix_transform.hpp>
#include <vector>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace
{
	using namespace Engine;

	struct ReleaseObject
	{
		void operator()(Base* object) const
		{
			if (object)
				object->Release();
		}
	};

	bool ApproxEqual(f32 a, f32 b, f32 eps = 0.001f)
	{
		return std::fabs(a - b) <= eps;
	}

	bool Expect(bool condition, const char* message)
	{
		if (!condition)
		{
			std::cerr << "[FAIL] " << message << '\n';
			return false;
		}
		return true;
	}

	bool CheckSaveGameSchemaMigration()
	{
		SaveGameManager manager;
		manager.ClearMigrations();

		// 1. 구버전(0) -> CurrentSchemaVersion(1) 자동 폴백
		SaveGameData legacyData{};
		legacyData.metadata.schemaVersion = 0;
		if (!Expect(manager.MigrateSaveData(legacyData, SaveGameData::CurrentSchemaVersion), "Legacy schema 0 -> 1 fallback failed"))
			return false;
		if (!Expect(legacyData.metadata.schemaVersion == SaveGameData::CurrentSchemaVersion, "Legacy schema version not updated"))
			return false;

		// 2. 단계적 BFS 마이그레이션 (1 -> 2 -> 3)
		manager.RegisterMigration(1, 2, [](SaveGameData& d) {
			d.intFlags["migrated_v2"] = 200;
			return true;
		});
		manager.RegisterMigration(2, 3, [](SaveGameData& d) {
			d.intFlags["migrated_v3"] = d.intFlags["migrated_v2"] + 100;
			return true;
		});

		SaveGameData multiStep{};
		multiStep.metadata.schemaVersion = 1;
		if (!Expect(manager.MigrateSaveData(multiStep, 3), "Multi-step migration 1 -> 3 failed"))
			return false;
		if (!Expect(multiStep.metadata.schemaVersion == 3 && multiStep.intFlags["migrated_v3"] == 300, "Multi-step migrated values mismatch"))
			return false;

		// 3. 마이그레이션 실패 시 원본 보존 롤백
		manager.RegisterMigration(3, 4, [](SaveGameData& d) {
			d.intFlags["corrupted"] = 999;
			return false;
		});
		if (!Expect(!manager.MigrateSaveData(multiStep, 4), "Failing migration should return false"))
			return false;
		if (!Expect(multiStep.metadata.schemaVersion == 3 && !multiStep.intFlags.contains("corrupted"), "Failed migration must rollback data"))
			return false;

		// 실행 중 등록을 모두 바꿔도 현재 호출은 처음 선택한 경로를 끝까지 사용한다.
		manager.ClearMigrations();
		manager.RegisterMigration(1, 2, [&manager](SaveGameData& d) {
			manager.ClearMigrations();
			manager.RegisterMigration(1, 3, [](SaveGameData& next) {
				next.intFlags["route"] = 13;
				return true;
			});
			d.intFlags["route"] = 12;
			return true;
		});
		manager.RegisterMigration(2, 3, [](SaveGameData& d) {
			d.intFlags["route"] = 123;
			return d.metadata.schemaVersion == 2;
		});

		SaveGameData first{};
		first.metadata.schemaVersion = 1;
		if (!Expect(manager.MigrateSaveData(first, 3) && first.intFlags["route"] == 123,
			"Clearing registrations interrupted the active migration")) return false;

		SaveGameData next{};
		next.metadata.schemaVersion = 1;
		if (!Expect(manager.MigrateSaveData(next, 3) && next.intFlags["route"] == 13,
			"Replacement migration was not used on the next call")) return false;

		manager.RegisterMigration(3, 4, [](SaveGameData& d) -> bool {
			d.intFlags.clear();
			throw std::runtime_error("migration test");
		});
		const SaveGameData before = next;
		return Expect(!manager.MigrateSaveData(next, 4) && next == before, "Throwing migration changed the original save");
	}

	bool CheckEntityPoolLifecycle()
	{
		std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
		if (!Expect(scene != nullptr, "Scene::Create failed"))
			return false;

		int acquireCalls = 0;
		int releaseCalls = 0;
		EntityPool pool(scene.get(), nullptr,
			[&](Entity) { ++acquireCalls; },
			[&](Entity) { ++releaseCalls; });

		if (!Expect(pool.IsSceneValid(), "Pool scene should be valid"))
			return false;
		if (!Expect(pool.Prewarm(3) == 3, "Prewarm(3) should create 3 entities"))
			return false;
		if (!Expect(pool.GetAvailableCount() == 3 && pool.GetActiveCount() == 0, "Prewarm counts mismatch"))
			return false;

		Entity e1 = pool.Acquire();
		Entity e2 = pool.Acquire();
		if (!Expect(e1 && e2 && e1 != e2, "Acquire should return distinct entities"))
			return false;
		if (!Expect(pool.GetActiveCount() == 2 && pool.GetAvailableCount() == 1 && acquireCalls == 2, "Acquire counts mismatch"))
			return false;

		// 정상 반납 및 중복 반납 방어
		if (!Expect(pool.Release(e1), "First Release(e1) should succeed"))
			return false;
		if (!Expect(!pool.Release(e1), "Duplicate Release(e1) should fail"))
			return false;
		if (!Expect(pool.GetActiveCount() == 1 && pool.GetAvailableCount() == 2 && releaseCalls == 1, "Release counts mismatch"))
			return false;

		// 외부 파괴 후 PruneInvalid 방어
		if (!Expect(scene->DestroyEntity(e2), "DestroyEntity(e2) should succeed"))
			return false;
		const std::size_t pruned = pool.PruneInvalid();
		if (!Expect(pruned == 1 && pool.GetActiveCount() == 0, "PruneInvalid should remove externally destroyed entity"))
			return false;

		// 씬 파괴 이후 dangling 접근 방어
		scene.reset();
		if (!Expect(!pool.IsSceneValid(), "Pool should detect destroyed scene"))
			return false;
		if (!Expect(!pool.Acquire(), "Acquire after scene destruction must return null entity"))
			return false;

		return true;
	}

	bool CheckUIProjectionAndTween()
	{
		const glm::mat4 view = glm::lookAtLH(glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
		const glm::mat4 proj = glm::perspectiveLH_ZO(glm::radians(90.0f), 16.0f / 9.0f, 0.1f, 100.0f);
		const glm::vec2 viewport(1280.0f, 720.0f);

		const auto front = UIProjection::WorldToScreen(glm::vec3(0.0f, 0.0f, 5.0f), view, proj, viewport);
		if (!Expect(front.isInFront && front.isOnScreen, "Front center point should be in front and on screen"))
			return false;
		if (!Expect(ApproxEqual(front.screenPosition.x, 640.0f, 0.5f) && ApproxEqual(front.screenPosition.y, 360.0f, 0.5f),
			"Front center point should project to viewport center"))
			return false;

		const auto behind = UIProjection::WorldToScreen(glm::vec3(0.0f, 0.0f, -5.0f), view, proj, viewport);
		if (!Expect(!behind.isInFront, "Point behind camera must report isInFront == false"))
			return false;

		const glm::vec2 canvasPos = UIProjection::ScreenToCanvas(glm::vec2(640.0f, 360.0f), viewport, glm::vec2(1920.0f, 1080.0f));
		if (!Expect(ApproxEqual(canvasPos.x, 960.0f, 0.5f) && ApproxEqual(canvasPos.y, 540.0f, 0.5f), "ScreenToCanvas scaling mismatch"))
			return false;

		if (!Expect(ApproxEqual(UITweenMath::EvaluateEase(EUITweenEase::Linear, 0.5f), 0.5f), "Linear ease mismatch"))
			return false;
		if (!Expect(ApproxEqual(UITweenMath::EvaluateEase(EUITweenEase::EaseOutQuad, 1.0f), 1.0f), "EaseOutQuad(1) mismatch"))
			return false;
		if (!Expect(ApproxEqual(UITweenMath::EvaluatePunch(0.0f), 0.0f) &&
			ApproxEqual(UITweenMath::EvaluatePunch(0.5f), 1.0f) &&
			ApproxEqual(UITweenMath::EvaluatePunch(1.0f), 0.0f), "EvaluatePunch curve mismatch"))
			return false;

		return true;
	}

	bool CheckInputRebindAndDeadzone()
	{
		if (!Expect(StringToEngineGamepadButton(EngineGamepadButtonToString(EGamepadButton::South)) == EGamepadButton::South,
			"Gamepad button string round-trip failed"))
			return false;

		const bool createdHere = !InputManager::IsCreated();
		if (createdHere && !InputManager::Create())
			return Expect(false, "InputManager::Create failed");

		auto& input = InputManager::Get();
		input.SetGamepadDeadzone(1.5f, -0.5f);
		if (!Expect(input.GetGamepadStickDeadzone() <= 0.99f && input.GetGamepadTriggerDeadzone() >= 0.0f,
			"Gamepad deadzone clamping failed"))
		{
			if (createdHere) InputManager::Destroy();
			return false;
		}

		InputActionSettings defaults{};
		InputActionMap mapSettings{};
		mapSettings.Id = "TestGameplay";
		InputAction jumpAction{};
		jumpAction.Id = "Jump";
		mapSettings.Actions.push_back(jumpAction);
		InputBinding jumpBinding{};
		jumpBinding.ActionId = "Jump";
		jumpBinding.Key = "Space";
		mapSettings.Bindings.push_back(jumpBinding);
		defaults.Maps.push_back(mapSettings);
		input.SetInputActionSettings(defaults);

		if (!Expect(input.RebindAction("TestGameplay", "Jump", "Gamepad:South"), "RebindAction failed"))
		{
			if (createdHere) InputManager::Destroy();
			return false;
		}

		const auto tempFile = std::filesystem::temp_directory_path() / "BamEngine_GameplayCommonCheck_Bindings.json";
		std::error_code ec;
		std::filesystem::remove(tempFile, ec);

		bool ok = Expect(input.SaveBindingsToFile(tempFile), "SaveBindingsToFile failed");
		if (ok)
		{
			input.ResetAllBindingsToDefault();
			const auto resetKeys = input.GetActionBindings("TestGameplay", "Jump");
			ok = Expect(resetKeys.size() == 1 && resetKeys[0] == "Space", "ResetAllBindingsToDefault failed");
		}
		if (ok)
		{
			ok = Expect(input.LoadBindingsFromFile(tempFile), "LoadBindingsFromFile failed");
			const auto loadedKeys = input.GetActionBindings("TestGameplay", "Jump");
			ok = ok && Expect(loadedKeys.size() == 1 && loadedKeys[0] == "Gamepad:South", "Loaded binding mismatch");
		}

		std::filesystem::remove(tempFile, ec);
		if (createdHere)
			InputManager::Destroy();
		return ok;
	}

	bool CheckSceneTransitionStateMachine()
	{
		const bool createdHere = !SceneTransitionManager::IsCreated();
		if (createdHere && !SceneTransitionManager::Create())
			return Expect(false, "SceneTransitionManager::Create failed");

		auto& transition = SceneTransitionManager::Get();
		bool ok = Expect(transition.TransitionToScene({}, 0.5f, 0.5f) == EResult::InvalidArgument, "Empty path must return InvalidArgument");

		if (ok)
		{
			ok = Expect(transition.TransitionToScene("NonExistent_Check.bamscene.json", 0.5f, 0.5f) == EResult::Success,
				"TransitionToScene start failed");
			ok = ok && Expect(transition.GetState() == ESceneTransitionState::FadingOut && transition.IsTransitioning(),
				"State should be FadingOut");
			ok = ok && Expect(transition.TransitionToScene("Duplicate.bamscene.json", 0.5f, 0.5f) == EResult::Fail,
				"Duplicate transition must be rejected");
		}

		if (ok)
		{
			transition.Update(0.25f);
			ok = Expect(ApproxEqual(transition.GetFadeAlpha(), 0.5f, 0.01f), "FadeOut alpha at midpoint should be 0.5");
			ok = ok && Expect(ApproxEqual(transition.GetProgress(), 0.0f), "Progress must stay 0 while fading out");
		}

		if (ok)
		{
			// FadeOut 완료 -> SceneManager 미생성/로드 실패 시 안전하게 Idle + alpha 0.0 복구
			transition.Update(0.30f);
			ok = Expect(transition.GetState() == ESceneTransitionState::Idle && ApproxEqual(transition.GetFadeAlpha(), 0.0f),
				"Failed load should safely reset to Idle with alpha 0");
			ok = ok && Expect(ApproxEqual(transition.GetProgress(), 0.0f) && transition.GetTargetScenePath().empty(),
				"Idle transition must report zero progress and no target");
		}

		if (createdHere)
			SceneTransitionManager::Destroy();
		return ok;
	}

	bool CheckActionCombatHelpers()
	{
		// 1. HitstopState: 중첩 시 최장 시간, 최소 배율, 만료 복귀
		HitstopState hitstop;
		hitstop.Trigger(0.2f, 0.2f);
		if (!Expect(hitstop.IsActive() && ApproxEqual(hitstop.GetEffectiveTimeScale(), 0.2f), "Hitstop initial trigger mismatch"))
			return false;

		hitstop.Trigger(0.5f, 0.0f);
		if (!Expect(hitstop.IsActive() && ApproxEqual(hitstop.GetEffectiveTimeScale(), 0.0f), "Hitstop overlap min timeScale mismatch"))
			return false;

		hitstop.Update(0.25f);
		if (!Expect(hitstop.IsActive(), "Hitstop should remain active for longest duration"))
			return false;

		hitstop.Update(0.30f);
		if (!Expect(!hitstop.IsActive() && ApproxEqual(hitstop.GetEffectiveTimeScale(), 1.0f), "Hitstop should expire and restore scale 1.0"))
			return false;

		// 1-1. 엔티티별 히트스톱: 계층 루트에 걸리고, 다른 엔티티는 영향이 없으며, 비스케일 dt로 만료된다.
		{
			entt::registry registry;
			const entt::entity root = registry.create();
			const entt::entity child = registry.create();
			const entt::entity other = registry.create();
			registry.emplace<HierarchyComponent>(child).parent = root;

			const entt::entity targets[] = { child };
			CombatEffectService::TriggerEntityHitstop(registry, targets, 0.2f, 0.1f);
			if (!Expect(ApproxEqual(CombatEffectService::GetEntityTimeScale(registry, child), 0.1f) &&
				ApproxEqual(CombatEffectService::GetEntityTimeScale(registry, root), 0.1f), "Entity hitstop must apply to the hierarchy root"))
				return false;
			if (!Expect(ApproxEqual(CombatEffectService::GetEntityTimeScale(registry, other), 1.0f), "Entity hitstop must not affect unrelated entities"))
				return false;

			CombatEffectService::UpdateEntityHitstops(registry, 0.1f);
			if (!Expect(ApproxEqual(CombatEffectService::GetEntityTimeScale(registry, root), 0.1f), "Entity hitstop must remain before expiry"))
				return false;
			CombatEffectService::UpdateEntityHitstops(registry, 0.15f);
			if (!Expect(ApproxEqual(CombatEffectService::GetEntityTimeScale(registry, root), 1.0f) && !registry.all_of<LocalHitstopComponent>(root),
				"Entity hitstop must expire and remove its component"))
				return false;
		}

		// 2. CameraShakeState: 발동, 감쇠, 종료
		CameraShakeState shake;
		shake.Trigger(1.0f, 0.4f, 25.0f);
		if (!Expect(shake.IsActive(), "CameraShake should be active after Trigger"))
			return false;

		shake.Update(0.05f);
		if (!Expect(glm::length(shake.GetPositionOffset()) > 0.0f || glm::length(shake.GetRotationOffsetDeg()) > 0.0f,
			"CameraShake should produce non-zero offset while active"))
			return false;

		shake.Update(0.5f);
		if (!Expect(!shake.IsActive() &&
			ApproxEqual(glm::length(shake.GetPositionOffset()), 0.0f) &&
			ApproxEqual(glm::length(shake.GetRotationOffsetDeg()), 0.0f),
			"CameraShake should stop and zero offsets after duration"))
			return false;

		// 3. TargetLockOnSelector: FindBestTarget, SwitchTarget 좌/우, IsTargetValid
		const std::array<TargetCandidate, 3> candidates{ {
			{ 1, vec3(0.0f, 0.0f, 5.0f) },
			{ 2, vec3(3.0f, 0.0f, 5.0f) },
			{ 3, vec3(-3.0f, 0.0f, 5.0f) }
		} };
		const vec3 cameraPos(0.0f, 0.0f, 0.0f);
		const vec3 cameraForward(0.0f, 0.0f, 1.0f);
		const vec3 cameraRight(1.0f, 0.0f, 0.0f);

		const auto best = TargetLockOnSelector::FindBestTarget(candidates, cameraPos, cameraForward, 20.0f, 90.0f);
		if (!Expect(best.has_value() && *best == 1, "FindBestTarget should select center target 1"))
			return false;

		const auto rightTarget = TargetLockOnSelector::SwitchTarget(candidates, cameraPos, cameraForward, cameraRight, 20.0f, 90.0f, 1, true);
		if (!Expect(rightTarget.has_value() && *rightTarget == 2, "SwitchTarget(right) should select target 2"))
			return false;

		const auto leftTarget = TargetLockOnSelector::SwitchTarget(candidates, cameraPos, cameraForward, cameraRight, 20.0f, 90.0f, 1, false);
		if (!Expect(leftTarget.has_value() && *leftTarget == 3, "SwitchTarget(left) should select target 3"))
			return false;

		if (!Expect(TargetLockOnSelector::IsTargetValid(vec3(0.0f, 0.0f, 5.0f), cameraPos, 20.0f), "Target within maxDistance should be valid"))
			return false;
		if (!Expect(!TargetLockOnSelector::IsTargetValid(vec3(0.0f, 0.0f, 25.0f), cameraPos, 20.0f), "Target beyond maxDistance should be invalid"))
			return false;

		return true;
	}

	bool CheckPlatformer2DHelpers()
	{
		// 1. PlatformerJumpController: 코요테 타임 내 점프 소비 & 점프 버퍼링 후 착지 소비
		PlatformerJumpController jump(0.12f, 0.12f);
		jump.Update(true, 0.016f);
		jump.Update(false, 0.05f);
		jump.RequestJump();
		if (!Expect(jump.CanJump() && jump.ConsumeJump() && !jump.ConsumeJump(), "Coyote time jump consume failed"))
			return false;

		jump.Update(false, 0.20f);
		jump.RequestJump();
		if (!Expect(jump.HasBufferedJump(), "Jump should be buffered in mid-air"))
			return false;

		jump.Update(true, 0.05f);
		if (!Expect(jump.ConsumeJump(), "Buffered jump should be consumable upon landing"))
			return false;

		// 2. OneWayPlatform2D::ShouldCollide: 하강 착지 true, 상승/하향 드롭 false
		if (!Expect(OneWayPlatform2D::ShouldCollide(1.1f, 0.95f, -2.0f, 1.0f, false), "Falling onto one-way platform should collide"))
			return false;
		if (!Expect(!OneWayPlatform2D::ShouldCollide(0.9f, 1.1f, 2.0f, 1.0f, false), "Rising through one-way platform must not collide"))
			return false;
		if (!Expect(!OneWayPlatform2D::ShouldCollide(1.1f, 0.95f, -2.0f, 1.0f, true), "Drop-through request must not collide"))
			return false;

		// 3. Camera2DRoomBounds::ClampPosition: 대형 룸 클램프, 소형 룸 중앙 정렬
		const vec2 largeClamped = Camera2DRoomBounds::ClampPosition(vec2(2.0f, 58.0f), vec2(10.0f, 5.0f), vec2(0.0f, 0.0f), vec2(100.0f, 60.0f));
		if (!Expect(ApproxEqual(largeClamped.x, 10.0f) && ApproxEqual(largeClamped.y, 55.0f), "Large room camera clamp mismatch"))
			return false;

		const vec2 smallCentered = Camera2DRoomBounds::ClampPosition(vec2(0.0f, 0.0f), vec2(10.0f, 5.0f), vec2(0.0f, 0.0f), vec2(12.0f, 8.0f));
		if (!Expect(ApproxEqual(smallCentered.x, 6.0f) && ApproxEqual(smallCentered.y, 4.0f), "Small room camera centering mismatch"))
			return false;

		return true;
	}

#if BAM_WITH_NAVIGATION_MODULE
	bool CheckNavGridDynamicObstacles()
	{
		NavGrid grid;
		if (!Expect(grid.Initialize(10, 10, 1.0f, vec3(0.0f)), "NavGrid::Initialize failed"))
			return false;

		const int32 box1Added = grid.SetDynamicObstacleBox(vec3(1.0f, 0.0f, 1.0f), vec3(3.0f, 1.0f, 3.0f), true);
		const int32 box2Added = grid.SetDynamicObstacleBox(vec3(2.0f, 0.0f, 2.0f), vec3(4.0f, 1.0f, 4.0f), true);
		if (!Expect(box1Added > 0 && box2Added > 0, "SetDynamicObstacleBox should affect cells"))
			return false;

		if (!Expect(grid.IsDynamicBlocked(1, 1) && !grid.IsWalkable(1, 1) &&
			grid.IsDynamicBlocked(2, 2) && !grid.IsWalkable(2, 2),
			"Overlapped and non-overlapped cells should be blocked"))
			return false;

		grid.SetDynamicObstacleBox(vec3(1.0f, 0.0f, 1.0f), vec3(3.0f, 1.0f, 3.0f), false);
		if (!Expect(!grid.IsDynamicBlocked(1, 1) && grid.IsWalkable(1, 1) &&
			grid.IsDynamicBlocked(2, 2) && !grid.IsWalkable(2, 2),
			"Removing first box should restore (1,1) while keeping overlapped (2,2) blocked"))
			return false;

		grid.SetDynamicObstacleBox(vec3(2.0f, 0.0f, 2.0f), vec3(4.0f, 1.0f, 4.0f), false);
		if (!Expect(!grid.IsDynamicBlocked(2, 2) && grid.IsWalkable(2, 2),
			"Removing second box should restore (2,2) walkability"))
			return false;

		const int32 circleAdded = grid.SetDynamicObstacleCircle(vec3(5.5f, 0.0f, 5.5f), 1.5f, true);
		if (!Expect(circleAdded > 0 && grid.IsDynamicBlocked(5, 5) && !grid.IsWalkable(5, 5),
			"SetDynamicObstacleCircle should block center cell (5,5)"))
			return false;

		grid.ClearDynamicObstacles();
		if (!Expect(!grid.IsDynamicBlocked(5, 5) && grid.IsWalkable(5, 5),
			"ClearDynamicObstacles should restore all cells"))
			return false;

		return true;
	}
#endif

	bool CheckDataTable()
	{
		DataTable table;
		const std::string csv =
			"\xEF\xBB\xBFid,name,hp,speed,boss,bad_num\r\n"
			"101,\"Goblin, \"\"Elite\"\"\",250,3.5,YES,abc\r\n"
			"102,Slime,50,1.25,off,\r\n";

		std::string err;
		if (!Expect(table.LoadFromCsvString(csv, &err, "id"), "DataTable::LoadFromCsvString failed"))
			return false;

		std::vector<std::string> missing;
		if (!Expect(table.ValidateRequiredColumns({ "id", "name", "hp" }, &missing) && missing.empty(),
			"ValidateRequiredColumns should pass for existing columns"))
			return false;
		if (!Expect(!table.ValidateRequiredColumns({ "id", "missing_col" }, &missing) && missing.size() == 1 && missing[0] == "missing_col",
			"ValidateRequiredColumns should report missing column"))
			return false;

		const auto rowByKey = table.FindRowIndexByKey("101");
		const auto rowByCol = table.FindRowIndex("name", "Slime");
		if (!Expect(rowByKey.has_value() && *rowByKey == 0 && rowByCol.has_value() && *rowByCol == 1,
			"FindRowIndexByKey / FindRowIndex mismatch"))
			return false;

		if (!Expect(table.GetString(0, "name") == "Goblin, \"Elite\"" &&
			table.GetInt(0, "hp") == 250 &&
			ApproxEqual(table.GetFloat(0, "speed"), 3.5f) &&
			table.GetBool(0, "boss", false) == true &&
			table.GetBool(1, "boss", true) == false,
			"DataTable typed getters mismatch"))
			return false;

		if (!Expect(table.GetInt(0, "bad_num", -1) == -1 &&
			ApproxEqual(table.GetFloat(1, "bad_num", 9.5f), 9.5f) &&
			table.GetString(99, "name", "fallback") == "fallback",
			"DataTable invalid format / out-of-range fallback mismatch"))
			return false;

		if (!Expect(!table.AddColumn(" \t") && !table.AddColumn("id") &&
			table.AddColumn("loot") && table.GetColumnCount() == 7 &&
			table.GetCell(0, 6).empty() && table.GetCell(1, 6).empty() && table.SetCell(1, 6, "gem"),
			"DataTable should validate new column names and append empty cells"))
			return false;
		if (!Expect(!table.RemoveColumn(99) && table.RemoveColumn(1) && !table.HasColumn("name") &&
			table.GetInt(0, "hp") == 250 && table.GetString(1, "loot") == "gem" && table.FindRowIndexByKey("102") == 1,
			"Removing a non-key column should preserve remaining cells and key lookup"))
			return false;
		if (!Expect(table.RemoveColumn(0) && table.GetKeyColumn().empty() && !table.FindRowIndexByKey("102") &&
			table.GetInt(0, "hp") == 250 && table.GetString(1, "loot") == "gem",
			"Removing the key column should clear key lookup and preserve the remaining columns"))
			return false;

		DataTable singleColumn;
		if (!Expect(singleColumn.LoadFromCsvString("Id\n1\n") && !singleColumn.RemoveColumn(0) &&
			singleColumn.GetCell(0, 0) == "1", "DataTable should preserve its last column"))
			return false;

		const auto csvPath = std::filesystem::temp_directory_path() / "BamEngine_GameplayCommonCheck_DataTable.csv";
		DataTable reloadedTable;
		const bool loaded = singleColumn.AddEmptyRow() && singleColumn.SaveToCsvFile(csvPath) &&
			reloadedTable.LoadFromCsvFile(csvPath);
		std::error_code removeError;
		std::filesystem::remove(csvPath, removeError);
		return Expect(loaded && reloadedTable.GetRowCount() == 2 && reloadedTable.GetCell(1, 0).empty(),
			"DataTable should preserve an empty single-cell row when saved and reloaded");
	}

	bool CheckGameplaySession()
	{
		using Game = GraphGameplayLibrary;
		Game::ResetSessionState();

		const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
		const auto path = std::filesystem::temp_directory_path() / ("BamGameplay-" + std::to_string(stamp) + ".csv");
		const auto utf8 = path.u8string();
		DataTable table;
		const bool loaded = table.LoadFromCsvString("Id,Price\npotion,15\n") && table.SaveToCsvFile(path) &&
			Game::LoadDataTableCsv("items", std::string(utf8.begin(), utf8.end()));
		std::error_code ignored;
		std::filesystem::remove(path, ignored);

		Game::TriggerHitstop(1.0f);
		Game::TriggerCameraShake(1.0f, 1.0f);
		const bool ready = loaded && Game::GetDataTableInt("items", "potion", "Price", -1) == 15 &&
			Game::AddInventoryItem("potion", 2) == 2 && Game::GetInventoryItemCount("potion") == 2 &&
			Game::StartQuest("intro") && Game::AdvanceQuest("intro") && Game::IsQuestCompleted("intro") &&
			Game::IsHitstopActive() && Game::IsCameraShakeActive();

		Game::ResetSessionState();
		Game::ResetSessionState();
		if (!Expect(ready, "gameplay session fixture")) return false;
		const bool cleared = Game::GetDataTableInt("items", "potion", "Price", -1) == -1 &&
			Game::GetInventoryItemCount("potion") == 0 && !Game::IsQuestCompleted("intro") &&
			!Game::IsHitstopActive() && !Game::IsCameraShakeActive() && Game::StartQuest("intro");
		Game::ResetSessionState();
		return Expect(cleared, "gameplay session reset must clear state and allow quest restart");
	}

	bool CheckStrategyRpgHelpers()
	{
		// 1. DragBoxSelector: 역전 사각형 정규화 및 카메라 앞쪽 필터
		const mat4 viewProj = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f) *
			glm::lookAt(vec3(0.0f, 0.0f, 5.0f), vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f));
		const vec2 viewport(800.0f, 600.0f);
		const std::array<DragBoxCandidate, 3> candidates = {
			DragBoxCandidate{ 1, vec3(0.0f, 0.0f, 0.0f) },   // 화면 중앙 (선택 대상)
			DragBoxCandidate{ 2, vec3(0.0f, 0.0f, 10.0f) },  // 카메라 뒤쪽 (제외)
			DragBoxCandidate{ 3, vec3(50.0f, 0.0f, 0.0f) }   // 사각형 밖 (제외)
		};
		const auto selected = DragBoxSelector::SelectInScreenRect(
			candidates, viewProj, viewport, vec2(500.0f, 400.0f), vec2(300.0f, 200.0f));
		if (!Expect(selected.size() == 1 && selected[0] == 1,
			"DragBoxSelector should normalize reversed rect and filter front-only"))
			return false;

		// 2. MinimapProjection: UV/픽셀 양방향 왕복 및 클램프
		const vec2 worldMin(-100.0f, -100.0f);
		const vec2 worldMax(100.0f, 100.0f);
		const vec2 minimapSize(200.0f, 200.0f);
		const vec2 clampedUV = MinimapProjection::WorldToMinimapUV(vec2(150.0f, -150.0f), worldMin, worldMax, true);
		const vec2 pixel = MinimapProjection::WorldToMinimapPixel(vec2(50.0f, -50.0f), worldMin, worldMax, minimapSize, true);
		const vec2 roundTrip = MinimapProjection::MinimapPixelToWorldXZ(pixel, worldMin, worldMax, minimapSize, true);
		if (!Expect(ApproxEqual(clampedUV.x, 1.0f) && ApproxEqual(clampedUV.y, 0.0f) &&
			ApproxEqual(roundTrip.x, 50.0f) && ApproxEqual(roundTrip.y, -50.0f),
			"MinimapProjection round-trip or clamp mismatch"))
			return false;

		// 3. InventoryContainer: 고정 슬롯 상한 및 스택 추가/제거
		InventoryContainer inv(2);
		const uint32 added1 = inv.AddItem(10, 15, 10); // 슬롯 1(10) + 슬롯 2(5)
		const uint32 added2 = inv.AddItem(20, 5, 10);  // 빈 슬롯 없음 -> 0
		const uint32 removed = inv.RemoveItem(10, 7);  // 15 - 7 = 8
		if (!Expect(inv.IsFixedSize() && inv.GetCapacity() == 2 &&
			added1 == 15 && added2 == 0 && removed == 7 && inv.GetItemCount(10) == 8,
			"InventoryContainer fixed slot stack/remove mismatch"))
			return false;

		// 4. QuestTracker: 시작 -> 진행 -> 완료 / 실패 상태 전이
		QuestTracker quests;
		if (!Expect(quests.StartQuest(1, 2) && quests.GetQuestState(1) == QuestState::Active,
			"QuestTracker::StartQuest failed"))
			return false;
		if (!Expect(quests.AdvanceQuest(1, 1) && quests.GetQuestState(1) == QuestState::Active &&
			quests.AdvanceQuest(1, 1) && quests.GetQuestState(1) == QuestState::Completed,
			"QuestTracker::AdvanceQuest completion transition failed"))
			return false;
		if (!Expect(quests.StartQuest(2, 3) && quests.FailQuest(2) && quests.GetQuestState(2) == QuestState::Failed,
			"QuestTracker::FailQuest transition failed"))
			return false;

		return true;
	}
}

int main()
{
	if (!CheckSaveGameSchemaMigration()) return 1;
	if (!CheckEntityPoolLifecycle()) return 2;
	if (!CheckUIProjectionAndTween()) return 3;
	if (!CheckInputRebindAndDeadzone()) return 4;
	if (!CheckSceneTransitionStateMachine()) return 5;
	if (!CheckActionCombatHelpers()) return 6;
	if (!CheckPlatformer2DHelpers()) return 7;
#if BAM_WITH_NAVIGATION_MODULE
	if (!CheckNavGridDynamicObstacles()) return 8;
#endif
	if (!CheckDataTable()) return 9;
	if (!CheckStrategyRpgHelpers()) return 10;
	if (!CheckGameplaySession()) return 11;

	std::cout << "[PASS] GameplayCommonCheck (SaveMigration, EntityPool, UIProjection/Tween, InputRebind/Deadzone, SceneTransition, ActionCombat, Platformer2D, NavGridDynamic, DataTable, StrategyRpgHelpers, GameplaySession)\n";
	return 0;
}
