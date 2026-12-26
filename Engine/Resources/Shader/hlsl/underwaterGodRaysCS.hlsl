// Feature (5): Half-Resolution Volumetric Underwater God Rays (Light Shafts)
// Dispatched ONLY when UnderwaterImmersion > 0.001 and r.Underwater.GodRays is enabled (0.00 ms above water).
// Performs jittered volumetric sun-shaft raymarching with CSM shadow visibility and wave-refracted caustic curtains,
// followed by temporal reprojection + 3x3 groupshared neighborhood variance clamping to eliminate flicker & ghosting.
#include "common.hlsli"
#include "worldPosition.hlsli"

struct UnderwaterGodRaysParams
{
    float4x4 PrevViewProjection;     // 0
    float4x4 ShadowMatrices[3];      // 64
    float4 ShadowSplitsAndBias;      // 256
    float4 SunDirectionAndIntensity; // 272: xyz = world dir to sun, w = sun intensity
    float4 SunColorAndScatter;       // 288: rgb = sunColor * scatterTint, w = scattering coeff
    float4 WaterAbsorptionAndRestY;  // 304: rgb = extinction (a + bb), w = rest water Y
    float4 WaterSurfaceAndCaustics;  // 320: x = waveReach, y = causticStrength, z = rippleStrength, w = waveTime
    float4 RippleWindAndTile;        // 336: xy = normalized wind XZ, z = rippleSlopeVar, w = tileSize
    float4 PrevCameraPosAndMaxRange; // 352: xyz = prev camera pos, w = max raymarch range (m)
    float4 IntensityAndFlags;        // 368: x = godRaysIntensity, y = immersion, z = hasTranslucentDepth, w = hasRippleMap
    uint FullWidth;                  // 384
    uint FullHeight;                 // 388
    uint HalfWidth;                  // 392
    uint HalfHeight;                 // 396
    uint HistoryValid;               // 400
    uint FrameIndex;                 // 404
    uint HasShadowMap;               // 408
    uint CausticsEnabled;            // 412
};

ConstantBuffer<UnderwaterGodRaysParams> gGodRays : register(b0, space3);

Texture2D<float4> gRippleSlope : register(t0, space1);
SamplerState gRippleSampler : register(s0, space1);

Texture2D<float> gDepth : register(t0, space3);
Texture2D<float> gTranslucentDepth : register(t1, space3);
Texture2D<float> gShadow : register(t2, space3);
Texture2D<float4> gPrevGodRays : register(t3, space3);

[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gOutGodRays : register(u2, space3);

static const uint UNDERWATER_SHAFT_STEPS = 16u;
static const float UNDERWATER_WATER_F0 = 0.02f;
static const float UNDERWATER_PHASE_G = 0.80f;

groupshared float4 gsCurrent[8][8];

float UnderwaterFresnel(float nDotV)
{
    return UNDERWATER_WATER_F0 + (1.0f - UNDERWATER_WATER_F0) * pow(1.0f - saturate(nDotV), 5.0f);
}

float GodRaysIGN(float2 pixel, uint frameIndex)
{
    // R2 quasi-random temporal offset + Interleaved Gradient Noise for clean temporal convergence.
    const float2 temporalOffset = frac(float2(0.754877666f, 0.569840291f) * float(frameIndex & 63u)) * 64.0f;
    return frac(52.9829189f * frac(dot(pixel + temporalOffset, float2(0.06711056f, 0.00583715f))));
}

float2x2 GodRaysLayerRotation(float2 wind, uint layer)
{
    const float angle = (layer == 0u) ? -0.349066f : 0.453786f;
    const float s = sin(angle);
    const float c = cos(angle);
    const float2 dir = float2(wind.x * c - wind.y * s, wind.x * s + wind.y * c);
    return float2x2(dir.x, dir.y, -dir.y, dir.x);
}

float2 GodRaysHash22(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * float3(0.1031f, 0.1030f, 0.0973f));
    p3 += dot(p3, p3.yzx + 33.33f);
    return frac((p3.xx + p3.yz) * p3.zy);
}

