#pragma once

#include "Types.h"
#include <entt/entity/entity.hpp>

namespace Engine
{
    // 범용 GPU MLS-MPM 점탄성 연속체(젤리·슬라임·점액·비뉴턴 유체) 런타임 볼륨 컴포넌트
    struct MpmViscoelasticComponent
    {
        bool IsEnabled = true;
        bool RequestReset = true;

        uint32 ParticleCount = 8192u;
        f32 SpawnRadius = 0.50f;
        vec3 SpawnCenterWorld{ 0.0f, 1.5f, 0.0f };
        f32 GridCellSize = 0.075f; // 64^3 이동 격자 -> 4.8m 활성 시뮬레이션 창

        // 점탄성·비뉴턴 연속체 물성 (Default / Bouncy / Sticky / Dense 등 프리셋 직결)
        f32 YoungsModulus = 28000.0f;       // Pa (rho=1000 기준, 1m 구 자중 ~9.8kPa -> ~22% 자연 처짐)
        f32 PoissonsRatio = 0.36f;          // 0.1..0.46
        f32 PlasticityRelaxation = 3.8f;    // Maxwell 이완율 (0=순수 탄성 고무, 높을수록 끈적하게 변형 유지)
        f32 ShearThickening = 0.0f;         // 비뉴턴 전단 농화 계수 (Dense/Oobleck: 강충격 시 강성 급증)
        f32 Viscosity = 0.10f;              // Kirchhoff 동점성
        f32 SurfaceTension = 7.5f;          // 격자 질량 구배 기반 표면 장력
        f32 Friction = 0.45f;               // 장애물 접선 마찰
        f32 Restitution = 0.12f;            // 장애물 법선 반발 (Bouncy: 0.72)
        f32 Adhesion = 2.0f;                // 장애물 표면 점착력 (Sticky/Ctrl: 벽·천장·90° 모서리 밀착)
        f32 GravityScale = 1.0f;

        // 직접 물리 제어 입력 (조작 코어에서 GPU MPM 연속체에 직접 가속·임펄스·분열·합체 주입)
        // HybridCoreFollow=true이면 SpawnCenterWorld를 레거시 코어 목표 위치로, ControlAccelWorld를 목표 속도로 추종
        bool HybridCoreFollow = false;
        vec3 ControlAccelWorld{ 0.0f };
        vec3 PendingImpulseWorld{ 0.0f };
        vec3 SplitAxisWorld{ 1.0f, 0.0f, 0.0f };
        f32 SplitStrength = 0.0f;
        f32 MergeAttraction = 0.0f;
        entt::entity IgnoreObstacleEntity = entt::null;

        // 듀얼 셰이더 비교 파라미터 (0 = 실사 유리·젤리 굴절/분산, 1 = 스타일라이즈드 반투명 젤)
        uint32 ShadingMode = 0u;
        vec3 BaseColor{ 0.14f, 0.92f, 0.56f };
        vec3 DeepColor{ 0.02f, 0.34f, 0.24f };
        f32 RefractiveIndex = 1.38f;
        f32 Dispersion = 0.032f;
        f32 Glossiness = 0.96f;
        f32 ParticleRenderRadius = 0.068f;

        // GPU -> CPU 비동기 리드백 텔레메트리 (카메라 추적·접촉 법선·점액 트레일 연동용)
        vec3 LiveCenterOfMass{ 0.0f };
        vec3 LiveVelocity{ 0.0f };
        vec3 LiveContactNormal{ 0.0f, 1.0f, 0.0f };
        bool HasLiveContact = false;
        bool HasValidTelemetry = false;
    };
}
