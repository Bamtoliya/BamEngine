// 바다 거스트너 파도. 표는 CPU가 OceanWavesComponent(JONSWAP)로 만들어 waterLighting(b1, space3)에 올린다.
// 식은 Engine/Source/Physics/Public/WaterSurface.h의 EvaluateDisplacement와 같아야 부력이 보이는 수면과 맞는다.
#ifndef BAM_OCEAN_WAVES_HLSLI
#define BAM_OCEAN_WAVES_HLSLI

#include "waterLighting.hlsli"
#include "bindlessSpace4.hlsli"

struct OceanSurface
{
    float3 Offset;    // 월드 변위(수평 + 수직)
    float3 Normal;    // 월드 법선(정규화 전)
    float3 Tangent;   // 월드 접선(정규화 전)
    float Jacobian;   // 수평 변위의 야코비안 행렬식. 1 미만이면 파도가 모이고 0 이하면 마루가 말린다.
    float FilteredSlopeVariance; // 화면 픽셀보다 짧아 끈 파도의 평균 제곱 기울기. 러프니스로 옮긴다.
};

// U3-1: 주기 타일 FFT 텍스처(space4 Bindless)를 경계 이음새 없이 정확히 쌍선형 래핑 샘플링한다.
float4 SampleOceanFftPeriodic(uint texIdx, float2 worldXZ, float patchSize, out uint outWidth)
{
    outWidth = 0u;
#if !defined(_WEBGPU_) && (defined(_DX12_) || defined(__spirv__))
    if (texIdx == 0xFFFFFFFFu || patchSize <= 1.0e-3f)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    uint width = 0u, height = 0u;
    g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].GetDimensions(width, height);
    if (width == 0u || height == 0u)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    outWidth = width;

    const float2 uv = frac(worldXZ / patchSize);
    const float2 p = uv * float2(width, height) - 0.5f;
    const float2 f = frac(p);
    const int2 base = int2(floor(p));
    const int w = int(width);
    const int h = int(height);
    const int x0 = ((base.x % w) + w) % w;
    const int y0 = ((base.y % h) + h) % h;
    const int x1 = (x0 + 1) % w;
    const int y1 = (y0 + 1) % h;

    const float4 c00 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(x0, y0, 0));
    const float4 c10 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(x1, y0, 0));
    const float4 c01 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(x0, y1, 0));
    const float4 c11 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(x1, y1, 0));
    return lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y);
#else
    return float4(0.0f, 0.0f, 0.0f, 0.0f);
#endif
}

