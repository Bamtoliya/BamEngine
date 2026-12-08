#pragma once

#include "ComponentAnnotations.h"
#include "SceneEntityReference.h"
#include "Types.h"
#include <glm/glm.hpp>

namespace Engine
{
	// 이 UI 엔티티의 RectTransform 위치를 월드 위치의 화면 투영으로 정한다(뷰포트 카메라마다 따로 계산).
	// 부모 캔버스 아래 RectTransform이 있어야 하며, 앵커는 왼쪽 위(0,0)로 강제된다.
	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_UI_WORLD_ANCHOR"), CATEGORY("CATEGORY_UI"))
	struct UIWorldAnchorComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
		bool IsEnabled = true;
		static constexpr auto ComponentEnableMember = &UIWorldAnchorComponent::IsEnabled;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_WORLD_ANCHOR_TARGET"), CATEGORY("CATEGORY_UI_LAYOUT"))
		SceneEntityReference target;

		PROPERTY(EDITABLE, ALLOW_MISSING, STEP(0.1), DISPLAY_NAME("PROP_UI_WORLD_ANCHOR_OFFSET"), CATEGORY("CATEGORY_UI_LAYOUT"))
		glm::vec3 worldOffset{ 0.0f };

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 100000.0, 1.0), DISPLAY_NAME("PROP_UI_WORLD_ANCHOR_MAX_DISTANCE"), CATEGORY("CATEGORY_UI_LAYOUT"))
		f32 maxDistance = 0.0f;
	};
}
