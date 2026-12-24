#include "common.hlsli"
#include "worldPosition.hlsli"

// b0, space3 (RHI CBV slot 2) — 96 bytes
cbuffer MpmCompositeParams : register(b0, space3)
{
    float4 BaseColorAndIor;         // rgb: base jelly color, w: refractive index (1.33..1.52)
    float4 DeepColorAndDispersion;  // rgb: thick core absorption tint, w: chromatic dispersion
    float4 LightDirAndIntensity;    // xyz: sun direction (towards sun), w: intensity
    float4 LightColorAndMode;       // rgb: sun color, w: shading mode (0 = Realistic Glass/Jelly, 1 = Stylized Gel)
    float4 SurfaceParams;           // x: glossiness, y: hasEnvCube (>0.5), z: time, w: translucentDepthAvailable
};

Texture2D<float4> gScene            : register(t0, space3);
Texture2D<float>  gSceneDepth       : register(t1, space3);
Texture2D<float>  gTranslucentDepth : register(t4, space3);
Texture2D<float>  gMpmDepth         : register(t5, space3);
Texture2D<float2> gMpmAttr          : register(t6, space3);
TextureCube<float4> gEnvPrefiltered : register(t11, space3);
SamplerState g_PassSampler          : register(s0, space3);

struct PSInput
{
    float4 Position : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

float3 ReconstructViewPos(float2 uv, float linearZ)
{
    float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    float4 farWorld = mul(commonData.InvViewProjection, float4(ndc, 0.5f, 1.0f));
    float3 worldRay = normalize(farWorld.xyz / max(farWorld.w, 1e-5f) - commonData.CameraPos);
    float3 viewRay = mul((float3x3)commonData.View, worldRay);
    return viewRay * (linearZ / max(viewRay.z, 1e-4f));
}

bool IsValidZ(float z)
{
    return z > 0.01f && z < 5000.0f;
}

float SampleDepthEdgeAware(float2 uv, uint2 size, out float coverage, out float2 attrOut)
{
    float2 pixel = uv * float2(size) - 0.5f;
    int2 base = int2(floor(pixel));
    float2 f = frac(pixel);
    int2 hi = int2(size) - 1;

    int2 c00 = clamp(base, int2(0, 0), hi);
    int2 c10 = clamp(base + int2(1, 0), int2(0, 0), hi);
    int2 c01 = clamp(base + int2(0, 1), int2(0, 0), hi);
    int2 c11 = clamp(base + int2(1, 1), int2(0, 0), hi);

    float4 depths = float4(
        gMpmDepth.Load(int3(c00, 0)),
        gMpmDepth.Load(int3(c10, 0)),
        gMpmDepth.Load(int3(c01, 0)),
        gMpmDepth.Load(int3(c11, 0)));
    float4 weights = float4(
        (1.0f - f.x) * (1.0f - f.y),
        f.x * (1.0f - f.y),
        (1.0f - f.x) * f.y,
        f.x * f.y);

    float zSum = 0.0f;
    float wSum = 0.0f;
    float2 aSum = float2(0.0f, 0.0f);
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float d = (i == 0) ? depths.x : ((i == 1) ? depths.y : ((i == 2) ? depths.z : depths.w));
        float w = (i == 0) ? weights.x : ((i == 1) ? weights.y : ((i == 2) ? weights.z : weights.w));
        if (IsValidZ(d))
        {
            int2 coord = (i == 0) ? c00 : ((i == 1) ? c10 : ((i == 2) ? c01 : c11));
            zSum += d * w;
            aSum += gMpmAttr.Load(int3(coord, 0)) * w;
            wSum += w;
        }
    }
    coverage = wSum;
    if (wSum <= 1e-4f)
    {
        attrOut = float2(0.0f, 0.0f);
        return 1.0e6f;
    }
    attrOut = aSum / wSum;
    return zSum / wSum;
}

float Hash31(float3 p)
{
    p = frac(p * 0.1031f);
    p += dot(p, p.yzx + 33.33f);
    return frac((p.x + p.y) * p.z);
}

