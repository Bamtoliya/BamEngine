#pragma once

#include "Editor_Includes.h"
#include "AntiAliasingMode.h"
#include "DynamicResolution.h"
#include "TemporalUpscaling.h"
#include "RenderPassTypes.h"
#include "CameraBuffer.h"
#include "DeferredProfilePasses.h"
#include "DeferredSceneRenderer.h"

BEGIN(Engine)
class Scene;
class RHIPipeline;
class RenderPass;
END

BEGIN(Editor)

class ViewportDeferredPipeline
{
public:
	ViewportDeferredPipeline() = default;
	~ViewportDeferredPipeline();

	// 1. 초기화: 뷰포트 고유 접두사(예: L"SceneView_", L"GameView_")와 해상도로 RT 및 Pass 생성
	bool Initialize(const std::wstring& viewportPrefix, uint32 width, uint32 height, bool acceptSceneMeshes = true);
	[[nodiscard]] Engine::RenderPipelineProfileResult Initialize(const Engine::RenderPipelineProfile& profile,
		const std::wstring& viewportPrefix, uint32 width, uint32 height);
	void Free();

	// 2. 해상도 리사이즈: 뷰포트 패널 크기가 바뀔 때 RT 리사이즈 (ShadowDepth 제외)
	EResult Resize(uint32 width, uint32 height);

	// 3. 매 프레임 렌더링 제출 (뷰포트 Update에서 호출)
	void Submit(const CameraBuffer& cameraBuffer, Engine::Scene* targetScene = nullptr);

	// 이 뷰포트의 레이트레이싱 그림자 덮어쓰기. 프로젝트·그래픽 설정은 Submit에서 매번 조회한다.
	void SetRaytracedShadowMode(Engine::ERaytracedShadowMode mode) { m_RaytracedShadowMode = mode; }
	[[nodiscard]] Engine::ERaytracedShadowMode GetRaytracedShadowMode() const { return m_RaytracedShadowMode; }
	[[nodiscard]] bool IsRaytracedShadowActive() const { return m_SceneRenderer.IsRaytracedShadowActive(); }
	void SetRaytracedReflectionMode(Engine::ERaytracedShadowMode mode) { m_RaytracedReflectionMode = mode; }
	[[nodiscard]] Engine::ERaytracedShadowMode GetRaytracedReflectionMode() const { return m_RaytracedReflectionMode; }
	[[nodiscard]] bool IsRaytracedReflectionActive() const { return m_SceneRenderer.IsRaytracedReflectionActive(); }
	void SetAntiAliasingMode(Engine::EAntiAliasingMode mode) { m_AntiAliasingMode = mode; }
	[[nodiscard]] Engine::EAntiAliasingMode GetAntiAliasingMode() const { return m_AntiAliasingMode; }
	[[nodiscard]] bool UsesFXAA() const { return m_EffectiveAntiAliasingMode == Engine::EAntiAliasingMode::FXAA; }
	[[nodiscard]] bool IsTemporalAAActive() const { return m_SceneRenderer.IsTemporalAAActive(); }
	void SetUpscalingQuality(Engine::EUpscalingQuality quality);
	[[nodiscard]] Engine::EUpscalingQuality GetUpscalingQuality() const { return m_UpscalingQuality; }
	void SetUpscalingSharpness(float sharpness) { m_UpscalingSharpness = sharpness; }
	[[nodiscard]] float GetUpscalingSharpness() const { return m_UpscalingSharpness; }
	void SetUpscalerBackend(Engine::EUpscalerBackend backend) { m_SceneRenderer.SetUpscalerBackend(backend); }
	[[nodiscard]] Engine::EUpscalerBackend GetUpscalerBackend() const { return m_SceneRenderer.GetUpscalerBackend(); }
	[[nodiscard]] bool IsFSRActive() const { return m_SceneRenderer.IsFSRActive(); }
	void SetDynamicResolutionEnabled(bool enabled);
	[[nodiscard]] bool IsDynamicResolutionEnabled() const { return m_DynamicResolutionEnabled; }
	void SetDynamicResolutionTargetFPS(float fps) { m_DynamicResolution.SetTargetFPS(fps); }
	[[nodiscard]] float GetDynamicResolutionTargetFPS() const { return m_DynamicResolution.GetTargetFPS(); }
	[[nodiscard]] float GetDynamicResolutionScale() const { return m_DynamicResolution.GetCurrentScale(); }
	[[nodiscard]] uint32 GetDisplayWidth() const { return m_DisplayWidth > 0 ? m_DisplayWidth : m_Width; }
	[[nodiscard]] uint32 GetDisplayHeight() const { return m_DisplayHeight > 0 ? m_DisplayHeight : m_Height; }
	// 알파 반투명 메시를 정렬 없이 가중 평균으로 합성한다. 뷰포트 확인용이라 저장하지 않는다.
	void SetOrderIndependentTransparency(bool enabled) { m_OrderIndependentTransparency = enabled; }
	[[nodiscard]] bool IsOrderIndependentTransparency() const { return m_OrderIndependentTransparency; }
	[[nodiscard]] bool IsOrderIndependentTransparencyActive() const { return m_SceneRenderer.IsOrderIndependentTransparencyActive(); }
	// 화면 공간 서브서피스 산란. 뷰포트 확인용이라 저장하지 않는다(끄면 Subsurface 확산광이 번지지 않아 켬/끔 비교에 쓴다).
	void SetSubsurfaceScattering(bool enabled, float width) { m_SubsurfaceScattering = enabled; m_SubsurfaceWidth = width; }
	[[nodiscard]] bool IsSubsurfaceScattering() const { return m_SubsurfaceScattering; }
	[[nodiscard]] float GetSubsurfaceWidth() const { return m_SubsurfaceWidth; }
	[[nodiscard]] bool IsSubsurfaceScatteringActive() const { return m_SceneRenderer.IsSubsurfaceScatteringActive(); }
	[[nodiscard]] Engine::DeferredSceneRenderer::EAmbientSource GetAmbientSource() const { return m_SceneRenderer.GetAmbientSource(); }
	void SetProbeGIMode(Engine::ERaytracedShadowMode mode) { m_ProbeGIMode = mode; }
	[[nodiscard]] Engine::ERaytracedShadowMode GetProbeGIMode() const { return m_ProbeGIMode; }
	[[nodiscard]] bool IsProbeGIActive() const { return m_SceneRenderer.IsProbeGIActive(); }
	void SetProbeGIDebugView(bool enabled) { m_SceneRenderer.SetProbeGIDebugView(enabled); }
	[[nodiscard]] bool IsProbeGIDebugView() const { return m_SceneRenderer.IsProbeGIDebugView(); }
	[[nodiscard]] vec2 GetTemporalJitterNDC() const { return m_SceneRenderer.GetTemporalJitterNDC(); }
	void SetAmbientOcclusionMode(Engine::EAmbientOcclusionMode mode) { m_AmbientOcclusionMode = mode; }
	[[nodiscard]] Engine::EAmbientOcclusionMode GetAmbientOcclusionMode() const { return m_AmbientOcclusionMode; }
	[[nodiscard]] Engine::EAmbientOcclusionMode GetActiveAmbientOcclusion() const { return m_SceneRenderer.GetActiveAmbientOcclusion(); }