// amplitudeScale: 모든 파도의 진폭 배율(R6c-3 수심 감쇠). 뾰족함 비 q는 원래 진폭으로 정해 모양을 유지하므로 변위·기울기가 배율에 비례한다.
OceanSurface EvaluateOcean(float2 originXZ, float time, float2 footprintDx, float2 footprintDy, float amplitudeScale)
{
    OceanSurface s;
    s.FilteredSlopeVariance = 0.0f;
    s.Offset = float3(0.0f, 0.0f, 0.0f);
    s.Normal = float3(0.0f, 1.0f, 0.0f);
    s.Tangent = float3(1.0f, 0.0f, 0.0f);

    // 야코비안 항: dOx/dx, dOz/dz, dOx/dz(= dOz/dx)
    float jxx = 0.0f;
    float jzz = 0.0f;
    float jxz = 0.0f;

    const uint waveCount = min(waterLighting.OceanWaveCount, (uint)OCEAN_MAX_WAVES);
    [loop]
    for (uint i = 0; i < waveCount; ++i)
    {
        const float4 shape = waterLighting.OceanWaveShape[i];
        const float2 d = normalize(shape.xy);
        const float wavelength = shape.z;
        const float steepness = waterLighting.OceanWaveMotion[i].x;
        const float k = 2.0f * 3.14159265f / wavelength;
        const float c = sqrt(9.81f / k);
        const float f = k * (dot(d, originXZ) - c * time) + waterLighting.OceanWaveMotion[i].y;
        const float q = steepness / (k * shape.w * 4.0f + 0.001f);
        const float a = shape.w * amplitudeScale;
        const float phaseFootprint = k * (abs(dot(d, footprintDx)) + abs(dot(d, footprintDy)));
        const float waveWeight = 1.0f - smoothstep(1.57079633f, 3.14159265f, phaseFootprint);
        const float cosF = cos(f) * waveWeight;
        const float sinF = sin(f) * waveWeight;
        s.FilteredSlopeVariance += (1.0f - waveWeight * waveWeight) * 0.5f * (k * a) * (k * a);

        s.Offset.x += q * a * d.x * cosF;
        s.Offset.y += a * sinF;
        s.Offset.z += q * a * d.y * cosF;

        const float wa = k * a;
        s.Normal.x -= d.x * wa * cosF;
        s.Normal.z -= d.y * wa * cosF;
        s.Normal.y -= q * wa * sinF;

        s.Tangent.x -= q * d.x * d.x * wa * sinF;
        s.Tangent.y += d.x * wa * cosF;
        s.Tangent.z -= q * d.x * d.y * wa * sinF;

        const float qwa = q * wa * sinF;
        jxx -= qwa * d.x * d.x;
        jzz -= qwa * d.y * d.y;
        jxz -= qwa * d.x * d.y;
    }

    s.Jacobian = (1.0f + jxx) * (1.0f + jzz) - jxz * jxz;

#if !defined(_WEBGPU_) && (defined(_DX12_) || defined(__spirv__))
    // U3-1: GPU FFT 오션 스펙트럼(space4 Bindless)을 Gerstner 스웰과 블렌딩해 다중 스케일 파랑·법선·야코비안을 합성한다.
    // (CPU 부력 완전 정합이 필요하면 WaterQuery::SampleUnified로 동일 FFT 솔버를 연동한다.)
    const float fftBlend = saturate(waterLighting.OceanFftBlend);
    [branch] if (fftBlend > 0.001f && waterLighting.OceanFftDispTex != 0xFFFFFFFFu && waterLighting.OceanFftNormJacTex != 0xFFFFFFFFu)
    {
        const float patchSize = max(waterLighting.OceanFftPatchSize, 4.0f);
        uint fftWidth = 0u;
        uint fftNormWidth = 0u;
        const float4 fftDisp = SampleOceanFftPeriodic(waterLighting.OceanFftDispTex, originXZ, patchSize, fftWidth);
        const float4 fftNormJac = SampleOceanFftPeriodic(waterLighting.OceanFftNormJacTex, originXZ, patchSize, fftNormWidth);
        if (fftWidth > 0u && fftNormWidth > 0u)
        {
            const float texelSize = patchSize / float(fftWidth);
            const float pixelSpan = max(length(footprintDx), length(footprintDy));
            const float fftNormalWeight = 1.0f - smoothstep(texelSize * 0.75f, texelSize * 3.0f, pixelSpan);

            s.Offset = lerp(s.Offset, fftDisp.xyz * amplitudeScale, fftBlend);

            const float2 gerstnerSlope = -s.Normal.xz / max(s.Normal.y, 0.08f);
            const float2 fftRawSlope = (-fftNormJac.xz / max(fftNormJac.y, 0.12f)) * amplitudeScale;
            const float2 blendedSlope = lerp(gerstnerSlope, fftRawSlope * fftNormalWeight, fftBlend);
            s.Normal = normalize(float3(-blendedSlope.x, 1.0f, -blendedSlope.y));
            s.Tangent = normalize(float3(1.0f, blendedSlope.x, 0.0f));
            s.FilteredSlopeVariance += fftBlend * (1.0f - fftNormalWeight * fftNormalWeight) * 0.25f * min(dot(fftRawSlope, fftRawSlope), 0.75f);

            const float fftJac = lerp(1.0f, fftNormJac.w, amplitudeScale);
            s.Jacobian = lerp(s.Jacobian, fftJac, fftBlend);
        }
    }
#endif

    return s;
}

OceanSurface EvaluateOcean(float2 originXZ, float time, float2 footprintDx, float2 footprintDy)
{
    return EvaluateOcean(originXZ, time, footprintDx, footprintDy, 1.0f);
}

