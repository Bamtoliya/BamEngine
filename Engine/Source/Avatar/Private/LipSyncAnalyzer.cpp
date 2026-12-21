#include "LipSyncAnalyzer.h"

#include <algorithm>
#include <cmath>

namespace Engine::Avatar
{
	namespace
	{
		f32 ApplyBlend(f32 existing, f32 incoming, ELipSyncBlendMode mode)
		{
			switch (mode)
			{
			case ELipSyncBlendMode::Override: return std::clamp(incoming, 0.0f, 1.0f);
			case ELipSyncBlendMode::Additive: return std::clamp(existing + incoming, 0.0f, 1.0f);
			case ELipSyncBlendMode::Max:
			default: return std::clamp(std::max(existing, incoming), 0.0f, 1.0f);
			}
		}
	}

	LipSyncAnalyzer::LipSyncAnalyzer(LipSyncConfig config)
		: m_Config(config)
	{
	}

	void LipSyncAnalyzer::Reset()
	{
		m_Current = {};
	}

	f32 LipSyncAnalyzer::SmoothValue(f32 current, f32 target, f32 dt) const
	{
		if (!std::isfinite(dt) || dt <= 0.0f) return target;
		const f32 speed = (target > current) ? std::max(m_Config.attackSpeed, 0.1f) : std::max(m_Config.releaseSpeed, 0.1f);
		const f32 alpha = std::clamp(1.0f - std::exp(-speed * dt), 0.0f, 1.0f);
		const f32 v = current + (target - current) * alpha;
		return (std::abs(v) < 1.0e-4f) ? 0.0f : std::clamp(v, 0.0f, 1.0f);
	}

	LipSyncResult LipSyncAnalyzer::ProcessPcmSamples(std::span<const f32> interleavedSamples, uint32 sampleRate, uint32 channels, f32 dt)
	{
		const uint32 ch = std::max(channels, 1u);
		const std::size_t frameCount = interleavedSamples.size() / ch;
		if (frameCount == 0u || sampleRate == 0u)
		{
			m_Current.rms = 0.0f;
			m_Current.jawOpen = SmoothValue(m_Current.jawOpen, 0.0f, dt);
			m_Current.aa = SmoothValue(m_Current.aa, 0.0f, dt);
			m_Current.ih = SmoothValue(m_Current.ih, 0.0f, dt);
			m_Current.ou = SmoothValue(m_Current.ou, 0.0f, dt);
			m_Current.ee = SmoothValue(m_Current.ee, 0.0f, dt);
			m_Current.oh = SmoothValue(m_Current.oh, 0.0f, dt);
			return m_Current;
		}

		double sumSq = 0.0;
		uint32 zeroCrossings = 0u;
		f32 prevSample = 0.0f;
		f32 lowPass = 0.0f;
		double lowEnergy = 0.0;
		double highEnergy = 0.0;
		const f32 lpAlpha = std::clamp(2.0f * 3.14159265f * 700.0f / static_cast<f32>(sampleRate), 0.01f, 0.9f);

		for (std::size_t f = 0; f < frameCount; ++f)
		{
			f32 s = 0.0f;
			for (uint32 c = 0; c < ch; ++c)
			{
				const f32 v = interleavedSamples[f * ch + c];
				if (std::isfinite(v)) s += v;
			}
			s /= static_cast<f32>(ch);

			sumSq += static_cast<double>(s) * static_cast<double>(s);
			if (f > 0u && ((prevSample >= 0.0f && s < 0.0f) || (prevSample < 0.0f && s >= 0.0f)))
				++zeroCrossings;
			prevSample = s;

			lowPass += lpAlpha * (s - lowPass);
			const f32 highPass = s - lowPass;
			lowEnergy += static_cast<double>(lowPass) * static_cast<double>(lowPass);
			highEnergy += static_cast<double>(highPass) * static_cast<double>(highPass);
		}

		const f32 rms = static_cast<f32>(std::sqrt(sumSq / static_cast<double>(frameCount)));
		m_Current.rms = rms;

		f32 targetJaw = 0.0f;
		f32 targetAa = 0.0f, targetIh = 0.0f, targetOu = 0.0f, targetEe = 0.0f, targetOh = 0.0f;

		if (rms > m_Config.noiseGateRms)
		{
			const f32 denom = std::max(m_Config.maxRms - m_Config.noiseGateRms, 1.0e-4f);
			targetJaw = std::clamp(((rms - m_Config.noiseGateRms) / denom) * m_Config.gain, 0.0f, 1.0f);

			// 경량 스펙트럼 기울기(저주파 vs 고주파 에너지 비율) + 영교차율 기반 5모음 추정
			const f32 totalBand = static_cast<f32>(lowEnergy + highEnergy) + 1.0e-9f;
			const f32 highRatio = static_cast<f32>(highEnergy) / totalBand;
			const f32 zcrHz = (static_cast<f32>(zeroCrossings) * static_cast<f32>(sampleRate)) /
				(2.0f * static_cast<f32>(std::max<std::size_t>(frameCount, 1u)));

			if (zcrHz < 450.0f && highRatio < 0.25f)
			{
				targetOu = targetJaw * 0.85f;
				targetOh = targetJaw * 0.45f;
			}
			else if (zcrHz < 950.0f)
			{
				targetAa = targetJaw * 0.90f;
				targetOh = targetJaw * 0.35f;
			}
			else if (zcrHz < 1700.0f)
			{
				targetEe = targetJaw * 0.80f;
				targetAa = targetJaw * 0.30f;
			}
			else
			{
				targetIh = targetJaw * 0.85f;
				targetEe = targetJaw * 0.35f;
			}
		}

		m_Current.jawOpen = SmoothValue(m_Current.jawOpen, targetJaw, dt);
		m_Current.aa = SmoothValue(m_Current.aa, targetAa, dt);
		m_Current.ih = SmoothValue(m_Current.ih, targetIh, dt);
		m_Current.ou = SmoothValue(m_Current.ou, targetOu, dt);
		m_Current.ee = SmoothValue(m_Current.ee, targetEe, dt);
		m_Current.oh = SmoothValue(m_Current.oh, targetOh, dt);
		return m_Current;
	}

	void LipSyncAnalyzer::ApplyToBlendshapes(std::unordered_map<std::string, f32>& inOutBlendshapes, ELipSyncBlendMode mode) const
	{
		auto applyOne = [&](const char* key, f32 val)
		{
			const f32 existing = inOutBlendshapes.contains(key) ? inOutBlendshapes[key] : 0.0f;
			inOutBlendshapes[key] = ApplyBlend(existing, val, mode);
		};
		applyOne("jawOpen", m_Current.jawOpen);
		applyOne("aa", m_Current.aa);
		applyOne("ih", m_Current.ih);
		applyOne("ou", m_Current.ou);
		applyOne("ee", m_Current.ee);
		applyOne("oh", m_Current.oh);
	}
}
