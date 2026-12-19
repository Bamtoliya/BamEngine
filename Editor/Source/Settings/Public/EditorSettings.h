#pragma once

#include <reflection/Annotations.h>

#include <cstdint>
#include <string>
#include <map>
#include <cmath>
#include <array>
#include <vector>

namespace Editor
{
    struct EditorApplicationState
    {
        bool HasWindow = false;
        bool HasWindowSize = false;
        std::int32_t WindowWidth = 0;
        std::int32_t WindowHeight = 0;
        bool WindowMinimized = false;
        bool WindowMaximized = false;
        bool WindowFullscreen = false;

        bool HasTargetFPS = false;
        std::uint32_t TargetFPS = 0;
    };

    STRUCT()
    struct EditorPreferences
    {
        static constexpr std::uint32_t CurrentSchemaVersion = 1;
        static constexpr float MinUIScale = 0.5f;
        static constexpr float MaxUIScale = 3.0f;
        static constexpr std::int32_t MaxTargetFPS = 1000;
        PROPERTY()
        std::uint32_t SchemaVersion = CurrentSchemaVersion;
        PROPERTY(META("Optional", true))
        std::string Language = "Korean";
        // "" = 호스트 기본값, "dx12" | "vulkan" | "sdlgpu"
        PROPERTY(META("Optional", true))
        std::string PreferredRHI;
        // 0 = 프로젝트 Workspace 마지막 창 크기 사용, >0 = 시작 창 너비/높이 지정
        PROPERTY(META("Optional", true))
        std::int32_t StartupWindowWidth = 0;
        PROPERTY(META("Optional", true))
        std::int32_t StartupWindowHeight = 0;
        // 0 = 프로젝트 Workspace 따름, 1 = 창 모드, 2 = 최대화, 3 = 전체화면
        PROPERTY(META("Optional", true))
        std::int32_t StartupWindowMode = 0;
        PROPERTY(META("Optional", true))
        float UIScale = 1.0f;
        PROPERTY(META("Optional", true))
            std::int32_t TargetFPS = 0;
        PROPERTY(META("Optional", true))
            bool VSync = true;
        // 0 프로젝트 설정 따름, 1 켜기, 2 끄기 (Engine::ERaytracedShadowMode)
        PROPERTY(META("Optional", true))
            std::int32_t RaytracedShadowMode = 0;
        // 0 프로젝트 설정 따름, 1 켜기, 2 끄기 (Engine::ERaytracedShadowMode)
        PROPERTY(META("Optional", true))
            std::int32_t RaytracedReflectionMode = 0;
        // 기존 저장 키. 0 상위 설정 따름, 1 TAA, 2 끄기, 3 FXAA.
        PROPERTY(META("Optional", true))
            std::int32_t TemporalAAMode = 0;
        // 0 프로젝트 설정 따름, 1 끄기, 2 화면 공간, 3 레이트레이싱 (Engine::EAmbientOcclusionMode)
        PROPERTY(META("Optional", true))
            std::int32_t AmbientOcclusionMode = 0;
        // 0 프로젝트 설정 따름, 1 켜기, 2 끄기 (Engine::ERaytracedShadowMode)
        PROPERTY(META("Optional", true))
            std::int32_t ProbeGIMode = 0;
        // Geometry 패스 GPU 컬링 + 간접 드로우 (기본 꺼짐)
        PROPERTY(META("Optional", true))
            bool GpuDrivenGeometry = false;
        PROPERTY(META("Optional", true))
            std::string CustomFontPath;
        PROPERTY(META("Optional", true))
            float FontSize = 18.0f;
        PROPERTY(META("Optional", true))
            std::string DxcExecutablePath; // 복구
        PROPERTY(META("Optional", true))
            std::string PythonExecutablePath; // 복구
        PROPERTY(META("Optional", true))
            std::string Theme = "Dark";
        PROPERTY(META("Optional", true))
            bool AutoSaveEnabled = true;
        PROPERTY(META("Optional", true))
            std::int32_t AutoSaveIntervalMinutes = 5;
        PROPERTY(META("Optional", true))
            bool EnableAIBridge = false;
        PROPERTY(META("Optional", true))
            float CameraSpeed = 100.0f;
        PROPERTY(META("Optional", true))
            float CameraFOV = 60.0f;
        PROPERTY(META("Optional", true))
            float CameraNearPlane = 0.1f;
        PROPERTY(META("Optional", true))
            float CameraFarPlane = 1000.0f;
        PROPERTY(META("Optional", true))
            float GizmoSnapTranslation = 1.0f;
        PROPERTY(META("Optional", true))
            float GizmoSnapRotation = 15.0f;
        PROPERTY(META("Optional", true))
            float GizmoSnapScale = 0.1f;
        static constexpr float MaxPreviewLightIntensity = 10.0f;
        PROPERTY(META("Optional", true))
            std::array<float, 3> PreviewLightIntensity{ 3.0f, 1.2f, 1.5f };
        // 프리뷰·썸네일 스튜디오 하늘의 환경광(IBLIntensity) 배율. 조명 세기와 함께 두 화면이 공유한다.
        static constexpr float MaxPreviewAmbientIntensity = 4.0f;
        PROPERTY(META("Optional", true))
            float PreviewAmbientIntensity = 1.0f;
        static constexpr float MinCameraNearPlane = 0.001f;
        static constexpr float MaxCameraFarPlane = 1000000.0f;
        static constexpr float MinCameraClipRange = 0.01f;
        [[nodiscard]] static bool IsValidClipPlanes(float nearPlane, float farPlane)
        {
            return std::isfinite(nearPlane) && std::isfinite(farPlane) && nearPlane >= MinCameraNearPlane &&
                farPlane <= MaxCameraFarPlane && farPlane - nearPlane >= MinCameraClipRange;
        }
        [[nodiscard]] bool HasValidValues() const
        {
            for (const float intensity : PreviewLightIntensity)
            {
                if (!std::isfinite(intensity) || intensity < 0.0f || intensity > MaxPreviewLightIntensity)
                    return false;
            }
            if (!std::isfinite(PreviewAmbientIntensity) || PreviewAmbientIntensity < 0.0f ||
                PreviewAmbientIntensity > MaxPreviewAmbientIntensity)
                return false;
            const bool validPreferredRhi =
                PreferredRHI.empty() || PreferredRHI == "dx12" || PreferredRHI == "vulkan" || PreferredRHI == "sdlgpu";
            const bool validStartupWindowSize =
                (StartupWindowWidth == 0 && StartupWindowHeight == 0) ||
                (StartupWindowWidth >= 320 && StartupWindowWidth <= 16384 &&
                 StartupWindowHeight >= 240 && StartupWindowHeight <= 16384);
            const bool validStartupWindowMode = StartupWindowMode >= 0 && StartupWindowMode <= 3;
            return SchemaVersion == CurrentSchemaVersion && (Language == "English" || Language == "Korean") &&
                validPreferredRhi && validStartupWindowSize && validStartupWindowMode &&
                std::isfinite(UIScale) && UIScale >= MinUIScale && UIScale <= MaxUIScale &&
                TargetFPS >= 0 && TargetFPS <= MaxTargetFPS &&
                (Theme.empty() || Theme == "Dark" || Theme == "Light" || Theme == "Classic" || Theme == "Custom") &&
                (AutoSaveIntervalMinutes <= 0 || (AutoSaveIntervalMinutes >= 1 && AutoSaveIntervalMinutes <= 60)) &&
                (!std::isfinite(FontSize) || (FontSize >= 10.0f && FontSize <= 48.0f)) &&
                (!std::isfinite(CameraSpeed) || CameraSpeed > 0.0f) &&
                (!std::isfinite(CameraFOV) || (CameraFOV >= 10.0f && CameraFOV <= 140.0f)) &&
                IsValidClipPlanes(CameraNearPlane, CameraFarPlane) &&
                (!std::isfinite(GizmoSnapTranslation) || GizmoSnapTranslation > 0.0f) &&
                (!std::isfinite(GizmoSnapRotation) || GizmoSnapRotation > 0.0f) &&
                (!std::isfinite(GizmoSnapScale) || GizmoSnapScale > 0.0f);
        }
    };

