#ifndef BAM_LIQUID_SURFACE_GRAPH_HLSLI
#define BAM_LIQUID_SURFACE_GRAPH_HLSLI

Texture2D<float> g_GraphLiquidDepth : register(t12, space3);
Texture2D<uint>  g_GraphLiquidThickness : register(t13, space3);
Texture2D<uint>  g_GraphLiquidFoam : register(t15, space3);
SamplerState     g_GraphLiquidSampler : register(s1, space1);

struct GraphLiquidSurface
{
    float  HasLiquid;
    float3 WorldNormal;
    float  Thickness;
    float  Foam;
    float  SurfaceGap;
};

float3 GraphLiquidViewPosFromLinearZ(float2 uv, float linearZ)
{
    float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    float4 farWorld = mul(commonData.InvViewProjection, float4(ndc, 0.5f, 1.0f));
    float3 worldRay = normalize(farWorld.xyz / farWorld.w - commonData.CameraPos);
    float3 viewRay = mul((float3x3)commonData.View, worldRay);
    return viewRay * (linearZ / max(viewRay.z, 1e-4f));
}

GraphLiquidSurface SampleGraphLiquidSurface(float2 uv, float sceneNdcDepth)
{
    GraphLiquidSurface result;
    result.HasLiquid = 0.0f;
    result.WorldNormal = float3(0.0f, 1.0f, 0.0f);
    result.Thickness = 0.0f;
    result.Foam = 0.0f;
    result.SurfaceGap = 10.0f;

    uint w, h;
    g_GraphLiquidDepth.GetDimensions(w, h);
    if (w == 0u || h == 0u)
        return result;

    float depth = g_GraphLiquidDepth.SampleLevel(g_GraphLiquidSampler, uv, 0.0f);
    if (depth >= 1.0e5f)
        return result;

    // 씬 깊이 클리핑 및 바닥 표면과의 거리 차 계산
    if (sceneNdcDepth < 0.99999f)
    {
        float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
        float4 worldP = mul(commonData.InvViewProjection, float4(ndc, sceneNdcDepth, 1.0f));
        float3 surfaceWorld = worldP.xyz / max(worldP.w, 1e-5f);
        float surfaceViewZ = mul(commonData.View, float4(surfaceWorld, 1.0f)).z;
        if (depth > surfaceViewZ + 0.05f)
            return result;
        result.SurfaceGap = max(surfaceViewZ - depth, 0.0f);
    }

    float2 texel = 1.0f / float2(w, h);
    float dL = g_GraphLiquidDepth.SampleLevel(g_GraphLiquidSampler, uv - float2(texel.x, 0.0f), 0.0f);
    float dR = g_GraphLiquidDepth.SampleLevel(g_GraphLiquidSampler, uv + float2(texel.x, 0.0f), 0.0f);
    float dU = g_GraphLiquidDepth.SampleLevel(g_GraphLiquidSampler, uv - float2(0.0f, texel.y), 0.0f);
    float dD = g_GraphLiquidDepth.SampleLevel(g_GraphLiquidSampler, uv + float2(0.0f, texel.y), 0.0f);

    float3 posC = GraphLiquidViewPosFromLinearZ(uv, depth);
    float3 posL = (dL < 1.0e5f) ? GraphLiquidViewPosFromLinearZ(uv - float2(texel.x, 0.0f), dL) : posC;
    float3 posR = (dR < 1.0e5f) ? GraphLiquidViewPosFromLinearZ(uv + float2(texel.x, 0.0f), dR) : posC;
    float3 posU = (dU < 1.0e5f) ? GraphLiquidViewPosFromLinearZ(uv - float2(0.0f, texel.y), dU) : posC;
    float3 posD = (dD < 1.0e5f) ? GraphLiquidViewPosFromLinearZ(uv + float2(0.0f, texel.y), dD) : posC;

    float3 ddx1 = posR - posC;
    float3 ddx2 = posC - posL;
    float3 ddx = (abs(ddx1.z) < abs(ddx2.z) && dR < 1.0e5f) ? ddx1 : ((dL < 1.0e5f) ? ddx2 : ddx1);

    float3 ddy1 = posD - posC;
    float3 ddy2 = posC - posU;
    float3 ddy = (abs(ddy1.z) < abs(ddy2.z) && dD < 1.0e5f) ? ddy1 : ((dU < 1.0e5f) ? ddy2 : ddy1);

    float3 viewNormal = normalize(cross(ddy, ddx) + float3(0.0f, 0.0f, -1e-4f));
    if (viewNormal.z > 0.0f)
        viewNormal = -viewNormal;

    int2 px = clamp(int2(uv * float2(w, h)), int2(0, 0), int2(int(w) - 1, int(h) - 1));
    result.HasLiquid = 1.0f;
    result.WorldNormal = normalize(mul(viewNormal, (float3x3)commonData.View));
    result.Thickness = clamp(float(g_GraphLiquidThickness.Load(int3(px, 0))) / 256.0f, 0.0f, 6.0f);
    result.Foam = saturate(float(g_GraphLiquidFoam.Load(int3(px, 0))) / 65535.0f);
    return result;
}

#endif // BAM_LIQUID_SURFACE_GRAPH_HLSLI