// 내부 미세 기포 + 굴절 코스틱 패턴 (3D 셀룰러 근사)
float InternalBubbleSparkle(float3 worldPos, float3 viewDir, float time)
{
    float3 q = worldPos * 9.5f + float3(0.0f, -time * 0.35f, 0.0f);
    float3 cell = floor(q);
    float3 f = frac(q);
    float minD = 1.0f;
    [unroll]
    for (int z = 0; z <= 1; ++z)
    {
        [unroll]
        for (int y = 0; y <= 1; ++y)
        {
            [unroll]
            for (int x = 0; x <= 1; ++x)
            {
                float3 nCell = cell + float3(x, y, z);
                float h = Hash31(nCell);
                float3 center = float3(x, y, z) + float3(h, frac(h * 17.3f), frac(h * 41.7f)) * 0.72f + 0.14f;
                float d = length(f - center);
                minD = min(minD, d);
            }
        }
    }
    float bubble = smoothstep(0.19f, 0.06f, minD);
    return bubble * (0.45f + 0.55f * abs(viewDir.y));
}

float3 SampleSkyOrEnv(float3 reflDir, float roughness)
{
    if (SurfaceParams.y > 0.5f)
    {
        return gEnvPrefiltered.SampleLevel(g_PassSampler, reflDir, roughness * 4.0f).rgb;
    }
    float t = saturate(reflDir.y * 0.5f + 0.5f);
    float3 groundCol = float3(0.18f, 0.22f, 0.28f);
    float3 horizonCol = float3(0.62f, 0.74f, 0.86f);
    float3 zenithCol = float3(0.24f, 0.46f, 0.82f);
    float3 sky = (t < 0.5f) ? lerp(groundCol, horizonCol, t * 2.0f) : lerp(horizonCol, zenithCol, (t - 0.5f) * 2.0f);
    return sky * 1.15f;
}

