#include "RenderSceneSnapshot.h"
#include "RenderThread.h"
#include "FogComponent.h"
#include "LightComponent.h"
#include "PostProcessComponent.h"
#include "StaticMeshRendererComponent.h"
#include "WorldTransformComponent.h"

#include <entt/entity/registry.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace Engine;

namespace
{
	int g_Failures = 0;

	void Expect(bool condition, const char* message)
	{
		if (condition)
			return;
		std::fprintf(stderr, "[RenderPipelineThreadCheck] FAILED: %s\n", message);
		++g_Failures;
	}

	struct FrameRecord
	{
		uint64 FrameIndex = 0u;
		uint32 DrawCount = 0u;
		std::size_t MeshCount = 0u;
		std::size_t LightCount = 0u;
		uint64 ContentHash = 0u;
	};

	void PopulateGameFrame(
		entt::registry& registry,
		const std::vector<entt::entity>& meshEntities,
		entt::entity lightEntity,
		entt::entity fogEntity,
		entt::entity postProcessEntity,
		std::vector<mat4>& gameBoneMatrices,
		RenderSceneSnapshot& snapshot,
		uint64 frameIndex)
	{
		const f32 t = static_cast<f32>(frameIndex) * 0.016f;

		// 1. Game Thread ECS 상태 변이 (매 프레임 위치·광원·안개·포스트프로세스 갱신)
		for (std::size_t i = 0; i < meshEntities.size(); ++i)
		{
			auto& wt = registry.get<WorldTransformComponent>(meshEntities[i]);
			const vec3 pos(static_cast<f32>(frameIndex) + static_cast<f32>(i) * 2.0f, std::sin(t + static_cast<f32>(i)), -static_cast<f32>(i));
			wt.worldMatrix = glm::translate(mat4(1.0f), pos);
		}

		{
			auto& light = registry.get<LightComponent>(lightEntity);
			light.Intensity = 1.0f + static_cast<f32>(frameIndex) * 0.05f;
			light.Color = vec3(1.0f, 0.5f + 0.001f * static_cast<f32>(frameIndex), 0.25f);
			auto& wt = registry.get<WorldTransformComponent>(lightEntity);
			wt.worldMatrix = glm::translate(mat4(1.0f), vec3(0.0f, 10.0f + static_cast<f32>(frameIndex) * 0.1f, 0.0f));
		}

		{
			auto& fog = registry.get<FogComponent>(fogEntity);
			fog.FogDensity = 0.01f + static_cast<f32>(frameIndex % 20u) * 0.001f;
		}

		{
			auto& pp = registry.get<PostProcessComponent>(postProcessEntity);
			pp.PresetName = "FramePreset_" + std::to_string(frameIndex);
			pp.Priority = static_cast<f32>(frameIndex);
		}

		// 2. Game Thread 본 행렬 버퍼 갱신 (스냅샷이 깊은 복사를 하지 않으면 다음 프레임에 즉시 오염됨)
		for (std::size_t b = 0; b < gameBoneMatrices.size(); ++b)
		{
			gameBoneMatrices[b] = glm::translate(mat4(1.0f),
				vec3(static_cast<f32>(frameIndex), static_cast<f32>(b), t));
		}

		// 3. ECS -> 불변 RenderSceneSnapshot 추출
		snapshot.ExtractFromRegistry(registry, 7u, nullptr);

		// 4. 패스별 드로우 큐(정적·스킨드·스프라이트) 및 카메라 스냅샷 적재
		SnapshotCameraItem cam{};
		cam.PassID = 1u;
		cam.ViewID = 1u;
		cam.HasCamera = true;
		cam.Camera = CameraBuffer::FromMatrices(
			glm::translate(mat4(1.0f), vec3(0.0f, 0.0f, -static_cast<f32>(frameIndex))),
			mat4(1.0f),
			vec3(static_cast<f32>(frameIndex), 2.0f, -5.0f),
			t);
		snapshot.ViewportCameras.push_back(cam);

		auto& bucket = snapshot.PassQueues[1u];
		for (uint32 i = 0u; i < 8u; ++i)
		{
			StaticDrawCommand cmd{};
			cmd.objectId = { 7u, i + 1u, 0u };
			cmd.worldMatrix = glm::translate(mat4(1.0f), vec3(static_cast<f32>(frameIndex), static_cast<f32>(i), 0.0f));
			bucket.StaticDraws.push_back(cmd);
		}

		SkinnedDrawCommand skinnedCmd{};
		skinnedCmd.objectId = { 7u, 900u, 0u };
		skinnedCmd.worldMatrix = glm::translate(mat4(1.0f), vec3(0.0f, static_cast<f32>(frameIndex), 0.0f));
		skinnedCmd.boneMatrices = &gameBoneMatrices;
		bucket.SkinnedDraws.emplace_back(skinnedCmd);

		SpriteDrawCommand spriteCmd{};
		spriteCmd.objectId = { 7u, 1000u, 0u };
		spriteCmd.worldMatrix = glm::translate(mat4(1.0f), vec3(1.0f, 2.0f, static_cast<f32>(frameIndex)));
		bucket.SpriteDraws.push_back(spriteCmd);
	}