float GodRaysVoronoiFilament(float2 uv, float phase)
{
    const float2 cell = floor(uv);
    const float2 fracUv = frac(uv);
    float d1 = 8.0f;
    float d2 = 8.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            const float2 neighbor = float2(float(x), float(y));
            const float2 rnd = GodRaysHash22(cell + neighbor);
            const float2 pt = neighbor + 0.5f + 0.42f * sin(phase + 6.2831853f * rnd) - fracUv;
            const float d = dot(pt, pt);
            if (d < d1)
            {
                d2 = d1;
                d1 = d;
            }
            else if (d < d2)
            {
                d2 = d;
            }
        }
    }
    const float edge = sqrt(d2) - sqrt(d1);
    return pow(saturate(1.0f - edge * 1.45f), 2.4f);
}

float SampleShadowCascadeLoad(float3 worldPos, uint cascade)
{
    const float4 clip = mul(gGodRays.ShadowMatrices[cascade], float4(worldPos, 1.0f));
    const float3 proj = clip.xyz / max(clip.w, 1.0e-4f);
    if (any(abs(proj.xy) > 1.0f) || proj.z < 0.0f || proj.z > 1.0f)
        return 1.0f;

    const float2 offset = float2(float(cascade % 2u), float(cascade / 2u)) * 0.5f;
    const float2 uv = proj.xy * float2(0.25f, -0.25f) + 0.25f + offset;
    uint shadowW = 0u, shadowH = 0u;
    gShadow.GetDimensions(shadowW, shadowH);
    if (shadowW == 0u || shadowH == 0u)
        return 1.0f;

    const float2 clampedUV = clamp(uv, offset + 0.5f / float2(shadowW, shadowH), offset + 0.5f - 0.5f / float2(shadowW, shadowH));
    const int2 coord = clamp(int2(clampedUV * float2(shadowW, shadowH)), int2(0, 0), int2(int(shadowW) - 1, int(shadowH) - 1));
    const float depth = gShadow.Load(int3(coord, 0));
    return (proj.z - max(gGodRays.ShadowSplitsAndBias.w, 1.0e-4f) <= depth) ? 1.0f : 0.0f;
}

float EvaluateShadowVisibility(float3 worldPos)
{
    if (gGodRays.HasShadowMap == 0u || gGodRays.ShadowSplitsAndBias.z <= 0.0f)
        return 1.0f;

    const float3 splits = gGodRays.ShadowSplitsAndBias.xyz;
    const float viewDepth = mul(commonData.View, float4(worldPos, 1.0f)).z;
    if (viewDepth <= 0.0f || viewDepth >= splits.z)
        return 1.0f;

    const uint cascade = (viewDepth > splits.y) ? 2u : ((viewDepth > splits.x) ? 1u : 0u);
    float vis = SampleShadowCascadeLoad(worldPos, cascade);
    const float blend = smoothstep(splits[cascade] * 0.85f, splits[cascade], viewDepth);
    if (blend > 0.0f)
        vis = lerp(vis, (cascade < 2u) ? SampleShadowCascadeLoad(worldPos, cascade + 1u) : 1.0f, blend);
    return vis;
}

