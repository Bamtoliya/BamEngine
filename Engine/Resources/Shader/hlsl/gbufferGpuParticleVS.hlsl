#include "common.hlsli"
#include "gpuParticle.hlsli"
#include "weatherOcclusion.hlsli"

// GPU 입자. 칸(GpuParticleState)의 위치·속도는 Compute(gpuParticleSpawnCS)가 생성하고 매 프레임 적분한다. 여기서는 나이로 크기·색·방향만 계산한다.
// 출력은 gbufferSpriteVS와 같아 스프라이트용 픽셀 셰이더(gbufferSpritePS, gbufferSpriteLitPS 등)를 그대로 쓴다.
struct VS_INPUT
{
    float3 Position : POSITION;
    float3 Normal : NORMAL;
    float2 TexCoord : TEXCOORD0;
    float4 Color : COLOR;
};

struct VS_OUTPUT
{
    float4 Position : SV_POSITION;
    float3 WorldPos : WORLD_POSITION;
    float3 Normal : NORMAL;
    float2 TexCoord : TEXCOORD0;
    float3 Tangent : TANGENT;
    float4 Color : COLOR0;
    nointerpolation float PickingId : TEXCOORD5;
    float4 ParticleData : TEXCOORD1;
    nointerpolation float3 SpriteMeta : TEXCOORD6;
};

StructuredBuffer<GpuParticleState> g_Particles : register(t0, space2);

// RenderCommands.h의 GpuParticleConstants(672바이트)와 같아야 한다.
cbuffer GpuParticleConstants : register(b0, space2)
{
    float4x4 World;
    float4 Clock;
    float4 SizeFlags;
    float4 SizeStartEnd;
    float4 ColorStart;
    float4 ColorEnd;
    float4 SubUV;
    float4 Curves[32];
};

static const uint FlagBillboardNone = 1u;
static const uint FlagSurfaceDisk = 2u;
static const uint FlagAlignVelocity = 4u;
static const uint FlagWeatherOcclusion = 8u;

VS_OUTPUT Discard()
{
    VS_OUTPUT output = (VS_OUTPUT)0;
    output.Position = float4(0.0f, 0.0f, 0.0f, 1.0f); // 네 정점이 한 점이라 그려지지 않는다
    return output;
}