    STRUCT()
    struct ViewportWorkspace
    {
        PROPERTY(META("Optional", true))
        std::int32_t ResolutionMode = 0;

        PROPERTY(META("Optional", true))
        std::int32_t AspectRatioMode = 0;

        PROPERTY(META("Optional", true))
        std::int32_t PresetWidth = 1920;

        PROPERTY(META("Optional", true))
        std::int32_t PresetHeight = 1080;

        PROPERTY(META("Optional", true))
        std::int32_t CustomWidth = 1920;

        PROPERTY(META("Optional", true))
        std::int32_t CustomHeight = 1080;

        PROPERTY(META("Optional", true))
        bool HasCamera = false;

        PROPERTY(META("Optional", true))
        std::array<float, 3> CameraPosition{};

        PROPERTY(META("Optional", true))
        std::array<float, 3> CameraRotation{};

        PROPERTY(META("Optional", true))
        bool Perspective = true;

        PROPERTY(META("Optional", true))
        float FOV = 60.0f;

        PROPERTY(META("Optional", true))
        float OrthographicSize = 720.0f;

        PROPERTY(META("Optional", true))
        float CameraSpeed = 100.0f;

        PROPERTY(META("Optional", true))
        float NearPlane = 0.1f;

        PROPERTY(META("Optional", true))
        float FarPlane = 1000.0f;

