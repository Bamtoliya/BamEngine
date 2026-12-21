#ifndef TERRAIN_LAYERS_HLSLI
#define TERRAIN_LAYERS_HLSLI

#include "common.hlsli"
#include "normalMapDecode.hlsli"

// 지형 픽셀 셰이더 공용 선언: terrainPS.hlsl과 셰이더 그래프 Terrain 도메인 생성 코드가 함께 포함한다.
// 바인딩은 BINDING_LAYOUT.md "지형 바인딩"과 Renderer.cpp의 TerrainObjectData·지형 슬롯 상수와 같아야 한다.

// ── 지형 드로우 상수 (b0, space2) ──
// 앞 96바이트는 terrainVS·terrainShadowDepthVS·motionVectorTerrainVS의 ObjectData와 같다.
struct TerrainObjectData
{
	float4x4 WorldMatrix;
	float4 PickingData;
	float4 HeightfieldData;      // x 최대 높이, yz 칸 간격
	float4 LayerTiling[2];       // 레이어 0~7 반복 길이(m): [i / 4][i % 4]
	float4 LayerTint[8];         // 레이어 색 배율(알베도가 없으면 기본 색)
	float4 LayerPbrParams[8];    // x: Roughness, y: Metallic, z: HasNormalMap, w: Flags(0=ORMH, 1=Triplanar, 2=BC5, 3=StochasticTiling)
	float4 TerrainShadingParams; // x: HeightBlendContrast, y: MacroTilingScale, z: MacroStart, w: MacroEnd
	float4 TerrainShadingExtra;  // x: MacroBlendStrength, y: CliffCosEnd, z: CliffCosStart, w: CliffLayerIndex(<0 disabled)
};
// DX12 Compute는 b0, space2(Object CBV)를 묶지 않는다. Compute에서 포함할 때는 TERRAIN_OBJECT_REGISTER를 다른 레지스터로 정의한다.
#ifndef TERRAIN_OBJECT_REGISTER
#define TERRAIN_OBJECT_REGISTER register(b0, space2)
#endif
ConstantBuffer<TerrainObjectData> terrainObject : TERRAIN_OBJECT_REGISTER;

// ── 텍스처 ──
// t0~t7, space1은 머티리얼(셰이더 그래프) 범위라 지형 데이터를 두지 않는다.
#ifdef _WEBGPU_
Texture2D terrainLayerNormal0 : register(t0, space3);
Texture2D terrainLayerNormal1 : register(t1, space3);
Texture2D terrainLayerNormal2 : register(t2, space3);
Texture2D terrainLayerNormal3 : register(t3, space3);
Texture2D terrainLayerNormal4 : register(t4, space3);
Texture2D terrainLayerNormal5 : register(t5, space3);
Texture2D terrainLayerNormal6 : register(t6, space3);
Texture2D terrainLayerNormal7 : register(t7, space3);
Texture2D<float> terrainHeightMap : register(t8, space3); // 0~1 높이
Texture2D terrainSplatMap0 : register(t9, space3);        // 레이어 0~3 가중치 (RGBA)
Texture2D terrainSplatMap1 : register(t10, space3);       // 레이어 4~7 가중치 (RGBA)
Texture2D<float> terrainHoleMask : register(t11, space3); // 구멍 마스크 (1=Hole, 0=Solid)
Texture2D terrainLayerOrmh0 : register(t16, space3);
Texture2D terrainLayerOrmh1 : register(t17, space3);
Texture2D terrainLayerOrmh2 : register(t18, space3);
Texture2D terrainLayerOrmh3 : register(t19, space3);
Texture2D terrainLayerOrmh4 : register(t20, space3);
Texture2D terrainLayerOrmh5 : register(t21, space3);
Texture2D terrainLayerOrmh6 : register(t22, space3);
Texture2D terrainLayerOrmh7 : register(t23, space3);
Texture2D terrainLayerAlbedo0 : register(t8, space1);
Texture2D terrainLayerAlbedo1 : register(t9, space1);
Texture2D terrainLayerAlbedo2 : register(t10, space1);
Texture2D terrainLayerAlbedo3 : register(t11, space1);
Texture2D terrainLayerAlbedo4 : register(t12, space1);
Texture2D terrainLayerAlbedo5 : register(t13, space1);
Texture2D terrainLayerAlbedo6 : register(t14, space1);
Texture2D terrainLayerAlbedo7 : register(t15, space1);
#define BAM_TERRAIN_LAYER_TEX(name, idx) name##idx
#else
Texture2D terrainLayerNormal[8] : register(t0, space3);   // 레이어 0~7 접선 공간 노멀 (t0~t7, space3)
Texture2D<float> terrainHeightMap : register(t8, space3); // 0~1 높이
Texture2D terrainSplatMap0 : register(t9, space3);        // 레이어 0~3 가중치 (RGBA)
Texture2D terrainSplatMap1 : register(t10, space3);       // 레이어 4~7 가중치 (RGBA)
Texture2D<float> terrainHoleMask : register(t11, space3); // 구멍 마스크 (1=Hole, 0=Solid)
Texture2D terrainLayerOrmh[8] : register(t16, space3);    // 레이어 0~7 ORMH (t16~t23, space3: R=AO, G=Roughness, B=Metallic, A=Height)
Texture2D terrainLayerAlbedo[8] : register(t8, space1);   // 레이어 0~7 알베도 (t8~t15, space1)
#define BAM_TERRAIN_LAYER_TEX(name, idx) name[idx]
#endif

// 샘플러는 s0, space1 하나를 쓴다. 셰이더 그래프가 같은 레지스터에 materialSampler를 이미 선언했으면
// 포함하기 전에 TERRAIN_SAMPLER를 그 이름으로 정의한다(같은 레지스터 두 번 선언 방지).
#ifndef TERRAIN_SAMPLER
SamplerState terrainSampler : register(s0, space1);
#define TERRAIN_SAMPLER terrainSampler
#endif

