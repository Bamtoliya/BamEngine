#pragma once

#include "Engine_API.h"
#include "Types.h"
#include "Vertex.h"

#include <functional>
#include <vector>

BEGIN(Engine)

class Mesh;

// U3-2: 카메라 추종 동심원 클립맵 바다 그리드 설정.
// Ring 0(근거리 고밀도)부터 RingCount-1(원거리 저밀도)까지 2:1 격자 배율로 확장하며,
// 링 경계는 2-to-1 팬 스티칭으로 T-junction 및 파도 변위 균열을 원천 차단한다.
struct OceanClipmapConfig
{
	vec2 Extent{ 1024.0f, 1024.0f }; // 수체 로컬 전체 크기(Width, Length, m)
	uint32 RingResolution = 48u;     // 링 한 변 셀 수(4의 배수로 정규화, [16..128])
	f32 BaseCellSize = 0.40f;        // Ring 0 기본 셀 크기(m, [0.05..16.0])
	uint32 RingCount = 0u;           // 0이면 Extent 전체를 덮도록 자동 계산([1..8])
	bool BakeDepth = false;          // true이면 정점 색 A에 정지 수심(m)을 기록(R6c-3)
};

struct OceanClipmapStats
{
	uint32 RingResolution = 0u;
	uint32 RingCount = 0u;
	uint32 VertexCount = 0u;
	uint32 TriangleCount = 0u;
	f32 MinCellSize = 0.0f;
	f32 MaxCellSize = 0.0f;
	vec2 SnappedCenterXZ{ 0.0f };
	vec3 BoundsMin{ 0.0f };
	vec3 BoundsMax{ 0.0f };
};

struct OceanClipmapMeshData
{
	std::vector<VertexPosition> Positions;
	std::vector<VertexMaterial> Materials;
	std::vector<uint32> Indices;
	OceanClipmapStats Stats{};
};

class ENGINE_API OceanClipmapMesh
{
public:
	// 설정 값을 유효한 범위(4의 배수 해상도, 자동 링 수 등)로 정규화한다.
	static OceanClipmapConfig SanitizeConfig(const OceanClipmapConfig& config) noexcept;
	// 카메라 이동 시 정점 수영(vertex swimming)을 막기 위한 스냅 간격(m)을 반환한다.
	static f32 ComputeSnapStep(const OceanClipmapConfig& config) noexcept;
	// 카메라 로컬 XZ 좌표를 Extent 안으로 클램프하고 격자 배수로 스냅한다.
	static vec2 SnapCenterXZ(const vec2& cameraLocalXZ, const OceanClipmapConfig& config) noexcept;

	// CPU 정점·인덱스 배열을 생성한다(헤드리스 CTest 및 메쉬 빌더 공용).
	static OceanClipmapMeshData BuildGeometry(
		const OceanClipmapConfig& config,
		const vec2& cameraLocalXZ,
		const std::function<f32(f32 localX, f32 localZ)>& sampleDepth = {});

	// 렌더링용 Engine::Mesh를 생성한다. 호출자가 수명을 관리한다.
	static Mesh* BuildRenderMesh(
		const OceanClipmapConfig& config,
		const vec2& cameraLocalXZ,
		const std::function<f32(f32 localX, f32 localZ)>& sampleDepth = {});
};

END
