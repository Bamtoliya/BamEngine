#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Editor::Profiler
{
	struct PassSpan
	{
		std::string name;
		std::string lane;
		float startMs = 0.0f;
		float durationMs = 0.0f;
		bool isGpu = false;
		std::uint32_t depth = 0;
	};

	struct FrameSample
	{
		std::uint64_t frameIndex = 0;
		float deltaMs = 0.0f;
		float totalCpuMs = 0.0f;
		float totalGpuMs = 0.0f;
		std::uint64_t drawCalls = 0;
		bool isSpike = false;
		std::vector<PassSpan> spans;
	};

	struct FrameStats
	{
		float meanMs = 0.0f;
		float p95Ms = 0.0f;
		float maxMs = 0.0f;
		std::size_t spikeCount = 0;
		std::size_t sampleCount = 0;
	};

	struct TimelineViewState
	{
		float offsetMs = 0.0f;
		float pixelsPerMs = 28.0f;
		float minPixelsPerMs = 4.0f;
		float maxPixelsPerMs = 240.0f;

		void Reset()
		{
			offsetMs = 0.0f;
			pixelsPerMs = 28.0f;
		}

		void ZoomAt(float factor, float pivotMs)
		{
			if (!std::isfinite(factor) || factor <= 0.0f) return;
			const float oldScale = std::clamp(pixelsPerMs, minPixelsPerMs, maxPixelsPerMs);
			const float newScale = std::clamp(oldScale * factor, minPixelsPerMs, maxPixelsPerMs);
			const float pivotScreenX = (pivotMs - offsetMs) * oldScale;
			pixelsPerMs = newScale;
			offsetMs = std::max(0.0f, pivotMs - pivotScreenX / newScale);
		}

		void PanByPixels(float dx)
		{
			if (!std::isfinite(dx) || pixelsPerMs <= 0.0f) return;
			offsetMs = std::max(0.0f, offsetMs - dx / pixelsPerMs);
		}
	};

	class ProfilerRingBuffer
	{
	public:
		explicit ProfilerRingBuffer(std::size_t capacity = 240)
			: m_Capacity(std::max<std::size_t>(1, capacity))
		{
			m_Frames.reserve(m_Capacity);
		}

		void SetSpikeThresholdMs(float thresholdMs)
		{
			m_SpikeThresholdMs = (std::isfinite(thresholdMs) && thresholdMs > 0.1f) ? thresholdMs : 16.67f;
		}
		[[nodiscard]] float GetSpikeThresholdMs() const { return m_SpikeThresholdMs; }

		void PushFrame(FrameSample sample)
		{
			const float effectiveMs = std::max({ sample.deltaMs, sample.totalCpuMs, sample.totalGpuMs });
			sample.isSpike = effectiveMs > m_SpikeThresholdMs;

			if (sample.isSpike)
			{
				m_Spikes.push_back(sample);
				constexpr std::size_t kMaxSpikes = 64;
				if (m_Spikes.size() > kMaxSpikes) m_Spikes.erase(m_Spikes.begin());
			}

			if (m_Frames.size() < m_Capacity)
			{
				m_Frames.push_back(std::move(sample));
			}
			else
			{
				m_Frames[m_WriteIndex] = std::move(sample);
			}
			m_WriteIndex = (m_WriteIndex + 1) % m_Capacity;
			++m_TotalPushed;
		}

		void Clear()
		{
			m_Frames.clear();
			m_Spikes.clear();
			m_WriteIndex = 0;
			m_TotalPushed = 0;
		}

		[[nodiscard]] std::size_t Size() const { return m_Frames.size(); }
		[[nodiscard]] std::size_t Capacity() const { return m_Capacity; }
		[[nodiscard]] std::uint64_t TotalPushed() const { return m_TotalPushed; }

		// Returns frame in chronological order: index 0 is oldest, Size()-1 is newest.
		[[nodiscard]] const FrameSample* GetOrderedFrame(std::size_t orderedIndex) const
		{
			if (orderedIndex >= m_Frames.size()) return nullptr;
			if (m_Frames.size() < m_Capacity) return &m_Frames[orderedIndex];
			const std::size_t physical = (m_WriteIndex + orderedIndex) % m_Capacity;
			return &m_Frames[physical];
		}

		[[nodiscard]] const FrameSample* GetLatestFrame() const
		{
			return m_Frames.empty() ? nullptr : GetOrderedFrame(m_Frames.size() - 1);
		}

		[[nodiscard]] const std::vector<FrameSample>& GetSpikes() const { return m_Spikes; }

		[[nodiscard]] FrameStats ComputeStats() const
		{
			FrameStats stats{};
			stats.sampleCount = m_Frames.size();
			if (m_Frames.empty()) return stats;

			std::vector<float> durations;
			durations.reserve(m_Frames.size());
			double sum = 0.0;
			for (const auto& f : m_Frames)
			{
				const float d = std::max({ f.deltaMs, f.totalCpuMs, f.totalGpuMs });
				durations.push_back(d);
				sum += static_cast<double>(d);
				if (f.isSpike) ++stats.spikeCount;
			}
			std::sort(durations.begin(), durations.end());
			stats.meanMs = static_cast<float>(sum / static_cast<double>(durations.size()));
			const std::size_t p95Idx = std::min(durations.size() - 1,
				static_cast<std::size_t>(static_cast<double>(durations.size()) * 0.95));
			stats.p95Ms = durations[p95Idx];
			stats.maxMs = durations.back();
			return stats;
		}

	private:
		std::size_t m_Capacity = 240;
		float m_SpikeThresholdMs = 33.33f;
		std::vector<FrameSample> m_Frames;
		std::vector<FrameSample> m_Spikes;
		std::size_t m_WriteIndex = 0;
		std::uint64_t m_TotalPushed = 0;
	};
}
