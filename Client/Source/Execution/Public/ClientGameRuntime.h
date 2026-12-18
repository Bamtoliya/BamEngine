#pragma once

#include "ClientRenderPipeline.h"
#include "ClientStartupStage.h"
#include "AssetIdResolver.h"
#include "Config.h"
#include "ConfigManager.h"
#include "ProjectContentMounts.h"
#include "RuntimeUIInput.h"

#include <filesystem>
#include <functional>

namespace Engine
{
    class Runtime;
    class Scene;
    struct RendererDesc;
}

namespace Client
{
    class ClientGameRuntime final
    {
    public:
        ClientGameRuntime() = default;
        ClientGameRuntime(const ClientGameRuntime&) = delete;
        ClientGameRuntime& operator=(const ClientGameRuntime&) = delete;
        ~ClientGameRuntime();

        Engine::EResult LoadProject(const std::filesystem::path& projectRoot);
        Engine::EResult Initialize(const Engine::RendererDesc& rendererDesc,
            const std::function<void()>& loadModules, const std::function<void(ClientStartupStage)>& onStageChanged);
        Engine::EResult RunFrame(Engine::uint32 width, Engine::uint32 height, glm::vec2 logicalSize,
            bool inputFocused, bool pointerInWindow);
        void Free();

        const Engine::ProjectSettings& GetProjectSettings() const { return m_ProjectSettings; }
        const ClientRenderPipeline& GetRenderPipeline() const { return m_RenderPipeline; }
        void SetStartupSceneOverride(std::string scenePathOrUri) { m_StartupSceneOverride = std::move(scenePathOrUri); }
        const std::string& GetStartupSceneOverride() const { return m_StartupSceneOverride; }
        std::filesystem::path GetRuntimeSettingsPath() const;
        Engine::ConfigSaveResult SaveRuntimeSettings() const;

        bool HasFocusedTextInput() const { return m_RuntimeUIInput.HasFocusedTextInput(); }
        bool ForwardTextInput(std::string_view utf8Text) { return m_RuntimeUIInput.ForwardTextInput(utf8Text); }
        bool ForwardImeComposition(std::string_view composition, bool commit = false) { return m_RuntimeUIInput.ForwardImeComposition(composition, commit); }
        bool TryGetFocusedTextInputNormalizedRect(glm::vec4& outRect) const { return m_RuntimeUIInput.TryGetFocusedTextInputNormalizedRect(outRect); }
        void SetUIClipboardCallbacks(std::function<std::string()> getText, std::function<void(std::string_view)> setText)
        {
            m_RuntimeUIInput.SetClipboardCallbacks(std::move(getText), std::move(setText));
        }

    private:
        Engine::EResult LoadProjectSettings();
        Engine::EResult InitializeSystems();
        Engine::EResult LoadStartupScene();
        void TryMountPackages();
        void TryLoadAssetIdManifest();
        void TryLoadAudioMixerSettings();
        void SubmitRenderPipeline(Engine::f32 dt, Engine::uint32 width, Engine::uint32 height);
        bool ValidateStartupGraphs();

        Engine::Runtime* m_Runtime = nullptr;
        std::filesystem::path m_ProjectRoot;
        std::string m_StartupSceneOverride;
        Engine::ProjectSettings m_ProjectSettings;
        Engine::ProjectContentMounts m_ProjectMounts;
        Engine::ManifestAssetIdResolver m_AssetIdResolver;
        ClientRenderPipeline m_RenderPipeline;
        Engine::RuntimeUIInput m_RuntimeUIInput;
        const Engine::Scene* m_GameplayCameraScene = nullptr;
        glm::mat4 m_GameplayInverseViewProjection{ 1.0f };
        bool m_ProjectLoaded = false;
        bool m_OwnsStartupReflection = false;
        bool m_OwnsStartupRuntimeSettings = false;
    };
}
