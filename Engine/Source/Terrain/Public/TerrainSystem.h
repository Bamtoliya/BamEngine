#pragma once

#include "System.h"
#include "TerrainComponent.h"
#include "TerrainDataFile.h"
#include <array>
#include <future>
#include <optional>
#include <span>
#include <unordered_map>

BEGIN(Engine)
class ENGINE_API TerrainSystem : public ISystem
{
private:
	TerrainSystem() = default;
	virtual ~TerrainSystem() = default;
	TerrainSystem(const TerrainSystem&) = delete;
	TerrainSystem& operator=(const TerrainSystem&) = delete;
	EResult Initialize(void* arg = nullptr);

public:
	static TerrainSystem* Create(void* arg = nullptr);
	virtual void Free() override;

public:
	virtual void OnUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;
	// 에디터 편집 모드에서도 실행되는 단계에서 랜드스케이프 설정·격자 Transform을 타일에 맞춘다(R1-2).
	virtual void OnLateUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;
	virtual void OnSubmit(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;

	// 지형 단위 및 프레임 전체 청크 LOD·컬링·스트리밍 통계 조회 API
	static TerrainChunkStats GetTerrainChunkStats(const TerrainComponent& terrain) { return terrain.ChunkStats; }
	TerrainChunkStats GetLastFrameTotalChunkStats() const { return m_LastFrameStats; }

private:
	struct AsyncTileLoadJob
	{
		std::string DataPath;
		std::future<std::optional<TerrainDataContent>> Future;
	};

	bool EnsureTerrainResources(TerrainComponent& terrain);
	void EnsureTerrainChunks(TerrainComponent& terrain);
	void UpdateTerrainChunkBounds(TerrainComponent& terrain);
	std::shared_ptr<Mesh> EnsureChunkLodMesh(const TerrainComponent& terrain, TerrainChunkRuntime& chunk, uint32 lodLevel);
	std::shared_ptr<Mesh> EnsureProxyMesh(TerrainComponent& terrain);
	// True when synchronous loads changed the model state and every requested model source was prepared.
	bool RebuildFoliageDrawSources(TerrainComponent& terrain, const mat4& world, bool forceRebuildAll = true);
	bool BuildFoliageDrawSourcesForInstances(TerrainComponent& terrain, const mat4& world,
		std::span<const TerrainFoliageInstance> instances, std::size_t pickingIndexBase, std::size_t totalTileInstanceCount,
		std::vector<std::shared_ptr<FoliageDrawSource>>& outSources, bool& outLoadedPending);
	Mesh* EnsureFoliageCardMesh(ETerrainFoliageCardPreset preset);
	void PollAsyncTileLoad(uint64 tileKey, TerrainComponent& terrain);
	void StartAsyncTileLoad(uint64 tileKey, TerrainComponent& terrain);
	void UpdateTerrainHeightmap(TerrainComponent& terrain);
	void UpdateTerrainSplatmap(TerrainComponent& terrain);
	void UpdateTerrainHoleMask(TerrainComponent& terrain);

	std::array<std::shared_ptr<Mesh>, 4> m_FoliageCardMeshes{};
	TerrainChunkStats m_LastFrameStats{};
	std::unordered_map<uint64, AsyncTileLoadJob> m_PendingTileLoads;
};
END