	std::vector<FrameRecord> RunWorkload(uint32 frameCount, bool useAsyncRenderThread, bool& outObservedDifferentThread)
	{
		entt::registry registry;
		std::vector<entt::entity> meshEntities;
		meshEntities.reserve(12);
		for (int i = 0; i < 12; ++i)
		{
			const entt::entity e = registry.create();
			registry.emplace<WorldTransformComponent>(e);
			auto& meshComp = registry.emplace<StaticMeshRendererComponent>(e);
			meshComp.castShadow = (i % 2) == 0;
			meshComp.receiveDecals = true;
			meshEntities.push_back(e);
		}

		const entt::entity lightEntity = registry.create();
		registry.emplace<WorldTransformComponent>(lightEntity);
		auto& lightComp = registry.emplace<LightComponent>(lightEntity);
		lightComp.LightType = ELightType::Point;

		const entt::entity fogEntity = registry.create();
		registry.emplace<FogComponent>(fogEntity);

		const entt::entity ppEntity = registry.create();
		registry.emplace<PostProcessComponent>(ppEntity);

		std::vector<mat4> gameBoneMatrices(16, mat4(1.0f));

		DoubleBufferedRenderSnapshot doubleBuffer;
		RenderThread renderThread;
		if (useAsyncRenderThread)
		{
			const bool started = renderThread.Start();
#if !defined(__EMSCRIPTEN__)
			Expect(started && renderThread.IsRunning(), "RenderThread should start on native platforms");
#else
			(void)started;
#endif
		}

		const std::thread::id gameThreadId = std::this_thread::get_id();
		std::vector<uint64> expectedHashes(frameCount + 1u, 0u);
		std::vector<FrameRecord> consumedRecords;
		consumedRecords.reserve(frameCount);
		std::mutex recordMutex;
		std::atomic<uint64> lastConsumedFrame{ 0u };
		std::atomic<bool> observedDifferentThread{ false };
		const RenderSceneSnapshot* prevBufferAddr = nullptr;
		uint32 pingPongSwitches = 0u;

		for (uint32 f = 1u; f <= frameCount; ++f)
		{
			RenderSceneSnapshot& writeSnap = doubleBuffer.BeginExtract(f, 0.016f, static_cast<f64>(f) * 0.016);
			PopulateGameFrame(registry, meshEntities, lightEntity, fogEntity, ppEntity, gameBoneMatrices, writeSnap, f);
			expectedHashes[f] = writeSnap.ComputeContentHash();

			const RenderSceneSnapshot* published = doubleBuffer.EndExtract();
			Expect(published != nullptr, "EndExtract must return published snapshot pointer");
			if (prevBufferAddr != nullptr && published != prevBufferAddr)
				++pingPongSwitches;
			prevBufferAddr = published;

			// Game Thread가 EndExtract 직후 원본 본 행렬 및 ECS 컴포넌트를 즉시 오염시켜
			// Render Thread 스냅샷 격리(Zero Cross-Frame Race)를 공격적으로 검증한다.
			for (auto& bone : gameBoneMatrices)
				bone = glm::translate(mat4(1.0f), vec3(-9999.0f, -9999.0f, -9999.0f));
			registry.get<PostProcessComponent>(ppEntity).PresetName = "CORRUPTED_BY_NEXT_FRAME";

			renderThread.EnqueueFrame(
				published,
				[&](const RenderSceneSnapshot& /*unused*/) -> EResult
				{
					const RenderSceneSnapshot* active = doubleBuffer.AcquireForRender();
					if (!active)
						return EResult::Fail;

					struct ScopedRelease
					{
						DoubleBufferedRenderSnapshot& Buffers;
						const RenderSceneSnapshot* Snap;
						~ScopedRelease() { Buffers.ReleaseFromRender(Snap); }
					} releaseGuard{ doubleBuffer, active };

					if (std::this_thread::get_id() != gameThreadId)
						observedDifferentThread.store(true, std::memory_order_relaxed);

					const uint64 idx = active->FrameIndex;
					const uint64 prev = lastConsumedFrame.exchange(idx, std::memory_order_acq_rel);
					Expect(idx == prev + 1u, "Render thread must consume frames in strictly monotonic order");

					const uint64 hashBefore = active->ComputeContentHash();
					// Game Thread와 실제 시간 중첩을 유도하여 레이스 가능성을 극대화한다.
					if (useAsyncRenderThread && (idx % 4u == 0u))
						std::this_thread::yield();

					// 스킨드 본 행렬 및 포스트프로세스 문자열이 Game Thread 오염으로부터 격리되었는지 검증
					const auto passIt = active->PassQueues.find(1u);
					Expect(passIt != active->PassQueues.end(), "Snapshot pass 1 bucket missing");
					if (passIt != active->PassQueues.end() && !passIt->second.SkinnedDraws.empty())
					{
						const auto& skinned = passIt->second.SkinnedDraws[0];
						Expect(skinned.Command.boneMatrices == &skinned.OwnedBoneMatrices,
							"Skinned boneMatrices must point to snapshot-owned storage");
						Expect(skinned.OwnedBoneMatrices.size() == 16u, "Skinned bone matrix count mismatch");
						if (!skinned.OwnedBoneMatrices.empty())
						{
							const f32 tx = skinned.OwnedBoneMatrices[0][3][0];
							Expect(std::fabs(tx - static_cast<f32>(idx)) < 1e-4f,
								"Skinned bone matrix was corrupted by Game Thread mutation");
						}
					}

					const std::string expectedPreset = "FramePreset_" + std::to_string(idx);
					Expect(active->PostProcess.HasVolume && active->PostProcess.PresetName == expectedPreset,
						"PostProcess snapshot string was corrupted by Game Thread mutation");

					const uint64 hashAfter = active->ComputeContentHash();
					Expect(hashBefore == expectedHashes[idx] && hashAfter == expectedHashes[idx],
						"Snapshot content hash changed or mismatched during Render Thread consumption");

					{
						std::lock_guard<std::mutex> lock(recordMutex);
						consumedRecords.push_back({
							idx,
							active->GetTotalDrawCount(),
							active->ExtractedMeshes.size(),
							active->Lights.size(),
							hashAfter
						});
					}
					return EResult::Success;
				});
		}

		renderThread.Flush();
		Expect(renderThread.GetCompletedFrameCount() == frameCount, "All submitted frames must complete after Flush");
		Expect(renderThread.GetPendingFrameCount() == 0u, "Pending frame count must be 0 after Flush");
		Expect(doubleBuffer.GetPublishedFrameCount() == frameCount, "Published frame count mismatch");
		Expect(doubleBuffer.GetReleasedFrameCount() == frameCount, "Released frame count mismatch");
		Expect(pingPongSwitches == frameCount - 1u, "Double-buffer ping-pong must strictly alternate every frame");

		renderThread.Shutdown();
		Expect(!renderThread.IsRunning(), "RenderThread must not be running after Shutdown");

		outObservedDifferentThread = observedDifferentThread.load(std::memory_order_relaxed);
		return consumedRecords;
	}

