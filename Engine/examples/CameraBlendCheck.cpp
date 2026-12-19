#include "CameraBlend.h"
#include "CameraComponent.h"
#include "Camera2DRoomComponent.h"
#include "CameraSystem.h"
#include "FlagComponent.h"
#include "Scene.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"

#include <cmath>
#include <glm/gtc/quaternion.hpp>
#include <iostream>
#include <limits>
#include <memory>
#include <tuple>
#include <vector>

namespace
{
	using namespace Engine;

	bool Check(bool condition, const char* message)
	{
		if (!condition)
			std::cerr << "[CameraBlendCheck] " << message << '\n';
		return condition;
	}

	bool Near(f32 a, f32 b, f32 tolerance = 1.0e-4f)
	{
		return std::abs(a - b) <= tolerance;
	}

	bool NearVec3(const vec3& a, const vec3& b, f32 tolerance = 1.0e-4f)
	{
		return glm::distance(a, b) <= tolerance;
	}

	bool NearQuat(const quat& a, const quat& b, f32 tolerance = 1.0e-4f)
	{
		const f32 dotAbs = std::abs(glm::dot(glm::normalize(a), glm::normalize(b)));
		return dotAbs >= 1.0f - tolerance;
	}

	bool CheckCurves()
	{
		bool passed = true;
		const ECameraBlendCurve curves[] = {
			ECameraBlendCurve::Linear,
			ECameraBlendCurve::EaseIn,
			ECameraBlendCurve::EaseOut,
			ECameraBlendCurve::EaseInOut,
			ECameraBlendCurve::Cubic
		};

		const f32 nan = std::numeric_limits<f32>::quiet_NaN();
		const f32 inf = std::numeric_limits<f32>::infinity();

		for (const ECameraBlendCurve curve : curves)
		{
			passed &= Check(Near(EvaluateCameraBlendCurve(curve, 0.0f), 0.0f), "Curve must return 0 at t=0.");
			passed &= Check(Near(EvaluateCameraBlendCurve(curve, 1.0f), 1.0f), "Curve must return 1 at t=1.");
			passed &= Check(Near(EvaluateCameraBlendCurve(curve, -2.5f), 0.0f), "Curve must clamp negative t to 0.");
			passed &= Check(Near(EvaluateCameraBlendCurve(curve, 3.0f), 1.0f), "Curve must clamp t>1 to 1.");
			passed &= Check(Near(EvaluateCameraBlendCurve(curve, nan), 0.0f), "Curve must handle NaN safely as 0.");
			passed &= Check(Near(EvaluateCameraBlendCurve(curve, -inf), 0.0f), "Curve must handle -Inf safely as 0.");
			passed &= Check(Near(EvaluateCameraBlendCurve(curve, inf), 1.0f), "Curve must handle +Inf safely as 1.");
		}

		// t = 0.5
		passed &= Check(Near(EvaluateCameraBlendCurve(ECameraBlendCurve::Linear, 0.5f), 0.5f), "Linear(0.5) must be 0.5.");
		passed &= Check(Near(EvaluateCameraBlendCurve(ECameraBlendCurve::EaseIn, 0.5f), 0.25f), "EaseIn(0.5) must be 0.25.");
		passed &= Check(Near(EvaluateCameraBlendCurve(ECameraBlendCurve::EaseOut, 0.5f), 0.75f), "EaseOut(0.5) must be 0.75.");
		passed &= Check(Near(EvaluateCameraBlendCurve(ECameraBlendCurve::EaseInOut, 0.5f), 0.5f), "EaseInOut(0.5) must be 0.5.");
		passed &= Check(Near(EvaluateCameraBlendCurve(ECameraBlendCurve::Cubic, 0.5f), 0.5f), "Cubic(0.5) must be 0.5.");

		// t = 0.25 shape distinction
		passed &= Check(Near(EvaluateCameraBlendCurve(ECameraBlendCurve::Cubic, 0.25f), 0.0625f), "Cubic(0.25) must be 0.0625.");
		passed &= Check(Near(EvaluateCameraBlendCurve(ECameraBlendCurve::EaseInOut, 0.25f), 0.15625f), "EaseInOut(0.25) must be 0.15625.");
		return passed;
	}