// 픽셀마다 한 번 구하는 지형 값. TerrainBeginPixel로 채운다.
struct TerrainPixel
{
	float3 WorldPos;
	float3 WorldNormal;
	float3 WorldTangent;
	float3 WorldBitangent;
	float3 WorldDx;    // 분기 안 SampleGrad용 3D 월드 기울기(Planar/Triplanar 공용)
	float3 WorldDy;
	float4 Weights0;   // 정규화한 레이어 0~3 가중치
	float4 Weights1;   // 정규화한 레이어 4~7 가중치
	bool HasWeights;   // 칠한 가중치가 하나라도 있는가(없으면 레이어 0)
	float Slope;       // 1 평지, 0 수직
	float Height;      // 0~1 높이맵 값
	float Hole;        // 0~1 구멍 마스크(>= 0.5이면 절단)
	float CameraDist;  // 카메라와의 월드 거리(m)
	float MacroBlend;  // 원거리 매크로 타일링 혼합 계수(0~1)
};

// 미분·카메라 거리를 인자로 받는다. Compute(ColorBake)처럼 암묵 미분이 없는 곳에서 직접 부른다.
// 스플랫·구멍 텍스처는 밉이 1개라 SampleLevel(0)이 Sample과 같다.
TerrainPixel TerrainBeginPixelExplicit(float3 worldPos, float3 normal, float2 terrainUV, float3 worldDx, float3 worldDy, float cameraDist)
{
	TerrainPixel pixel;
	pixel.WorldPos = worldPos;
	pixel.WorldNormal = normalize(normal);
	const float3 baseTangent = mul((float3x3)terrainObject.WorldMatrix, float3(1.0f, 0.0f, 0.0f));
	float3 orthoTangent = baseTangent - dot(baseTangent, pixel.WorldNormal) * pixel.WorldNormal;
	if (dot(orthoTangent, orthoTangent) < 1e-6f)
		orthoTangent = cross(pixel.WorldNormal, float3(0.0f, 0.0f, 1.0f));
	pixel.WorldTangent = normalize(orthoTangent);
	pixel.WorldBitangent = cross(pixel.WorldNormal, pixel.WorldTangent);
	pixel.WorldDx = worldDx;
	pixel.WorldDy = worldDy;

	// 페인트가 합을 255로 맞추지만 양자화 오차를 고려해 다시 정규화한다.
	const float4 w0 = terrainSplatMap0.SampleLevel(TERRAIN_SAMPLER, terrainUV, 0.0f);
	const float4 w1 = terrainSplatMap1.SampleLevel(TERRAIN_SAMPLER, terrainUV, 0.0f);
	const float sum = dot(w0, 1.0f.xxxx) + dot(w1, 1.0f.xxxx);
	pixel.HasWeights = sum > 1e-4f;
	const float invSum = pixel.HasWeights ? 1.0f / sum : 0.0f;
	pixel.Weights0 = w0 * invSum;
	pixel.Weights1 = w1 * invSum;
	if (!pixel.HasWeights) pixel.Weights0 = float4(1.0f, 0.0f, 0.0f, 0.0f);

	pixel.Slope = saturate(pixel.WorldNormal.y);

	// 지형 UV(0~1)를 정점 격자로 바꿔 가장 가까운 높이를 읽는다(지형 이동·회전과 무관).
	uint width, height;
	terrainHeightMap.GetDimensions(width, height);
	const int2 texel = int2(saturate(terrainUV) * float2(width - 1, height - 1) + 0.5f);
	pixel.Height = terrainHeightMap.Load(int3(texel, 0));
	pixel.Hole = terrainHoleMask.SampleLevel(TERRAIN_SAMPLER, terrainUV, 0.0f);

	pixel.CameraDist = cameraDist;
	const float macroStart = terrainObject.TerrainShadingParams.z;
	const float macroEnd = terrainObject.TerrainShadingParams.w;
	const float macroStrength = saturate(terrainObject.TerrainShadingExtra.x);
	pixel.MacroBlend = (macroStrength > 1e-4f && macroEnd > macroStart)
		? saturate((pixel.CameraDist - macroStart) / (macroEnd - macroStart)) * macroStrength
		: 0.0f;
	return pixel;
}

TerrainPixel TerrainBeginPixel(float3 worldPos, float3 normal, float2 terrainUV)
{
	return TerrainBeginPixelExplicit(worldPos, normal, terrainUV, ddx(worldPos), ddy(worldPos), length(commonData.CameraPos - worldPos));
}

bool TerrainIsHole(TerrainPixel pixel)
{
	return pixel.Hole >= 0.5f;
}

float TerrainLayerRoughness(uint layer)
{
	return clamp(terrainObject.LayerPbrParams[layer].x, 0.04f, 1.0f);
}

float TerrainLayerMetallic(uint layer)
{
	return saturate(terrainObject.LayerPbrParams[layer].y);
}

bool TerrainLayerHasNormal(uint layer)
{
	return terrainObject.LayerPbrParams[layer].z > 0.5f;
}

uint TerrainLayerFlags(uint layer)
{
	return (uint)round(max(terrainObject.LayerPbrParams[layer].w, 0.0f));
}

bool TerrainLayerHasOrmh(uint layer)
{
	return (TerrainLayerFlags(layer) & 1u) != 0u;
}

bool TerrainLayerUseTriplanar(uint layer)
{
	return (TerrainLayerFlags(layer) & 2u) != 0u;
}

bool TerrainLayerUseStochasticTiling(uint layer)
{
	return (TerrainLayerFlags(layer) & 8u) != 0u;
}

float TerrainLayerWeight(TerrainPixel pixel, uint layer)
{
	return layer < 4 ? pixel.Weights0[layer] : pixel.Weights1[layer - 4];
}

float TerrainLayerTiling(uint layer)
{
	return max(terrainObject.LayerTiling[layer / 4][layer % 4], 0.01f);
}

float TerrainMacroTilingScale()
{
	return clamp(terrainObject.TerrainShadingParams.y, 0.05f, 1.0f);
}

