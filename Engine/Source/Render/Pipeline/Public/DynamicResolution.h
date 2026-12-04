#pragma once

#include <algorithm>
#include <cstdint>

namespace Engine
{
    struct DynamicResolutionConfig
    {
        float TargetFrameTimeMs = 16.67f;  // 60 FPS default
        float MinScale = 0.50f;
        float MaxScale = 1.00f;
        float ScaleStep = 0.05f;
        float UpperThresholdRatio = 0.95f; // Scale down when GPU > 95% of budget
        float LowerThresholdRatio = 0.75f; // Scale up when GPU < 75% of budget
        std::uint32_t CooldownFrames = 15u;
        float EmaAlpha = 0.15f;
    };

    class DynamicResolutionController
    {
    public:
        explicit DynamicResolutionController(DynamicResolutionConfig config = {}) noexcept
            : m_Config(config)
            , m_CurrentScale(config.MaxScale)
        {
        }

        void SetConfig(const DynamicResolutionConfig& config) noexcept
        {
            m_Config = config;
            m_CurrentScale = std::clamp(m_CurrentScale, m_Config.MinScale, m_Config.MaxScale);
        }

        void SetTargetFPS(float targetFPS) noexcept
        {
            const float clampedFps = std::clamp(targetFPS, 30.0f, 240.0f);
            m_Config.TargetFrameTimeMs = 1000.0f / clampedFps;
        }

        [[nodiscard]] float GetTargetFPS() const noexcept
        {
            return (m_Config.TargetFrameTimeMs > 0.0f) ? (1000.0f / m_Config.TargetFrameTimeMs) : 60.0f;
        }

        void Reset() noexcept
        {
            m_CurrentScale = m_Config.MaxScale;
            m_SmoothedGpuMs = 0.0f;
            m_HasSample = false;
            m_FramesSinceChange = 0u;
        }

        // Returns true when CurrentScale changed and caller should resize internal render targets.
        bool Update(float gpuTimeMs) noexcept
        {
            if (gpuTimeMs <= 0.0f)
                return false;

            if (!m_HasSample)
            {
                m_SmoothedGpuMs = gpuTimeMs;
                m_HasSample = true;
            }
            else
            {
                m_SmoothedGpuMs += m_Config.EmaAlpha * (gpuTimeMs - m_SmoothedGpuMs);
            }

            ++m_FramesSinceChange;
            if (m_FramesSinceChange < m_Config.CooldownFrames)
                return false;

            const float upperLimit = m_Config.TargetFrameTimeMs * m_Config.UpperThresholdRatio;
            const float lowerLimit = m_Config.TargetFrameTimeMs * m_Config.LowerThresholdRatio;
            const float prevScale = m_CurrentScale;

            if (m_SmoothedGpuMs > upperLimit && m_CurrentScale > m_Config.MinScale)
            {
                m_CurrentScale = std::max(m_Config.MinScale, m_CurrentScale - m_Config.ScaleStep);
            }
            else if (m_SmoothedGpuMs < lowerLimit && m_CurrentScale < m_Config.MaxScale)
            {
                m_CurrentScale = std::min(m_Config.MaxScale, m_CurrentScale + m_Config.ScaleStep);
            }

            if (std::abs(m_CurrentScale - prevScale) > 1e-4f)
            {
                m_FramesSinceChange = 0u;
                return true;
            }
            return false;
        }

        [[nodiscard]] float GetCurrentScale() const noexcept { return m_CurrentScale; }
        [[nodiscard]] float GetSmoothedGpuMs() const noexcept { return m_SmoothedGpuMs; }
        [[nodiscard]] const DynamicResolutionConfig& GetConfig() const noexcept { return m_Config; }

    private:
        DynamicResolutionConfig m_Config{};
        float m_CurrentScale = 1.0f;
        float m_SmoothedGpuMs = 0.0f;
        bool m_HasSample = false;
        std::uint32_t m_FramesSinceChange = 0u;
    };
}