	bool CheckPoseInterpolation()
	{
		bool passed = true;

		const quat rotA = glm::angleAxis(glm::radians(0.0f), vec3(0.0f, 1.0f, 0.0f));
		const quat rotB = glm::angleAxis(glm::radians(90.0f), vec3(0.0f, 1.0f, 0.0f));
		const quat rotBNeg = -rotB; // 동일 회전이지만 부호가 반대 (dot < 0)

		const CameraPose from{ vec3(0.0f, 2.0f, -4.0f), rotA, 60.0f };
		const CameraPose to{ vec3(10.0f, 6.0f, 4.0f), rotB, 40.0f };
		const CameraPose toNeg{ to.position, rotBNeg, to.fovY };

		const CameraPose atStart = BlendCameraPose(from, to, -0.5f);
		const CameraPose atMid = BlendCameraPose(from, to, 0.5f);
		const CameraPose atMidNeg = BlendCameraPose(from, toNeg, 0.5f);
		const CameraPose atEnd = BlendCameraPose(from, to, 1.5f);

		passed &= Check(NearVec3(atStart.position, from.position) && Near(atStart.fovY, 60.0f) &&
			NearQuat(atStart.rotation, rotA), "BlendCameraPose must clamp alpha < 0 to start pose.");
		passed &= Check(NearVec3(atEnd.position, to.position) && Near(atEnd.fovY, 40.0f) &&
			NearQuat(atEnd.rotation, rotB), "BlendCameraPose must clamp alpha > 1 to end pose.");

		const quat expectedMidRot = glm::angleAxis(glm::radians(45.0f), vec3(0.0f, 1.0f, 0.0f));
		passed &= Check(NearVec3(atMid.position, vec3(5.0f, 4.0f, 0.0f)) && Near(atMid.fovY, 50.0f) &&
			NearQuat(atMid.rotation, expectedMidRot), "BlendCameraPose must linearly mix pos/FOV and slerp rot.");

		// 최단 호 검증: 부호 반전된 쿼터니언이라도 45도 지점으로 보간되어야 한다.
		passed &= Check(NearQuat(atMidNeg.rotation, expectedMidRot),
			"BlendCameraPose must take the shortest slerp arc when dot(from, to) < 0.");
		passed &= Check(glm::dot(atMidNeg.rotation, atMid.rotation) > 0.9999f,
			"Shortest-arc slerp with negated quaternion must match positive quaternion hemisphere.");

		// NaN/영벡터 안전성
		const CameraPose badPose{
			vec3(std::numeric_limits<f32>::quiet_NaN()),
			quat(0.0f, 0.0f, 0.0f, 0.0f),
			std::numeric_limits<f32>::quiet_NaN()
		};
		const CameraPose safeOut = BlendCameraPose(badPose, to, 0.5f);
		passed &= Check(std::isfinite(safeOut.position.x) && std::isfinite(safeOut.fovY) &&
			Near(glm::length(safeOut.rotation), 1.0f), "BlendCameraPose must sanitize invalid poses.");

		return passed;
	}