int TerrainCliffLayerIndex()
{
	return terrainObject.TerrainShadingExtra.w < 0.0f ? -1 : clamp((int)(terrainObject.TerrainShadingExtra.w + 0.5f), 0, 7);
}

float TerrainCliffWeight(TerrainPixel pixel)
{
	if (TerrainCliffLayerIndex() < 0) return 0.0f;
	const float cosEnd = terrainObject.TerrainShadingExtra.y;
	const float cosStart = max(terrainObject.TerrainShadingExtra.z, cosEnd + 1e-4f);
	return 1.0f - smoothstep(cosEnd, cosStart, pixel.Slope);
}

float3 TerrainTriplanarWeights(float3 worldNormal)
{
	float3 w = pow(abs(worldNormal), 4.0f);
	return w / max(dot(w, 1.0f.xxx), 1e-5f);
}

float4 TerrainSampleAlbedoRawUV(uint layer, float2 uv, float2 dx, float2 dy)
{
	switch (layer)
	{
	case 0: return BAM_TERRAIN_LAYER_TEX(terrainLayerAlbedo, 0).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 1: return BAM_TERRAIN_LAYER_TEX(terrainLayerAlbedo, 1).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 2: return BAM_TERRAIN_LAYER_TEX(terrainLayerAlbedo, 2).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 3: return BAM_TERRAIN_LAYER_TEX(terrainLayerAlbedo, 3).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 4: return BAM_TERRAIN_LAYER_TEX(terrainLayerAlbedo, 4).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 5: return BAM_TERRAIN_LAYER_TEX(terrainLayerAlbedo, 5).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 6: return BAM_TERRAIN_LAYER_TEX(terrainLayerAlbedo, 6).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	default: return BAM_TERRAIN_LAYER_TEX(terrainLayerAlbedo, 7).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	}
}

float4 TerrainSampleNormalRawUV(uint layer, float2 uv, float2 dx, float2 dy)
{
	switch (layer)
	{
	case 0: return BAM_TERRAIN_LAYER_TEX(terrainLayerNormal, 0).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 1: return BAM_TERRAIN_LAYER_TEX(terrainLayerNormal, 1).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 2: return BAM_TERRAIN_LAYER_TEX(terrainLayerNormal, 2).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 3: return BAM_TERRAIN_LAYER_TEX(terrainLayerNormal, 3).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 4: return BAM_TERRAIN_LAYER_TEX(terrainLayerNormal, 4).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 5: return BAM_TERRAIN_LAYER_TEX(terrainLayerNormal, 5).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 6: return BAM_TERRAIN_LAYER_TEX(terrainLayerNormal, 6).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	default: return BAM_TERRAIN_LAYER_TEX(terrainLayerNormal, 7).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	}
}

float4 TerrainSampleOrmhRawUV(uint layer, float2 uv, float2 dx, float2 dy)
{
	switch (layer)
	{
	case 0: return BAM_TERRAIN_LAYER_TEX(terrainLayerOrmh, 0).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 1: return BAM_TERRAIN_LAYER_TEX(terrainLayerOrmh, 1).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 2: return BAM_TERRAIN_LAYER_TEX(terrainLayerOrmh, 2).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 3: return BAM_TERRAIN_LAYER_TEX(terrainLayerOrmh, 3).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 4: return BAM_TERRAIN_LAYER_TEX(terrainLayerOrmh, 4).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 5: return BAM_TERRAIN_LAYER_TEX(terrainLayerOrmh, 5).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	case 6: return BAM_TERRAIN_LAYER_TEX(terrainLayerOrmh, 6).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	default: return BAM_TERRAIN_LAYER_TEX(terrainLayerOrmh, 7).SampleGrad(TERRAIN_SAMPLER, uv, dx, dy);
	}
}

float4 TerrainSampleAlbedoAtScale(TerrainPixel pixel, uint layer, float scale)
{
	const float invTiling = scale / TerrainLayerTiling(layer);
	[branch] if (TerrainLayerUseTriplanar(layer))
	{
		const float3 tw = TerrainTriplanarWeights(pixel.WorldNormal);
		float4 accum = 0.0f.xxxx;
		[branch] if (tw.x > 0.01f)
			accum += TerrainSampleAlbedoRawUV(layer, pixel.WorldPos.zy * invTiling, pixel.WorldDx.zy * invTiling, pixel.WorldDy.zy * invTiling) * tw.x;
		[branch] if (tw.y > 0.01f)
			accum += TerrainSampleAlbedoRawUV(layer, pixel.WorldPos.xz * invTiling, pixel.WorldDx.xz * invTiling, pixel.WorldDy.xz * invTiling) * tw.y;
		[branch] if (tw.z > 0.01f)
			accum += TerrainSampleAlbedoRawUV(layer, pixel.WorldPos.xy * invTiling, pixel.WorldDx.xy * invTiling, pixel.WorldDy.xy * invTiling) * tw.z;
		return accum;
	}
	return TerrainSampleAlbedoRawUV(layer, pixel.WorldPos.xz * invTiling, pixel.WorldDx.xz * invTiling, pixel.WorldDy.xz * invTiling);
}

float3 TerrainDecodeNormalSample(float4 normalSample, bool isBC5)
{
	float3 tangentNormal;
	return TryDecodeTangentNormal(normalSample.xyz, isBC5, tangentNormal) ? normalize(tangentNormal) : float3(0.0f, 0.0f, 1.0f);
}

