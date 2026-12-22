// 반투명 메시 위의 데칼. G-Buffer에 없는 반투명 표면을 메시 자체로 다시 그려 상자 안의 표면에 기본 색 텍스처를 투영한다.
// 조명을 받지 않는 색을 HDR 장면에 알파로 섞는다(RGB만 쓰고 장면 알파는 유지). 법선·PBR 채널은 쓰지 않는다.
// 표면 법선은 월드 위치의 화면 기울기로 구하므로 메시의 법선 스트림이 필요 없다. decalPS.hlsl과 같은 식을 쓴다.
#include "decal.hlsli"

Texture2D gBaseColorMap : register(t0, space1);
SamplerState gDecalSampler : register(s0, space1);

// decalPS.hlsl의 MAX_UV_GRADIENT와 같다.
static const float MAX_UV_GRADIENT = 0.05f;

struct PS_INPUT
{
	float4 Position : SV_POSITION;
	float3 WorldPosition : TEXCOORD0;
};

float2 ClampGradient(float2 gradient)
{
	const float len = length(gradient);
	return len > MAX_UV_GRADIENT ? gradient * (MAX_UV_GRADIENT / len) : gradient;
}

float4 main(PS_INPUT input) : SV_TARGET0
{
	const float3 local = mul(gDecal.WorldToBox, float4(input.WorldPosition, 1.0f)).xyz;

	// 기울기는 버리기 전에 모든 픽셀에서 구한다.
	const float2 uv = float2(local.x + 0.5f, 0.5f - local.y) * gDecal.UVScaleOffset.xy + gDecal.UVScaleOffset.zw;
	const float2 uvDx = ClampGradient(ddx(uv));
	const float2 uvDy = ClampGradient(ddy(uv));
	const float3 geometricNormal = cross(ddx(input.WorldPosition), ddy(input.WorldPosition));

	if (any(abs(local) > 0.5f) || dot(geometricNormal, geometricNormal) < 1e-20f)
		discard;

	const float cosAngle = abs(dot(normalize(geometricNormal), gDecal.AxisZ));
	const float fadeWidth = gDecal.AngleFadeRange.y - gDecal.AngleFadeRange.x;
	float angleFade = cosAngle >= gDecal.AngleFadeRange.x ? 1.0f : 0.0f;
	if (fadeWidth > 1e-5f)
	{
		const float t = saturate((cosAngle - gDecal.AngleFadeRange.x) / fadeWidth);
		angleFade = t * t * (3.0f - 2.0f * t);
	}

	const float depthWidth = saturate(gDecal.DepthFade) * 0.5f;
	const float distanceToEnd = 0.5f - abs(local.z);
	const float depthFade = depthWidth > 1e-5f ? saturate(distanceToEnd / depthWidth) : 1.0f;

	const float fade = angleFade * depthFade * gDecal.Opacity;
	if (fade <= 0.0f)
		discard;

	float4 baseColor = gDecal.BaseColor;
	float shape = 1.0f;
	if ((gDecal.TextureFlags & DECAL_HAS_BASE_COLOR_TEXTURE) != 0u)
	{
		const float4 texel = gBaseColorMap.SampleGrad(gDecalSampler, uv, uvDx, uvDy);
		baseColor.rgb *= texel.rgb;
		shape = texel.a;
	}
	return float4(baseColor.rgb, saturate(baseColor.a * shape * fade));
}
