#include "FlagComponent.h"
#include "Functions.h"
#include "HierarchyComponent.h"
#include "LargeWorldCoordinates.h"
#include "LightComponent.h"
#include "RenderSceneSnapshot.h"
#include "Scene.h"
#include "StaticMeshRendererComponent.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldPartitionManager.h"
#include "WorldTransformComponent.h"

#include <entt/entity/registry.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace
{
	using namespace Engine;

	// Verify 100% backward source compatibility: TransformComponent::position MUST remain glm::vec3.
	static_assert(std::is_same_v<decltype(TransformComponent::position), glm::vec3>,
		"TransformComponent::position must remain glm::vec3 for backward compatibility");

	bool Expect(bool condition, std::string_view description)
	{
		if (!condition)
		{
			std::cerr << "[FAIL] " << description << '\n';
			return false;
		}
		std::cout << "[PASS] " << description << '\n';
		return true;
	}

	// -------------------------------------------------------------------------
	// Test 1: LWC Precision at 50km (50,000.0, 0.0, 50,000.0) & World Origin Shifting
	// -------------------------------------------------------------------------
	bool TestLargeWorldPrecisionAndOriginShift()
	{
		std::cout << "\n=== [Test 1] LWC Precision at 50km & Deterministic Origin Shift ===\n";
		bool ok = true;

		const glm::dvec3 cameraWorldPos(50000.0, 0.0, 50000.0);
		const glm::dvec3 expectedRelOffset(0.001234, 1.250750, 0.005678);
		const glm::dvec3 objectWorldPos = cameraWorldPos + expectedRelOffset;

		// 1A. Demonstrate naive float32 precision loss at 50km vs LWC camera-relative precision (< 1e-4m).
		const glm::vec3 naiveObjF32(
			static_cast<float>(objectWorldPos.x),
			static_cast<float>(objectWorldPos.y),
			static_cast<float>(objectWorldPos.z));
		const glm::vec3 naiveCamF32(
			static_cast<float>(cameraWorldPos.x),
			static_cast<float>(cameraWorldPos.y),
			static_cast<float>(cameraWorldPos.z));
		const glm::dvec3 naiveRel = glm::dvec3(naiveObjF32 - naiveCamF32);
		const f64 naiveError = glm::length(naiveRel - expectedRelOffset);
		ok &= Expect(naiveError > 1.0e-3,
			"Naive float32 subtraction at 50km exhibits > 1mm precision loss (baseline check)");

		const glm::quat rot = glm::angleAxis(glm::radians(35.0f), glm::normalize(glm::vec3(0.0f, 1.0f, 0.0f)));
		const glm::vec3 scl(2.0f, 0.5f, 1.5f);
		const glm::mat4 lwcMat = LargeWorldOrigin::ToCameraRelativeMatrix(objectWorldPos, rot, scl, cameraWorldPos);
		const glm::dvec3 lwcRel(lwcMat[3][0], lwcMat[3][1], lwcMat[3][2]);
		const f64 lwcError = glm::length(lwcRel - expectedRelOffset);
		ok &= Expect(lwcError < 1.0e-4,
			"LargeWorldOrigin::ToCameraRelativeMatrix(TRS) at 50km has < 1e-4m jitter");
		ok &= Expect(lwcError < 1.0e-6,
			"LargeWorldOrigin::ToCameraRelativeMatrix(TRS) at 50km achieves sub-micrometer precision");

		// Verify glm::dmat4 overload matches TRS overload.
		const glm::dquat rotD = glm::dquat::wxyz(rot.w, rot.x, rot.y, rot.z);
		glm::dmat4 objectWorldMatD = glm::mat4_cast(rotD) * glm::scale(glm::dmat4(1.0), glm::dvec3(scl));
		objectWorldMatD[3] = glm::dvec4(objectWorldPos, 1.0);
		const glm::mat4 lwcMatFromDMat = LargeWorldOrigin::ToCameraRelativeMatrix(objectWorldMatD, cameraWorldPos);
		f64 maxMatDiff = 0.0;
		for (int c = 0; c < 4; ++c)
		{
			for (int r = 0; r < 4; ++r)
			{
				maxMatDiff = (std::max)(maxMatDiff, std::abs(static_cast<f64>(lwcMat[c][r]) - static_cast<f64>(lwcMatFromDMat[c][r])));
			}
		}
		ok &= Expect(maxMatDiff < 1.0e-6,
			"LargeWorldOrigin::ToCameraRelativeMatrix(dmat4) matches TRS overload");

		// 1B. ToLocalFloat / ToWorldDouble round-trip & RebaseToNewOrigin.
		const LargeWorldOrigin origin50k{ cameraWorldPos };
		const glm::vec3 localAt50k = origin50k.ToLocalFloat(objectWorldPos);
		const glm::dvec3 roundTripWorld = origin50k.ToWorldDouble(localAt50k);
		ok &= Expect(glm::length(roundTripWorld - objectWorldPos) < 1.0e-6,
			"ToLocalFloat / ToWorldDouble round-trip at 50km preserves < 1e-6m accuracy");

		glm::vec3 rebasedLocal = localAt50k;
		const glm::dvec3 shiftedOrigin(50256.0, 0.0, 49744.0);
		origin50k.RebaseToNewOrigin(shiftedOrigin, rebasedLocal);
		const glm::dvec3 rebasedWorld = LargeWorldOrigin{ shiftedOrigin }.ToWorldDouble(rebasedLocal);
		ok &= Expect(glm::length(rebasedWorld - objectWorldPos) < 1.0e-4,
			"RebaseToNewOrigin preserves world coordinates across origin rebasing");

		// 1C. TransformComponent double-precision helpers.
		TransformComponent helperTransform{};
		ok &= Expect(helperTransform.SetWorldPositionDouble(objectWorldPos, cameraWorldPos),
			"TransformComponent::SetWorldPositionDouble succeeds at 50km");
		const glm::dvec3 readBack = helperTransform.GetWorldPositionDouble(cameraWorldPos);
		ok &= Expect(glm::length(readBack - objectWorldPos) < 1.0e-6,
			"TransformComponent::GetWorldPositionDouble matches 50km world position");
		const glm::dmat4 worldMatD = helperTransform.GetWorldMatrixDouble(cameraWorldPos);
		ok &= Expect(glm::length(glm::dvec3(worldMatD[3]) - objectWorldPos) < 1.0e-6,
			"TransformComponent::GetWorldMatrixDouble preserves 50km double translation");

		// 1D. Deterministic ShiftWorldOrigin across 50km travel with hierarchy & LargeWorldPositionComponent.
		Scene* scene = Scene::Create();
		if (!Expect(scene != nullptr, "Scene::Create succeeds for origin shift test"))
			return false;

		auto& reg = scene->GetRegistry();
		const Entity rootEnt = scene->CreateEntity();
		const Entity childEnt = scene->CreateEntity();
		const Entity syncedEnt = scene->CreateEntity();
		const entt::entity rootH = rootEnt.GetEntityHandle();
		const entt::entity childH = childEnt.GetEntityHandle();
		const entt::entity syncedH = syncedEnt.GetEntityHandle();

		reg.emplace<TransformComponent>(rootH);
		reg.emplace<WorldTransformComponent>(rootH);
		reg.emplace<TransformComponent>(childH).position = glm::vec3(3.5f, 2.0f, -1.25f);
		reg.emplace<WorldTransformComponent>(childH);
		reg.emplace<HierarchyComponent>(rootH).children.push_back(childH);
		reg.emplace<HierarchyComponent>(childH).parent = rootH;

		const glm::dvec3 rootTargetWorld(50000.375, 4.0, 50000.8125);
		ok &= Expect(TransformSystem::SetWorldPositionDouble(reg, rootH, rootTargetWorld),
			"TransformSystem::SetWorldPositionDouble places root entity at 50km");

		auto& syncedTr = reg.emplace<TransformComponent>(syncedH);
		syncedTr.position = glm::vec3(12.25f, 0.5f, -8.75f);
		reg.emplace<WorldTransformComponent>(syncedH);
		auto& syncedLwp = reg.emplace<LargeWorldPositionComponent>(syncedH);
		syncedLwp.SyncFromLocalTransform = true;

		ok &= Expect(TransformSystem::UpdateHierarchy(reg), "Initial TransformSystem::UpdateHierarchy succeeds");
		ok &= Expect(glm::length(syncedLwp.WorldPosition - glm::dvec3(12.25, 0.5, -8.75)) < 1.0e-6,
			"SyncFromLocalTransform captures initial world position");

		// Travel across 50km in multiple origin-shift hops and return.
		const std::vector<glm::dvec3> hops = {
			{ 10000.0, 0.0, 10000.0 },
			{ 25000.0, 0.0, 25000.0 },
			{ 40000.0, 0.0, 40000.0 },
			{ 50000.0, 0.0, 50000.0 }
		};
		for (const glm::dvec3& hop : hops)
		{
			ok &= Expect(TransformSystem::ShiftWorldOrigin(*scene, hop),
				"ShiftWorldOrigin succeeds during 50km travel hop");
		}

		const glm::dvec3 finalOrigin = GetWorldOrigin(*scene).Origin;
		ok &= Expect(finalOrigin == glm::dvec3(50000.0, 0.0, 50000.0),
			"Scene LargeWorldOrigin reflects 50km shifted origin");

		const glm::dvec3 rootWorldAfter = TransformSystem::GetWorldPositionDouble(reg, rootH);
		ok &= Expect(glm::length(rootWorldAfter - rootTargetWorld) < 1.0e-6,
			"Root LargeWorldPositionComponent preserves exact 50km world position across multi-hop shifts");

		const glm::vec3 rootLocalAfter = reg.get<TransformComponent>(rootH).position;
		ok &= Expect(glm::length(glm::dvec3(rootLocalAfter) - glm::dvec3(0.375, 4.0, 0.8125)) < 1.0e-5,
			"Root local float TransformComponent::position stays small near shifted 50km origin");

		const glm::dvec3 childExpectedWorld = rootTargetWorld + glm::dvec3(3.5, 2.0, -1.25);
		const glm::dvec3 childWorldAfter = TransformSystem::GetWorldPositionDouble(reg, childH);
		ok &= Expect(glm::length(childWorldAfter - childExpectedWorld) < 1.0e-4,
			"Child entity maintains exact hierarchy offset after 50km origin shifts");

		// Determinism: shifting to same origin again is a clean no-op.
		const glm::vec3 rootLocalBeforeNoop = reg.get<TransformComponent>(rootH).position;
		ok &= Expect(ShiftWorldOrigin(*scene, glm::dvec3(50000.0, 0.0, 50000.0)) &&
			reg.get<TransformComponent>(rootH).position == rootLocalBeforeNoop,
			"Repeated ShiftWorldOrigin to same origin is deterministic no-op");

		Safe_Release(scene);
		return ok;
	}

	// -------------------------------------------------------------------------
	// Test 2: RenderSceneSnapshot Camera-Relative LWC Extraction at 50km
	// -------------------------------------------------------------------------
	bool TestRenderSceneSnapshotLWC()
	{
		std::cout << "\n=== [Test 2] RenderSceneSnapshot Camera-Relative Extraction at 50km ===\n";
		bool ok = true;

		// 2A. LargeWorldPositionComponent extraction with explicit Snapshot CameraWorldPosition.
		{
			entt::registry reg;
			const entt::entity e = reg.create();
			auto& tr = reg.emplace<TransformComponent>(e);
			const glm::quat rot = glm::angleAxis(glm::radians(45.0f), glm::vec3(0.0f, 1.0f, 0.0f));
			static_cast<void>(tr.SetLocalRotation(rot));
			static_cast<void>(tr.SetLocalScale(glm::vec3(2.0f, 3.0f, 4.0f)));
			reg.emplace<WorldTransformComponent>(e);
			reg.emplace<StaticMeshRendererComponent>(e);

			const glm::dvec3 camPos(50000.0, 0.0, 50000.0);
			const glm::dvec3 relOffset(0.001234, 1.5, 0.005678);
			const glm::dvec3 objWorldPos = camPos + relOffset;

			auto& lwp = reg.emplace<LargeWorldPositionComponent>(e);
			lwp.WorldPosition = objWorldPos;
			lwp.SyncFromLocalTransform = false;

			// Also add a headless point light with LargeWorldPositionComponent.
			const entt::entity lightE = reg.create();
			reg.emplace<WorldTransformComponent>(lightE);
			auto& lightComp = reg.emplace<LightComponent>(lightE);
			lightComp.LightType = ELightType::Point;
			auto& lightLwp = reg.emplace<LargeWorldPositionComponent>(lightE);
			lightLwp.WorldPosition = camPos + glm::dvec3(-2.5, 4.0, 1.25);

			RenderSceneSnapshot snap;
			snap.Reset(1u, 0.016f, 0.016);
			snap.CameraWorldPosition = camPos;
			snap.ExtractFromRegistry(reg, 1u, nullptr);

			ok &= Expect(snap.ExtractedMeshes.size() == 1u,
				"Snapshot extracted 1 LWC static mesh entity");
			if (snap.ExtractedMeshes.size() == 1u)
			{
				const glm::mat4 expectedMat = LargeWorldOrigin::ToCameraRelativeMatrix(objWorldPos, rot, tr.scale, camPos);
				const glm::mat4& gotMat = snap.ExtractedMeshes[0].WorldMatrix;
				const glm::dvec3 gotPos(gotMat[3][0], gotMat[3][1], gotMat[3][2]);
				const f64 posErr = glm::length(gotPos - relOffset);
				ok &= Expect(posErr < 1.0e-4,
					"Snapshot mesh camera-relative translation at 50km has < 1e-4m error");
				ok &= Expect(posErr < 1.0e-6,
					"Snapshot mesh camera-relative translation at 50km achieves < 1e-6m accuracy");

				f64 basisDiff = 0.0;
				for (int c = 0; c < 3; ++c)
					for (int r = 0; r < 3; ++r)
						basisDiff = (std::max)(basisDiff, std::abs(static_cast<f64>(gotMat[c][r]) - static_cast<f64>(expectedMat[c][r])));
				ok &= Expect(basisDiff < 1.0e-5,
					"Snapshot mesh camera-relative matrix preserves rotation and non-uniform scale");
			}

			ok &= Expect(snap.Lights.size() == 1u, "Snapshot extracted 1 LWC headless light");
			if (snap.Lights.size() == 1u)
			{
				const glm::dvec3 gotLightPos(snap.Lights[0].GpuLight.Position);
				const f64 lightErr = glm::length(gotLightPos - glm::dvec3(-2.5, 4.0, 1.25));
				ok &= Expect(lightErr < 1.0e-4,
					"Snapshot headless light at 50km has < 1e-4m camera-relative position error");
			}
		}

		// 2B. SnapshotCameraItem::CameraWorldPosition & non-zero shifted Scene WorldOrigin (no LWP component).
		{
			Scene* scene = Scene::Create();
			if (!Expect(scene != nullptr, "Scene::Create succeeds for shifted-origin snapshot test"))
				return false;

			auto& reg = scene->GetRegistry();
			const Entity ent = scene->CreateEntity();
			const entt::entity h = ent.GetEntityHandle();
			auto& tr = reg.emplace<TransformComponent>(h);
			tr.position = glm::vec3(1.25f, 2.5f, -3.75f);
			reg.emplace<WorldTransformComponent>(h);
			reg.emplace<StaticMeshRendererComponent>(h);
			static_cast<void>(TransformSystem::UpdateHierarchy(reg));

			// Shift origin to (50000, 0, 50000) directly via SetWorldOrigin so local tr.position represents offset from 50km.
			SetWorldOrigin(*scene, glm::dvec3(50000.0, 0.0, 50000.0));

			RenderSceneSnapshot snap;
			snap.Reset(2u, 0.016f, 0.032);
			SnapshotCameraItem camItem{};
			camItem.HasCamera = true;
			camItem.HasCameraWorldPosition = true;
			camItem.CameraWorldPosition = glm::dvec3(50000.5, 0.0, 49999.25);
			snap.ViewportCameras.push_back(camItem);

			Scene* sceneList[1] = { scene };
			snap.ExtractFromScenes(std::span<Scene* const>(sceneList, 1u));

			ok &= Expect(snap.WorldOrigin == glm::dvec3(50000.0, 0.0, 50000.0),
				"ExtractFromScenes picks up shifted registry LargeWorldOrigin");
			ok &= Expect(snap.ExtractedMeshes.size() == 1u,
				"ExtractFromScenes extracted shifted-origin mesh");
			if (snap.ExtractedMeshes.size() == 1u)
			{
				const glm::dvec3 expectedRel = (glm::dvec3(50000.0, 0.0, 50000.0) + glm::dvec3(1.25, 2.5, -3.75)) -
					camItem.CameraWorldPosition;
				const glm::dvec3 gotRel(snap.ExtractedMeshes[0].WorldMatrix[3]);
				ok &= Expect(glm::length(gotRel - expectedRel) < 1.0e-5,
					"Shifted-origin mesh uses SnapshotCameraItem::CameraWorldPosition with < 1e-5m error");
			}

			Safe_Release(scene);
		}

		// 2C. Legacy non-LWC scene at origin remains bit-for-bit untouched.
		{
			entt::registry reg;
			const entt::entity e = reg.create();
			const glm::mat4 legacyMat = glm::translate(glm::mat4(1.0f), glm::vec3(10.0f, 20.0f, 30.0f));
			reg.emplace<WorldTransformComponent>(e).worldMatrix = legacyMat;
			reg.emplace<StaticMeshRendererComponent>(e);

			RenderSceneSnapshot snap;
			snap.Reset(3u, 0.016f, 0.048);
			snap.ExtractFromRegistry(reg, 1u, nullptr);

			ok &= Expect(snap.ExtractedMeshes.size() == 1u && snap.ExtractedMeshes[0].WorldMatrix == legacyMat,
				"Legacy non-LWC snapshot extraction preserves WorldTransformComponent::worldMatrix identically");
		}

		return ok;
	}

	// -------------------------------------------------------------------------
	// Test 3: WorldPartitionManager (Hysteresis, MaxConcurrentLoads, HLOD, 50km Streaming)
	// -------------------------------------------------------------------------
	bool TestWorldPartitionManager()
	{
		std::cout << "\n=== [Test 3] WorldPartitionManager Hysteresis, HLOD & 50km Streaming ===\n";
		bool ok = true;

		WorldPartitionConfig cfg{};
		cfg.CellSize = 256.0;
		cfg.LoadRadius = 512.0;
		cfg.UnloadRadius = 640.0;
		cfg.HLODRadius = 1024.0;
		cfg.MaxConcurrentLoads = 4u;

		WorldPartitionManager wp(cfg);

		// 3A. WorldToCellCoord checks (negative, origin, 50km).
		ok &= Expect(wp.WorldToCellCoord(glm::dvec3(0.0, 0.0, 0.0)) == WorldCellCoord{ 0, 0 },
			"WorldToCellCoord(0, 0) == (0, 0)");
		ok &= Expect(wp.WorldToCellCoord(glm::dvec3(-1.0, 0.0, -256.1)) == WorldCellCoord{ -1, -2 },
			"WorldToCellCoord handles negative coordinates via floor");
		const WorldCellCoord coord50k = wp.WorldToCellCoord(glm::dvec3(50000.0, 0.0, 50000.0));
		ok &= Expect(coord50k == WorldCellCoord{ 195, 195 },
			"WorldToCellCoord(50000, 0, 50000) == (195, 195) at 256m cell size");

		// 3B. Hysteresis & HLOD state machine on a single tracked cell (0, 0) with ECS HLOD entity.
		entt::registry hlodReg;
		const entt::entity hlodEntity = hlodReg.create();
		auto& hlodFlags = hlodReg.emplace<FlagComponent>(hlodEntity);
		hlodFlags.SetVisible(true); // RegisterCell should initialize it hidden until HLOD activates.
		wp.SetHLODRegistry(&hlodReg);

		std::vector<EWorldCellState> stateHistory;
		wp.SetCellStateChangedCallback([&](const WorldCellCoord& c, EWorldCellState, EWorldCellState next)
		{
			if (c == WorldCellCoord{ 0, 0 })
				stateHistory.push_back(next);
		});

		const WorldCellCoord originCell{ 0, 0 }; // Footprint [0..256] x [0..256]
		ok &= Expect(wp.RegisterCell(originCell, "Scenes/Cell_0_0.bamscene.json", {}, hlodEntity, "HLOD/Cell_0_0.bammesh"),
			"RegisterCell(0, 0) with HLOD entity and asset succeeds");
		ok &= Expect(wp.GetCellState(originCell) == EWorldCellState::Unloaded && !hlodFlags.IsVisible(),
			"Newly registered cell starts Unloaded with HLOD entity hidden");

		// Approach from far away: d = 1500m (> HLODRadius 1024) -> stays Unloaded.
		wp.UpdateStreaming(glm::dvec3(256.0 + 1500.0, 0.0, 128.0));
		ok &= Expect(wp.GetCellState(originCell) == EWorldCellState::Unloaded && !wp.IsCellHLODActive(originCell),
			"Cell beyond HLODRadius (1500m) remains Unloaded");

		// Cross into HLOD range: d = 800m (UnloadRadius 640 < 800 <= HLODRadius 1024) -> HLODProxy!
		wp.UpdateStreaming(glm::dvec3(256.0 + 800.0, 0.0, 128.0));
		ok &= Expect(wp.GetCellState(originCell) == EWorldCellState::HLODProxy &&
			wp.IsCellHLODActive(originCell) && hlodFlags.IsVisible(),
			"Cell entering HLOD band (800m) activates HLODProxy & ECS FlagComponent visibility");

		// Enter hysteresis deadband from outside: d = 580m (LoadRadius 512 < 580 <= UnloadRadius 640) -> MUST stay HLODProxy!
		wp.UpdateStreaming(glm::dvec3(256.0 + 580.0, 0.0, 128.0));
		ok &= Expect(wp.GetCellState(originCell) == EWorldCellState::HLODProxy && wp.IsCellHLODActive(originCell),
			"Cell in hysteresis deadband (580m) approaching from outside remains HLODProxy without premature load");

		// Cross inside LoadRadius: d = 400m (<= 512) -> Loading (HLOD stays active until Loaded) -> Loaded (HLOD off)!
		wp.UpdateStreaming(glm::dvec3(256.0 + 400.0, 0.0, 128.0));
		ok &= Expect(wp.GetCellState(originCell) == EWorldCellState::Loading && wp.IsCellHLODActive(originCell),
			"Crossing LoadRadius (400m) enters Loading while keeping HLOD active to prevent pop-out");

		wp.UpdateStreaming(glm::dvec3(256.0 + 400.0, 0.0, 128.0));
		ok &= Expect(wp.GetCellState(originCell) == EWorldCellState::Loaded &&
			!wp.IsCellHLODActive(originCell) && !hlodFlags.IsVisible(),
			"Completing load transitions to Loaded and deactivates HLOD proxy");

		// Hysteresis anti-thrashing test: oscillate across LoadRadius (512m) inside [490m, 620m] 10 times!
		const WorldPartitionStats beforeOsc = wp.GetStats();
		for (int i = 0; i < 10; ++i)
		{
			const f64 dist = (i % 2 == 0) ? 620.0 : 490.0;
			wp.UpdateStreaming(glm::dvec3(256.0 + dist, 0.0, 128.0));
		}
		const WorldPartitionStats afterOsc = wp.GetStats();
		ok &= Expect(wp.GetCellState(originCell) == EWorldCellState::Loaded &&
			afterOsc.TotalUnloads == beforeOsc.TotalUnloads &&
			afterOsc.TotalLoadStarts == beforeOsc.TotalLoadStarts,
			"Oscillating 10x across LoadRadius within [490m..620m] causes ZERO unloads/reloads (hysteresis)");

		// Cross beyond UnloadRadius (640m) into HLOD band (800m): Loaded -> Unloading -> HLODProxy.
		wp.UpdateStreaming(glm::dvec3(256.0 + 800.0, 0.0, 128.0));
		ok &= Expect(wp.GetCellState(originCell) == EWorldCellState::Unloading,
			"Crossing beyond UnloadRadius (800m) transitions Loaded -> Unloading");

		wp.UpdateStreaming(glm::dvec3(256.0 + 800.0, 0.0, 128.0));
		ok &= Expect(wp.GetCellState(originCell) == EWorldCellState::HLODProxy &&
			wp.IsCellHLODActive(originCell) && hlodFlags.IsVisible(),
			"Completing unload inside HLODRadius transitions Unloading -> HLODProxy and shows HLOD");

		// Cross beyond HLODRadius (1200m > 1024m): HLODProxy -> Unloading -> Unloaded.
		wp.UpdateStreaming(glm::dvec3(256.0 + 1200.0, 0.0, 128.0));
		ok &= Expect(wp.GetCellState(originCell) == EWorldCellState::Unloading &&
			!wp.IsCellHLODActive(originCell) && !hlodFlags.IsVisible(),
			"Crossing beyond HLODRadius (1200m) deactivates HLOD and enters Unloading");

		wp.UpdateStreaming(glm::dvec3(256.0 + 1200.0, 0.0, 128.0));
		ok &= Expect(wp.GetCellState(originCell) == EWorldCellState::Unloaded,
			"Completing unload beyond HLODRadius transitions to Unloaded");

		// 3C. MaxConcurrentLoads throttling & priority loading on a 3x3 grid (9 cells within LoadRadius).
		wp.Clear();
		wp.SetCellStateChangedCallback(nullptr);
		for (int32 x = -1; x <= 1; ++x)
		{
			for (int32 z = -1; z <= 1; ++z)
			{
				wp.RegisterCell({ x, z }, "Scenes/Grid_" + std::to_string(x) + "_" + std::to_string(z) + ".bamscene.json",
					{}, entt::null, "HLOD/Grid_" + std::to_string(x) + "_" + std::to_string(z) + ".bammesh");
			}
		}

		const glm::dvec3 centerPos(128.0, 0.0, 128.0);
		wp.UpdateStreaming(centerPos);
		WorldPartitionStats s1 = wp.GetStats();
		ok &= Expect(s1.LoadingCells == 4u && s1.LoadedCells == 0u &&
			wp.GetCellState({ 0, 0 }) == EWorldCellState::Loading,
			"MaxConcurrentLoads=4 caps initial simultaneous loads to 4 and prioritizes center cell (0,0)");

		wp.UpdateStreaming(centerPos);
		WorldPartitionStats s2 = wp.GetStats();
		ok &= Expect(s2.LoadedCells == 4u && s2.LoadingCells == 4u,
			"Second streaming tick completes first 4 cells and dispatches next 4 cells");

		const uint32 flushSteps = wp.FlushStreaming(centerPos);
		WorldPartitionStats s3 = wp.GetStats();
		ok &= Expect(s3.LoadedCells == 9u && s3.LoadingCells == 0u && flushSteps <= 4u,
			"FlushStreaming finishes loading all 9 cells within LoadRadius");

		// 3D. Multi-step streaming across 50km (0,0) -> (50,000, 0, 50,000).
		wp.Clear();
		const WorldCellCoord startCoord{ 0, 0 };
		const WorldCellCoord midCoord{ 97, 97 };    // ~24.8km
		const WorldCellCoord endCoord{ 195, 195 };  // ~50.0km

		const std::vector<WorldCellCoord> corridorCoords = {
			startCoord, { 1, 0 }, { 0, 1 },
			{ 96, 97 }, midCoord, { 98, 97 },
			{ 194, 195 }, endCoord, { 196, 195 }
		};
		for (const WorldCellCoord& c : corridorCoords)
		{
			wp.RegisterCell(c, "Scenes/Corridor_" + std::to_string(c.X) + "_" + std::to_string(c.Z) + ".bamscene.json",
				{}, entt::null, "HLOD/Corridor_" + std::to_string(c.X) + "_" + std::to_string(c.Z) + ".bammesh");
		}

		bool sawMidLoaded = false;
		bool sawMidHLOD = false;
		constexpr int kTravelSteps = 200;
		const glm::dvec3 startPos = wp.GetCellCenterWorld(startCoord);
		const glm::dvec3 endPos = wp.GetCellCenterWorld(endCoord);

		// Start at origin and settle.
		wp.FlushStreaming(startPos);
		ok &= Expect(wp.GetCellState(startCoord) == EWorldCellState::Loaded &&
			wp.GetCellState(endCoord) == EWorldCellState::Unloaded,
			"At 0km start: origin cell Loaded, 50km destination Unloaded");

		for (int step = 1; step <= kTravelSteps; ++step)
		{
			const f64 alpha = static_cast<f64>(step) / static_cast<f64>(kTravelSteps);
			const glm::dvec3 pos = glm::mix(startPos, endPos, alpha);
			wp.UpdateStreaming(pos);
			wp.UpdateStreaming(pos);

			const EWorldCellState midState = wp.GetCellState(midCoord);
			if (midState == EWorldCellState::Loaded)
				sawMidLoaded = true;
			if (midState == EWorldCellState::HLODProxy)
				sawMidHLOD = true;
		}
		wp.FlushStreaming(endPos);

		ok &= Expect(sawMidHLOD && sawMidLoaded,
			"Mid-journey 25km cell transitioned through HLODProxy and Loaded during 50km traversal");
		ok &= Expect(wp.GetCellState(startCoord) == EWorldCellState::Unloaded &&
			wp.GetCellState(midCoord) == EWorldCellState::Unloaded,
			"After reaching 50km, 0km and 25km cells are cleanly Unloaded");
		ok &= Expect(wp.GetCellState(endCoord) == EWorldCellState::Loaded &&
			!wp.IsCellHLODActive(endCoord),
			"At 50km destination (195, 195), target cell is Loaded with HLOD deactivated");

		return ok;
	}
}

int main()
{
	std::cout << "====================================================\n";
	std::cout << "Starting LWCWorldPartitionCheck (Stage 4 Step 4 Q6-D)\n";
	std::cout << "====================================================\n";

	bool allPassed = true;
	allPassed &= TestLargeWorldPrecisionAndOriginShift();
	allPassed &= TestRenderSceneSnapshotLWC();
	allPassed &= TestWorldPartitionManager();

	std::cout << "\n====================================================\n";
	if (!allPassed)
	{
		std::cerr << "LWCWorldPartitionCheck FAILED!\n";
		return 1;
	}
	std::cout << "All LWCWorldPartitionCheck tests PASSED!\n";
	std::cout << "====================================================\n";
	return 0;
}