        PROPERTY(META("Optional", true))
        std::map<std::wstring, bool> RenderPassStates;

        // 0 그래픽 설정 따름, 1 켜기, 2 끄기 (Engine::ERaytracedShadowMode)
        PROPERTY(META("Optional", true))
        std::int32_t RaytracedShadowMode = 0;

        // 0 그래픽 설정 따름, 1 켜기, 2 끄기 (Engine::ERaytracedShadowMode)
        PROPERTY(META("Optional", true))
        std::int32_t RaytracedReflectionMode = 0;

        // 기존 저장 키. 0 상위 설정 따름, 1 TAA, 2 끄기, 3 FXAA.
        PROPERTY(META("Optional", true))
        std::int32_t TemporalAAMode = 0;

        // 0 그래픽 설정 따름, 1 끄기, 2 화면 공간, 3 레이트레이싱 (Engine::EAmbientOcclusionMode)
        PROPERTY(META("Optional", true))
        std::int32_t AmbientOcclusionMode = 0;
        // 0 그래픽 설정 따름, 1 켜기, 2 끄기 (Engine::ERaytracedShadowMode)
        PROPERTY(META("Optional", true))
        std::int32_t ProbeGIMode = 0;
    };

    STRUCT()
    struct BuildProfileWorkspace
    {
        PROPERTY(META("Optional", true))
        std::string StartupScene;

        PROPERTY(META("Optional", true))
        std::string OutputDirectory;

        PROPERTY(META("Optional", true))
        std::string PackageDirectoryName;

        PROPERTY(META("Optional", true))
        std::string ProgramName;

        PROPERTY(META("Optional", true))
        std::vector<std::string> AdditionalScenes;

        PROPERTY(META("Optional", true))
        std::vector<std::string> AdditionalAssets;

        PROPERTY(META("Optional", true))
        std::string BuildPlatform = "windows-x64";

        PROPERTY(META("Optional", true))
        bool ShippingBuild = false;
    };

    STRUCT()
    struct EditorWorkspace
    {
        static constexpr std::uint32_t CurrentSchemaVersion = 1;

        PROPERTY()
        std::uint32_t SchemaVersion = CurrentSchemaVersion;

        PROPERTY(META("Optional", true))
        std::int32_t WindowWidth = 1280;

        PROPERTY(META("Optional", true))
        std::int32_t WindowHeight = 720;

        PROPERTY(META("Optional", true))
        bool WindowMaximized = false;

        PROPERTY(META("Optional", true))
        bool WindowFullscreen = false;

        PROPERTY(META("Optional", true))
        std::string LastScenePath;

        [[nodiscard]] static constexpr bool HasValidWindowSize(std::int32_t width, std::int32_t height)
        {
            return width >= 320 && width <= 16384 && height >= 240 && height <= 16384;
        }

        [[nodiscard]] bool HasValidWindowSize() const
        {
            return HasValidWindowSize(WindowWidth, WindowHeight);
        }

        PROPERTY(META("Optional", true))
        std::map<std::wstring, bool> PanelOpenStates;

        PROPERTY(META("Optional", true))
        bool DisplaySettingsOpen = false;

        PROPERTY(META("Optional", true))
        std::string ImGuiLayout;

        PROPERTY(META("Optional", true))
        std::string ContentBrowserDirectory;

        PROPERTY(META("Optional", true))
        float ContentBrowserThumbnailSize = 64.0f;

        // 추가 콘텐츠 브라우저(Content Browser 2~)의 패널 이름별 현재 폴더(프로젝트 루트 기준 상대 경로)
        PROPERTY(META("Optional", true))
        std::map<std::wstring, std::string> ContentBrowserDirectories;

        PROPERTY(META("Optional", true))
        std::map<std::wstring, ViewportWorkspace> ViewportStates;

        // EditorWorkspace 내부
        PROPERTY(META("Optional", true))
        BuildProfileWorkspace BuildProfile;

        // 패널별 스플리터 분할 위치 영속화 맵 (순수 std::string 키 사용)
        PROPERTY(META("Optional", true))
        std::map<std::string, float> SplitterStates;
        void SetSplitter(const std::string& key, float value)
        {
            SplitterStates[key] = value;
        }
        [[nodiscard]] float GetSplitter(const std::string& key, float defaultValue) const
        {
            const auto it = SplitterStates.find(key);
            return (it != SplitterStates.end()) ? it->second : defaultValue;
        }
    };

    struct EditorWindowRequest
    {
        std::int32_t Width = 1280;
        std::int32_t Height = 720;
        bool Fullscreen = false;
        bool Maximized = false;

        [[nodiscard]] bool HasValidValues() const
        {
            return Fullscreen || EditorWorkspace::HasValidWindowSize(Width, Height);
        }
    };
}
