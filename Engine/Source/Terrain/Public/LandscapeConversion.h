#pragma once

#include "Engine_API.h"
#include "Types.h"

BEGIN(Engine)

class Scene;

// 기존 씬의 독립 지형들을 랜드스케이프로 묶은 결과(R1-3, LandscapeRestructurePlan 5절).
struct LandscapeConversionResult
{
	uint32 TerrainCount = 0;
	uint32 LandscapeCount = 0;
	// 한 랜드스케이프로 묶인 타일들의 LOD·스트리밍·셰이딩·식생 설정이 달라 대표 타일 값을 썼다.
	bool UsedRepresentativeSettings = false;
};

// 랜드스케이프에 속하지 않은 지형을 메모리에서만 랜드스케이프로 바꾼다. 이미 변환된 씬에서는 아무것도 하지 않는다.
ENGINE_API LandscapeConversionResult ConvertLegacyTerrainsToLandscapes(Scene& scene);

END
