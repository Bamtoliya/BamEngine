#pragma once

#include "System.h"
#include "ActionTimelineAsset.h"
#include "AnimatorComponent.h"
#include <algorithm>
#include <string>
#include <vector>

BEGIN(Engine)

class ParticleEffect;
struct ParticleEffectComponent;

// Finite, one-shot effect shared by runtime playback and the timeline preview.
ENGINE_API entt::entity SpawnActionTimelineParticle(Scene& scene, const ResourceHandle<ParticleEffect>& effect,
	const vec3& position, const quat& rotation, const std::wstring& name);
ENGINE_API bool IsActionTimelineParticleFinished(const ParticleEffectComponent& particle);

// 레이어 노티파이를 Animator에 적용한다. 같은 이름 레이어가 없으면 만들고, 노티파이에 지정된 클립·마스크·반복 여부를 반영한 뒤 처음부터 재생한다.
// clip이 비어 있고 레이어에도 클립이 없으면 재생하지 않고 false를 돌려준다. 런타임 타임라인과 에디터 미리보기가 같이 쓴다.
ENGINE_API bool StartAnimatorLayerNotify(AnimatorComponent& animator, const AnimNotifyData& notify, const ResourceHandle<Animation>& clip);

// 지속형(Duration > 0) 레이어 노티파이의 끝 처리 시각: 페이드 아웃이 있으면 그만큼 앞서 시작해 Duration 끝에서 가중치가 0이 된다.
inline float AnimatorLayerNotifyReleaseTime(const AnimNotifyData& notify)
{
	return notify.TriggerTime + notify.Duration - std::clamp(notify.LayerFadeOut, 0.0f, notify.Duration);
}
// 끝 처리: 페이드 아웃이 있으면 서서히 줄이며 멈추고, 없으면 바로 멈춘다.
inline void ReleaseAnimatorLayerNotify(AnimatorComponent& animator, const AnimNotifyData& notify)
{
	if (notify.LayerFadeOut > 0.0f) animator.FadeLayer(notify.LayerName, 0.0f, std::min(notify.LayerFadeOut, notify.Duration), true);
	else animator.StopLayer(notify.LayerName);
}

class ENGINE_API ActionTimelineSystem : public ISystem
{
private:
	ActionTimelineSystem() = default;
	virtual ~ActionTimelineSystem() = default;
	EResult Initialize(void* arg = nullptr) { return EResult::Success; }

public:
	using HitboxWindowHandlerFn = void(*)(entt::registry&, entt::entity, bool active, bool includeChildren);
	static void SetHitboxWindowHandler(HitboxWindowHandlerFn fn);

	static ActionTimelineSystem* Create(void* arg = nullptr);
	static void PrepareSceneResources(const Scene& scene);
#if BAM_EDITOR
	static void PreviewSocketAttachments(Scene& scene);
#else
	static inline void PreviewSocketAttachments(Scene&) {}
#endif
	virtual void Free() override {}
	virtual void OnUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;
	virtual uint8 GetExecutionPhases() const override { return static_cast<uint8>(ESystemPhase::Gameplay); }
};

END