float3 TerrainSampleNormalAtScale(TerrainPixel pixel, uint layer, float scale)
{
	const float invTiling = scale / TerrainLayerTiling(layer);
	const bool isBC5 = (TerrainLayerFlags(layer) & 4u) != 0u;
	[branch] if (TerrainLayerUseTriplanar(layer))
	{
		// R4-2: 투영 축별 접선 노멀을 Whiteout 방식으로 월드 공간에 재배향한 뒤 합성하고, 지형 TBN 접선 공간으로 되돌린다.
		const float3 tw = TerrainTriplanarWeights(pixel.WorldNormal);
		float3 worldAccum = 0.0f.xxx;
		[branch] if (tw.x > 0.01f)
		{
			const float3 nX = TerrainDecodeNormalSample(TerrainSampleNormalRawUV(layer, pixel.WorldPos.zy * invTiling, pixel.WorldDx.zy * invTiling, pixel.WorldDy.zy * invTiling), isBC5);
			const float3 wX = float3(nX.z * pixel.WorldNormal.x, nX.y + pixel.WorldNormal.y, nX.x + pixel.WorldNormal.z);
			worldAccum += normalize(wX) * tw.x;
		}
		[branch] if (tw.y > 0.01f)
		{
			const float3 nY = TerrainDecodeNormalSample(TerrainSampleNormalRawUV(layer, pixel.WorldPos.xz * invTiling, pixel.WorldDx.xz * invTiling, pixel.WorldDy.xz * invTiling), isBC5);
			const float3 wY = float3(nY.x + pixel.WorldNormal.x, nY.z * pixel.WorldNormal.y, -nY.y + pixel.WorldNormal.z);
			worldAccum += normalize(wY) * tw.y;
		}
		[branch] if (tw.z > 0.01f)
		{
			const float3 nZ = TerrainDecodeNormalSample(TerrainSampleNormalRawUV(layer, pixel.WorldPos.xy * invTiling, pixel.WorldDx.xy * invTiling, pixel.WorldDy.xy * invTiling), isBC5);
			const float3 wZ = float3(nZ.x + pixel.WorldNormal.x, nZ.y + pixel.WorldNormal.y, nZ.z * pixel.WorldNormal.z);
			worldAccum += normalize(wZ) * tw.z;
		}
		const float lenSq = dot(worldAccum, worldAccum);
		const float3 worldN = lenSq > 1e-6f ? worldAccum * rsqrt(lenSq) : pixel.WorldNormal;
		return normalize(float3(dot(worldN, pixel.WorldTangent), dot(worldN, pixel.WorldBitangent), dot(worldN, pixel.WorldNormal)));
	}
	return TerrainDecodeNormalSample(TerrainSampleNormalRawUV(layer, pixel.WorldPos.xz * invTiling, pixel.WorldDx.xz * invTiling, pixel.WorldDy.xz * invTiling), isBC5);
}

// 레이어 하나의 알베도 × 색 배율. 원거리 매크로 타일링과 Triplanar 옵션을 반영한다.
float4 TerrainSampleRegularLayerAlbedo(TerrainPixel pixel, TerrainPixel detail, uint layer)
{
	float4 albedo = TerrainSampleAlbedoAtScale(detail, layer, 1.0f);
	[branch] if (pixel.MacroBlend > 0.01f)
	{
		const float4 macroAlbedo = TerrainSampleAlbedoAtScale(pixel, layer, TerrainMacroTilingScale());
		albedo = lerp(albedo, macroAlbedo, pixel.MacroBlend);
	}
	return albedo * terrainObject.LayerTint[layer];
}

// 레이어 하나의 접선 공간 노멀. 노멀 텍스처가 없거나 값이 비정상이면 기본 접선 노멀(0, 0, 1)을 반환한다.
float3 TerrainSampleLayerNormalTS(TerrainPixel pixel, TerrainPixel detail, uint layer)
{
	[branch] if (!TerrainLayerHasNormal(layer))
		return float3(0.0f, 0.0f, 1.0f);

	float3 n = TerrainSampleNormalAtScale(detail, layer, 1.0f);
	[branch] if (pixel.MacroBlend > 0.01f)
	{
		const float3 macroN = TerrainSampleNormalAtScale(pixel, layer, TerrainMacroTilingScale());
		n = normalize(lerp(n, macroN, pixel.MacroBlend));
	}
	return n;
}

// 레이어 하나의 ORMH(R=AO, G=Roughness, B=Metallic, A=Height). 텍스처 미지정 시 스칼라 PBR + fallbackHeight를 반환한다.
float4 TerrainSampleLayerOrmh(TerrainPixel pixel, uint layer, float fallbackHeight)
{
	[branch] if (!TerrainLayerHasOrmh(layer))
		return float4(1.0f, TerrainLayerRoughness(layer), TerrainLayerMetallic(layer), fallbackHeight);

	const float invTiling = 1.0f / TerrainLayerTiling(layer);
	float4 sampleVal;
	[branch] if (TerrainLayerUseTriplanar(layer))
	{
		const float3 tw = TerrainTriplanarWeights(pixel.WorldNormal);
		sampleVal = 0.0f.xxxx;
		[branch] if (tw.x > 0.01f)
			sampleVal += TerrainSampleOrmhRawUV(layer, pixel.WorldPos.zy * invTiling, pixel.WorldDx.zy * invTiling, pixel.WorldDy.zy * invTiling) * tw.x;
		[branch] if (tw.y > 0.01f)
			sampleVal += TerrainSampleOrmhRawUV(layer, pixel.WorldPos.xz * invTiling, pixel.WorldDx.xz * invTiling, pixel.WorldDy.xz * invTiling) * tw.y;
		[branch] if (tw.z > 0.01f)
			sampleVal += TerrainSampleOrmhRawUV(layer, pixel.WorldPos.xy * invTiling, pixel.WorldDx.xy * invTiling, pixel.WorldDy.xy * invTiling) * tw.z;
	}
	else
	{
		sampleVal = TerrainSampleOrmhRawUV(layer, pixel.WorldPos.xz * invTiling, pixel.WorldDx.xz * invTiling, pixel.WorldDy.xz * invTiling);
	}
	return float4(saturate(sampleVal.r), clamp(sampleVal.g, 0.04f, 1.0f), saturate(sampleVal.b), saturate(sampleVal.a));
}

uint TerrainTilingHash(int2 cell)
{
	uint hash = asuint(cell.x) * 0x8da6b343u ^ asuint(cell.y) * 0xd8163841u;
	hash = (hash ^ (hash >> 16u)) * 0x7feb352du;
	hash = (hash ^ (hash >> 15u)) * 0x846ca68bu;
	return hash ^ (hash >> 16u);
}



