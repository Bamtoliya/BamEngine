#pragma once

#include "ComponentAnnotations.h"
#include "Engine_API.h"
#include "Types.h"

#include <cstdint>
#include <string>
#include <unordered_map>

namespace Engine
{
	// 독자 2D 아바타(.bamavatar2d.json) ECS 컴포넌트.
	// AvatarSystem이 에셋 로드·파라미터/VMC 갱신·ForwardTransparent 동적 메시 제출을 담당한다.
	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_AVATAR_2D"), CATEGORY("CATEGORY_ANIMATION"))
	struct ENGINE_API Avatar2DComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
		bool Enabled = true;
		static constexpr auto ComponentEnableMember = &Avatar2DComponent::Enabled;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_2D_ASSET_PATH"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		std::string assetPath;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.01, 100.0), DISPLAY_NAME("PROP_AVATAR_2D_SCALE"), CATEGORY("CATEGORY_RENDER"))
		f32 scale = 1.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_2D_TINT"), CATEGORY("CATEGORY_RENDER"))
		vec4 tintColor = vec4(1.0f);

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_ENABLE_VMC"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		bool enableVmcReceiver = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableVmcReceiver), DISPLAY_NAME("PROP_AVATAR_VMC_BIND_IP"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		std::string vmcBindIp = "127.0.0.1";

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(enableVmcReceiver), RANGE(0.0, 65535.0), DISPLAY_NAME("PROP_AVATAR_VMC_PORT"), CATEGORY("CATEGORY_AVATAR_TRACKING"))
		int32 vmcPort = 39539;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AVATAR_2D_PARAMS"), CATEGORY("CATEGORY_ANIMATION"))
		std::unordered_map<std::string, f32> parameterOverrides;

		// 런타임 상태 (비직렬화)
		bool runtimeLoaded = false;
		uint32 runtimeVisibleParts = 0u;
		bool runtimeVmcListening = false;
		uint16 runtimeBoundPort = 0u;
	};
}
