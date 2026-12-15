#pragma once

#include "DeferredProfilePasses.h"
#include "AntiAliasingMode.h"
#include "DeferredSceneRenderer.h"
#include "ScenePostProcessSettings.h"

namespace Client
{
    class ClientRenderPipeline
    {
    public:
        Engine::EResult Initialize(const std::string& profileUri, Engine::uint32 width, Engine::uint32 height);
        Engine::EResult Resize(Engine::uint32 width, Engine::uint32 height);
        // depthOfField: 메인 카메라가 피사계 심도 초점 값을 덮어쓸 때만 값이 있다.
        void Submit(const CameraBuffer& camera, Engine::Scene& scene, Engine::f32 dt, bool pixelPerfect,
            const std::optional<Engine::DepthOfFieldSettings>& depthOfField = std::nullopt);
        void Free();
        // 프로젝트 설정의 레이트레이싱 그림자 모드. Client에는 그래픽·뷰포트 덮어쓰기가 없다.
        void SetRaytracedShadowMode(Engine::ERaytracedShadowMode mode)
        {
            m_SceneRenderer.SetRaytracedShadowOverrides({ mode });
        }
        void SetRaytracedReflectionMode(Engine::ERaytracedShadowMode mode)
        {
            m_SceneRenderer.SetRaytracedReflectionOverrides({ mode });
        }
        void SetAntiAliasingMode(Engine::EAntiAliasingMode mode)
        {
            m_AntiAliasingMode = Engine::ResolveAntiAliasingMode(mode);
            m_SceneRenderer.SetTemporalAAEnabled(m_AntiAliasingMode == Engine::EAntiAliasingMode::TAA);
        }
        void SetAmbientOcclusionMode(Engine::EAmbientOcclusionMode mode)
        {
            m_SceneRenderer.SetAmbientOcclusionOverrides({ mode });
        }
        void SetProbeGIMode(Engine::ERaytracedShadowMode mode)
        {
            m_SceneRenderer.SetProbeGIOverrides({ mode });
        }
        // 순서 무관 투명. Client에는 프로젝트 설정 항목이 아직 없어 게임 코드가 직접 켠다.
        void SetOrderIndependentTransparency(bool enabled)
        {
            m_SceneRenderer.SetOrderIndependentTransparency(enabled);
        }
        // 화면 공간 서브서피스 산란. 기본은 켬(폭 0.02m)이다. Client에는 프로젝트 설정 항목이 아직 없어 게임 코드가 직접 바꾼다.
        void SetSubsurfaceScattering(bool enabled, float width)
        {
            m_SceneRenderer.SetSubsurfaceScattering(enabled, width);
        }
        bool UsesDeferredProfile() const { return m_PresentPass != Engine::INVALID_PASS_ID; }
        const std::wstring& GetLastColorTargetName() const { return m_LastColorTarget; }

    private:
        Engine::DeferredProfilePasses m_Passes;
        Engine::DeferredSceneRenderer m_SceneRenderer;
        Engine::PostProcessPipeline m_PostProcess;
        Engine::ScenePostProcessSettings m_SceneSettings;
        Engine::RHIPipeline* m_PresentPipeline = nullptr;
        Engine::RenderPassID m_ForwardPass = Engine::INVALID_PASS_ID;
        Engine::RenderPassID m_UIPass = Engine::INVALID_PASS_ID;
        Engine::RenderPassID m_PresentPass = Engine::INVALID_PASS_ID;
        Engine::EAntiAliasingMode m_AntiAliasingMode = Engine::EAntiAliasingMode::Off;
        bool m_IntegerUpscale = false;
        bool m_PointUpscale = false;
        Engine::uint32 m_OutputWidth = 0;
        Engine::uint32 m_OutputHeight = 0;
        std::wstring m_LastColorTarget;
    };
}
