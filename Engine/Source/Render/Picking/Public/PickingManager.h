#pragma once

#include "Engine_Includes.h"
#include "Base.h"
#include "Structs.h"
#include <optional>

BEGIN(Engine)
struct PickingSubobject
{
	class Entity* entity = nullptr;
	uint32 index = 0;
	uint64 revision = 0;
	entt::id_type source = 0;
};

class ENGINE_API PickingManager final : public Base
{
	DECLARE_SINGLETON(PickingManager)
#pragma region Constructor&Destructor
private:
	PickingManager() {}
	virtual ~PickingManager() = default;
	EResult Initialize(void* arg = nullptr);
public:
	virtual void Free() override;
#pragma endregion

public:
	uint32 RegisterPickingEntity(class Scene* scene, entt::entity entity, entt::id_type source = 0);
	template<typename T>
	uint32 RegisterPickingEntity(class Scene* scene, entt::entity entity)
	{
		return RegisterPickingEntity(scene, entity, entt::type_hash<T>::value());
	}
	// 반환된 ID는 [시작, 시작 + count) 구간이다. revision의 유효성은 해당 데이터를 소유한 측에서 확인한다.
	uint32 RegisterPickingSubobjects(class Scene* scene, entt::entity entity, entt::id_type source, uint32 count, uint64 revision);
	class Entity* ResolvePickingEntity(uint32 pickingId) const;
	std::optional<PickingSubobject> ResolvePickingSubobject(uint32 pickingId) const;
	void BeginFrame();
	void EndFrame(bool frameSucceeded);
	void MarkPickingPass(RenderPassID passID) { m_PickingPasses.insert(passID); }
	void ClearState();
	bool HasPickingPass(RenderPassID passID) const { return m_CompletedPickingPasses.contains(passID); }
	uint64 GetPickingFrameSerial() const { return m_PickingFrameSerial; }
	uint64 GetCompletedPickingFrameSerial() const { return m_CompletedPickingFrameSerial; }
	static bool TryGetViewportUV(const vec2& mouse, const vec2& origin, const vec2& size, vec2& outUV);
	static bool TryBuildRay(const mat4& inverseViewProjection, const vec2& uv, Ray& outRay, f32* outMaxDistance = nullptr);
	class Entity* PickEntityByRay(const Ray& ray, f32 maxDistance, HitResult* outHitResult = nullptr, bool testTriangles = true) const;
private:
	struct PickingTarget
	{
		class Scene* scene = nullptr;
		entt::entity entity = entt::null;
		uint64 persistentId = 0;
		entt::id_type source = 0;
		uint32 firstId = 0;
		uint32 count = 1;
		uint64 revision = 0;
		bool subobjects = false;
	};
	const PickingTarget* FindCompletedTarget(uint32 pickingId) const;
	class Entity* ResolveTarget(const PickingTarget& target) const;
	void ClearPickingTargets(vector<PickingTarget>& targets);
private:
	vector<PickingTarget> m_PickingTargets;
	vector<PickingTarget> m_CompletedPickingTargets;
	unordered_map<class Scene*, unordered_map<entt::id_type, unordered_map<entt::entity, uint32>>> m_PickingIds;
	unordered_set<RenderPassID> m_PickingPasses;
	unordered_set<RenderPassID> m_CompletedPickingPasses;
	uint64 m_PickingFrameSerial = 0;
	uint64 m_CompletedPickingFrameSerial = 0;
	uint32 m_NextPickingId = 1;
};
END