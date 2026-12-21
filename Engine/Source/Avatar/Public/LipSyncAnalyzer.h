#pragma once

#include "Engine_API.h"
#include "Types.h"

#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>

namespace Engine::Avatar
{
	// 립싱크 출력과 기존 얼굴 추적 표정 간의 합성 정책 (16절 D).
	enum class ELipSyncBlendMode : uint8
	{
		Max = 0,  // 추적 표정과 립싱크 중 더 큰 개구값 채택 (기본 권장)
		Override, // 립싱크가 입 관련 블렌드쉐이프를 덮어씀
		Additive  // 합산 후 [0, 1] 클램프
	};

	struct ENGINE_API LipSyncConfig
	{
		f32 noiseGateRms = 0.015f;     // 이 RMS 미만은 무음 처리
		f32 maxRms = 0.25f;            // jawOpen=1.0 기준 RMS
		f32 attackSpeed = 28.0f;       // 발화 시작 반응 속도 (1/s)
		f32 releaseSpeed = 12.0f;      // 발화 종료 감쇠 속도 (1/s)
		f32 gain = 1.0f;
	};

	struct ENGINE_API LipSyncResult
	{
		f32 rms = 0.0f;
		f32 jawOpen = 0.0f;
		// VRM 1.0 표준 5모음 비젬 (aa, ih, ou, ee, oh)
		f32 aa = 0.0f;
		f32 ih = 0.0f;
		f32 ou = 0.0f;
		f32 ee = 0.0f;
		f32 oh = 0.0f;
	};

	// AF-59 Lip Sync: 오디오 PCM 버퍼에서 실시간 음량 Envelope(jawOpen) 및 5모음 Viseme을 추출한다.
	class ENGINE_API LipSyncAnalyzer
	{
	public:
		explicit LipSyncAnalyzer(LipSyncConfig config = {});

		void SetConfig(const LipSyncConfig& config) { m_Config = config; }
		[[nodiscard]] const LipSyncConfig& GetConfig() const { return m_Config; }

		void Reset();

		// float32 PCM([-1, 1]) 샘플(모노 또는 인터리브 다채널)을 분석해 스무딩된 입모양 가중치를 갱신한다.
		LipSyncResult ProcessPcmSamples(std::span<const f32> interleavedSamples, uint32 sampleRate, uint32 channels, f32 dt);

		[[nodiscard]] const LipSyncResult& GetCurrent() const { return m_Current; }

		// ARKit("jawOpen") 및 VRM("aa"/"ih"/"ou"/"ee"/"oh") 표정 가중치 맵에 합성 규칙에 따라 반영한다.
		void ApplyToBlendshapes(std::unordered_map<std::string, f32>& inOutBlendshapes, ELipSyncBlendMode mode = ELipSyncBlendMode::Max) const;

	private:
		f32 SmoothValue(f32 current, f32 target, f32 dt) const;

	private:
		LipSyncConfig m_Config{};
		LipSyncResult m_Current{};
	};
}