float EvaluateShaftWaveCurtain(float3 worldPos, float depth, float3 sunTravel, float sunCosine, float marchDist)
{
    if (gGodRays.CausticsEnabled == 0u)
        return 1.0f;

    const float2 surfaceXZ = worldPos.xz - sunTravel.xz * (min(depth, 45.0f) / sunCosine);
    const float2 wind = gGodRays.RippleWindAndTile.xy;
    const float time = gGodRays.WaterSurfaceAndCaustics.w;
    const float tile = max(gGodRays.RippleWindAndTile.w, 2.0f);

    if (gGodRays.IntensityAndFlags.w > 0.5f && gGodRays.WaterSurfaceAndCaustics.y > 0.0f)
    {
        // Ripple slope curvature approximation matched to WaterCaustics for cohesive surface-to-volume curtains.
        float focusing = 0.0f;
        const float lod = clamp(log2(max(marchDist * 0.35f, 1.0f)) + 1.0f, 1.0f, 5.5f);
        const float texelStep = exp2(lod) / 512.0f;
        [unroll]
        for (uint i = 0u; i < 2u; ++i)
        {
            const float layerTile = tile * ((i == 0u) ? 1.0f : 1.618034f);
            const float2x2 toLayer = GodRaysLayerRotation(wind, i);
            const float speed = sqrt(9.81f * layerTile / (32.0f * 6.2831853f));
            const float2 uv = (mul(toLayer, surfaceXZ) - float2(speed * time, 0.0f)) / layerTile;
            const float4 c = gRippleSlope.SampleLevel(gRippleSampler, uv, lod);
            if (c.a < 0.5f)
                continue;
            const float2 u1 = gRippleSlope.SampleLevel(gRippleSampler, uv + float2(texelStep, 0.0f), lod).rg;
            const float2 v1 = gRippleSlope.SampleLevel(gRippleSampler, uv + float2(0.0f, texelStep), lod).rg;
            const float div = (u1.x - c.r) + (v1.y - c.g);
            focusing += div * (2.6f / max(texelStep * 64.0f, 0.05f));
        }
        const float strength = saturate(gGodRays.WaterSurfaceAndCaustics.y * 0.85f);
        return clamp(1.0f + focusing * strength * 0.65f, 0.25f, 2.4f);
    }

    // Procedural dual-layer wave caustic curtain fallback (works even without ripple map / in UnderwaterVolumeComponent).
    const float2x2 r0 = GodRaysLayerRotation(wind, 0u);
    const float2x2 r1 = GodRaysLayerRotation(wind, 1u);
    const float2 p0 = mul(r0, surfaceXZ) * 0.22f - float2(time * 0.28f, time * 0.07f);
    const float2 p1 = mul(r1, surfaceXZ) * 0.31f + float2(time * 0.19f, -time * 0.24f);
    const float f0 = GodRaysVoronoiFilament(p0, time * 0.75f);
    const float f1 = GodRaysVoronoiFilament(p1, time * 0.92f + 1.7f);
    const float curtain = saturate(0.55f * (f0 + f1) + 0.90f * f0 * f1);
    return lerp(0.45f, 2.25f, curtain);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID, uint3 groupId : SV_GroupID)
{
    const bool inBounds = (id.x < gGodRays.HalfWidth && id.y < gGodRays.HalfHeight);
    float3 currentShafts = float3(0.0f, 0.0f, 0.0f);
    float rayDist = 0.0f;
    float3 reprojWorldPos = commonData.CameraPos;
    float3 endpointWorldPos = commonData.CameraPos;

    if (inBounds)
    {
        const uint2 fullSize = uint2(max(gGodRays.FullWidth, 1u), max(gGodRays.FullHeight, 1u));
        const uint2 fullPixel = min(id.xy * 2u + uint2(1u, 1u), fullSize - uint2(1u, 1u));
        const float2 uv = (float2(fullPixel) + 0.5f) / float2(fullSize);

        const float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
        const float4 target = mul(commonData.InvViewProjection, float4(ndc, 0.5f, 1.0f));
        const float3 origin = commonData.CameraPos;
        const float3 ray = normalize(target.xyz / max(abs(target.w), 1.0e-5f) * (target.w < 0.0f ? -1.0f : 1.0f) - origin);

        const float maxRange = max(gGodRays.PrevCameraPosAndMaxRange.w, 1.0f);
        float distanceLimit = maxRange;

        const float ndcDepth = gDepth.Load(int3(fullPixel, 0));
        if (ndcDepth >= 0.0f && ndcDepth < 0.99999f)
        {
            const float3 surfacePos = ReconstructWorldPosition(uv, ndcDepth);
            distanceLimit = min(distanceLimit, max(dot(surfacePos - origin, ray), 0.0f));
        }

        if (gGodRays.IntensityAndFlags.z > 0.5f)
        {
            const float translucentDepth = gTranslucentDepth.Load(int3(fullPixel, 0));
            const float viewRayZ = mul((float3x3)commonData.View, ray).z;
            if (translucentDepth > 0.0f && viewRayZ > 1.0e-4f)
                distanceLimit = min(distanceLimit, translucentDepth / viewRayZ);
        }

        const float restY = gGodRays.WaterAbsorptionAndRestY.w;
        const float waveReach = gGodRays.WaterSurfaceAndCaustics.x;
        if (ray.y > 1.0e-4f)
            distanceLimit = min(distanceLimit, max(restY + waveReach - origin.y, 0.0f) / ray.y);

        rayDist = clamp(distanceLimit, 0.0f, maxRange);
        endpointWorldPos = origin + ray * rayDist;

        const float3 sunDir = normalize(gGodRays.SunDirectionAndIntensity.xyz + float3(0.0f, 1.0e-5f, 0.0f));
        const float sunIntensity = gGodRays.SunDirectionAndIntensity.w;
        const float godRaysStrength = gGodRays.IntensityAndFlags.x * saturate(gGodRays.IntensityAndFlags.y);

        if (rayDist > 0.05f && sunIntensity > 0.0f && sunDir.y > 0.01f && godRaysStrength > 0.001f)
        {
            const float3 travel = refract(-sunDir, float3(0.0f, 1.0f, 0.0f), 1.0f / 1.333f);
            const float sunCosine = max(-travel.y, 0.22f);
            const float cosTheta = dot(travel, -ray);
            const float g = UNDERWATER_PHASE_G;
            const float forwardPhase = (1.0f - g * g) / (4.0f * 3.14159265f * pow(max(1.0f + g * g - 2.0f * g * cosTheta, 1.0e-3f), 1.5f));
            const float isoPhase = 0.07957747f; // 1 / (4 * pi)
            const float phase = forwardPhase * 0.85f + isoPhase * 0.15f;

            const float3 extinction = max(gGodRays.WaterAbsorptionAndRestY.rgb, float3(1.0e-3f, 1.0e-3f, 1.0e-3f));
            const float scatterCoeff = max(gGodRays.SunColorAndScatter.w, 1.0e-4f);
            const float airToWaterTransmit = 1.0f - UnderwaterFresnel(saturate(sunDir.y));
            const float3 source = gGodRays.SunColorAndScatter.rgb *
                (sunIntensity * airToWaterTransmit * scatterCoeff * phase * godRaysStrength);

            const float jitter = GodRaysIGN(float2(id.xy), gGodRays.FrameIndex);
            float3 accum = float3(0.0f, 0.0f, 0.0f);
            float3 viewTrans = float3(1.0f, 1.0f, 1.0f);
            float prevS = 0.0f;
            float weightedDepthSum = 0.0f;
            float weightSum = 0.0f;

            [loop]
            for (uint i = 0u; i < UNDERWATER_SHAFT_STEPS; ++i)
            {
                const float fracStep = float(i + 1u) / float(UNDERWATER_SHAFT_STEPS);
                const float endS = rayDist * fracStep * fracStep;
                const float stepJitter = frac(jitter + 0.61803399f * float(i));
                const float s = lerp(prevS, endS, stepJitter);
                const float3 p = origin + ray * s;
                const float depth = max(restY - p.y, 0.0f);

                float vis = EvaluateShadowVisibility(p);
                [branch] if (vis > 0.001f)
                    vis *= EvaluateShaftWaveCurtain(p, depth, travel, sunCosine, s);

                const float3 segTrans = exp(-extinction * max(endS - prevS, 0.0f));
                const float3 downTrans = exp(-extinction * (depth / sunCosine));
                const float3 contrib = viewTrans * (1.0f - segTrans) / extinction * downTrans * vis;
                accum += contrib;

                const float contribLuma = dot(contrib, float3(0.2126f, 0.7152f, 0.0722f));
                weightedDepthSum += s * contribLuma;
                weightSum += contribLuma;

                viewTrans *= segTrans;
                prevS = endS;
            }

            currentShafts = max(accum * source, float3(0.0f, 0.0f, 0.0f));
            const float reprDist = (weightSum > 1.0e-5f) ? clamp(weightedDepthSum / weightSum, 0.25f, rayDist) : (rayDist * 0.5f);
            reprojWorldPos = origin + ray * reprDist;
        }
        else
        {
            reprojWorldPos = origin + ray * (rayDist * 0.5f);
        }
    }

    gsCurrent[gtid.y][gtid.x] = float4(currentShafts, rayDist);
    GroupMemoryBarrierWithGroupSync();

    if (!inBounds)
        return;

    // 3x3 local neighborhood statistics (mean + standard deviation) for variance AABB clamping.
    const int2 groupOrigin = int2(groupId.xy * 8u);
    const int2 maxLocal = min(int2(7, 7), int2(int(gGodRays.HalfWidth) - 1, int(gGodRays.HalfHeight) - 1) - groupOrigin);
    float3 m1 = float3(0.0f, 0.0f, 0.0f);
    float3 m2 = float3(0.0f, 0.0f, 0.0f);
    float3 minNbr = currentShafts;
    float3 maxNbr = currentShafts;
    float sampleCount = 0.0f;

    [unroll]
    for (int oy = -1; oy <= 1; ++oy)
    {
        [unroll]
        for (int ox = -1; ox <= 1; ++ox)
        {
            const int2 lc = clamp(int2(gtid.xy) + int2(ox, oy), int2(0, 0), maxLocal);
            const float4 nbr = gsCurrent[lc.y][lc.x];
            // Only mix neighbors with compatible ray depth so foreground/background silhouettes stay tight.
            const float depthDiff = abs(nbr.a - rayDist);
            if (depthDiff <= max(rayDist * 0.25f, 1.25f) || (ox == 0 && oy == 0))
            {
                m1 += nbr.rgb;
                m2 += nbr.rgb * nbr.rgb;
                minNbr = min(minNbr, nbr.rgb);
                maxNbr = max(maxNbr, nbr.rgb);
                sampleCount += 1.0f;
            }
        }
    }

    const float invCount = 1.0f / max(sampleCount, 1.0f);
    const float3 mean = m1 * invCount;
    const float3 variance = max(m2 * invCount - mean * mean, float3(0.0f, 0.0f, 0.0f));
    const float3 stddev = sqrt(variance);
    const float gamma = 1.25f;
    const float3 clampMin = max(minNbr, mean - stddev * gamma);
    const float3 clampMax = min(maxNbr, mean + stddev * gamma);

    float3 resolved = currentShafts;
    if (gGodRays.HistoryValid != 0u)
    {
        const float4 prevClip = mul(gGodRays.PrevViewProjection, float4(reprojWorldPos, 1.0f));
        if (prevClip.w > 1.0e-4f)
        {
            const float2 prevUV = prevClip.xy / prevClip.w * float2(0.5f, -0.5f) + 0.5f;
            if (all(prevUV >= 0.0f) && all(prevUV <= 1.0f))
            {
                const int2 halfDim = int2(int(gGodRays.HalfWidth), int(gGodRays.HalfHeight));
                const float2 texelPos = prevUV * float2(halfDim) - 0.5f;
                const int2 baseCoord = int2(floor(texelPos));
                const float2 f = frac(texelPos);
                const float expectedPrevRayDist = length(endpointWorldPos - gGodRays.PrevCameraPosAndMaxRange.xyz);
                const float distTolerance = max(max(expectedPrevRayDist, rayDist) * 0.25f, 1.5f);

                float3 histSum = float3(0.0f, 0.0f, 0.0f);
                float weightSum = 0.0f;

                [unroll]
                for (int tap = 0; tap < 4; ++tap)
                {
                    const int2 offset = int2(tap & 1, tap >> 1);
                    const int2 coord = clamp(baseCoord + offset, int2(0, 0), halfDim - int2(1, 1));
                    const float4 prevTap = gPrevGodRays.Load(int3(coord, 0));
                    const float tapDist = prevTap.a;
                    // Reject disoccluded history taps whose ray endpoint distance jumped across a silhouette.
                    const float distDelta = abs(tapDist - expectedPrevRayDist);
                    const float depthWeight = 1.0f - smoothstep(distTolerance * 0.5f, distTolerance * 1.5f, distDelta);
                    const float2 bi = lerp(1.0f - f, f, float2(offset));
                    const float w = bi.x * bi.y * depthWeight;
                    histSum += prevTap.rgb * w;
                    weightSum += w;
                }

                if (weightSum > 1.0e-4f)
                {
                    const float3 history = histSum / weightSum;
                    const float3 clampedHistory = clamp(history, clampMin, clampMax);
                    // Reduce history weight slightly under fast camera translation to minimize lag.
                    const float camMove = length(commonData.CameraPos - gGodRays.PrevCameraPosAndMaxRange.xyz);
                    const float motionAtten = lerp(1.0f, 0.65f, saturate(camMove * 0.5f));
                    const float historyBlend = saturate(weightSum) * 0.84f * motionAtten;
                    resolved = lerp(currentShafts, clampedHistory, historyBlend);
                }
            }
        }
    }

    gOutGodRays[id.xy] = float4(max(resolved, float3(0.0f, 0.0f, 0.0f)), rayDist);
}