OceanSurface EvaluateOcean(float2 originXZ, float time)
{
    return EvaluateOcean(originXZ, time, 0.0f.xx, 0.0f.xx, 1.0f);
}

// 정지 수심 depth(m)에서의 파도 진폭 배율(R6c-3). 쇄파 한계 H ≤ 0.78·d(H = 마루~골 ≈ 2 × 진폭 합)를 넘지 않게 줄인다.
// CPU WaterSurface::DepthWaveScale과 같은 식이다.
float OceanDepthWaveScale(float depth)
{
    float amplitudeSum = 0.0f;
    const uint waveCount = min(waterLighting.OceanWaveCount, (uint)OCEAN_MAX_WAVES);
    [loop]
    for (uint i = 0; i < waveCount; ++i)
        amplitudeSum += waterLighting.OceanWaveShape[i].w;
    return amplitudeSum > 0.0f ? saturate(0.39f * max(depth, 0.0f) / amplitudeSum) : 1.0f;
}

#if defined(_DX12_) || defined(__spirv__)
// 물체 항적 높이장(B1, waterWakeCS). g = 높이(m), ba = 높이의 XZ 기울기. 물 VS(변위)와 PS(법선)가 읽는다.
Texture2D<float4> g_WaterWake : register(t18, space3);
#endif

// 월드 XZ의 항적 높이(x, m)와 XZ 기울기(yz)를 쌍선형으로 읽는다. 버퍼가 없으면(DX12 외, 항적 없음) 0이다.
// 버퍼 가장자리는 시뮬레이션의 흡수 띠가 이미 0으로 줄여 둔다.
float3 WaterWakeSample(float2 worldXZ)
{
#if defined(_DX12_) || defined(__spirv__)
    const float4 wake = waterLighting.WakeHeight;
    if (wake.z <= 0.0f)
        return 0.0f.xxx;
    const float2 local = (worldXZ - wake.xy) / wake.z;
    if (any(local <= 0.0f) || any(local >= 1.0f))
        return 0.0f.xxx;
    uint width, height;
    g_WaterWake.GetDimensions(width, height);
    const float2 p = local * float2(width, height) - 0.5f;
    const float2 f = frac(p);
    const int2 base = int2(floor(p));
    const int2 last = int2(width, height) - 1;
    const float3 a = g_WaterWake.Load(int3(clamp(base, 0, last), 0)).gba;
    const float3 b = g_WaterWake.Load(int3(clamp(base + int2(1, 0), 0, last), 0)).gba;
    const float3 c = g_WaterWake.Load(int3(clamp(base + int2(0, 1), 0, last), 0)).gba;
    const float3 d = g_WaterWake.Load(int3(clamp(base + int2(1, 1), 0, last), 0)).gba;
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
#else
    return 0.0f.xxx;
#endif
}

