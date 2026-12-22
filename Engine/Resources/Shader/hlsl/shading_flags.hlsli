#ifndef BAM_SHADING_FLAGS_HLSLI
#define BAM_SHADING_FLAGS_HLSLI

static const uint SHADING_MODEL_MASK        = 0x0Fu;
static const uint SHADING_MODEL_DEFAULT_LIT = 0u;
static const uint SHADING_MODEL_UNLIT       = 1u;
static const uint SHADING_MODEL_TOON        = 2u;
static const uint SHADING_MODEL_SUBSURFACE  = 3u;
static const uint SHADING_MODEL_CLEAR_COAT  = 4u; // _ShadingData r 코트 양, g 코트 거칠기
static const uint SHADING_MODEL_CLOTH       = 5u; // _ShadingData rgb 시트(Sheen) 색
static const uint SHADING_MODEL_ANISOTROPIC = 6u; // _ShadingData r 세기(-1~1), g 접선 회전각(anisotropy.hlsli)
// 7은 엔진 예약, 8~15는 프로젝트 모델(GBufferRedesignPlan.md 3.1). 프로젝트 조명 셰이더(G13, lightingPS의 BAM_PROJECT_SHADING_MODELS)가
// 없으면 DefaultLit로 그린다.
static const uint SHADING_MODEL_PROJECT_FIRST = 8u;

// G-Buffer RT5(_ShadingData) 기본값: rgb 모델별 매개변수 0, a Specular Level 0.5(F0 0.04).
static const float4 DEFAULT_SHADING_DATA = float4(0.0f, 0.0f, 0.0f, 0.5f);

static const uint FLAG_RECEIVE_SHADOWS      = 1u << 4u; // 0x10 (그림자 수신)
static const uint FLAG_RECEIVE_DECALS       = 1u << 5u; // 0x20 (데칼 투영 수신)
static const uint FLAG_APPLY_SSAO           = 1u << 6u; // 0x40 (SSAO 적용)
static const uint FLAG_OUTLINE              = 1u << 7u; // 0x80 (외곽선 마스크)
static const uint FLAG_FOLIAGE_TRANSMISSION = 1u << 8u; // 0x100 (얇은 잎 역광 투과, 잔디 카드가 자동으로 켠다. _Normal이 16F라 정수로 보존된다)
static const uint FLAG_FOLIAGE_WIND         = 1u << 9u; // 0x200 (바람 변위 식생 — 잔디·나무 잎·가지. RT/AO 정적 TLAS 자기 교차 방지에 쓴다)

// ── 머티리얼 텍스처 유효성 플래그 (MaterialFeatureFlags) ──
static const uint FLAG_MATERIAL_NONE        = 0u;
static const uint FLAG_HAS_DIFFUSE_MAP      = 1u << 0u; // 슬롯 0: Base Color / Albedo Map
static const uint FLAG_HAS_NORMAL_MAP       = 1u << 1u; // 슬롯 1: Normal Map
static const uint FLAG_HAS_PBR_MAP          = 1u << 2u; // 슬롯 2: PBR Map (Roughness/Metallic/Cavity/AO)
static const uint FLAG_HAS_EMISSIVE_MAP     = 1u << 3u; // 슬롯 3: Emissive Map
// 분리 데이터 맵(R 채널). 같은 비트 값을 쓰는 FLAG_RECEIVE_SHADOWS 등은 G-Buffer packedData용이라 겹치지 않는다.
static const uint FLAG_HAS_ROUGHNESS_MAP    = 1u << 4u; // 슬롯 7
static const uint FLAG_HAS_METALLIC_MAP     = 1u << 5u; // 슬롯 8
static const uint FLAG_HAS_AO_MAP           = 1u << 6u; // 슬롯 9
static const uint FLAG_HAS_CAVITY_MAP       = 1u << 7u; // 슬롯 10
static const uint FLAG_NORMAL_MAP_BC5       = 1u << 8u; // 슬롯 1: XY에서 Z 복원
static const uint FLAG_HAS_PARALLAX_HEIGHT  = 1u << 12u; // 슬롯 4: POM 높이 맵
static const uint FLAG_HAS_TEXTURE5         = 1u << 13u; // 슬롯 5: 커스텀 텍스처 5
static const uint FLAG_HAS_TEXTURE6         = 1u << 14u; // 슬롯 6: 커스텀 텍스처 6
static const uint FLAG_TEXTURE6_BC5         = 1u << 15u; // 슬롯 6: BC5 노멀
static const uint FLAG_TEXTURE4_BC5         = 1u << 20u; // 셰이더 그래프 슬롯 4·5·7의 BC5 노멀
static const uint FLAG_TEXTURE5_BC5         = 1u << 21u;
static const uint FLAG_TEXTURE7_BC5         = 1u << 22u;
static const uint FLAG_MATERIAL_TWO_SIDED   = 1u << 23u; // CullMode::None 양면 재질(Probe GI 뒷면 반전 셰이딩)

// 슬롯별 BC5 비트. C++ MaterialTextureBC5Flag와 같은 표다. 슬롯 0~3의 값은 이전 공식과 같다.
bool IsBC5MaterialTexture(uint materialFlags, uint slot)
{
	static const uint bits[8] = { 9u, 8u, 10u, 11u, 20u, 21u, 15u, 22u };
	return slot < 8u && (materialFlags & (1u << bits[slot])) != 0u;
}

// 상위 8비트는 Masked 재질의 알파 기준값(1~255). 0이면 Masked가 아니다(C++ PackMaterialAlphaCutoff와 일치).
static const uint MATERIAL_ALPHA_CUTOFF_SHIFT = 24u;
static const float MIN_ALPHA_DISCARD = 0.01f;

static const uint MATERIAL_SHADING_MODEL_SHIFT = 16u;

uint GetMaterialShadingModel(uint materialFlags)
{
	return (materialFlags >> MATERIAL_SHADING_MODEL_SHIFT) & SHADING_MODEL_MASK;
}

float InterleavedGradientNoise(float2 pixelPosition)
{
	return frac(52.9829189f * frac(dot(pixelPosition, float2(0.06711056f, 0.00583715f))));
}

bool IsDistanceFadeDiscarded(float distanceFade, float2 pixelPosition)
{
	if (distanceFade == 0.0f) return false;
	const float noise = InterleavedGradientNoise(pixelPosition);
	return distanceFade > 0.0f ? noise < distanceFade : noise >= 1.0f + distanceFade;
}

float GetAlphaDiscardThreshold(uint materialFlags)
{
	return max(MIN_ALPHA_DISCARD, (float)(materialFlags >> MATERIAL_ALPHA_CUTOFF_SHIFT) / 255.0f);
}

float PackShadingData(uint shadingModel, uint flags)
{
	return (float)((shadingModel & SHADING_MODEL_MASK) | (flags & ~SHADING_MODEL_MASK));
}

uint UnpackShadingData(float packedFloat)
{
	return (uint)(packedFloat + 0.5f);
}

#endif
