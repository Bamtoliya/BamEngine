#pragma once

#include "ComponentAnnotations.h"
#include "ResourceHandle.h"
#include "Types.h"

namespace Engine
{
	class Mesh;
	class MaterialInterface;

	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_STATIC_MESH_RENDERER"), CATEGORY("CATEGORY_RENDER"))
	struct StaticMeshRendererComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_MESH_HANDLE"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		ResourceHandle<Mesh> meshHandle;
		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_MATERIAL_HANDLE"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		ResourceHandle<MaterialInterface> materialHandle;
		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_CAST_SHADOW"), CATEGORY("CATEGORY_RENDER"))
		bool castShadow = true;
		// 끄면 DecalComponent와 VFX 데칼이 이 메시에 투영되지 않는다.
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_RECEIVE_DECALS"), CATEGORY("CATEGORY_RENDER"))
		bool receiveDecals = true;
		// 인스턴스별 셰이더 파라미터(InstanceData.customData). 머티리얼을 나누지 않으므로 인스턴싱 배치가 유지된다.
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_CUSTOM_DATA"), CATEGORY("CATEGORY_RENDER"))
		vec4 customData{ 0.0f };
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_CONTRIBUTE_TRANSLUCENT_DEPTH"), CATEGORY("CATEGORY_RENDER"))
		bool contributeTranslucentDepth = true;
	};
}
