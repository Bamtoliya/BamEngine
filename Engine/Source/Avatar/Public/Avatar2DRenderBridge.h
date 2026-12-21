#pragma once

#include "Avatar2DDeformer.h"
#include "Engine_API.h"
#include "RenderCommands.h"
#include "Types.h"

#include <functional>
#include <string_view>
#include <vector>

namespace Engine
{
	class MaterialInterface;
	class Texture;
}

namespace Engine::Avatar
{
	using Avatar2DTextureResolver = std::function<Texture*(std::string_view texturePath)>;

	// Avatar2DRuntime::Evaluate 결과를 기존 Renderer::SubmitDynamicGeometry(ETopology::TriangleList)용
	// 월드 공간 정점 커맨드로 변환한다. (셰이더 ABI 무변경, DX12/Vulkan 동적 정점 버퍼 공용)
	ENGINE_API void BuildAvatar2DDrawCommands(
		const std::vector<Avatar2DEvaluatedPart>& evaluatedParts,
		const mat4& worldMatrix,
		f32 scale,
		const vec4& tintColor,
		MaterialInterface* material,
		const Avatar2DTextureResolver& resolveTexture,
		uint32 pickingId,
		std::vector<DynamicGeometryDrawCommand>& outCommands,
		f32 zStepPerPart = 0.001f);
}
