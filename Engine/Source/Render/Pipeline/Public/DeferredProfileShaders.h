#pragma once

#include "RenderPipelineProfile.h"
#include "ShaderReflection.h"
#include "ResourceHandle.h"
#include "Shader.h"

BEGIN(Engine)

struct DeferredProfileShader
{
	const wchar_t* Key;
	const wchar_t* DxilFile;
	EShaderType Type;
	bool DirectX12Only = false; // DXIL만 존재하므로 다른 백엔드에서는 등록하지 않는다.
};

[[nodiscard]] ENGINE_API std::vector<DeferredProfileShader> GetDeferredProfileShaders(const RenderPipelineProfile& profile);

// 조명 패스 PS. 프로젝트 조명 셰이더(G13, Project://Shader/bin의 projectLightingPS, 셰이딩 모델 8~15)가 있으면 그것을, 없으면 LightingPS를 준다.
[[nodiscard]] ENGINE_API ResourceHandle<Shader> GetLightingPixelShader();
// 프로젝트 조명 셰이더가 새로 생기면(에디터의 프로젝트 셰이더 컴파일·핫 리로드) 올린다. 조명 파이프라인은 값이 바뀌면 PS를 다시 고른다.
// 이미 쓰던 셰이더의 바이트코드 교체는 Shader::UpdateBytecode가 파이프라인을 다시 만들므로 필요 없다.
ENGINE_API void InvalidateLightingPixelShader();
[[nodiscard]] ENGINE_API uint32 GetLightingPixelShaderGeneration();

END