	void TestRenderThreadLifecycleAndSafety()
	{
		RenderThread rt;
		Expect(!rt.IsRunning(), "Fresh RenderThread should not be running");

		// 1. 시작 및 빈 프레임 / nullptr 스냅샷 안전성
		const bool started = rt.Start();
#if !defined(__EMSCRIPTEN__)
		Expect(started && rt.IsRunning(), "RenderThread::Start should launch dedicated thread");
		Expect(rt.GetThreadId() != std::thread::id{}, "RenderThread should have valid thread id");
#else
		(void)started;
#endif

		const uint64 emptySeq = rt.EnqueueFrame(nullptr, nullptr);
		Expect(rt.WaitForFrame(emptySeq) == EResult::Success, "Empty frame task should succeed");

		std::atomic<bool> sawEmptySnapshot{ false };
		const uint64 nullSnapSeq = rt.EnqueueFrame(nullptr, [&](const RenderSceneSnapshot& snap) -> EResult
		{
			sawEmptySnapshot.store(snap.FrameIndex == 0u && snap.GetTotalDrawCount() == 0u, std::memory_order_release);
			return EResult::Success;
		});
		Expect(rt.WaitForFrame(nullSnapSeq) == EResult::Success, "Null snapshot frame should succeed");
		Expect(sawEmptySnapshot.load(std::memory_order_acquire), "Null snapshot should deliver clean empty snapshot");

		// 2. 예외 안전성 및 onComplete 콜백 보장 검증
		std::atomic<bool> onCompleteAfterThrow{ false };
		EResult callbackResult = EResult::Success;
		const uint64 throwSeq = rt.EnqueueFrame(
			nullptr,
			[](const RenderSceneSnapshot&) -> EResult
			{
				throw std::runtime_error("Simulated render pass failure");
			},
			[&](const RenderSceneSnapshot*, EResult res)
			{
				callbackResult = res;
				onCompleteAfterThrow.store(true, std::memory_order_release);
			});

		const EResult waitThrowRes = rt.WaitForFrame(throwSeq);
		Expect(waitThrowRes == EResult::Fail, "Throwing frame task must report EResult::Fail");
		Expect(onCompleteAfterThrow.load(std::memory_order_acquire), "onComplete must run even after exception");
		Expect(callbackResult == EResult::Fail, "onComplete must receive EResult::Fail on exception");
		Expect(rt.GetCaughtExceptionCount() == 1u, "Caught exception count should be 1");

		// 예외 발생 이후에도 후속 프레임이 정상 동작해야 한다.
		std::atomic<int> postExceptionCounter{ 0 };
		for (int i = 0; i < 16; ++i)
		{
			rt.EnqueueFrame(nullptr, [&postExceptionCounter](const RenderSceneSnapshot&) -> EResult
			{
				postExceptionCounter.fetch_add(1, std::memory_order_relaxed);
				return EResult::Success;
			});
		}
		rt.Flush();
		Expect(postExceptionCounter.load(std::memory_order_relaxed) == 16, "RenderThread must recover cleanly after exception");
		Expect(rt.GetLastFrameResult() == EResult::Success, "Last frame result should recover to Success");

		// 3. Shutdown 후 재초기화(Start) 안전성 검증
		rt.Shutdown();
		Expect(!rt.IsRunning(), "RenderThread should be stopped after Shutdown");

		const bool restarted = rt.Start();
#if !defined(__EMSCRIPTEN__)
		Expect(restarted && rt.IsRunning(), "RenderThread should support clean Shutdown -> Start re-init");
#else
		(void)restarted;
#endif
		std::atomic<bool> postRestartRan{ false };
		const uint64 restartSeq = rt.EnqueueFrame(nullptr, [&postRestartRan](const RenderSceneSnapshot&) -> EResult
		{
			postRestartRan.store(true, std::memory_order_release);
			return EResult::Success;
		});
		Expect(rt.WaitForFrame(restartSeq) == EResult::Success, "Frame after re-init should succeed");
		Expect(postRestartRan.load(std::memory_order_acquire), "Task after re-init should execute");

		rt.Shutdown();
		rt.Shutdown(); // 중복 Shutdown 안전성
		Expect(!rt.IsRunning(), "Repeated Shutdown should remain cleanly stopped");

		// 4. DoubleBufferedRenderSnapshot::AbortWaiters() 대기 해제 및 Reset() 재사용 검증
		DoubleBufferedRenderSnapshot abortTest;
		std::atomic<bool> waiterReturnedNull{ false };
		std::thread waiter([&]()
		{
			const RenderSceneSnapshot* snap = abortTest.AcquireForRender();
			waiterReturnedNull.store(snap == nullptr, std::memory_order_release);
		});
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
		abortTest.AbortWaiters();
		waiter.join();
		Expect(waiterReturnedNull.load(std::memory_order_acquire), "AbortWaiters must unblock AcquireForRender with nullptr");

		abortTest.Reset();
		RenderSceneSnapshot& reused = abortTest.BeginExtract(1u, 0.016f, 0.016);
		Expect(reused.FrameIndex == 1u, "Reset double-buffer should accept new extraction cleanly");
		(void)abortTest.EndExtract();
		const RenderSceneSnapshot* acquired = abortTest.TryAcquireForRender();
		Expect(acquired != nullptr && acquired->FrameIndex == 1u, "Reset double-buffer should deliver extracted frame");
		abortTest.ReleaseFromRender(acquired);
	}
}

