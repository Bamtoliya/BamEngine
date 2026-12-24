#pragma once

#include "System.h"
#include "ScreenEffectTypes.h"
#include <cstdint>
#include <string>
#include <vector>

BEGIN(Engine)

class Scene;

// 씬 단위 풀스크린 화면 이펙트(Screen-Space VFX) 런타임 오케스트레이터.
// 상태는 전역 싱글턴이 아니라 각 Scene의 entt::registry::ctx()에 격리 저장된다.
class ENGINE_API ScreenEffectSystem : public ISystem
{
private:
	ScreenEffectSystem() = default;
	virtual ~ScreenEffectSystem() = default;
	EResult Initialize(void* arg = nullptr);

public:
	static ScreenEffectSystem* Create(void* arg = nullptr);
	virtual void Free() override;

public:
	virtual void OnUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;
	virtual uint8 GetExecutionPhases() const override { return static_cast<uint8>(ESystemPhase::All); }

public:
	// ── 게임플레이 API (Scene 격리) ──
	// 일회성 화면 이펙트 재생(피격 비네트, 패링 집중선, 충격파 방사형 블러 등). 반환된 핸들로 조기 정지 가능.
	static uint64 PlayOneShot(Scene& scene, const ScreenEffectPlayDesc& desc);
	static bool StopOneShot(Scene& scene, uint64 handle);

	// 지속형 상태 채널 갱신(대시/낙하 속도에 비례한 바람 속도선, 저체력 경고 등).
	static void SetChannel(Scene& scene, const std::string& channelKey, const ScreenEffectChannelDesc& desc);
	// 채널 목표 강도를 0으로 낮추고 페이드아웃 완료 시 자동 제거한다. fadeOutTime <= 0이면 즉시 제거.
	static void ClearChannel(Scene& scene, const std::string& channelKey, f32 fadeOutTime = 0.25f);

	// 씬의 모든 런타임 화면 이펙트(One-Shot, Channel, 트랙 기여분)를 즉시 초기화한다.
	static void ClearScene(Scene& scene);

	// ── CompositeVFXSystem / 독립 프리뷰 씬 연동 ──
	static void ClearTrackEffects(Scene& scene);
	static void SubmitTrackEffect(Scene& scene, const ScreenEffectDrawItem& item, bool useWorldAttenuation = false,
		const vec3& worldOrigin = vec3(0.0f), f32 attenuationRadius = 0.0f);
	static void SimulateSceneScreenEffects(Scene* scene, f32 dt);

	// ── RenderDomainHooks 소비자 (PostProcessPipeline) ──
	static bool HasActiveScreenEffects(const Scene& scene);
	static void CollectScreenEffects(const Scene& scene, const vec3& cameraPosition, std::vector<ScreenEffectDrawItem>& outItems);
};

END
