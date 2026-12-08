#pragma once

#include "Engine_API.h"
#include "Engine_Includes.h"
#include "ResourceHandle.h"
#include <string>

namespace Engine
{
	class RHI;
	class Texture;

	// 글자 비트맵 한 장을 만드는 설정. 기본값은 UI 텍스트와 같다(흰 글자, 투명 배경, 텍스처 알파 = 글자 농도).
	struct UITextBitmapStyle
	{
		vec3 textColor{ 1.0f };    // plate가 켜졌을 때만 비트맵에 굽는다(꺼져 있으면 흰색, 색은 그리는 쪽에서 곱한다)
		bool plate = false;        // true면 plateColor로 채운 불투명 판 위에 글자를 굽는다(Masked 재질에서 읽기 쉽게)
		vec3 plateColor{ 0.0f };
		int padding = 2;           // 글자 둘레 여백(픽셀)
	};

	// 같은 글자를 매번 만들지 않도록 호출자가 결과를 보관한다. 실패하거나 Windows가 아니면 빈 핸들이다.
	ENGINE_API ResourceHandle<Texture> CreateUITextTexture(RHI& rhi, const std::string& text, const std::string& fontFamily,
		int fontPixels, const UITextBitmapStyle& style = {});
}