// 한 레이어의 전체 깊이에 해당하는 월드 이동량. 평면은 기존 접선 방향을 XZ에 대응시킨다.
float3 TerrainParallaxTravel(TerrainPixel pixel, uint layer, out int steps)
{
	steps = 0;
	if (!TerrainLayerHasOrmh(layer) || pixel.CameraDist >= 32.0f)
		return 0.0f.xxx;

	const float3 viewOffset = commonData.CameraPos - pixel.WorldPos;
	const float viewLenSq = dot(viewOffset, viewOffset);
	if (viewLenSq <= 1e-6f)
		return 0.0f.xxx;

	const float3 V = viewOffset * rsqrt(viewLenSq);
	const float facing = dot(V, pixel.WorldNormal);
	const float distFade = 1.0f - smoothstep(16.0f, 32.0f, pixel.CameraDist);
	const float scale = 0.04f * distFade * smoothstep(0.15f, 0.35f, facing);
	if (scale <= 1e-4f)
		return 0.0f.xxx;

	const bool tri = TerrainLayerUseTriplanar(layer);
	const bool multi = tri || TerrainLayerUseStochasticTiling(layer);
	steps = (int)lerp(multi ? 6.0f : 16.0f, multi ? 4.0f : 6.0f, saturate(facing));
	const float3 direction = tri ? V - pixel.WorldNormal * facing
		: float3(dot(V, pixel.WorldTangent), 0.0f, dot(V, -pixel.WorldBitangent));
	return direction * (TerrainLayerTiling(layer) * scale / max(facing, 0.15f));
}

// Triplanar는 세 투영면이 같은 월드 교차점을 공유한다. 평면은 타일 회전까지 반영한 UV에서 탐색한다.
float TerrainParallaxDepth(TerrainPixel pixel, uint layer, int steps, bool triplanar, float3 worldTravel,
	float2 uv, float2 uvTravel, float2 uvDx, float2 uvDy)
{
	if (steps == 0)
		return 0.0f;

	const float stepSize = rcp((float)steps);
	float previousGap = 0.0f;
	[loop] for (int i = 0; i <= steps; ++i)
	{
		const float depth = i * stepSize;
		float height;
		[branch] if (triplanar)
		{
			TerrainPixel probe = pixel;
			probe.WorldPos -= worldTravel * depth;
			height = TerrainSampleLayerOrmh(probe, layer, 0.0f).a;
		}
		else
		{
			height = TerrainSampleOrmhRawUV(layer, uv - uvTravel * depth, uvDx, uvDy).a;
		}
		const float gap = 1.0f - height - depth;
		if (gap <= 0.0f)
			return max(0.0f, depth - stepSize * saturate(-gap / max(previousGap - gap, 1e-6f)));
		previousGap = gap;
	}
	return 1.0f;
}

// 각 투영면의 UV, 미분, 시차 방향을 같은 타일 좌표계에서 처리한다.
void TerrainSampleTiledPlane(TerrainPixel pixel, uint layer, int steps, uint plane, float2 uv, float2 uvDx, float2 uvDy,
	float2 uvTravel, out float4 albedo, out float3 normal, out float4 ormh)
{
	// 절벽은 정삼각 격자를 써서 수평·수직으로 늘어서는 혼합 경계를 줄인다.
	const bool tri = TerrainLayerUseTriplanar(layer);
	const float2 grid = tri ? float2(uv.x - uv.y * 0.57735027f, uv.y * 1.15470054f) : uv * 0.5f;
	const int2 cell = int2(floor(grid));
	const float2 fraction = frac(grid);
	const float diagonal = fraction.x + fraction.y;
	const bool upper = diagonal > 1.0f;
	const int2 corners[3] = { cell + int2(1, 0), cell + int2(0, 1), cell + (upper ? int2(1, 1) : int2(0, 0)) };
	// Neighboring triangles share their two edge samples, so the pattern stays continuous across cell boundaries.
	float3 weights = upper ? float3(1.0f - fraction.y, 1.0f - fraction.x, diagonal - 1.0f)
		: float3(fraction, 1.0f - diagonal);
	weights = smoothstep(0.0f, 1.0f, weights);
	if (tri)
		weights = max(weights * weights - 0.002f, 0.0f);
	weights /= dot(weights, 1.0f.xxx);

	const bool hasNormal = TerrainLayerHasNormal(layer);
	const bool hasOrmh = TerrainLayerHasOrmh(layer);
	const bool isBC5 = (TerrainLayerFlags(layer) & 4u) != 0u;
	albedo = 0.0f.xxxx;
	normal = 0.0f.xxx;
	ormh = 0.0f.xxxx;
	[unroll] for (uint i = 0; i < 3; ++i)
	{
		[branch] if (weights[i] <= 0.0f)
			continue;
		const uint hash = TerrainTilingHash(corners[i] + int2(37, 71) * (int(plane) - 1));
		const float direction = (hash & (1u << 21u)) != 0u ? -1.0f : 1.0f;
		float2 axis = (hash & (1u << 20u)) != 0u ? float2(0.0f, -direction) : float2(direction, 0.0f);
		float scale = 1.0f;
		if (tri)
		{
			const float angle = float((hash >> 20u) & 255u) * (6.28318531f / 256.0f);
			sincos(angle, axis.y, axis.x);
			scale = lerp(0.84f, 1.16f, float(hash >> 28u) / 15.0f);
		}
		const float2x2 rotation = float2x2(axis.x, axis.y, -axis.y, axis.x);
		const float2x2 mapping = rotation * scale;
		const float2 offset = float2(hash & 1023u, (hash >> 10u) & 1023u) / 1024.0f;
		const float2 baseUV = mul(mapping, uv) + offset;
		const float2 mappedDx = mul(mapping, uvDx);
		const float2 mappedDy = mul(mapping, uvDy);
		const float2 mappedTravel = mul(mapping, uvTravel);
		// 기여도가 낮은 타일은 시차만 부드럽게 줄인다. 색·노멀·높이의 혼합 가중치는 유지한다.
		const float relief = smoothstep(0.06f, 0.16f, weights[i]);
		float2 mappedUV = baseUV;
		[branch] if (steps > 0 && relief > 0.0f)
		{
			const float2 ray = mappedTravel * relief;
			const float depth = TerrainParallaxDepth(pixel, layer, steps, false, 0.0f.xxx, baseUV, ray, mappedDx, mappedDy);
			mappedUV -= ray * depth;
		}
		albedo += weights[i] * TerrainSampleAlbedoRawUV(layer, mappedUV, mappedDx, mappedDy);
		[branch] if (hasNormal)
		{
			const float3 mappedNormal = TerrainDecodeNormalSample(TerrainSampleNormalRawUV(layer, mappedUV, mappedDx, mappedDy), isBC5);
			// XZ 투영에서만 노멀의 녹색 축이 V와 반대여서 역회전 방향이 달라진다.
			const float2 n = plane == 1u ? mul(rotation, mappedNormal.xy) : mul(mappedNormal.xy, rotation);
			normal += weights[i] * float3(n, mappedNormal.z);
		}
		[branch] if (hasOrmh)
			ormh += weights[i] * TerrainSampleOrmhRawUV(layer, mappedUV, mappedDx, mappedDy);
	}

	[branch] if (pixel.MacroBlend > 0.01f)
	{
		const float scale = TerrainMacroTilingScale();
		const float2 macroUV = uv * scale;
		const float2 macroDx = uvDx * scale;
		const float2 macroDy = uvDy * scale;
		albedo = lerp(albedo, TerrainSampleAlbedoRawUV(layer, macroUV, macroDx, macroDy), pixel.MacroBlend);
		[branch] if (hasNormal)
		{
			const float3 macroNormal = TerrainDecodeNormalSample(TerrainSampleNormalRawUV(layer, macroUV, macroDx, macroDy), isBC5);
			normal = lerp(normal, macroNormal, pixel.MacroBlend);
		}
		[branch] if (hasOrmh)
			ormh = lerp(ormh, TerrainSampleOrmhRawUV(layer, macroUV, macroDx, macroDy), pixel.MacroBlend);
	}

	albedo *= terrainObject.LayerTint[layer];
	const float normalLenSq = dot(normal, normal);
	normal = normalLenSq > 1e-6f ? normal * rsqrt(normalLenSq) : float3(0.0f, 0.0f, 1.0f);
	if (hasOrmh)
		ormh = float4(saturate(ormh.r), clamp(ormh.g, 0.04f, 1.0f), saturate(ormh.b), saturate(ormh.a));
	else
		ormh = float4(1.0f, TerrainLayerRoughness(layer), TerrainLayerMetallic(layer), dot(albedo.rgb, float3(0.299f, 0.587f, 0.114f)));
}

