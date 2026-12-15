#pragma once

#include "ComponentAnnotations.h"
#include "MaterialInterface.h"
#include "Mesh.h"
#include "ResourceHandle.h"
#include "Types.h"
#include <memory>
#include <vector>

namespace Engine
{
	ENUM()
	enum class EWaterBodyType : uint8
	{
		River = 0,       // SplineComponent 경로를 따라 흐르는 강
		Lake = 1,        // 정적/잔물결 호수 평면
		Ocean = 2,       // Gerstner 파도 기반 바다 평면
		ShallowWater = 3 // 로컬 2D 천수 방정식(SWE) 유체 시뮬레이션(W4)
	};

	// 강·호수·바다 수체 컴포넌트(W3).
	// River는 같은 엔티티의 SplineComponent를 따라 리본 메시를 생성하고, Lake/Ocean은 Extent 크기 격자 평면을 생성한다.
	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_WATER_BODY"), CATEGORY("CATEGORY_RENDER"))
	struct WaterBodyComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
		bool IsEnabled = true;
		static constexpr auto ComponentEnableMember = &WaterBodyComponent::IsEnabled;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_WATER_BODY_TYPE"), CATEGORY("CATEGORY_RENDER"))
		EWaterBodyType BodyType = EWaterBodyType::River;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.5, 200.0, 0.5), DISPLAY_NAME("PROP_WATER_RIVER_WIDTH"), CATEGORY("CATEGORY_RENDER"))
		f32 RiverWidth = 8.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 10.0, 0.1), DISPLAY_NAME("PROP_WATER_FLOW_SPEED"), CATEGORY("CATEGORY_RENDER"))
		f32 FlowSpeed = 1.2f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(4, 256), DISPLAY_NAME("PROP_WATER_SUBDIVISIONS"), CATEGORY("CATEGORY_RENDER"))
		uint32 Subdivisions = 48u;

		// Lake/Ocean 수면 평면 가로/세로 크기(m).
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_WATER_EXTENT"), CATEGORY("CATEGORY_RENDER"))
		vec2 Extent{ 40.0f, 40.0f };

		// Ocean일 때 WaterSurface::SampleOcean 파도를 부력/조회에 반영할지 여부.
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_USE_OCEAN_WAVES"), CATEGORY("CATEGORY_RENDER"))
		bool UseOceanWaves = true;

		// ShallowWater일 때 엔티티 중심에서 솟아나는 물량(m/s). 0이면 초기 수면/물결만 유지한다.
		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 10.0, 0.1), DISPLAY_NAME("PROP_WATER_SOURCE_RATE"), CATEGORY("CATEGORY_RENDER"))
		f32 WaterSourceRate = 0.0f;

		// ShallowWater 수원 로컬 XZ 오프셋(m). 상류 경사면 위치 지정용.
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_WATER_SOURCE_OFFSET"), CATEGORY("CATEGORY_RENDER"))
		vec2 WaterSourceOffset{ 0.0f, 0.0f };

		// ShallowWater 초기화 시 중심부 수심(m).
		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 10.0, 0.1), DISPLAY_NAME("PROP_INITIAL_WATER_DEPTH"), CATEGORY("CATEGORY_RENDER"))
		f32 InitialWaterDepth = 0.8f;

		// 닫힌 볼륨(R6b): 0보다 크면 새 물 머티리얼(Absorption 매개변수) 수체 가장자리에 아래로 내려가는 옆면을 붙인다.
		// 옆면 바닥은 수면에서 이 깊이(m) 아래, 그 아래 지형이 더 깊으면 지형까지다. 0이면 옆면 없음. ShallowWater는 쓰지 않는다.
		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 100.0, 0.1), DISPLAY_NAME("PROP_WATER_VOLUME_DEPTH"), CATEGORY("CATEGORY_RENDER"))
		f32 VolumeDepth = 0.0f;

		// 비어 있으면 Engine://Material/WaterMaterial.bammat.json을 기본 사용한다.
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_WATER_MATERIAL"), CATEGORY("CATEGORY_RENDER"))
		ResourceHandle<MaterialInterface> WaterMaterial;

		// 런타임 메시/유체 솔버 캐시 (직렬화 제외)
		std::shared_ptr<Mesh> CachedMesh;
		std::shared_ptr<Mesh> CachedSkirtMesh; // 닫힌 볼륨 옆면(R6b)
		std::vector<std::vector<vec3>> CachedSkirtOutlines; // 수면 메시를 만들 때 함께 만든 가장자리 고리(로컬)
		std::shared_ptr<class ShallowWaterSolver> FluidSolver;
		uint64 CachedSignature = 0;
		uint64 CachedSkirtSignature = 0;
	};
}