VS_OUTPUT main(VS_INPUT input, uint instanceId : SV_InstanceID)
{
    const GpuParticleState p = g_Particles[instanceId];
    if (p.Lifetime <= 0.0f) return Discard();
    const uint flags = (uint)SizeFlags.w;
    const float clock = Clock.x;

    // 즉시 교체 입자는 Release(초)까지 멈춰 있다가 그때부터 나이를 먹는다. 연속 방출은 Birth부터.
    const bool holding = p.Release >= 0.0f && clock < p.Release;
    const float age = p.Release >= 0.0f ? (holding ? 0.0f : clock - p.Release) : clock - p.Birth;
    if (age < 0.0f || age >= p.Lifetime) return Discard();

    const float3 worldPos = mul(World, float4(p.Position, 1.0f)).xyz;
    if ((flags & FlagWeatherOcclusion) != 0u && SampleWeatherOcclusion(worldPos) < 0.5f)
        return Discard();

    // 수명 곡선(32칸 표): x 크기 배율, y 알파 배율
    const float t = saturate(age / p.Lifetime);
    const float slot = t * 31.0f;
    const uint index = min((uint)slot, 30u);
    const float4 curve = lerp(Curves[index], Curves[index + 1u], slot - index);

    const float2 size = lerp(SizeStartEnd.xy, SizeStartEnd.zw, t) * curve.x * SizeFlags.x;
    float4 color = lerp(ColorStart, ColorEnd, t);
    color.a *= curve.y;
    if (SizeFlags.y > 0.0f) color = lerp(p.Tint, color, saturate(age / SizeFlags.y));

    const float halfW = size.x * 0.5f;
    const float halfH = size.y * 0.5f;
    float3 axisX, axisY, axisZ;
    float3 anchor = worldPos;
    if (holding && dot(p.Normal, p.Normal) > 0.0f)
    {
        // 멈춘 입자는 표면 법선에 붙은 원판이다(조명 받는 머티리얼이면 표면과 같은 음영).
        axisZ = normalize(mul((float3x3)World, p.Normal));
        const float3 right = normalize(cross(abs(axisZ.y) < 0.999f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f), axisZ));
        axisX = right * halfW;
        axisY = cross(axisZ, right) * halfH;
    }
    else if ((flags & FlagSurfaceDisk) != 0u)
    {
        axisX = float3(halfW, 0.0f, 0.0f);
        axisY = float3(0.0f, 0.0f, halfH);
        axisZ = float3(0.0f, 1.0f, 0.0f);
        anchor += float3(0.0f, 0.015f, 0.0f);
    }
    else
    {
        const float3 camRight = normalize(float3(commonData.InvView[0][0], commonData.InvView[1][0], commonData.InvView[2][0]));
        const float3 camUp = normalize(float3(commonData.InvView[0][1], commonData.InvView[1][1], commonData.InvView[2][1]));
        const float3 camForward = normalize(float3(commonData.InvView[0][2], commonData.InvView[1][2], commonData.InvView[2][2]));
        float rotation = p.Rotation + p.AngularVelocity * age;
        if ((flags & FlagAlignVelocity) != 0u && (flags & FlagBillboardNone) == 0u)
        {
            const float3 worldVel = mul((float3x3)World, p.Velocity);
            const float2 projected = float2(dot(worldVel, camRight), dot(worldVel, camUp));
            if (dot(projected, projected) > 1e-4f) rotation = atan2(projected.y, projected.x);
        }
        float sinR, cosR;
        sincos(rotation, sinR, cosR);
        if ((flags & FlagBillboardNone) != 0u)
        {
            axisX = float3(cosR, sinR, 0.0f) * halfW;
            axisY = float3(-sinR, cosR, 0.0f) * halfH;
            axisZ = float3(0.0f, 0.0f, 1.0f);
        }
        else
        {
            axisX = (camRight * cosR + camUp * sinR) * halfW;
            axisY = (-camRight * sinR + camUp * cosR) * halfH;
            axisZ = camForward;
        }
    }

    // 하위 UV(플립북): 정규화 나이로 칸을 고른다
    float4 uvTransform = float4(0.0f, 0.0f, 1.0f, 1.0f);
    const uint columns = max((uint)SubUV.x, 1u);
    const uint rows = max((uint)SubUV.y, 1u);
    if (columns > 1u || rows > 1u)
    {
        const uint frames = columns * rows;
        const uint frame = min((uint)(frac(t * max(1.0f, SubUV.z)) * frames), frames - 1u);
        uvTransform = float4((frame % columns) / (float)columns, (frame / columns) / (float)rows, 1.0f / columns, 1.0f / rows);
    }

    const float3 vertexWorld = anchor + axisX * input.Position.x + axisY * input.Position.y + axisZ * input.Position.z;
    VS_OUTPUT output;
    output.Position = mul(commonData.ViewProjection, float4(vertexWorld, 1.0f));
    output.WorldPos = vertexWorld;
    output.Normal = normalize(axisX * input.Normal.x + axisY * input.Normal.y + axisZ * input.Normal.z);
    output.TexCoord = uvTransform.xy + input.TexCoord * uvTransform.zw;
    output.ParticleData = float4(t, age, p.Lifetime, frac(sin((float)instanceId * 12.9898f + p.Birth * 78.233f) * 43758.5453f));
    output.Tangent = normalize(axisX);
    output.Color = input.Color * color;
    output.PickingId = SubUV.w;
    output.SpriteMeta = float3(0.0f, 1.0f, 1.0f);
    return output;
}
