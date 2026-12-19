// P5-2: 하이브리드 Hi-Z Screen-Space Reflection + 3단 반사 폴백 합성 (DirectX12 전용)
// RT 반사 결과(있으면)를 1순위로 유지하고, RT 미스·지형·비DXR 영역을 SSR로 보완한다.
// 최종 출력(RGBA16F)은 Premultiplied (rgb = radiance * alpha, a = alpha)이며 lightingPS에서 Probe 감쇠 IBL과 합성된다.
#include "common.hlsli"
#include "shading_flags.hlsli"
#include "bindlessSpace4.hlsli"
#include "worldPosition.hlsli"

Texture2D gDiffuse : register(t0, space3);
Texture2D gNormal : register(t1, space3);
Texture2D gPBR : register(t2, space3);
Texture2D<float> gDepth : register(t4, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gSsrOutput : register(u2, space3);

struct SsrParams
{
	float4x4 PrevViewProj;
	uint4 TextureIndices;   // x: PrevSceneColorIdx, y: RtReflectionIdx, z: HiZIdx, w: Flags (bit0=PrevColor, bit1=RT, bit2=HiZ)
	float4 ScreenAndParams; // x: width, y: height, z: maxRoughness, w: maxDistance
};
ConstantBuffer<SsrParams> gSsr : register(b1, space3);

static const uint SSR_FLAG_PREV_COLOR = 1u;
static const uint SSR_FLAG_RT_REFLECTION = 2u;
static const uint SSR_FLAG_HIZ = 4u;

static const uint SSR_STEPS = 32u;
static const uint SSR_BINARY_STEPS = 5u;

float ProjectToScreenUV(float3 worldPos, out float2 uv, out float ndcZ)
{
	const float4 clip = mul(commonData.ViewProjection, float4(worldPos, 1.0f));
	if (clip.w <= 1e-4f)
	{
		uv = float2(-1.0f, -1.0f);
		ndcZ = 1.0f;
		return -1.0f;
	}
	const float invW = rcp(clip.w);
	const float3 ndc = clip.xyz * invW;
	uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
	ndcZ = ndc.z;
	return mul(commonData.View, float4(worldPos, 1.0f)).z;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	const uint2 size = uint2(gSsr.ScreenAndParams.xy);
	if (id.x >= size.x || id.y >= size.y)
		return;

	const int2 pixel = int2(id.xy);
#ifdef _WEBGPU_
	gSsrOutput[pixel] = float4(0.0f, 0.0f, 0.0f, 0.0f);
	return;
#else
	const uint flags = gSsr.TextureIndices.w;

	// 1. DXR RT 반사가 있으면 1순위로 먼저 읽는다.
	float4 rtRefl = float4(0.0f, 0.0f, 0.0f, 0.0f);
	if ((flags & SSR_FLAG_RT_REFLECTION) != 0u && gSsr.TextureIndices.y != 0xFFFFFFFFu)
	{
		rtRefl = g_BindlessTextures2D[NonUniformResourceIndex(gSsr.TextureIndices.y)].Load(int3(pixel, 0));
		if (any(isnan(rtRefl)) || any(isinf(rtRefl)))
			rtRefl = float4(0.0f, 0.0f, 0.0f, 0.0f);
		rtRefl.rgb = clamp(rtRefl.rgb, 0.0f, 65000.0f);
		rtRefl.a = saturate(rtRefl.a);
	}

	// RT 반사가 이미 픽셀을 완전히 덮었거나 이전 프레임 컬러가 없으면 그대로 통과한다.
	if (rtRefl.a >= 0.99f || (flags & SSR_FLAG_PREV_COLOR) == 0u || gSsr.TextureIndices.x == 0xFFFFFFFFu)
	{
		gSsrOutput[pixel] = rtRefl;
		return;
	}

	const float4 diffuse = gDiffuse.Load(int3(pixel, 0));
	if (diffuse.a < 0.01f)
	{
		gSsrOutput[pixel] = rtRefl;
		return;
	}

	const float4 normalSample = gNormal.Load(int3(pixel, 0));
	const uint shadingModel = UnpackShadingData(normalSample.a) & SHADING_MODEL_MASK;
	const float roughness = max(gPBR.Load(int3(pixel, 0)).r, 0.04f);
	const float maxRoughness = gSsr.ScreenAndParams.z;
	if (shadingModel == SHADING_MODEL_UNLIT || roughness >= maxRoughness)
	{
		gSsrOutput[pixel] = rtRefl;
		return;
	}

	const float2 invSize = 1.0f / float2(size);
	const float centerDepth = gDepth.Load(int3(pixel, 0));
	if (centerDepth >= 0.99999f)
	{
		gSsrOutput[pixel] = rtRefl;
		return;
	}
	const float3 worldPos = ReconstructWorldPositionFromPixel(pixel, invSize, centerDepth);
	const float3 normal = normalize(normalSample.rgb * 2.0f - 1.0f);
	const float3 viewVec = commonData.CameraPos - worldPos;
	const float camDist = length(viewVec);
	if (camDist <= 1e-4f)
	{
		gSsrOutput[pixel] = rtRefl;
		return;
	}

	const float3 V = viewVec / camDist;
	const float3 R = reflect(-V, normal);

	// 카메라를 정면으로 마주하는 반사는 화면 뒤에 가려진 정보라 신뢰도가 낮으므로 페이드한다.
	const float facingFade = 1.0f - smoothstep(0.35f, 0.85f, dot(R, V));
	if (facingFade <= 0.001f)
	{
		gSsrOutput[pixel] = rtRefl;
		return;
	}

	const float maxDistance = gSsr.ScreenAndParams.w;
	const float jitter = InterleavedGradientNoise(float2(id.xy));
	const float3 rayOrigin = worldPos + normal * clamp(camDist * 0.004f, 0.03f, 0.35f);

	const bool hasHiZ = (flags & SSR_FLAG_HIZ) != 0u && gSsr.TextureIndices.z != 0xFFFFFFFFu;
	uint hizW = 1u, hizH = 1u;
	if (hasHiZ)
		g_BindlessTextures2D[NonUniformResourceIndex(gSsr.TextureIndices.z)].GetDimensions(hizW, hizH);

	bool hit = false;
	float prevT = 0.0f;
	float hitT = 0.0f;
	float2 hitUV = float2(0.0f, 0.0f);

	// 2. 지수적 간격 32-Step 스크린 공간 레이마칭 (근거리 정밀 + 원거리 도달)
	for (uint step = 0u; step < SSR_STEPS; ++step)
	{
		const float u = (float(step) + jitter) / float(SSR_STEPS);
		const float t = maxDistance * (u * u * 0.85f + u * 0.15f);
		const float3 samplePos = rayOrigin + R * t;

		float2 uv;
		float rayNdcZ;
		const float rayViewZ = ProjectToScreenUV(samplePos, uv, rayNdcZ);
		if (rayViewZ <= 0.0f || any(uv < 0.0f) || any(uv > 1.0f))
			break;

		// Hi-Z 8x8 Max-Depth 조기 필터: 블록 내 가장 먼 표면(hizMaxZ)보다도 광선이 더 뒤에 있으면 교차 불가로 스킵한다.
		if (hasHiZ)
		{
			const int2 hizCoord = clamp(int2(uv * float2(hizW, hizH)), int2(0, 0), int2(int(hizW) - 1, int(hizH) - 1));
			const float hizMaxZ = g_BindlessTextures2D[NonUniformResourceIndex(gSsr.TextureIndices.z)].Load(int3(hizCoord, 0)).r;
			if (hizMaxZ < 0.9995f && rayNdcZ > hizMaxZ + 0.02f)
			{
				prevT = t;
				continue;
			}
		}

		const int2 samplePx = clamp(int2(uv * float2(size)), int2(0, 0), int2(size) - 1);
		const float sceneDepth = gDepth.Load(int3(samplePx, 0));
		if (sceneDepth >= 0.99999f)
		{
			prevT = t;
			continue;
		}

		const float sceneViewZ = ReconstructViewPosition((float2(samplePx) + 0.5f) * invSize, sceneDepth).z;
		const float depthDiff = rayViewZ - sceneViewZ;
		const float thickness = max(0.20f, (t - prevT) * 1.25f + rayViewZ * 0.02f);

		if (depthDiff > 0.02f && depthDiff < thickness)
		{
			hit = true;
			hitT = t;
			hitUV = uv;
			break;
		}
		prevT = t;
	}

	if (!hit)
	{
		gSsrOutput[pixel] = rtRefl;
		return;
	}

	// 3. 5-Step 이진 탐색으로 적중 지점 정밀화
	float lo = prevT;
	float hi = hitT;
	float3 hitWorldPos = rayOrigin + R * hitT;
	[unroll]
	for (uint b = 0u; b < SSR_BINARY_STEPS; ++b)
	{
		const float mid = 0.5f * (lo + hi);
		const float3 midPos = rayOrigin + R * mid;
		float2 midUV;
		float midNdcZ;
		const float midViewZ = ProjectToScreenUV(midPos, midUV, midNdcZ);
		if (midViewZ <= 0.0f || any(midUV < 0.0f) || any(midUV > 1.0f))
			break;

		const int2 midPx = clamp(int2(midUV * float2(size)), int2(0, 0), int2(size) - 1);
		const float midDepth = gDepth.Load(int3(midPx, 0));
		const float midSceneZ = ReconstructViewPosition((float2(midPx) + 0.5f) * invSize, midDepth).z;
		if (midDepth < 0.99999f && midViewZ > midSceneZ)
		{
			hi = mid;
			hitUV = midUV;
			hitWorldPos = ReconstructWorldPositionFromPixel(midPx, invSize, midDepth);
		}
		else
		{
			lo = mid;
		}
	}

	// 4. 이전 프레임 HDR 컬러 재투영 샘플링
	const float4 prevClip = mul(gSsr.PrevViewProj, float4(hitWorldPos, 1.0f));
	if (prevClip.w <= 1e-4f)
	{
		gSsrOutput[pixel] = rtRefl;
		return;
	}
	const float2 prevNdc = prevClip.xy / prevClip.w;
	const float2 prevUV = float2(prevNdc.x * 0.5f + 0.5f, 0.5f - prevNdc.y * 0.5f);
	const float edgeDist = min(min(prevUV.x, 1.0f - prevUV.x), min(prevUV.y, 1.0f - prevUV.y));
	if (edgeDist <= 0.0f)
	{
		gSsrOutput[pixel] = rtRefl;
		return;
	}

	float3 ssrColor = g_BindlessTextures2D[NonUniformResourceIndex(gSsr.TextureIndices.x)].SampleLevel(
		g_BindlessLinearSampler, prevUV, 0.0f).rgb;
	if (any(isnan(ssrColor)) || any(isinf(ssrColor)))
	{
		gSsrOutput[pixel] = rtRefl;
		return;
	}
	ssrColor = clamp(ssrColor, 0.0f, 65000.0f);

	// 5. 가장자리·거칠기·거리·시선 페이드 및 RT → SSR Premultiplied Over 합성
	const float edgeFade = smoothstep(0.0f, 0.08f, edgeDist);
	const float roughFade = 1.0f - smoothstep(maxRoughness * 0.55f, maxRoughness, roughness);
	const float distFade = 1.0f - smoothstep(maxDistance * 0.70f, maxDistance, hi);
	const float ssrAlpha = saturate(edgeFade * roughFade * distFade * facingFade);

	const float remain = saturate(1.0f - rtRefl.a);
	const float ssrWeight = remain * ssrAlpha;
	gSsrOutput[pixel] = float4(rtRefl.rgb + ssrColor * ssrWeight, saturate(rtRefl.a + ssrWeight));
#endif
}