	// 4. 게터 (최종 조명 합성 완료 텍스처 및 주요 패스 정보)
	[[nodiscard]] const std::wstring& GetFinalColorRTName() const
	{
		return ((m_SceneRenderer.IsFSRActive() || m_SceneRenderer.HasUpscaledOutput()) && !m_SceneRenderer.GetFSROutputRTName().empty())
			? m_SceneRenderer.GetFSROutputRTName()
			: m_LightingColorName;
	}
	[[nodiscard]] const std::wstring& GetSceneColorCopyRTName() const { return m_SceneColorCopyName; }
	[[nodiscard]] const std::wstring& GetSceneDepthCopyRTName() const { return m_SceneDepthCopyName; }
	[[nodiscard]] const std::wstring& GetDepthRTName() const { return m_DepthName; }
	[[nodiscard]] const std::wstring& GetPickingRTName() const { return m_PickingName; }
	[[nodiscard]] const std::wstring& GetDiffuseRTName() const { return m_LightingInputs[0]; }
	[[nodiscard]] const std::wstring& GetNormalRTName() const { return m_LightingInputs[1]; }
	[[nodiscard]] const std::wstring& GetPBRRTName() const { return m_LightingInputs[2]; }
	[[nodiscard]] const std::wstring& GetEmissionRTName() const { return m_LightingInputs[3]; }
	[[nodiscard]] const std::wstring& GetPositionRTName() const { return m_LightingInputs[4]; }
	[[nodiscard]] const std::wstring& GetShadingDataRTName() const { return m_LightingInputs[5]; }
	[[nodiscard]] const std::wstring& GetLightingColorRTName() const { return m_LightingColorName; }
	// 피사계 심도처럼 반투명 깊이를 읽는 후처리가 켜져 있을 때 Submit 전에 켠다. 이름은 Submit 뒤에 읽고, 기록하지 않은 프레임은 비어 있다.
	void SetTranslucentDepthEnabled(bool enabled) { m_SceneRenderer.SetTranslucentDepthEnabled(enabled); }
	[[nodiscard]] const std::wstring& GetTranslucentDepthRTName() const { return m_SceneRenderer.GetTranslucentDepthRTName(); }
	[[nodiscard]] const std::wstring& GetShadowDepthRTName() const { return m_ShadowDepthName; }
	[[nodiscard]] const Engine::WaterViewBinding* GetWaterViewBinding() const { return m_SceneRenderer.GetWaterViewBinding(); }
	[[nodiscard]] const std::wstring& GetPointShadowDepthRTName() const { return m_PointShadowDepthName; }
	[[nodiscard]] const std::vector<std::wstring>& GetOwnedRTNames() const { return m_OwnedRTNames; }

