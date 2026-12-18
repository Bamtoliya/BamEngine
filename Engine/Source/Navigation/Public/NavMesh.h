#pragma once

#include "Engine_API.h"
#include "Types.h"
#include "BoundingBox.h"
#include "NavMeshLinkComponent.h"
#include <glm/glm.hpp>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

BEGIN(Engine)

class Scene;
struct NavMeshSpatialIndex;

struct ENGINE_API NavMeshBuildSettings
{
	f32 maxSlopeDegrees = 45.0f;
	f32 agentRadius = 0.4f;
	f32 agentHeight = 1.8f;
	f32 maxStepHeight = 0.5f;
	f32 vertexWeldTolerance = 1e-3f;
	f32 edgeMatchTolerance = 0.05f;
};

// 베이크 진단. 실행 중에만 유지하고 파일에는 저장하지 않는다.
struct NavMeshBuildStats
{
	uint32 terrainCount = 0;
	uint32 colliderCount = 0;
	size_t inputTriangles = 0;
	size_t slopeRejected = 0;
	f64 collectMs = 0.0;
	f64 triangleMs = 0.0;   // 경사 필터·정점 병합
	f64 sharedEdgeMs = 0.0; // 1차: 공유 에지
	f64 stepEdgeMs = 0.0;   // 2차: 단차 경계 에지
	f64 landingMs = 0.0;    // 3차: 면 위 착지
};

enum class ENavMeshObstacleType : uint8
{
	Box = 0,
	Sphere = 1,
	Capsule = 2
};

struct ENGINE_API NavMeshObstacle
{
	ENavMeshObstacleType type = ENavMeshObstacleType::Box;
	vec3 minBounds = vec3(0.0f);
	vec3 maxBounds = vec3(0.0f);
	vec3 center = vec3(0.0f);
	vec3 segmentEnd = vec3(0.0f);
	f32 radius = 0.0f;
};

struct ENGINE_API NavMeshBuildInput
{
	std::vector<vec3> vertices;
	std::vector<uint32> indices;
	std::vector<f32> triangleCosts;
	std::vector<NavMeshObstacle> obstacles;
	NavMeshBuildSettings settings;
	NavMeshBuildStats stats;

	void Clear();
	void AddTriangle(const vec3& a, const vec3& b, const vec3& c, f32 cost = 1.0f);
	void AddQuad(const vec3& a, const vec3& b, const vec3& c, const vec3& d, f32 cost = 1.0f);
	void AddBox(const vec3& center, const vec3& halfExtents, const mat4& transform = mat4(1.0f), f32 cost = 1.0f);
	bool CollectFromScene(const Scene& scene);
};

struct ENGINE_API NavMeshPortalLink
{
	int32 targetPoly = -1;
	vec3 left = vec3(0.0f);
	vec3 right = vec3(0.0f);
};

struct NavMeshMovementLink
{
	vec3 start{0.0f};
	vec3 end{0.0f};
	ENavMeshMovement movement = ENavMeshMovement::Jump;
	f32 duration = 0.5f;
	f32 arcHeight = 1.0f;
};

struct NavMeshPathTraversal
{
	size_t endWaypointIndex = 0;
	NavMeshMovementLink link;
};

struct ENGINE_API NavMeshPoly
{
	std::vector<uint32> vertexIndices;
	std::vector<int32> neighbors;
	std::vector<NavMeshPortalLink> extraLinks;
	vec3 center = vec3(0.0f);
	vec3 normal = vec3(0.0f, 1.0f, 0.0f);
	f32 cost = 1.0f;
	uint8 area = 0;
};

struct ENGINE_API NavMeshData
{
	NavMeshBuildSettings settings;
	std::vector<vec3> vertices;
	std::vector<NavMeshPoly> polygons;
	BoundingBox bounds;
	NavMeshBuildStats stats;
};

// 향후 recastnavigation(Recast/Detour) 빌더로 교체·위임할 수 있는 추상 빌더 인터페이스
class ENGINE_API INavMeshBuilder
{
public:
	virtual ~INavMeshBuilder() = default;
	[[nodiscard]] virtual bool Build(const NavMeshBuildInput& input, NavMeshData& outData) const = 0;
};

// 외부 의존성 없이 동작하는 자체 3D 다층 NavMesh 빌더
class ENGINE_API DefaultNavMeshBuilder : public INavMeshBuilder
{
public:
	[[nodiscard]] bool Build(const NavMeshBuildInput& input, NavMeshData& outData) const override;
};