float2 TerrainPlaneUV(float3 p, uint plane)
{
	return plane == 0u ? p.zy : (plane == 1u ? p.xz : p.xy);
}

void TerrainSampleLayerSurface(TerrainPixel pixel, uint layer, out float4 albedo, out float3 normal, out float4 ormh)
{
	const float invTiling = 1.0f / TerrainLayerTiling(layer);
	const float2 uv = pixel.WorldPos.xz * invTiling;
	const float2 uvDx = pixel.WorldDx.xz * invTiling;
	const float2 uvDy = pixel.WorldDy.xz * invTiling;
	int steps;
	const float3 travel = TerrainParallaxTravel(pixel, layer, steps);
	const float2 uvTravel = travel.xz * invTiling;
	const bool triplanar = TerrainLayerUseTriplanar(layer);
	const bool stochastic = TerrainLayerUseStochasticTiling(layer);
	[branch] if (!stochastic)
	{
		TerrainPixel detail = pixel;
		detail.WorldPos -= travel * TerrainParallaxDepth(pixel, layer, steps, triplanar, travel, uv, uvTravel, uvDx, uvDy);
		albedo = TerrainSampleRegularLayerAlbedo(pixel, detail, layer);
		normal = TerrainSampleLayerNormalTS(pixel, detail, layer);
		ormh = TerrainSampleLayerOrmh(detail, layer, dot(albedo.rgb, float3(0.299f, 0.587f, 0.114f)));
		return;
	}
	[branch] if (!triplanar)
	{
		TerrainSampleTiledPlane(pixel, layer, steps, 1u, uv, uvDx, uvDy, uvTravel, albedo, normal, ormh);
		return;
	}

	const float3 N = pixel.WorldNormal;
	float3 weights = TerrainTriplanarWeights(N);
	weights = max(weights - 0.01f, 0.0f);
	weights /= dot(weights, 1.0f.xxx);
	albedo = 0.0f.xxxx;
	ormh = 0.0f.xxxx;
	float3 worldNormal = 0.0f.xxx;
	[loop] for (uint plane = 0; plane < 3; ++plane)
	{
		const float weight = weights[plane];
		[branch] if (weight <= 0.0f)
			continue;

		float4 color, material;
		float3 n;
		TerrainSampleTiledPlane(pixel, layer, steps, plane, TerrainPlaneUV(pixel.WorldPos, plane) * invTiling,
			TerrainPlaneUV(pixel.WorldDx, plane) * invTiling, TerrainPlaneUV(pixel.WorldDy, plane) * invTiling,
			TerrainPlaneUV(travel, plane) * invTiling, color, n, material);
		albedo += weight * color;
		ormh += weight * material;
		const float3 projected = plane == 0u ? float3(n.z * N.x, n.y + N.y, n.x + N.z)
			: (plane == 1u ? float3(n.x + N.x, n.z * N.y, -n.y + N.z) : float3(n.x + N.x, n.y + N.y, n.z * N.z));
		worldNormal += weight * normalize(projected);
	}
	normal = normalize(float3(dot(worldNormal, pixel.WorldTangent), dot(worldNormal, pixel.WorldBitangent), dot(worldNormal, N)));
}

