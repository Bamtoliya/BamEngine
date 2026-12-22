#pragma once

#include "AvatarEditorViewModel.h"
#include "Editor_Includes.h"

namespace Engine
{
    struct AvatarControllerComponent;
}

BEGIN(Editor)

// Dedicated 3D/2D Avatar Authoring & Preview panel backed by pure C++ AvatarEditorViewModel.
class AvatarEditorPanel
{
public:
    AvatarEditorPanel() = default;

    void Update(float dt);
    void Draw(Engine::AvatarControllerComponent* targetController = nullptr);

    AvatarEditorViewModel& GetViewModel() { return m_ViewModel; }
    const AvatarEditorViewModel& GetViewModel() const { return m_ViewModel; }

private:
    void DrawTrackingTab(Engine::AvatarControllerComponent* controller);
    void DrawMappingTab(Engine::AvatarControllerComponent* controller);
    void DrawPhysicsTab(Engine::AvatarControllerComponent* controller);
    void DrawPresetsTab();
    void DrawBroadcastTab();

private:
    AvatarEditorViewModel m_ViewModel;
    char m_MappingFilterBuf[128] = "";
};

END
