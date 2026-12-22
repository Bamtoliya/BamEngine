#pragma once

#include "Avatar2DDeformer.h"
#include "AvatarEditorViewModel.h"
#include "ImGuiInterface.h"

#include <string>

namespace Engine
{
    struct Avatar2DComponent;
    struct AvatarControllerComponent;
}

BEGIN(Editor)

// Dedicated 3D/2D Avatar Authoring & Preview panel backed by pure C++ AvatarEditorViewModel.
class AvatarEditorPanel final : public IImGui
{
    friend struct AvatarBridgeAccess;
public:
    AvatarEditorPanel();

    void Update(f32 dt) override;
    void Draw() override;
    EPanelMenuCategory GetPanelMenuCategory() const override { return EPanelMenuCategory::GraphAnimation; }

    void DrawContents(Engine::AvatarControllerComponent* targetController, Engine::Avatar2DComponent* targetAvatar2D = nullptr);

    AvatarEditorViewModel& GetViewModel() { return m_ViewModel; }
    const AvatarEditorViewModel& GetViewModel() const { return m_ViewModel; }

private:
    void DrawTrackingTab(Engine::AvatarControllerComponent* controller);
    void DrawMappingTab(Engine::AvatarControllerComponent* controller);
    void DrawPhysicsTab(Engine::AvatarControllerComponent* controller);
    void DrawPresetsTab(Engine::AvatarControllerComponent* controller);
    void DrawAvatar2DTab(Engine::Avatar2DComponent* avatar2D);
    void DrawBroadcastTab();

    bool LoadAvatar2DAssetFromPath(const std::string& assetPath);
    bool SaveAvatar2DAsset();

private:
    AvatarEditorViewModel m_ViewModel;
    char m_MappingFilterBuf[128] = "";

    // 2D 아바타 파츠·클리핑 마스크 편집 버퍼
    std::string m_LoadedAvatar2DPath;
    Engine::Avatar::Avatar2DModelAsset m_Avatar2DAsset{};
    bool m_Avatar2DAssetLoaded = false;
    bool m_Avatar2DDirty = false;
    std::string m_Avatar2DStatus;
};

END