	bool CheckInterruptAndRestore()
	{
		bool passed = true;
		CameraBlendController controller;
		CameraPose out{};

		const entt::entity camA = static_cast<entt::entity>(1);
		const entt::entity camB = static_cast<entt::entity>(2);
		const entt::entity camC = static_cast<entt::entity>(3);

		const CameraPose mainPose{ vec3(0.0f, 0.0f, 0.0f), quat(1.0f, 0.0f, 0.0f, 0.0f), 60.0f };
		const CameraPose poseA{ vec3(10.0f, 0.0f, 0.0f), glm::angleAxis(glm::radians(90.0f), vec3(0.0f, 1.0f, 0.0f)), 40.0f };
		const CameraPose poseB{ vec3(10.0f, 10.0f, 0.0f), glm::angleAxis(glm::radians(180.0f), vec3(0.0f, 1.0f, 0.0f)), 30.0f };
		const CameraPose poseC{ vec3(0.0f, 0.0f, 20.0f), quat(1.0f, 0.0f, 0.0f, 0.0f), 70.0f };

		// idle 상태에서는 Step이 false를 반환해야 한다.
		passed &= Check(!controller.IsOverriding() && !controller.Step(0.016f, poseA, out),
			"Idle controller must return false from Step.");

		// 1) A로 블렌드 시작 후 중간 지점(0.5s)에서 중단하고 B로 재전환
		controller.StartBlend(camA, mainPose, 1.0f, ECameraBlendCurve::Linear);
		passed &= Check(controller.Step(0.5f, poseA, out), "First blend step must succeed.");
		const CameraPose midPoseA = out;
		passed &= Check(NearVec3(midPoseA.position, vec3(5.0f, 0.0f, 0.0f)) && Near(midPoseA.fovY, 50.0f),
			"First blend midpoint must match expected pose.");

		// 잘못된 정적 포즈(mainPose)를 넘겨도 직전 보간 포즈(midPoseA)에서 끊김 없이 이어받아야 한다.
		controller.StartBlend(camB, mainPose, 1.0f, ECameraBlendCurve::Linear);
		passed &= Check(controller.GetTargetEntity() == camB && controller.IsBlending(),
			"Re-blend must update target entity and remain blending.");
		passed &= Check(controller.Step(0.0f, poseB, out), "Zero-dt step right after interrupt must succeed.");
		passed &= Check(NearVec3(out.position, midPoseA.position) && Near(out.fovY, midPoseA.fovY) &&
			NearQuat(out.rotation, midPoseA.rotation),
			"Interrupting blend must start seamlessly from previous interpolated pose without popping.");

		// 2) B 블렌드 도중 다시 C로 연속 재전환
		passed &= Check(controller.Step(0.25f, poseB, out), "Mid-step toward B must succeed.");
		const CameraPose midPoseB = out;
		controller.StartBlend(camC, mainPose, 0.5f, ECameraBlendCurve::Linear);
		passed &= Check(controller.Step(0.0f, poseC, out) && NearVec3(out.position, midPoseB.position),
			"Consecutive interrupt must continue from current pose without popping.");

		// 3) C 도달 후 holdingTarget 상태 유지 및 이동 타깃 추종
		passed &= Check(controller.Step(0.5f, poseC, out), "Completion step toward C must succeed.");
		passed &= Check(!controller.IsBlending() && controller.IsHoldingTarget() && controller.IsOverriding(),
			"Completed blend must enter holdingTarget state.");
		passed &= Check(NearVec3(out.position, poseC.position) && Near(out.fovY, poseC.fovY),
			"Completed blend must reach exact target pose.");

		const CameraPose movedC{ vec3(0.0f, 2.0f, 25.0f), poseC.rotation, 65.0f };
		passed &= Check(controller.Step(0.016f, movedC, out) && NearVec3(out.position, movedC.position),
			"Holding state must track moving target pose.");

		// 4) 원래 메인 카메라로 부드럽게 복원
		controller.Restore(movedC, 0.4f, ECameraBlendCurve::Linear);
		passed &= Check(controller.IsRestoring() && controller.IsBlending() && controller.GetTargetEntity() == entt::null,
			"Restore must clear target entity and enter restoring state.");
		passed &= Check(controller.Step(0.2f, mainPose, out) && NearVec3(out.position, vec3(0.0f, 1.0f, 12.5f)),
			"Restore midpoint must interpolate halfway back to main pose.");
		passed &= Check(controller.Step(0.2f, mainPose, out) && NearVec3(out.position, mainPose.position),
			"Restore completion must output exact main pose.");
		passed &= Check(!controller.IsOverriding() && !controller.IsRestoring() && !controller.IsHoldingTarget(),
			"Completed restore must reset controller state.");

		// 5) Reset 및 0초 전환 검증
		controller.StartBlend(camA, mainPose, 0.0f, ECameraBlendCurve::EaseInOut);
		passed &= Check(controller.Step(0.0f, poseA, out) && controller.IsHoldingTarget() &&
			NearVec3(out.position, poseA.position), "Zero-duration StartBlend must snap immediately to target.");
		controller.Reset();
		passed &= Check(!controller.IsOverriding() && controller.GetTargetEntity() == entt::null,
			"Reset must clear all controller state.");

		return passed;
	}