// U3-3: 로컬 2D 천수 방정식(SWE) 표면 맵(space4 Bindless)에서 높이 변화(x, m), XZ 기울기(yz), 도메인 블렌드 마스크(w)를 샘플링한다.
float4 SampleShallowWater2D(float2 worldXZ)
{
#if !defined(_WEBGPU_) && (defined(_DX12_) || defined(__spirv__))
    const float4 domain = waterLighting.ShallowWaterDomain;
    const uint texIdx = waterLighting.ShallowWaterSurfaceTex;
    if (domain.z <= 0.0f || domain.w <= 0.0f || texIdx == 0xFFFFFFFFu)
        return 0.0f.xxxx;
    const float2 local = (worldXZ - domain.xy) / domain.zw;
    if (any(local <= 0.0f) || any(local >= 1.0f))
        return 0.0f.xxxx;

    uint width = 0u, height = 0u;
    g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].GetDimensions(width, height);
    if (width < 2u || height < 2u)
        return 0.0f.xxxx;

    const float2 p = local * float2(width, height) - 0.5f;
    const float2 f = frac(p);
    const int2 base = int2(floor(p));
    const int2 last = int2(width, height) - 1;

    const float h00 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base, 0, last), 0)).r;
    const float h10 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(1, 0), 0, last), 0)).r;
    const float h01 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(0, 1), 0, last), 0)).r;
    const float h11 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(1, 1), 0, last), 0)).r;
    const float eta = lerp(lerp(h00, h10, f.x), lerp(h01, h11, f.x), f.y);

    // 축별 정확한 셀 크기로 4코너 중앙 차분을 쌍선형 보간해 셀 경계 법선 각짐(Faceting)과 직사각형 왜곡을 방지한다.
    const float2 cellSizeXZ = max(domain.zw / float2(width, height), 0.05f.xx);
    const float2 invTwoCell = 0.5f / cellSizeXZ;
    const float hL0 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(-1, 0), 0, last), 0)).r;
    const float hR0 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(2, 0), 0, last), 0)).r;
    const float hL1 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(-1, 1), 0, last), 0)).r;
    const float hR1 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(2, 1), 0, last), 0)).r;
    const float hD0 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(0, -1), 0, last), 0)).r;
    const float hU0 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(0, 2), 0, last), 0)).r;
    const float hD1 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(1, -1), 0, last), 0)).r;
    const float hU1 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(1, 2), 0, last), 0)).r;

    const float dhdx = lerp(lerp(h10 - hL0, hR0 - h00, f.x), lerp(h11 - hL1, hR1 - h01, f.x), f.y) * invTwoCell.x;
    const float dhdz = lerp(lerp(h01 - hD0, h11 - hD1, f.x), lerp(hU0 - h00, hU1 - h10, f.x), f.y) * invTwoCell.y;

    const float minEdge = min(min(local.x, 1.0f - local.x), min(local.y, 1.0f - local.y));
    const float edgeFade = smoothstep(0.0f, 0.06f, minEdge);
    return float4(float3(eta, dhdx, dhdz) * edgeFade, edgeFade);
#else
    return 0.0f.xxxx;
#endif
}

// 2D 해안선 SDF(space4 Bindless): x = 벽까지 부호 있는 거리(m, >0 물 / <=0 육지·바위), yz = 벽→물 단위 법선 XZ, w = 도메인 유효 가중치(0..1).
float4 SampleWaterShoreSdf(float2 worldXZ)
{
#if !defined(_WEBGPU_) && (defined(_DX12_) || defined(__spirv__))
    const float4 domain = waterLighting.ShoreSdfDomain;
    const uint texIdx = waterLighting.ShoreSdfTex;
    if (domain.z <= 0.0f || texIdx == 0xFFFFFFFFu)
        return float4(1000.0f, 0.0f, 0.0f, 0.0f);
    const float2 local = (worldXZ - domain.xy) / domain.z;
    if (any(local <= 0.0f) || any(local >= 1.0f))
        return float4(1000.0f, 0.0f, 0.0f, 0.0f);

    uint width = 0u, height = 0u;
    g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].GetDimensions(width, height);
    if (width < 2u || height < 2u)
        return float4(1000.0f, 0.0f, 0.0f, 0.0f);

    const float2 p = local * float2(width, height) - 0.5f;
    const float2 f = frac(p);
    const int2 base = int2(floor(p));
    const int2 last = int2(width, height) - 1;

    const float4 s00 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base, 0, last), 0));
    const float4 s10 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(1, 0), 0, last), 0));
    const float4 s01 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(0, 1), 0, last), 0));
    const float4 s11 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(1, 1), 0, last), 0));
    const float4 s = lerp(lerp(s00, s10, f.x), lerp(s01, s11, f.x), f.y);
    const float nLen = length(s.gb);
    const float2 n = nLen > 1.0e-4f ? (s.gb / nLen) : float2(0.0f, 0.0f);
    const float edgeDist = min(min(local.x, 1.0f - local.x), min(local.y, 1.0f - local.y)) * domain.z;
    const float weight = smoothstep(0.0f, 8.0f, edgeDist) * step(1.0e-4f, nLen);
    return float4(s.r, n.x, n.y, weight);
#else
    return float4(1000.0f, 0.0f, 0.0f, 0.0f);
#endif
}

#endif