// 절벽의 갈라진 면은 월드 공간에 고정한다. 픽셀보다 가는 틈은 폭을 넓히며 대비를 줄인다.
float TerrainRockJoint(TerrainPixel pixel, float3 axis, float phase, float strength, inout float3 slope)
{
	const float d = frac(dot(pixel.WorldPos, axis) + phase + 0.5f) - 0.5f;
	const float footprint = abs(dot(pixel.WorldDx, axis)) + abs(dot(pixel.WorldDy, axis));
	const float width = 0.009f + 0.5f * footprint;
	const float depth = strength * (0.009f / width);
	const float rim = 1.0f - smoothstep(width, width + 0.055f, abs(d));
	slope += normalize(axis) * (sign(d) * rim * depth);
	return depth * (1.0f - smoothstep(0.0f, width, abs(d)));
}

// 기존 ORMH와 노멀을 큰 스케일로 겹쳐 암반과 세부 결을 분리한다. 페인트 레이어에는 적용하지 않는다.
void TerrainSampleCliffSurface(TerrainPixel pixel, uint layer, out float4 color, out float3 normal, out float4 ormh)
{
	TerrainSampleLayerSurface(pixel, layer, color, normal, ormh);
	const float strength = saturate(terrainObject.TerrainShadingExtra.x * 2.0f);
	[branch] if (!TerrainLayerUseTriplanar(layer) || !TerrainLayerUseStochasticTiling(layer)
		|| !TerrainLayerHasOrmh(layer) || strength <= 0.0f)
		return;

	const float scale = TerrainMacroTilingScale();
	TerrainPixel rock = pixel;
	rock.WorldPos *= scale * 0.31f;
	rock.WorldDx *= scale * 0.31f;
	rock.WorldDy *= scale * 0.31f;
	const float mass = TerrainSampleLayerOrmh(rock, layer, 0.5f).a;
	// 큰 홈이 같은 높이에 늘어서지 않도록 암반 좌표와 밉 기울기를 함께 변형한다.
	const float3 frequency = float3(0.41f, 0.29f, 0.37f);
	float3 wave, derivative;
	sincos(pixel.WorldPos.yzx * frequency, wave, derivative);
	const float3 gradient = derivative * frequency * 1.15f;
	rock.WorldPos = (pixel.WorldPos + wave * 1.15f) * (scale * 0.83f) + float3(0.53f, 0.19f, 0.71f);
	rock.WorldDx = (pixel.WorldDx + gradient * pixel.WorldDx.yzx) * (scale * 0.83f);
	rock.WorldDy = (pixel.WorldDy + gradient * pixel.WorldDy.yzx) * (scale * 0.83f);
	const float block = TerrainSampleLayerOrmh(rock, layer, 0.5f).a;

	const float relief = 0.58f * mass + 0.42f * block;
	const float crest = smoothstep(0.25f, 0.76f, relief);
	const float cavity = 1.0f - smoothstep(0.12f, 0.40f, lerp(block, mass, 0.20f));
	float3 slope = 0.0f.xxx;
	const float warp = (mass - 0.5f) * 0.63f + (block - 0.5f) * 0.24f;
	const float bedding = TerrainRockJoint(pixel, float3(0.061f, 0.24f, -0.047f), warp, 1.0f - crest, slope);
	const float fracture = TerrainRockJoint(pixel, float3(0.17f, -0.042f, 0.13f), 0.37f - warp, cavity, slope);
	const float crack = max(bedding, fracture);

	const float3 tint = lerp(float3(0.48f, 0.54f, 0.60f), float3(1.22f, 1.14f, 1.02f), crest);
	color.rgb *= lerp(1.0f.xxx, tint * (1.0f - 0.28f * cavity - 0.52f * crack), strength);
	ormh.r *= 1.0f - strength * (0.22f * cavity + 0.55f * crack);
	ormh.g = saturate(ormh.g + strength * (0.07f * cavity - 0.08f * crest));
	// 암반 돌출부(crest)는 먼저 드러나고 절리·층리 틈(cavity·crack)은 풀·흙이 남도록 높이 채널에 반영한다.
	const float rockHeight = lerp(ormh.a, saturate(ormh.a * 0.62f + relief * 0.38f), strength * 0.75f);
	ormh.a = saturate(rockHeight - strength * (0.18f * cavity + 0.38f * crack));

	float2 bump = -float2(dot(slope, pixel.WorldTangent), dot(slope, pixel.WorldBitangent));
	[branch] if (TerrainLayerHasNormal(layer))
		bump += 1.35f * TerrainSampleNormalAtScale(rock, layer, 1.0f).xy;
	normal = normalize(float3(normal.xy + strength * bump * normal.z, normal.z));
}

float4 TerrainSampleLayer(TerrainPixel pixel, uint layer)
{
	float4 albedo;
	float3 unusedNormal;
	float4 unusedOrmh;
	TerrainSampleLayerSurface(pixel, layer, albedo, unusedNormal, unusedOrmh);
	return albedo;
}

float4 TerrainSampleCliffLayer(TerrainPixel pixel)
{
	const int idx = TerrainCliffLayerIndex();
	if (idx < 0)
		return float4(0.0f, 0.0f, 0.0f, 1.0f);
	float4 color, ormh;
	float3 normal;
	TerrainSampleCliffSurface(pixel, (uint)idx, color, normal, ormh);
	return color;
}

// 근거리 ORMH 높이·AO로부터 자갈 틈·암반 절리의 미세 차폐(G-Buffer Cavity: 0.5 중립, 그 아래는 틈새 자기 그림자)를 구한다.
float TerrainEvaluateMicroCavity(TerrainPixel pixel, float4 ormh)
{
	const float microFade = 1.0f - smoothstep(18.0f, 42.0f, pixel.CameraDist);
	if (microFade <= 0.001f)
		return 0.5f;
	const float pit = saturate((0.52f - ormh.a) * 1.45f) * (0.45f + 0.55f * (1.0f - ormh.r));
	const float aoCrevice = saturate((0.82f - ormh.r) * 1.15f);
	const float crevice = saturate(max(pit, aoCrevice * 0.75f)) * microFade;
	return clamp(0.5f - crevice * 0.34f, 0.12f, 0.5f);
}