	[[nodiscard]] Engine::RenderPassID GetShadowPassID() const { return m_ShadowPassID; }
	[[nodiscard]] Engine::RenderPassID GetPointShadowPassID() const { return m_PointShadowPassID; }
	[[nodiscard]] Engine::RenderPassID GetGeometryPassID() const { return m_GeometryPassID; }
	[[nodiscard]] Engine::RenderPassID GetLightingPassID() const { return m_LightingPassID; }
	[[nodiscard]] Engine::RenderPassID GetForwardPassID() const { return m_ForwardPassID; }
	[[nodiscard]] Engine::RenderPassID GetForwardTransparentPassID() const { return m_ForwardTransparentPassID; }
	[[nodiscard]] Engine::RenderPassID GetDistortionWritePassID() const { return m_SceneRenderer.GetDistortionWritePassID(); }

	[[nodiscard]] uint32 GetWidth() const { return m_Width; }
	[[nodiscard]] uint32 GetHeight() const { return m_Height; }
	[[nodiscard]] bool UsesScenePostProcess() const { return m_ProfilePasses.UsesScenePostProcess(); }

	// 배경 클리어 색상 오버라이드 (VFX 에디터 배경 모드 전환용)
	void SetClearColor(const Engine::vec4& color)
	{
		if (auto* pass = Engine::RenderPassManager::Get().GetRenderPassByID(m_LightingPassID))
			pass->SetOverrideClearColor(color);
	}

private:
	void CreateRenderTargets(uint32 width, uint32 height);
	void RegisterRenderPasses();

private:
	std::wstring m_Prefix;
	uint32 m_Width = 0;
	uint32 m_Height = 0;
	uint32 m_DisplayWidth = 0;
	uint32 m_DisplayHeight = 0;
	Engine::EUpscalingQuality m_UpscalingQuality = Engine::EUpscalingQuality::Native;
	float m_UpscalingSharpness = 0.5f;
	bool m_DynamicResolutionEnabled = false;
	Engine::DynamicResolutionController m_DynamicResolution;
	bool m_AcceptSceneMeshes = true;
	Engine::ERaytracedShadowMode m_RaytracedShadowMode = Engine::ERaytracedShadowMode::Inherit;
	Engine::ERaytracedShadowMode m_RaytracedReflectionMode = Engine::ERaytracedShadowMode::Inherit;
	Engine::EAntiAliasingMode m_AntiAliasingMode = Engine::EAntiAliasingMode::Inherit;
	Engine::EAntiAliasingMode m_EffectiveAntiAliasingMode = Engine::EAntiAliasingMode::Off;
	bool m_OrderIndependentTransparency = false;
	bool m_SubsurfaceScattering = true;
	float m_SubsurfaceWidth = 0.02f;
	Engine::EAmbientOcclusionMode m_AmbientOcclusionMode = Engine::EAmbientOcclusionMode::Inherit;
	Engine::ERaytracedShadowMode m_ProbeGIMode = Engine::ERaytracedShadowMode::Inherit;

	// 타깃 목록은 기존 구성에서는 고정 슬롯 순서, 프로필 구성에서는 생성 순서를 따른다.
	std::vector<std::wstring> m_OwnedRTNames;
	Engine::DeferredProfilePasses m_ProfilePasses;
	std::array<std::wstring, 7> m_LightingInputs;
	std::wstring m_ShadowDepthName;
	std::wstring m_PointShadowDepthName;
	std::wstring m_DepthName;
	std::wstring m_PickingName;
	std::wstring m_LightingColorName;
	std::wstring m_SssDiffuseName; // 조명 패스의 두 번째 대상(Subsurface 확산광)
	std::wstring m_SceneColorCopyName;
	std::wstring m_SceneDepthCopyName;
	std::wstring m_SceneColorMipsName; // 흐린 굴절(G9) 피라미드, 예전 경로 전용(프로필 경로는 DeferredProfilePasses가 만든다)

	// 렌더패스 ID
	Engine::RenderPassID m_ShadowPassID = Engine::INVALID_PASS_ID;
	Engine::RenderPassID m_PointShadowPassID = Engine::INVALID_PASS_ID;
	Engine::RenderPassID m_GeometryPassID = Engine::INVALID_PASS_ID;
	Engine::RenderPassID m_LightingPassID = Engine::INVALID_PASS_ID;
	Engine::RenderPassID m_ForwardPassID = Engine::INVALID_PASS_ID;
	Engine::RenderPassID m_ForwardTransparentPassID = Engine::INVALID_PASS_ID;

	Engine::DeferredSceneRenderer m_SceneRenderer;
};

END
