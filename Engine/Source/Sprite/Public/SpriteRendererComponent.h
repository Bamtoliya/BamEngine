#pragma once

#include "ComponentAnnotations.h"
#include "ResourceHandle.h"

namespace Engine
{
	class Sprite;
	class Mesh;
	class MaterialInterface;
	class Texture;

	ENUM()
	enum class ESpriteDrawMode
	{
		Simple,
		Sliced,
		Tiled,
		Filled
	};

	ENUM()
	enum class ESpriteFillMethod : uint8
	{
		Horizontal = 0,
		Vertical,
		Radial360
	};

	ENUM()
	enum class ESpriteBillboardMode : uint8
	{
		None,           // 일반 3D 회전 (바닥, 벽 타일)
		CameraFacing,   // 완전 구면 빌보드 (파티클, 폭발 이펙트)
		AxialY          // Y축 고정 원통형 빌보드 (2.5D 캐릭터, 나무)
	};

	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_SPRITE_RENDERER"), CATEGORY("CATEGORY_RENDER"))
	struct SpriteRendererComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_SPRITE_HANDLE"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		ResourceHandle<Sprite> spriteHandle;
		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_MESH_HANDLE"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		ResourceHandle<Mesh> meshHandle;
		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_MATERIAL_HANDLE"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		ResourceHandle<MaterialInterface> materialHandle;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_DRAW_MODE"), CATEGORY("CATEGORY_SPRITE_DRAW"))
		ESpriteDrawMode drawMode = ESpriteDrawMode::Simple;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_BILLBOARD_MODE"), CATEGORY("CATEGORY_SPRITE_DRAW"))
		ESpriteBillboardMode billboardMode = ESpriteBillboardMode::None;

		// ── 9-Slice / Tiled 전용 크기 ──
		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_SIZE"), EDITCONDITION(drawMode == Sliced || drawMode == Tiled),
		    CATEGORY("CATEGORY_SPRITE_DRAW"))
		vec2 size = vec2(1.0f, 1.0f);

		// ── Filled 모드 전용 설정 ──
		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_FILL_METHOD"), EDITCONDITION(drawMode == Filled),
		    CATEGORY("CATEGORY_SPRITE_DRAW"))
		ESpriteFillMethod fillMethod = ESpriteFillMethod::Horizontal;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_FILL_AMOUNT"), EDITCONDITION(drawMode == Filled),
		    CATEGORY("CATEGORY_SPRITE_DRAW"))
		f32 fillAmount = 1.0f; // 0.0 ~ 1.0

		// ── 2D 정렬 순서 ──
		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_SORTING_LAYER"), CATEGORY("CATEGORY_SORT_ORDER"))
		int32 sortingLayerID = 0;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ORDER_IN_LAYER"), CATEGORY("CATEGORY_SORT_ORDER"))
		int32 orderInLayer = 0;

		PROPERTY(EDITABLE, COLOR_PROPERTY, DISPLAY_NAME("PROP_COLOR"), CATEGORY("CATEGORY_SPRITE_DRAW"))
		vec4 color = vec4(1.f);
		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_TILING"), EDITCONDITION(drawMode != Sliced), CATEGORY("CATEGORY_SPRITE_DRAW"))
		vec2 tiling = vec2(1.f);
		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_OFFSET"), EDITCONDITION(drawMode != Sliced), CATEGORY("CATEGORY_SPRITE_DRAW"))
		vec2 offset = vec2(0.f);
		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_FLIPX"), EDITCONDITION(drawMode != Sliced), CATEGORY("CATEGORY_SPRITE_DRAW"))
		bool flipX = false;
		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_FLIPY"), EDITCONDITION(drawMode != Sliced), CATEGORY("CATEGORY_SPRITE_DRAW"))
		bool flipY = false;

		// ── 2D Lit Sprite / Normal Map ──
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_SPRITE_NORMAL_TEXTURE"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		ResourceHandle<Texture> normalTextureHandle;
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_SPRITE_USE_LIT_MATERIAL"), CATEGORY("CATEGORY_SPRITE_DRAW"))
		bool useLitMaterial = false;
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_SPRITE_LIGHT_LAYER_MASK"), CATEGORY("CATEGORY_SPRITE_DRAW"))
		uint32 lightLayerMask = 0xFFFFFFFFu;
	};
}