	bool CheckDeletedTargetFallback()
	{
		bool passed = true;
		entt::registry registry;

		const auto createCam = [&](const vec3& pos, f32 fov, bool isMain)
		{
			const entt::entity e = registry.create();
			auto& trans = registry.emplace<TransformComponent>(e);
			auto& world = registry.emplace<WorldTransformComponent>(e);
			(void)trans.SetLocalPosition(pos);
			(void)TransformSystem::UpdateRootWorld(trans, world);
			auto& cam = registry.emplace<CameraComponent>(e);
			cam.FOV = fov;
			cam.IsMainCamera = isMain;
			return e;
		};

		const entt::entity mainCam = createCam(vec3(0.0f, 1.0f, -5.0f), 60.0f, true);
		const entt::entity targetA = createCam(vec3(10.0f, 2.0f, 0.0f), 40.0f, false);
		const entt::entity targetB = createCam(vec3(-8.0f, 3.0f, 2.0f), 50.0f, false);

		CameraPose mainPose{};
		passed &= Check(TryExtractCameraPose(registry, mainCam, mainPose), "Main camera pose extraction must succeed.");

		// 케이스 A: 대상 삭제 시 즉시 폴백 (invalidTargetRestoreDuration = 0)
		CameraBlendController controller;
		CameraPose out{};
		controller.StartBlend(targetA, mainPose, 1.0f, ECameraBlendCurve::Linear);
		passed &= Check(controller.Step(registry, 0.5f, mainPose, out), "Valid target step must succeed.");
		passed &= Check(NearVec3(out.position, vec3(5.0f, 1.5f, -2.5f)), "Registry step must blend toward targetA.");

		registry.destroy(targetA);
		passed &= Check(!controller.Step(registry, 0.016f, mainPose, out),
			"Destroyed target with instant fallback must reset and return false.");
		passed &= Check(!controller.IsOverriding() && controller.GetTargetEntity() == entt::null &&
			NearVec3(out.position, mainPose.position),
			"Destroyed target instant fallback must restore mainPose output and clear override.");

		// 케이스 B: 대상 삭제 시 부드러운 복원 폴백 (invalidTargetRestoreDuration > 0)
		controller.StartBlend(targetB, mainPose, 1.0f, ECameraBlendCurve::Linear);
		passed &= Check(controller.Step(registry, 0.5f, mainPose, out), "Second target step must succeed.");
		const CameraPose interruptedPose = out;

		registry.destroy(targetB);
		passed &= Check(controller.Step(registry, 0.0f, mainPose, out, 0.4f),
			"Destroyed target with smooth fallback must transition into restoring.");
		passed &= Check(controller.IsRestoring() && NearVec3(out.position, interruptedPose.position),
			"Smooth fallback must start from the last interpolated pose without popping.");
		passed &= Check(controller.Step(registry, 0.4f, mainPose, out, 0.4f) &&
			NearVec3(out.position, mainPose.position) && !controller.IsOverriding(),
			"Smooth fallback must complete cleanly back to main camera pose.");

		return passed;
	}