// 절벽 가중치(0~1) 양 끝 경계(0→0, 1→1)를 정확히 보존하면서 바위 돌출부가 먼저 드러나고 틈새에 토양·식생이 남는 Height-Blend 계수를 계산한다.
float TerrainComputeCliffHeightBlend(float cliffWeight, float baseHeight, float cliffHeight)
{
	if (cliffWeight <= 0.0f) return 0.0f;
	if (cliffWeight >= 1.0f) return 1.0f;
	const float contrast = saturate(terrainObject.TerrainShadingParams.x);
	const float halfWidth = lerp(0.55f, 0.14f, contrast);
	const float baseScore = (1.0f - cliffWeight) * (1.0f + saturate(baseHeight));
	const float cliffScore = cliffWeight * (1.0f + saturate(cliffHeight));
	return smoothstep(-halfWidth, halfWidth, cliffScore - baseScore);
}

// 가중치가 있는 레이어의 알베도·접선 노멀·거칠기·금속성·AO·합성 높이·미세 Cavity를 Height-based Blending으로 섞는다.
void TerrainBlendLayersPBRDetail(TerrainPixel pixel, out float4 outAlbedo, out float3 outTangentNormal,
	out float outRoughness, out float outMetallic, out float outAO, out float outHeight, out float outCavity)
{
	float4 layerAlbedos[8];
	float3 layerNormals[8];
	float4 layerOrmhs[8];
	float rawWeights[8];
	float heightScores[8];
	float maxScore = -1.0f;

	[unroll] for (uint layer = 0; layer < 8; ++layer)
	{
		const float weight = TerrainLayerWeight(pixel, layer);
		rawWeights[layer] = weight;
		heightScores[layer] = -1.0f;
		layerAlbedos[layer] = 0.0f.xxxx;
		layerNormals[layer] = float3(0.0f, 0.0f, 1.0f);
		layerOrmhs[layer] = float4(1.0f, 0.85f, 0.0f, 0.5f);

		[branch] if (weight > 0.004f)
		{
			float4 albedo;
			float3 normal;
			float4 ormh;
			TerrainSampleLayerSurface(pixel, layer, albedo, normal, ormh);
			layerAlbedos[layer] = albedo;
			layerNormals[layer] = normal;
			layerOrmhs[layer] = ormh;
			const float score = weight + ormh.a * saturate(weight * 4.0f);
			heightScores[layer] = score;
			maxScore = max(maxScore, score);
		}
	}

	const float contrast = saturate(terrainObject.TerrainShadingParams.x);
	const bool useHeightBlend = (contrast > 1e-4f && maxScore > 0.0f);
	const float depth = lerp(0.5f, 0.02f, contrast);

	outAlbedo = 0.0f.xxxx;
	outTangentNormal = 0.0f.xxx;
	outRoughness = 0.0f;
	outMetallic = 0.0f;
	outAO = 0.0f;
	outHeight = 0.0f;
	outCavity = 0.0f;
	float weightSum = 0.0f;

	[unroll] for (uint i = 0; i < 8; ++i)
	{
		if (rawWeights[i] <= 0.0f) continue;
		const float w = useHeightBlend ? max(heightScores[i] - (maxScore - depth), 0.0f) : rawWeights[i];
		if (w <= 0.0f) continue;
		outAlbedo += layerAlbedos[i] * w;
		outTangentNormal += layerNormals[i] * w;
		outAO += layerOrmhs[i].r * w;
		outRoughness += layerOrmhs[i].g * w;
		outMetallic += layerOrmhs[i].b * w;
		outHeight += layerOrmhs[i].a * w;
		const float layerCavity = TerrainLayerHasOrmh(i) ? TerrainEvaluateMicroCavity(pixel, layerOrmhs[i]) : 0.5f;
		outCavity += layerCavity * w;
		weightSum += w;
	}

	if (weightSum > 1e-6f)
	{
		const float invSum = 1.0f / weightSum;
		outAlbedo *= invSum;
		outRoughness *= invSum;
		outMetallic *= invSum;
		outAO *= invSum;
		outHeight *= invSum;
		outCavity *= invSum;
	}
	else
	{
		outAO = 1.0f;
		outRoughness = 0.85f;
		outHeight = 0.5f;
		outCavity = 0.5f;
	}

	const float normalLenSq = dot(outTangentNormal, outTangentNormal);
	outTangentNormal = normalLenSq > 1e-6f ? outTangentNormal * rsqrt(normalLenSq) : float3(0.0f, 0.0f, 1.0f);
}

void TerrainBlendLayersPBR(TerrainPixel pixel, out float4 outAlbedo, out float3 outTangentNormal, out float outRoughness, out float outMetallic, out float outAO)
{
	float unusedHeight, unusedCavity;
	TerrainBlendLayersPBRDetail(pixel, outAlbedo, outTangentNormal, outRoughness, outMetallic, outAO, unusedHeight, unusedCavity);
}

// 하위 호환 4-출력 오버로드.
void TerrainBlendLayersPBR(TerrainPixel pixel, out float4 outAlbedo, out float3 outTangentNormal, out float outRoughness, out float outMetallic)
{
	float unusedAO, unusedHeight, unusedCavity;
	TerrainBlendLayersPBRDetail(pixel, outAlbedo, outTangentNormal, outRoughness, outMetallic, unusedAO, unusedHeight, unusedCavity);
}

// 가중치가 있는 레이어 알베도만 합성(셰이더 그래프 Terrain.LayerBlend 노드 공용).
float4 TerrainBlendLayers(TerrainPixel pixel)
{
	float4 color;
	float3 unusedNormal;
	float unusedRoughness, unusedMetallic, unusedAO, unusedHeight, unusedCavity;
	TerrainBlendLayersPBRDetail(pixel, color, unusedNormal, unusedRoughness, unusedMetallic, unusedAO, unusedHeight, unusedCavity);
	return color;
}

#endif
