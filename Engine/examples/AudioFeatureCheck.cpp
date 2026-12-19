#include "AudioEvent.h"
#include "AudioOcclusion.h"
#include "FootstepSurfaceMap.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace
{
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

	bool ApproxEqual(Engine::f32 a, Engine::f32 b, Engine::f32 epsilon = 0.001f)
	{
		return std::abs(a - b) <= epsilon;
	}
}

int main()
{
	using namespace Engine;
	std::cout << "=== AudioFeature Check Starting ===" << '\n';

	bool allPassed = true;

	// 1. AF-50 AudioEvent: 변주 선택, 결정적 시드, 반복 방지, 쿨다운, 볼륨/피치 범위
	{
		AudioEventAsset eventAsset{};
		eventAsset.name = "SFX_SwordSlash";
		eventAsset.variations = {
			{ "Assets/Audio/slash_01.wav", 1.0f },
			{ "Assets/Audio/slash_02.wav", 2.0f },
			{ "Assets/Audio/slash_03.wav", 1.0f }
		};
		eventAsset.avoidImmediateRepeat = true;
		eventAsset.volumeMin = 0.7f;
		eventAsset.volumeMax = 0.95f;
		eventAsset.pitchMin = 0.9f;
		eventAsset.pitchMax = 1.15f;
		eventAsset.cooldownSeconds = 0.2f;
		eventAsset.bus = EAudioBus::SFX;
		eventAsset.spatial3D = true;

		AudioEventPlaybackState stateA{};
		AudioEventPlaybackState stateB{};
		bool noImmediateRepeat = true;
		bool rangesValid = true;
		bool deterministicMatch = true;
		int32 prevIndex = -1;

		constexpr uint64 kSeed = 1337ULL;
		for (int i = 0; i < 32; ++i)
		{
			const f32 t = static_cast<f32>(i) * 0.25f;
			const ResolvedAudioEvent resA = eventAsset.ResolveVariation(stateA, t, kSeed);
			const ResolvedAudioEvent resB = ResolveVariation(eventAsset, stateB, t, kSeed);

			if (!resA.valid || !resB.valid)
			{
				deterministicMatch = false;
				break;
			}
			if (resA.variationIndex != resB.variationIndex || resA.clipPath != resB.clipPath ||
				!ApproxEqual(resA.volume, resB.volume) || !ApproxEqual(resA.pitch, resB.pitch))
			{
				deterministicMatch = false;
			}
			if (prevIndex >= 0 && resA.variationIndex == prevIndex)
			{
				noImmediateRepeat = false;
			}
			if (resA.volume < eventAsset.volumeMin - 0.0001f || resA.volume > eventAsset.volumeMax + 0.0001f ||
				resA.pitch < eventAsset.pitchMin - 0.0001f || resA.pitch > eventAsset.pitchMax + 0.0001f)
			{
				rangesValid = false;
			}
			prevIndex = resA.variationIndex;
		}

		allPassed &= Expect(deterministicMatch, "AF-50: ResolveVariation is deterministic for identical seed and state");
		allPassed &= Expect(noImmediateRepeat, "AF-50: avoidImmediateRepeat prevents consecutive identical variations");
		allPassed &= Expect(rangesValid, "AF-50: resolved volume and pitch stay within configured [min, max] bounds");

		// 쿨다운 검증
		AudioEventPlaybackState cdState{};
		const ResolvedAudioEvent first = eventAsset.ResolveVariation(cdState, 1.00f, kSeed);
		const ResolvedAudioEvent blocked = eventAsset.ResolveVariation(cdState, 1.10f, kSeed);
		const ResolvedAudioEvent allowed = eventAsset.ResolveVariation(cdState, 1.25f, kSeed);

		allPassed &= Expect(first.valid, "AF-50: first play succeeds");
		allPassed &= Expect(!blocked.valid, "AF-50: play within cooldownSeconds is rejected");
		allPassed &= Expect(allowed.valid, "AF-50: play after cooldownSeconds succeeds");

		// 빈 변주 목록 방어
		AudioEventAsset emptyEvent{};
		AudioEventPlaybackState emptyState{};
		allPassed &= Expect(!emptyEvent.ResolveVariation(emptyState, 0.0f, kSeed).valid, "AF-50: empty variations returns invalid result");

		// JSON 왕복 테스트 (파일 + 문자열)
		const std::filesystem::path tempPath = std::filesystem::temp_directory_path() / "AudioEventRoundTripTest.json";
		allPassed &= Expect(eventAsset.SaveToFile(tempPath), "AF-50: AudioEventAsset::SaveToFile succeeds");

		AudioEventAsset loadedAsset{};
		allPassed &= Expect(loadedAsset.LoadFromFile(tempPath), "AF-50: AudioEventAsset::LoadFromFile succeeds");

		std::error_code ec;
		std::filesystem::remove(tempPath, ec);

		bool jsonMatch =
			loadedAsset.name == eventAsset.name &&
			loadedAsset.avoidImmediateRepeat == eventAsset.avoidImmediateRepeat &&
			ApproxEqual(loadedAsset.volumeMin, eventAsset.volumeMin) &&
			ApproxEqual(loadedAsset.volumeMax, eventAsset.volumeMax) &&
			ApproxEqual(loadedAsset.pitchMin, eventAsset.pitchMin) &&
			ApproxEqual(loadedAsset.pitchMax, eventAsset.pitchMax) &&
			ApproxEqual(loadedAsset.cooldownSeconds, eventAsset.cooldownSeconds) &&
			loadedAsset.bus == eventAsset.bus &&
			loadedAsset.spatial3D == eventAsset.spatial3D &&
			loadedAsset.variations.size() == eventAsset.variations.size();

		if (jsonMatch)
		{
			for (size_t i = 0; i < eventAsset.variations.size(); ++i)
			{
				if (loadedAsset.variations[i].clipPath != eventAsset.variations[i].clipPath ||
					!ApproxEqual(loadedAsset.variations[i].weight, eventAsset.variations[i].weight))
				{
					jsonMatch = false;
					break;
				}
			}
		}
		allPassed &= Expect(jsonMatch, "AF-50: AudioEventAsset JSON file round-trip preserves all fields and variations");

		std::string jsonStr;
		AudioEventAsset fromStrAsset{};
		allPassed &= Expect(eventAsset.SaveToJson(jsonStr) && fromStrAsset.LoadFromJson(jsonStr) && fromStrAsset.variations.size() == 3,
			"AF-50: AudioEventAsset JSON string round-trip succeeds");
	}

	// 2. AF-51 AudioOcclusion: 차폐 계수, 로우패스 스무딩, 히트 없음 복귀
	{
		AudioOcclusionConfig config{};
		config.occlusionPerHit = 0.5f;
		config.maxOcclusion = 1.0f;
		config.minVolumeScale = 0.25f;
		config.openLowPassCutoffHz = 22000.0f;
		config.occludedLowPassCutoffHz = 1000.0f;
		config.smoothingTimeSeconds = 0.1f;

		uint32 simulatedHits = 0;
		AudioOcclusionEvaluator evaluator(config, [&simulatedHits](const AudioOcclusionRayQuery&) {
			return AudioOcclusionRayResult{ simulatedHits, 1.0f };
		});

		allPassed &= Expect(ApproxEqual(evaluator.ComputeTargetOcclusion(0), 0.0f), "AF-51: 0 hits produces occlusion 0.0");
		allPassed &= Expect(ApproxEqual(evaluator.ComputeTargetOcclusion(1), 0.5f), "AF-51: 1 hit produces occlusion 0.5");
		allPassed &= Expect(ApproxEqual(evaluator.ComputeTargetOcclusion(3), 1.0f), "AF-51: 3 hits clamps to maxOcclusion 1.0");
		allPassed &= Expect(ApproxEqual(evaluator.ComputeVolumeScale(0.0f), 1.0f), "AF-51: unoccluded volumeScale is 1.0");
		allPassed &= Expect(ApproxEqual(evaluator.ComputeVolumeScale(1.0f), 0.25f), "AF-51: fully occluded volumeScale is minVolumeScale");
		allPassed &= Expect(ApproxEqual(evaluator.ComputeLowPassCutoffHz(0.0f), 22000.0f), "AF-51: unoccluded cutoff is openLowPassCutoffHz");
		allPassed &= Expect(ApproxEqual(evaluator.ComputeLowPassCutoffHz(1.0f), 1000.0f), "AF-51: fully occluded cutoff is occludedLowPassCutoffHz");

		// 스무딩 점진적 상승 (벽 2개 -> targetOcclusion = 1.0)
		AudioOcclusionState state{};
		simulatedHits = 2;
		const vec3 listenerPos(0.0f, 1.7f, 0.0f);
		const vec3 sourcePos(10.0f, 1.7f, 0.0f);

		evaluator.Evaluate(listenerPos, sourcePos, state, 0.05f);
		const f32 occStep1 = state.currentOcclusion;
		const f32 cutoffStep1 = state.lowPassCutoffHz;
		allPassed &= Expect(occStep1 > 0.0f && occStep1 < 1.0f, "AF-51: exponential smoothing prevents instant jump on occlusion");
		allPassed &= Expect(cutoffStep1 < 22000.0f && cutoffStep1 > 1000.0f, "AF-51: low-pass cutoff smoothly decreases");

		for (int i = 0; i < 20; ++i)
		{
			evaluator.Evaluate(listenerPos, sourcePos, state, 0.05f);
		}
		allPassed &= Expect(state.currentOcclusion > 0.99f, "AF-51: smoothed occlusion converges to 1.0 over time");
		allPassed &= Expect(state.lowPassCutoffHz < 1200.0f, "AF-51: low-pass cutoff converges near occludedLowPassCutoffHz");
		allPassed &= Expect(state.volumeScale < 0.26f, "AF-51: volumeScale converges near minVolumeScale");

		// 장애물 해제(히트 없음) 시 비차폐 상태로 복귀
		simulatedHits = 0;
		evaluator.Evaluate(listenerPos, sourcePos, state, 0.05f);
		allPassed &= Expect(state.currentOcclusion < 0.99f && state.currentOcclusion > 0.0f, "AF-51: release smoothly decays occlusion");

		for (int i = 0; i < 30; ++i)
		{
			evaluator.Evaluate(listenerPos, sourcePos, state, 0.05f);
		}
		allPassed &= Expect(state.currentOcclusion < 0.01f, "AF-51: occlusion recovers to ~0.0 when ray has no hits");
		allPassed &= Expect(state.lowPassCutoffHz > 21700.0f, "AF-51: low-pass cutoff recovers near openLowPassCutoffHz");
		allPassed &= Expect(state.volumeScale > 0.99f, "AF-51: volumeScale recovers near 1.0");
	}

	// 3. AF-54 FootstepSurfaceMap: 표면 전환, 미등록 폴백, 중복 방지, Notify 필터링
	{
		FootstepSurfaceMap surfaceMap{};
		surfaceMap.SetMinIntervalSeconds(0.18f);

		AudioEventAsset grassEvent{};
		grassEvent.name = "Footstep_Grass";
		grassEvent.variations = {
			{ "Assets/Audio/step_grass_01.wav", 1.0f },
			{ "Assets/Audio/step_grass_02.wav", 1.0f }
		};
		grassEvent.avoidImmediateRepeat = true;

		AudioEventAsset stoneEvent{};
		stoneEvent.name = "Footstep_Stone";
		stoneEvent.variations = {
			{ "Assets/Audio/step_stone_01.wav", 1.0f },
			{ "Assets/Audio/step_stone_02.wav", 1.0f }
		};
		stoneEvent.avoidImmediateRepeat = true;

		FootstepSurfaceEntry grassEntry{};
		grassEntry.surfaceType = "Grass";
		grassEntry.audioEventPath = "Assets/Audio/Events/Footstep_Grass.json";
		grassEntry.audioEvent = grassEvent;
		grassEntry.vfxPath = "Assets/VFX/Dust_Grass.bamvfx";
		surfaceMap.RegisterSurface(grassEntry);

		FootstepSurfaceEntry stoneEntry{};
		stoneEntry.surfaceType = "Stone";
		stoneEntry.audioEventPath = "Assets/Audio/Events/Footstep_Stone.json";
		stoneEntry.audioEvent = stoneEvent;
		stoneEntry.vfxPath = "Assets/VFX/Spark_Stone.bamvfx";
		surfaceMap.RegisterSurface(stoneEntry);

		surfaceMap.RegisterSurface("Default", "Assets/Audio/Events/Footstep_Default.json", "Assets/VFX/Dust_Default.bamvfx");

		FootstepPlaybackState stepState{};

		// Notify 필터링 검증
		const FootstepTriggerResult ignoredNotify = surfaceMap.TryTriggerFootstep("Attack_Swing", "Grass", 1.0f, stepState, 42);
		allPassed &= Expect(!ignoredNotify.triggered, "AF-54: non-footstep AnimNotify is filtered out");

		// 표면 1: Grass
		const FootstepTriggerResult grassStep = surfaceMap.TryTriggerFootstep("Footstep_L", "Grass", 1.0f, stepState, 42);
		allPassed &= Expect(grassStep.triggered && !grassStep.usedFallback && grassStep.resolvedSurface == "Grass" &&
			grassStep.vfxPath == "Assets/VFX/Dust_Grass.bamvfx" && grassStep.resolvedAudio.valid,
			"AF-54: Footstep_L on Grass triggers Grass AudioEvent and VFX");

		// 중복 발소리 방지 (0.18초 이내)
		const FootstepTriggerResult duplicateStep = surfaceMap.TryTriggerFootstep("Footstep_R", "Stone", 1.10f, stepState, 42);
		allPassed &= Expect(!duplicateStep.triggered, "AF-54: duplicate footstep within minIntervalSeconds is blocked");

		// 표면 2로 전환: Stone (최소 간격 경과 후)
		const FootstepTriggerResult stoneStep = surfaceMap.TryTriggerFootstep("Footstep_R", "Stone", 1.25f, stepState, 42);
		allPassed &= Expect(stoneStep.triggered && !stoneStep.usedFallback && stoneStep.resolvedSurface == "Stone" &&
			stoneStep.vfxPath == "Assets/VFX/Spark_Stone.bamvfx" && stoneStep.resolvedAudio.valid &&
			stoneStep.resolvedAudio.clipPath.find("step_stone") != std::string::npos,
			"AF-54: switching surface to Stone triggers Stone AudioEvent and VFX");

		// 미등록 표면 -> Default 폴백
		const FootstepTriggerResult fallbackStep = surfaceMap.TryTriggerFootstep("Footstep_L", "UnknownLava", 1.50f, stepState, 42);
		allPassed &= Expect(fallbackStep.triggered && fallbackStep.usedFallback && fallbackStep.resolvedSurface == "Default" &&
			fallbackStep.audioEventPath == "Assets/Audio/Events/Footstep_Default.json",
			"AF-54: unregistered surface falls back to Default entry");

		// JSON 저장/로드 왕복 검증
		const std::filesystem::path mapPath = std::filesystem::temp_directory_path() / "FootstepSurfaceMapRoundTripTest.json";
		allPassed &= Expect(surfaceMap.SaveToFile(mapPath), "AF-54: FootstepSurfaceMap::SaveToFile succeeds");

		FootstepSurfaceMap loadedMap{};
		allPassed &= Expect(loadedMap.LoadFromFile(mapPath), "AF-54: FootstepSurfaceMap::LoadFromFile succeeds");
		std::error_code ec;
		std::filesystem::remove(mapPath, ec);

		allPassed &= Expect(loadedMap.GetSurfaceCount() == 3 && ApproxEqual(loadedMap.GetMinIntervalSeconds(), 0.18f) &&
			loadedMap.IsFootstepNotify("Footstep_L") && !loadedMap.IsFootstepNotify("Jump"),
			"AF-54: FootstepSurfaceMap JSON round-trip preserves surfaces, minInterval, and notify filters");
	}

	std::cout << "=== AudioFeature Check Finished: " << (allPassed ? "ALL PASSED" : "FAILED") << " ===" << '\n';
	return allPassed ? 0 : 1;
}