	bool CheckCameraSystemIntegration()
	{
		bool passed = true;
		auto sceneDeleter = [](Scene* s) { if (s) s->Release(); };
		auto sysDeleter = [](CameraSystem* s) { if (s) s->Release(); };
		std::unique_ptr<Scene, decltype(sceneDeleter)> scene(Scene::Create(), sceneDeleter);
		std::unique_ptr<CameraSystem, decltype(sysDeleter)> system(CameraSystem::Create(), sysDeleter);
		if (!scene || !system)
			return Check(false, "Scene or CameraSystem creation failed.");

		auto& world = scene->GetRegistry();
		auto& controller = CameraSystem::GetBlendController();
		controller.Reset();

		const auto mainEntity = scene->CreateEntity().GetEntityHandle();
		auto& mainTrans = world.get_or_emplace<TransformComponent>(mainEntity);
		auto& mainWorld = world.get_or_emplace<WorldTransformComponent>(mainEntity);
		(void)mainTrans.SetLocalPosition(vec3(0.0f, 2.0f, -6.0f));
		(void)TransformSystem::UpdateRootWorld(mainTrans, mainWorld);
		std::ignore = world.get_or_emplace<FlagComponent>(mainEntity);
		auto& mainCam = world.emplace<CameraComponent>(mainEntity);
		mainCam.FOV = 60.0f;
		mainCam.IsMainCamera = true;

		const auto targetEntity = scene->CreateEntity().GetEntityHandle();
		auto& targetTrans = world.get_or_emplace<TransformComponent>(targetEntity);
		auto& targetWorld = world.get_or_emplace<WorldTransformComponent>(targetEntity);
		(void)targetTrans.SetLocalPosition(vec3(10.0f, 2.0f, -6.0f));
		(void)TransformSystem::UpdateRootWorld(targetTrans, targetWorld);
		std::ignore = world.get_or_emplace<FlagComponent>(targetEntity);
		auto& targetCam = world.emplace<CameraComponent>(targetEntity);
		targetCam.FOV = 40.0f;
		targetCam.IsMainCamera = false;

		CameraPose mainPose{};
		passed &= Check(TryExtractCameraPose(world, mainEntity, mainPose), "Main camera pose extraction failed.");

		entt::registry globalRegistry;
		const std::vector<Scene*> activeScenes{ scene.get() };

		controller.StartBlend(targetEntity, mainPose, 1.0f, ECameraBlendCurve::Linear);
		system->OnLateUpdate(globalRegistry, activeScenes, 0.5f);

		const auto blendedBuffer = mainCam.GetCameraBuffer();
		passed &= Check(blendedBuffer.has_value() && NearVec3(blendedBuffer->cameraPosition, vec3(5.0f, 2.0f, -6.0f)),
			"CameraSystem must apply blended pose to main camera buffer.");
		passed &= Check(NearVec3(mainTrans.position, vec3(0.0f, 2.0f, -6.0f)) && Near(mainCam.FOV, 60.0f),
			"CameraSystem blend must not mutate main camera transform or base FOV.");

		controller.Restore(mainPose, 0.0f);
		system->OnLateUpdate(globalRegistry, activeScenes, 0.016f);
		const auto restoredBuffer = mainCam.GetCameraBuffer();
		passed &= Check(restoredBuffer.has_value() && NearVec3(restoredBuffer->cameraPosition, vec3(0.0f, 2.0f, -6.0f)),
			"CameraSystem must return cleanly to main camera position after restore.");

		// Camera2DRoom 동작 보존 검증 (블렌드 미사용 시 기존 클램프 유지)
		mainCam.CameraType = ECameraType::Orthographic;
		mainCam.OrthographicSize = 10.0f;
		mainCam.AspectRatio = 1.0f;
		auto& room = world.emplace<Camera2DRoomComponent>(mainEntity);
		room.roomMin = vec2(-8.0f, -8.0f);
		room.roomMax = vec2(8.0f, 8.0f);
		(void)mainTrans.SetLocalPosition(vec3(20.0f, 0.0f, -6.0f));
		(void)TransformSystem::UpdateRootWorld(mainTrans, mainWorld);

		system->OnLateUpdate(globalRegistry, activeScenes, 0.016f);
		const auto roomBuffer = mainCam.GetCameraBuffer();
		passed &= Check(roomBuffer.has_value() && Near(roomBuffer->cameraPosition.x, 3.0f),
			"Camera2DRoom clamping must remain intact when camera blend is idle.");

		controller.Reset();
		return passed;
	}
}

int main()
{
	bool passed = true;
	passed &= CheckCurves();
	passed &= CheckPoseInterpolation();
	passed &= CheckInterruptAndRestore();
	passed &= CheckDeletedTargetFallback();
	passed &= CheckCameraSystemIntegration();
	return passed ? 0 : 1;
}