class ENGINE_API NavMesh
{
public:
	NavMesh() = default;
	~NavMesh();
	NavMesh(const NavMesh&) = default;
	NavMesh& operator=(const NavMesh&) = default;
	NavMesh(NavMesh&&) noexcept = default;
	NavMesh& operator=(NavMesh&&) noexcept = default;

	[[nodiscard]] bool Build(const NavMeshBuildInput& input, const INavMeshBuilder* builder = nullptr);
	[[nodiscard]] bool BuildFromScene(
		const Scene& scene,
		const NavMeshBuildSettings& settings = {},
		const INavMeshBuilder* builder = nullptr);

	void SetData(NavMeshData data);
	[[nodiscard]] const NavMeshData& GetData() const { return m_Data; }
	[[nodiscard]] bool IsValid() const { return !m_Data.polygons.empty() && !m_Data.vertices.empty(); }
	[[nodiscard]] size_t GetPolygonCount() const { return m_Data.polygons.size(); }
	[[nodiscard]] size_t GetVertexCount() const { return m_Data.vertices.size(); }
	[[nodiscard]] const BoundingBox& GetBounds() const { return m_Data.bounds; }
	void Clear();

	[[nodiscard]] int32 FindClosestPolygon(const vec3& worldPos, vec3* outClosestPoint = nullptr) const;
	[[nodiscard]] bool FindPath(
		const vec3& startWorld,
		const vec3& goalWorld,
		std::vector<vec3>& outWaypoints) const;
	// Runtime-only, one-way link. Endpoints are snapped to different polygons within snapDistance.
	[[nodiscard]] bool AddMovementLink(NavMeshMovementLink link, f32 snapDistance = 0.5f);
	[[nodiscard]] bool CanAddMovementLink(NavMeshMovementLink link, f32 snapDistance = 0.5f) const;
	[[nodiscard]] bool FindPath(
		const vec3& startWorld, const vec3& goalWorld, std::vector<vec3>& outWaypoints,
		std::vector<NavMeshPathTraversal>& outTraversals,
		std::span<const NavMeshMovementLink> excludedLinks = {}) const;

	[[nodiscard]] bool IsPolygonDynamicBlocked(int32 polyIdx) const;
	int32 SetDynamicObstacleBox(const vec3& minBounds, const vec3& maxBounds, bool addObstacle);
	int32 SetDynamicObstacleSphere(const vec3& center, f32 radius, bool addObstacle);
	void ClearDynamicObstacles();

	[[nodiscard]] bool SaveToFile(const std::filesystem::path& path) const;
	[[nodiscard]] bool LoadFromFile(const std::filesystem::path& path);
	[[nodiscard]] static std::filesystem::path MakeDefaultPath(const std::filesystem::path& scenePath);
	[[nodiscard]] static std::filesystem::path ResolveDataPath(const std::string& navMeshUri);

private:
	friend class NavigationSystem;
	[[nodiscard]] bool AddMovementLinkInternal(NavMeshMovementLink link, f32 snapDistance, bool sceneAuthored);
	[[nodiscard]] bool TryResolveMovementLink(NavMeshMovementLink& link, f32 snapDistance,
		int32& startPoly, int32& endPoly) const;
	void ClearSceneMovementLinks();
	[[nodiscard]] bool FindPathInternal(
		const vec3& startWorld, const vec3& goalWorld, std::vector<vec3>& outWaypoints,
		std::vector<NavMeshPathTraversal>* outTraversals, std::span<const NavMeshMovementLink> excludedLinks) const;
	[[nodiscard]] bool GetPortalEdge(int32 polyA, int32 polyB, vec3& outLeft, vec3& outRight) const;
	[[nodiscard]] vec3 ClosestPointOnPolygon(int32 polyIdx, const vec3& point) const;
	void EnsureSpatialIndex() const;
	void InvalidateSpatialIndex();

private:
	struct MovementEdge
	{
		int32 targetPoly;
		NavMeshMovementLink link;
		bool sceneAuthored;
	};
	NavMeshData m_Data;
	std::vector<std::vector<MovementEdge>> m_MovementEdges;
	std::vector<uint16_t> m_DynamicObstacleCounts;
	mutable std::shared_ptr<NavMeshSpatialIndex> m_SpatialIndex;
};

END
