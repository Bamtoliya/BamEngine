#pragma once

#include "System.h"
#include "SpriteBatcher.h"
#include "ResourceHandle.h"
#include <deque>

struct ViewportCameraInfo;

BEGIN(Engine)
class ENGINE_API SpriteRenderSystem : public ISystem
{
private:
	SpriteRenderSystem() {}
	virtual ~SpriteRenderSystem() = default;
	EResult Initialize(void* arg = nullptr);
public:
	static SpriteRenderSystem* Create(void* arg = nullptr);
	virtual void Free() override;
public:
	virtual void OnSubmit(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt) override;

	SpriteBatcher& GetBatcher() { return m_Batcher; }
	const SpriteBatcher& GetBatcher() const { return m_Batcher; }

private:
	// WorldTextComponent를 월드 쿼드로 제출한다(글자 비트맵은 컴포넌트가 들고 있다가 바뀔 때만 다시 만든다).
	void SubmitWorldText(const vector<Scene*>& activeScenes, const vector<ViewportCameraInfo>& targets);

	SpriteBatcher m_Batcher;
	uint64 m_Frame = 0;
	std::deque<std::pair<uint64, ResourceHandle<class Texture>>> m_RetiredTexts;
};
END
