#pragma once

#include "ImGuiInterface.h"
#include <entt/entity/entity.hpp>

namespace Engine { class Scene; }

BEGIN(Editor)

class CameraManagerPanel final : public IImGui
{
public:
	CameraManagerPanel();
	void Draw() override;
	void OnBeforeSceneUnload() override;
	EPanelMenuCategory GetPanelMenuCategory() const override { return EPanelMenuCategory::SceneEditing; }

private:
	void DrawSceneCameras(Engine::Scene& scene);

	Engine::Scene* m_SelectedScene = nullptr;
	entt::entity m_SelectedCamera = entt::null;
};

END