float4 main(PSInput input) : SV_TARGET
{
    uint mpmW = 0u, mpmH = 0u;
    gMpmDepth.GetDimensions(mpmW, mpmH);
    if (mpmW == 0u || mpmH == 0u)
        discard;

    float2 uv = input.TexCoord;
    uint2 mpmSize = uint2(mpmW, mpmH);
    float coverage = 0.0f;
    float2 attr = float2(0.0f, 0.0f);
    float depth = SampleDepthEdgeAware(uv, mpmSize, coverage, attr);
    if (!IsValidZ(depth) || coverage < 0.08f)
        discard;

    // 1. 씬 불투명 깊이(gSceneDepth)와 정밀 오클루전 판정 (벽·바닥·상자 뒤에서 정확히 가려짐)
    float occlusionFade = 1.0f;
    float sceneViewZ = 1.0e5f;
    float ndcDepth = gSceneDepth.SampleLevel(g_PassSampler, uv, 0.0f);
    if (ndcDepth < 0.99999f)
    {
        float3 opaqueWorld = ReconstructWorldPosition(uv, ndcDepth);
        sceneViewZ = mul(commonData.View, float4(opaqueWorld, 1.0f)).z;
        if (depth > sceneViewZ + 0.045f)
            discard;
        occlusionFade = smoothstep(-0.045f, 0.06f, sceneViewZ - depth);
    }

    // 2. Bilateral 깊이 미분으로 매끈한 뷰/월드 법선 복원
    float2 texel = 1.0f / float2(mpmW, mpmH);
    float tmpC;
    float2 tmpA;
    float dL = SampleDepthEdgeAware(uv - float2(texel.x, 0.0f), mpmSize, tmpC, tmpA);
    float dR = SampleDepthEdgeAware(uv + float2(texel.x, 0.0f), mpmSize, tmpC, tmpA);
    float dU = SampleDepthEdgeAware(uv - float2(0.0f, texel.y), mpmSize, tmpC, tmpA);
    float dD = SampleDepthEdgeAware(uv + float2(0.0f, texel.y), mpmSize, tmpC, tmpA);

    float3 posC = ReconstructViewPos(uv, depth);
    float3 posL = IsValidZ(dL) ? ReconstructViewPos(uv - float2(texel.x, 0.0f), dL) : posC;
    float3 posR = IsValidZ(dR) ? ReconstructViewPos(uv + float2(texel.x, 0.0f), dR) : posC;
    float3 posU = IsValidZ(dU) ? ReconstructViewPos(uv - float2(0.0f, texel.y), dU) : posC;
    float3 posD = IsValidZ(dD) ? ReconstructViewPos(uv + float2(0.0f, texel.y), dD) : posC;

    float3 ddx1 = posR - posC;
    float3 ddx2 = posC - posL;
    float3 ddx = (IsValidZ(dR) && (!IsValidZ(dL) || abs(ddx1.z) < abs(ddx2.z))) ? ddx1 : ddx2;

    float3 ddy1 = posD - posC;
    float3 ddy2 = posC - posU;
    float3 ddy = (IsValidZ(dD) && (!IsValidZ(dU) || abs(ddy1.z) < abs(ddy2.z))) ? ddy1 : ddy2;

    float3 viewNormal = normalize(cross(ddy, ddx) + float3(0.0f, 0.0f, -1e-4f));
    if (viewNormal.z > 0.0f)
        viewNormal = -viewNormal;
    float3 worldNormal = normalize(mul(viewNormal, (float3x3)commonData.View));
    float3 viewDir = normalize(mul(-normalize(posC), (float3x3)commonData.View));
    float3 hitWorld = commonData.CameraPos - viewDir * length(posC);

    float NdotV = saturate(dot(worldNormal, viewDir));
    float thickness = clamp(attr.x * 1.15f, 0.05f, 5.0f);
    float strain = saturate(attr.y);

    float3 sunDir = normalize(LightDirAndIntensity.xyz + float3(0.0f, 1e-4f, 0.0f));
    float sunIntensity = max(LightDirAndIntensity.w, 1.0f);
    float3 sunColor = max(LightColorAndMode.rgb, float3(0.85f, 0.90f, 0.96f));
    float3 halfVec = normalize(sunDir + viewDir);
    float NdotL = saturate(dot(worldNormal, sunDir));
    float NdotH = saturate(dot(worldNormal, halfVec));

    float3 baseCol = BaseColorAndIor.rgb;
    float3 deepCol = DeepColorAndDispersion.rgb;
    float ior = clamp(BaseColorAndIor.w, 1.15f, 1.65f);
    float f0 = pow((ior - 1.0f) / (ior + 1.0f), 2.0f);
    float fresnel = f0 + (1.0f - f0) * pow(1.0f - NdotV, 5.0f);
    float3 reflDir = reflect(-viewDir, worldNormal);
    float3 envRefl = SampleSkyOrEnv(reflDir, 1.0f - SurfaceParams.x);

    float3 finalColor = baseCol;
    float alpha = smoothstep(0.08f, 0.50f, coverage) * smoothstep(0.03f, 0.14f, attr.x) * occlusionFade;

    if (LightColorAndMode.w < 0.5f)
    {
        // =========================================================================
        // Mode 0: 리치한 Jell-O / 젤리 굴절형 (백화/과반사 억제 + 채도 높은 Beer-Lambert 투과 + 촉촉한 캐치라이트)
        // =========================================================================
        float disp = DeepColorAndDispersion.w;
        float refractStrength = 0.044f * (ior - 1.0f) * clamp(thickness * 0.70f, 0.35f, 1.35f);
        float2 refractOffset = float2(viewNormal.x, -viewNormal.y) * refractStrength;

        float2 uvR = saturate(uv + refractOffset * (1.0f - disp * 7.0f));
        float2 uvG = saturate(uv + refractOffset);
        float2 uvB = saturate(uv + refractOffset * (1.0f + disp * 8.0f));

        float3 bgRaw = gScene.SampleLevel(g_PassSampler, uv, 0.0f).rgb;
        float3 bgRefr = float3(
            gScene.SampleLevel(g_PassSampler, uvR, 0.0f).r,
            gScene.SampleLevel(g_PassSampler, uvG, 0.0f).g,
            gScene.SampleLevel(g_PassSampler, uvB, 0.0f).b);
        // 밝은 바닥/하늘 배경이 젤리 색을 하얗게 날리지 않도록 굴절 배경 휘도를 부드럽게 톤압축 후 젤리 색 필터링
        float3 bgSoft = bgRefr / (1.0f + bgRefr * 0.45f);
        float3 bg = lerp(bgRaw / (1.0f + bgRaw * 0.45f), bgSoft, smoothstep(0.04f, 0.24f, thickness));

        // Beer-Lambert 지수 두께 흡수 + 젤로 착색 필터 (얇은 가장자리=영롱한 연젤리, 두꺼운 배=깊고 탱글한 원색)
        float3 jellyFilter = lerp(float3(1.0f, 1.0f, 1.0f), baseCol, 0.72f);
        float3 absorptionCoeff = max(float3(1.0f, 1.0f, 1.0f) - baseCol, float3(0.12f, 0.12f, 0.12f)) * 2.85f;
        float3 transmittance = exp(-absorptionCoeff * (thickness * 0.90f + 0.22f)) * jellyFilter;

        // 젤로 내부 산란(SSS) + 역광 글로우 (젤리 특유의 속이 은은히 빛나는 느낌)
        float backScatter = pow(saturate(dot(viewDir, -sunDir + worldNormal * 0.45f)), 2.5f);
        float wrapDiff = saturate((dot(worldNormal, sunDir) + 0.65f) / 1.65f);
        float edgeGlow = pow(1.0f - NdotV, 2.2f);
        float3 coreJelly = lerp(baseCol * 0.92f, deepCol * 1.15f, saturate(thickness * 0.48f));
        float3 sss = lerp(coreJelly, baseCol * 1.32f, saturate(backScatter * 0.55f + edgeGlow * 0.42f))
                   * (0.48f + 0.52f * wrapDiff) * lerp(float3(1.0f, 1.0f, 1.0f), sunColor, 0.35f);

        // 내부 미세 기포 반짝임 (백화 방지를 위해 젤리 색 틴트 유지)
        float bubbles = InternalBubbleSparkle(hitWorld, viewDir, SurfaceParams.z);
        float3 internalGlow = lerp(baseCol, float3(1.0f, 1.0f, 1.0f), 0.35f) * bubbles * (0.24f + strain * 0.35f) * smoothstep(0.10f, 0.70f, thickness);

        // 절제된 프레넬 + 환경 반사 (과반사 백화 차단: 정면 ~2%, 외곽 최대 ~28%만 반사!)
        float jellyFresnel = clamp(fresnel * 0.48f, 0.015f, 0.28f);
        float3 envTint = lerp(envRefl, envRefl * baseCol * 1.15f, 0.45f) * 0.52f;

        // 촉촉한 젤리 캔디 캐치라이트 (좁고 선명한 습윤 하이라이트 1점 + 약한 보조 광택)
        float specSharp = pow(NdotH, 220.0f) * 1.35f;
        float specSoft = pow(NdotH, 32.0f) * 0.09f;
        float3 specular = lerp(float3(1.0f, 1.0f, 1.0f), sunColor, 0.25f) * (specSharp + specSoft);

        float3 refractedBody = bg * transmittance * 0.62f + sss * (0.58f + 0.42f * (1.0f - transmittance)) + internalGlow;
        finalColor = lerp(refractedBody, envTint, jellyFresnel) + specular;
    }
    else
    {
        // =========================================================================
        // Mode 1: 스타일라이즈드 귀여운 반투명 젤로 (선명한 젤리 색감 + 투명 굴절 + 캔디 하이라이트)
        // =========================================================================
        float2 refractUV = saturate(uv + float2(viewNormal.x, -viewNormal.y) * 0.018f);
        float3 bgRaw = gScene.SampleLevel(g_PassSampler, refractUV, 0.0f).rgb;
        float3 bg = bgRaw / (1.0f + bgRaw * 0.45f);

        float thickT = saturate(thickness * 0.55f);
        float wrapLight = saturate(dot(worldNormal, sunDir) * 0.55f + 0.58f);
        float celBand = lerp(0.76f, 1.10f, smoothstep(0.24f, 0.66f, wrapLight));
        float3 jellyTint = lerp(baseCol * 1.12f, deepCol * 1.18f, thickT * 0.68f) * celBand;

        float bodyOpacity = lerp(0.68f, 0.92f, thickT);
        float3 body = lerp(bg * lerp(float3(1.0f, 1.0f, 1.0f), baseCol, 0.72f), jellyTint, bodyOpacity);

        // 젤리 림 글로우 + 귀여운 습윤 캔디 하이라이트 (백화 없이 포인트 광택만!)
        float rim = pow(1.0f - NdotV, 2.8f);
        float3 rimGlow = lerp(baseCol, float3(1.0f, 1.0f, 1.0f), 0.42f) * rim * 0.58f;
        float specDot = smoothstep(0.962f, 0.986f, NdotH) * 0.95f + smoothstep(0.86f, 0.93f, NdotH) * 0.14f;
        float3 specular = float3(1.0f, 1.0f, 1.0f) * specDot;

        float edgeShade = lerp(0.74f, 1.0f, smoothstep(0.08f, 0.34f, NdotV));
        finalColor = body * edgeShade + rimGlow + specular;
    }

    return float4(finalColor, saturate(alpha));
}
