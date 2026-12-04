#pragma once

#include "TemporalUpscaling.h"
#include <cstdint>
#include <memory>

namespace Engine
{
    class ENGINE_API FSRUpscaler final : public IUpscaler
    {
    public:
        FSRUpscaler();
        ~FSRUpscaler() override;
        FSRUpscaler(const FSRUpscaler&) = delete;
        FSRUpscaler& operator=(const FSRUpscaler&) = delete;

        [[nodiscard]] EUpscalerBackend GetBackend() const noexcept override { return EUpscalerBackend::FSR; }
        bool Initialize(RHI& rhi, std::uint32_t maxDisplayWidth, std::uint32_t maxDisplayHeight) override;
        bool Dispatch(RHI& rhi, const UpscalerDispatchDesc& desc) override;
        void Reset() override;
        void Shutdown() override;

        [[nodiscard]] static bool IsSdkCompiledIn() noexcept;

    private:
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
        bool m_Initialized = false;
        bool m_PendingReset = true;
    };
}
