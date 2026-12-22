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
		Spout2DX12         // Windows Spout2 DX12 -> D3D11On12 공유 텍스처 (BAMENGINE_ENABLE_SPOUT2=ON)
	};

	struct ENGINE_API BroadcastOutputDesc
	{
		EBroadcastBackend backend = EBroadcastBackend::WindowCapture;
		std::string senderName = "BamEngineAvatar";
		uint32 width = 1280u;
		uint32 height = 720u;
		bool transparentAlpha = true;

		// 선택적 네이티브 DX12 핸들 주입 (비워두면 실행 중인 Renderer::Get().GetRHI()에서 자동 획득).
		// 헤드리스 CTest 및 독립 도구에서 전체 엔진 창 없이 Spout2 DX12 공유 텍스처 송출을 검증할 때 사용한다.
		void* nativeD3D12Device = nullptr;
		void* nativeD3D12CommandQueue = nullptr;
	};

	struct ENGINE_API BroadcastOutputStats
	{
		bool active = false;
		uint64 framesSubmitted = 0u;
		uint64 framesDropped = 0u;
		f64 lastTimestampSeconds = 0.0;
		uint32 width = 0u;
		uint32 height = 0u;
		uint32 dxgiFormat = 0u;
		uint32 sharedHandleValue = 0u;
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

	// Windows Spout2 DX12 공유 텍스처 출력기 (D3D11On12 래핑 + Spout 2.007 호환 DXGI 공유 핸들 & 공유 메모리 IPC).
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

		// 네이티브 ID3D12Resource* 직접 송출 (resourceState는 D3D12_RESOURCE_STATES 값, 기본 0 = COMMON).
		bool SubmitNativeD3D12Resource(void* d3d12Resource, uint32 resourceState, uint64 frameIndex, f64 timestampSeconds);

		[[nodiscard]] void* GetSharedTextureHandle() const;
		[[nodiscard]] virtual std::string_view GetBackendName() const override { return "Spout2DX12"; }
		[[nodiscard]] virtual BroadcastOutputStats GetStats() const override { return m_Stats; }

	private:
		struct Impl;
		std::unique_ptr<Impl> m_Impl;
		BroadcastOutputDesc m_Desc{};
		BroadcastOutputStats m_Stats{};
	};

	ENGINE_API std::unique_ptr<IBroadcastOutput> CreateBroadcastOutput(const BroadcastOutputDesc& desc, std::string& outError);
}
