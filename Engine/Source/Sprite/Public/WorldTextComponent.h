#pragma once

#include "ComponentAnnotations.h"
#include "ResourceHandle.h"
#include "SpriteRendererComponent.h"
#include "Types.h"
#include <string>
#include <glm/glm.hpp>

namespace Engine
{
	class Texture;

	// 월드에 떠 있는 글자. 문자열이 바뀌면 글자 비트맵을 다시 만들어 월드 쿼드로 그린다(SpriteRenderSystem이 제출).
	// 스프라이트 재질이 Masked라 반투명 배경은 지원하지 않는다. 배경 판을 켜면 불투명 판에 글자를 굽는다.
	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_WORLD_TEXT"), CATEGORY("CATEGORY_RENDER"))
	struct WorldTextComponent
	{
		REFLECT_BODY()

		static constexpr std::size_t MaxTextBytes = 256;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
		bool IsEnabled = true;
		static constexpr auto ComponentEnableMember = &WorldTextComponent::IsEnabled;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_TEXT"), CATEGORY("CATEGORY_UI_CONTENT"))
		std::string text = "Text";
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_TEXT_USE_LOCALIZATION"), CATEGORY("CATEGORY_UI_CONTENT"))
		bool useLocalization = false;
		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(useLocalization), DISPLAY_NAME("PROP_UI_TEXT_LOCALE_KEY"),
			CATEGORY("CATEGORY_UI_CONTENT"))
		std::string localizationKey;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_FONT_FAMILY"), CATEGORY("CATEGORY_UI_TEXT_FORMAT"))
		std::string fontFamily;
		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(8, 256, 1), DISPLAY_NAME("PROP_UI_FONT_PIXELS"), CATEGORY("CATEGORY_UI_TEXT_FORMAT"))
		int fontPixels = 64;
		PROPERTY(EDITABLE, ALLOW_MISSING, COLOR_PROPERTY, DISPLAY_NAME("PROP_COLOR"), CATEGORY("CATEGORY_UI_TEXT_FORMAT"))
		glm::vec4 color{ 1.0f };

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_WORLD_TEXT_BACKGROUND"), CATEGORY("CATEGORY_UI_TEXT_FORMAT"))
		bool background = true;
		PROPERTY(EDITABLE, ALLOW_MISSING, COLOR_PROPERTY, EDITCONDITION(background), DISPLAY_NAME("PROP_WORLD_TEXT_BACKGROUND_COLOR"),
			CATEGORY("CATEGORY_UI_TEXT_FORMAT"))
		glm::vec3 backgroundColor{ 0.03f, 0.03f, 0.05f };

		// 글자 한 줄 쿼드의 월드 높이(m). 너비는 비트맵 가로세로비로 정한다.
		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.01, 100.0, 0.01), DISPLAY_NAME("PROP_WORLD_TEXT_HEIGHT"), CATEGORY("CATEGORY_SPRITE_DRAW"))
		f32 worldHeight = 0.5f;
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_BILLBOARD_MODE"), CATEGORY("CATEGORY_SPRITE_DRAW"))
		ESpriteBillboardMode billboardMode = ESpriteBillboardMode::CameraFacing;

		// 런타임 캐시(직렬화 제외). signature가 바뀌면 SpriteRenderSystem이 비트맵을 다시 만든다.
		ResourceHandle<Texture> runtimeTexture;
		std::string runtimeSignature;
	};
}
