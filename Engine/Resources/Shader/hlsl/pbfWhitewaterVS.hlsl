// GPU 입자 유체 착수부 Whitewater(Splash + Mist) 소프트 빌보드 정점 셰이더 (Phase Q3)
#include "common.hlsli"

struct GpuWhitewaterParticle
{
    float4 PosAndAge;       // xyz: worldPos, w: remainingAge (<0 dead)
    float4 VelAndMaxAge;    // xyz: worldVel, w: maxAge
    float4 SizeRotTypeSeed; // x: radius(m), y: rotAngle(rad), z: type(0=Splash, 1=Mist), w: seed(0..1)
};

StructuredBuffer<GpuWhitewaterParticle> gWhitewater : register(t0, space2);

struct VSOutput
{
    float4 Position : SV_POSITION;
    float2 QuadUV   : TEXCOORD0; // -1..1
    float3 WorldPos : TEXCOORD1;
    float  ViewZ    : TEXCOORD2;
    float  Life     : TEXCOORD3; // 0(탄생) .. 1(소멸)
    float  Type     : TEXCOORD4; // 0=Splash, 1=Mist
    float  Seed     : TEXCOORD5;
};

static const float2 kQuadCorners[6] = {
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

    uint particleIdx = vertexId / 6u;
    uint cornerIdx = vertexId % 6u;

    GpuWhitewaterParticle p = gWhitewater[particleIdx];
    float age = p.PosAndAge.w;
    float maxAge = p.VelAndMaxAge.w;
    if (age <= 0.0f || maxAge <= 1e-4f)
        return output;

    float life = saturate(1.0f - age / maxAge);
    float radius = max(p.SizeRotTypeSeed.x, 0.02f);
    float rot = p.SizeRotTypeSeed.y;
    bool isMist = (p.SizeRotTypeSeed.z >= 0.5f);

    // View 행렬의 행 0(Right), 행 1(Up)으로 카메라 대면 빌보드 기저 구성
    float3 camRight = normalize(float3(commonData.View[0][0], commonData.View[0][1], commonData.View[0][2]));
    float3 camUp = normalize(float3(commonData.View[1][0], commonData.View[1][1], commonData.View[1][2]));

    float2 corner = kQuadCorners[cornerIdx];
    float c = cos(rot);
    float s = sin(rot);
    float2 rotCorner = float2(corner.x * c - corner.y * s, corner.x * s + corner.y * c);

    float3 worldOffset;
    if (!isMist)
    {
        // Splash: 속도 방향으로 살짝 늘려 튀어 오르는 물보라 실루엣 강화
        float3 vel = p.VelAndMaxAge.xyz;
        float vx = dot(vel, camRight);
        float vy = dot(vel, camUp);
        float vLen = length(float2(vx, vy));
        if (vLen > 0.35f)
        {
            float2 vDir = float2(vx, vy) / vLen;
            float2 vPerp = float2(-vDir.y, vDir.x);
            float stretch = clamp(1.0f + vLen * 0.14f, 1.0f, 1.75f);
            float2 stretched = vDir * (corner.y * stretch) + vPerp * corner.x;
            worldOffset = (camRight * stretched.x + camUp * stretched.y) * radius;
        }
        else
        {
            worldOffset = (camRight * rotCorner.x + camUp * rotCorner.y) * radius;
        }
    }
    else
    {
        worldOffset = (camRight * rotCorner.x + camUp * rotCorner.y) * radius;
    }

    float3 worldPos = p.PosAndAge.xyz + worldOffset;
    float3 viewPos = mul(commonData.View, float4(worldPos, 1.0f)).xyz;
    if (viewPos.z <= 0.15f)
        return output;

    output.Position = mul(commonData.ViewProjection, float4(worldPos, 1.0f));
    output.QuadUV = corner;
    output.WorldPos = worldPos;
    output.ViewZ = viewPos.z;
    output.Life = life;
    output.Type = p.SizeRotTypeSeed.z;
    output.Seed = p.SizeRotTypeSeed.w;
    return output;
}