int main()
{
	// 1. 240프레임 Game Thread <-> Render Thread 1프레임 파이프라이닝 동시성·격리 스트레스 검증
	bool asyncObservedDifferentThread = false;
	const auto asyncStressRecords = RunWorkload(240u, true, asyncObservedDifferentThread);
	Expect(asyncStressRecords.size() == 240u, "Async 240-frame stress test record count mismatch");
#if !defined(__EMSCRIPTEN__)
	Expect(asyncObservedDifferentThread, "Async RenderThread must execute on a distinct OS thread");
#endif

	// 2. RenderThread 수명주기(Flush/WaitForFrame/예외/빈 프레임/Shutdown+재초기화) 검증
	TestRenderThreadLifecycleAndSafety();

	// 3. 동기 폴백(SetRenderThreadEnabled(false) 동등 경로) vs 비동기 파이프라인 결과 동등성(Parity) 검증
	bool syncObservedDifferentThread = false;
	bool asyncParityObservedDifferentThread = false;
	const auto syncRecords = RunWorkload(48u, false, syncObservedDifferentThread);
	const auto asyncRecords = RunWorkload(48u, true, asyncParityObservedDifferentThread);

	Expect(!syncObservedDifferentThread, "Synchronous fallback mode must run inline on caller thread");
	Expect(syncRecords.size() == 48u && asyncRecords.size() == 48u, "Parity record counts must match (48)");
	if (syncRecords.size() == asyncRecords.size())
	{
		for (std::size_t i = 0; i < syncRecords.size(); ++i)
		{
			const bool same =
				syncRecords[i].FrameIndex == asyncRecords[i].FrameIndex &&
				syncRecords[i].DrawCount == asyncRecords[i].DrawCount &&
				syncRecords[i].MeshCount == asyncRecords[i].MeshCount &&
				syncRecords[i].LightCount == asyncRecords[i].LightCount &&
				syncRecords[i].ContentHash == asyncRecords[i].ContentHash;
			Expect(same, "Synchronous fallback and async RenderThread snapshots must be bit-for-bit identical");
		}
	}

	if (g_Failures > 0)
	{
		std::fprintf(stderr, "RenderPipelineThreadCheck finished with %d failure(s).\n", g_Failures);
		return 1;
	}

	std::printf("RenderPipelineThreadCheck passed (240-frame async stress + lifecycle + 48-frame sync parity).\n");
	return 0;
}
