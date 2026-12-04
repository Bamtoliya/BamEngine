#pragma once

struct CameraBuffer;

namespace Engine
{
	class RenderPass;
	class Scene;
	struct SceneEnvironment;

	void SubmitSceneRain(const Scene& scene, const SceneEnvironment& environment, const CameraBuffer& camera, const RenderPass& pass);
}
