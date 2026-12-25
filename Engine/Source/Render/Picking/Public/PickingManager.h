#pragma once

#include "Base.h"
#include "Entity.h"
#include "HitResult.h"
#include "Ray.h"
#include "RenderPassTypes.h"
#include <entt/core/type_info.hpp>
#include <entt/entity/entity.hpp>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

BEGIN(Engine)
struct PickingSubobject
{
	Entity entity{};
	uint32 index = 0;
	uint64 revision = 0;
	entt::id_type source = 0;
};

class ENGINE_API PickingManager final : public Base
{
	NO_COPY(PickingManager)
private:
	friend class Runtime;
	static PickingManager* CreateInstance(void* arg = nullptr);
	static void BindActiveInstance(PickingManager* instance) noexcept;
	static void UnbindActiveInstance(PickingManager* instance) noexcept;
public:
	static PickingManager* Create(void* arg = nullptr);
	static PickingManager& Get();
	static int32_t Destroy();
	static bool IsCreated() noexcept;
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
	template<typename T>
	static uint32 RegisterPickingEntityIfActive(class Scene* scene, entt::entity entity)
	{
#if BAM_EDITOR
		return IsCreated() ? Get().RegisterPickingEntity<T>(scene, entity) : 0u;
#else
		(void)scene;
		(void)entity;
		return 0u;
#endif
	}
	static uint32 RegisterPickingSubobjectsIfActive(class Scene* scene, entt::entity entity, entt::id_type source, uint32 count, uint64 revision)
	{
#if BAM_EDITOR
		return IsCreated() ? Get().RegisterPickingSubobjects(scene, entity, source, count, revision) : 0u;
#else
		(void)scene;
		(void)entity;
		(void)source;
		(void)count;
		(void)revision;
		return 0u;
#endif
	}
	static void MarkPickingPassIfActive(RenderPassID passID)
	{
#if BAM_EDITOR
		if (IsCreated()) Get().MarkPickingPass(passID);
#else
		(void)passID;
#endif
	}
	Entity ResolvePickingEntity(uint32 pickingId) const;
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
	Entity PickEntityByRay(const Ray& ray, f32 maxDistance, HitResult* outHitResult = nullptr, bool testTriangles = true) const;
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
	Entity ResolveTarget(const PickingTarget& target) const;
	void ClearPickingTargets(std::vector<PickingTarget>& targets);
private:
	std::vector<PickingTarget> m_PickingTargets;
	std::vector<PickingTarget> m_CompletedPickingTargets;
	std::unordered_map<class Scene*, std::unordered_map<entt::id_type, std::unordered_map<entt::entity, uint32>>> m_PickingIds;
	std::unordered_set<RenderPassID> m_PickingPasses;
	std::unordered_set<RenderPassID> m_CompletedPickingPasses;
	uint64 m_PickingFrameSerial = 0;
	uint64 m_CompletedPickingFrameSerial = 0;
	uint32 m_NextPickingId = 1;
};
END