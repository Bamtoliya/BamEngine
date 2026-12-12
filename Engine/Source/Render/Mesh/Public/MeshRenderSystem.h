#pragma once

#include "System.h"
#include "RenderTypes.h"
#include "StreamingDemand.h"
#include <unordered_map>

BEGIN(Engine)
class RenderPass;
class Shader;

class ENGINE_API MeshRenderSystem : public ISystem
{
private:
	struct PassTarget
	{
		RenderPass* pass = nullptr;
		RenderPassID viewID = INVALID_PASS_ID;
		vec3 cameraPos = vec3(0.0f);
		float projY = 1.0f;
		bool hasLODCamera = false;
		size_t viewIndex = SIZE_MAX; // views의 인덱스. 뷰에 속하지 않는 패스는 SIZE_MAX
		// 같은 뷰에 순서 무관 투명 패스가 있으면 true. 이 뷰의 일반 반투명 패스는 알파 반투명 메시를 그 패스에 넘긴다.
		bool viewHasOrderIndependent = false;
	};

private:
	MeshRenderSystem() {}
	virtual ~MeshRenderSystem() = default;
	EResult Initialize(void* arg = nullptr);
public:
	static MeshRenderSystem* Create(void* arg = nullptr);
	virtual void Free() override;
public:
	virtual void OnSubmit(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;

private:
	std::vector<PassTarget> m_ScratchTargets;
	std::vector<RenderPassID> m_ScratchViews;
	std::vector<StreamingView> m_ScratchStreamingViews;
	std::vector<int32> m_ScratchViewLODs;
	std::unordered_map<const Shader*, bool> m_ScratchPlainUVShaders;
};
END