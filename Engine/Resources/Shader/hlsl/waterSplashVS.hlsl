// Unified GPU Water Splash Billboard Vertex Shader (U2-1 / U2-2)
// Reads StructuredBuffer<GpuSplashParticle> from t0, space2 (BindInstanceBuffer)
#include "common.hlsli"

struct GpuSplashParticle
{
    float4 PosAndAge;                // xyz: worldPos, w: remainingAge (<= 0 dead)
    float4 VelAndMaxAge;             // xyz: worldVel, w: maxAge
    float4 SizeRotTypeSeed;          // x: radius(m), y: rotAngle(rad), z: particleType (0/1/2), w: seed(0..1)
    float4 WaterYStretchAlphaSource; // x: waterY(m), y: stretchFactor, z: alphaScale, w: sourceKind (0..3)
};

StructuredBuffer<GpuSplashParticle> gSplashParticles : register(t0, space2);

struct VSOutput
{
    float4 Position    : SV_POSITION;
    float2 QuadUV      : TEXCOORD0; // -1..1
    float3 WorldPos    : TEXCOORD1;
    float  ViewZ       : TEXCOORD2;
    float  Life        : TEXCOORD3; // 0 (birth) .. 1 (death)
    float  Type        : TEXCOORD4; // 0=Droplet, 1=SplashCrown, 2=FineMist
    float  Seed        : TEXCOORD5;
    float2 AlphaSource : TEXCOORD6; // x: alphaScale, y: sourceKind
};

static const float2 kSplashQuadCorners[6] = {
    float2(-1.0f, -1.0f),
    float2( 1.0f, -1.0f),
    float2( 1.0f,  1.0f),
    float2(-1.0f, -1.0f),
    float2( 1.0f,  1.0f),
    float2(-1.0f,  1.0f)
};

VSOutput main(uint vertexId : SV_VertexID)
{
    VSOutput output;
    output.Position = float4(0.0f, 0.0f, 0.0f, 0.0f);
    output.QuadUV = float2(0.0f, 0.0f);
    output.WorldPos = float3(0.0f, 0.0f, 0.0f);
    output.ViewZ = 0.0f;
    output.Life = 1.0f;
    output.Type = 0.0f;
    output.Seed = 0.0f;
    output.AlphaSource = float2(0.0f, 0.0f);

    const uint particleIdx = vertexId / 6u;
    const uint cornerIdx = vertexId % 6u;

    const GpuSplashParticle p = gSplashParticles[particleIdx];
    const float age = p.PosAndAge.w;
    const float maxAge = p.VelAndMaxAge.w;
    if (age <= 0.0f || maxAge <= 1.0e-4f)
        return output;

    const float life = saturate(1.0f - age / maxAge);
    const float radius = max(p.SizeRotTypeSeed.x, 0.015f);
    const float rot = p.SizeRotTypeSeed.y;
    const float pType = p.SizeRotTypeSeed.z;

    const float3 camRight = normalize(float3(commonData.View[0][0], commonData.View[0][1], commonData.View[0][2]));
    const float3 camUp = normalize(float3(commonData.View[1][0], commonData.View[1][1], commonData.View[1][2]));

    const float2 corner = kSplashQuadCorners[cornerIdx];
    const float c = cos(rot);
    const float s = sin(rot);
    const float2 rotCorner = float2(corner.x * c - corner.y * s, corner.x * s + corner.y * c);

    float3 worldOffset;
    if (pType < 0.5f)
    {
        // Type 0: Droplet / Streak aligned & stretched along screen-projected velocity
        const float3 vel = p.VelAndMaxAge.xyz;
        const float vx = dot(vel, camRight);
        const float vy = dot(vel, camUp);
        const float vLen = length(float2(vx, vy));
        const float stretchMul = clamp(p.WaterYStretchAlphaSource.y, 1.0f, 2.5f);
        if (vLen > 0.30f)
        {
            const float2 vDir = float2(vx, vy) / vLen;
            const float2 vPerp = float2(-vDir.y, vDir.x);
            const float stretch = clamp(1.0f + vLen * 0.18f * stretchMul, 1.0f, 2.8f);
            const float lateral = lerp(0.75f, 0.42f, saturate((stretch - 1.0f) * 0.55f));
            const float2 stretched = vDir * (corner.y * stretch) + vPerp * (corner.x * lateral);
            worldOffset = (camRight * stretched.x + camUp * stretched.y) * radius;
        }
        else
        {
            worldOffset = (camRight * rotCorner.x + camUp * rotCorner.y) * radius;
        }
    }
    else if (pType < 1.5f)
    {
        // Type 1: Splash Crown / Sheet — upright expanding flipbook card
        const float expand = lerp(0.72f, 1.32f, smoothstep(0.0f, 0.85f, life));
        worldOffset = (camRight * rotCorner.x + camUp * rotCorner.y) * (radius * expand);
    }
    else
    {
        // Type 2: Fine Mist — soft expanding spray cloud
        const float expand = lerp(0.80f, 1.55f, life);
        worldOffset = (camRight * rotCorner.x + camUp * rotCorner.y) * (radius * expand);
    }

    const float3 worldPos = p.PosAndAge.xyz + worldOffset;
    const float3 viewPos = mul(commonData.View, float4(worldPos, 1.0f)).xyz;
    if (viewPos.z <= 0.12f)
        return output;

    output.Position = mul(commonData.ViewProjection, float4(worldPos, 1.0f));
    output.QuadUV = corner;
    output.WorldPos = worldPos;
    output.ViewZ = viewPos.z;
    output.Life = life;
    output.Type = pType;
    output.Seed = p.SizeRotTypeSeed.w;
    output.AlphaSource = float2(p.WaterYStretchAlphaSource.z, p.WaterYStretchAlphaSource.w);
    return output;
}
