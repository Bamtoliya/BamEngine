#pragma once

#include "Engine_API.h"
#include "Types.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace Engine
{
	class RHITexture;
}

namespace Engine::Avatar
{
	enum class EBroadcastBackend : uint8
	{
		WindowCapture = 0, // OBS 창/게임 캡처 + 선택적 투명 배경
		Spout2DX12         // Windows Spout2 DX12 공유 텍스처 (선택적 BAMENGINE_ENABLE_SPOUT2=ON)
	};

	struct ENGINE_API BroadcastOutputDesc
	{
		EBroadcastBackend backend = EBroadcastBackend::WindowCapture;
		std::string senderName = "BamEngineAvatar";
		uint32 width = 1280u;
		uint32 height = 720u;
		bool transparentAlpha = true;
	};

	struct ENGINE_API BroadcastOutputStats
	{
		bool active = false;
		uint64 framesSubmitted = 0u;
		uint64 framesDropped = 0u;
		f64 lastTimestampSeconds = 0.0;
		uint32 width = 0u;
		uint32 height = 0u;
	};

	// 16절 F 방송·영상 출력 추상 경계 (OBS 창 캡처 / Spout2 공유 텍스처).
	class ENGINE_API IBroadcastOutput
	{
	public:
		virtual ~IBroadcastOutput() = default;

		virtual bool Initialize(const BroadcastOutputDesc& desc, std::string& outError) = 0;
		virtual bool SubmitFrame(RHITexture* sourceTexture, uint64 frameIndex, f64 timestampSeconds) = 0;
		virtual void Shutdown() = 0;

		[[nodiscard]] virtual std::string_view GetBackendName() const = 0;
		[[nodiscard]] virtual BroadcastOutputStats GetStats() const = 0;
	};

	// 기본 OBS 창/투명 배경 캡처용 경량 출력기 (외부 SDK 의존성 0).
	class ENGINE_API WindowBroadcastOutput final : public IBroadcastOutput
	{
	public:
		virtual bool Initialize(const BroadcastOutputDesc& desc, std::string& outError) override;
		virtual bool SubmitFrame(RHITexture* sourceTexture, uint64 frameIndex, f64 timestampSeconds) override;
		virtual void Shutdown() override;

		[[nodiscard]] virtual std::string_view GetBackendName() const override { return "WindowCapture"; }
		[[nodiscard]] virtual BroadcastOutputStats GetStats() const override { return m_Stats; }

	private:
		BroadcastOutputDesc m_Desc{};
		BroadcastOutputStats m_Stats{};
	};

	// 선택적 Windows Spout2 DX12 공유 텍스처 출력기 (BAMENGINE_ENABLE_SPOUT2=ON 시 활성화).
	class ENGINE_API Spout2BroadcastOutput final : public IBroadcastOutput
	{
	public:
		Spout2BroadcastOutput();
		virtual ~Spout2BroadcastOutput() override;

		Spout2BroadcastOutput(const Spout2BroadcastOutput&) = delete;
		Spout2BroadcastOutput& operator=(const Spout2BroadcastOutput&) = delete;

		static bool IsBackendAvailable();

		virtual bool Initialize(const BroadcastOutputDesc& desc, std::string& outError) override;
		virtual bool SubmitFrame(RHITexture* sourceTexture, uint64 frameIndex, f64 timestampSeconds) override;
		virtual void Shutdown() override;

		[[nodiscard]] virtual std::string_view GetBackendName() const override { return "Spout2DX12"; }
		[[nodiscard]] virtual BroadcastOutputStats GetStats() const override { return m_Stats; }

	private:
		BroadcastOutputDesc m_Desc{};
		BroadcastOutputStats m_Stats{};
	};

	ENGINE_API std::unique_ptr<IBroadcastOutput> CreateBroadcastOutput(const BroadcastOutputDesc& desc, std::string& outError);
}
