Texture2D<float4> inputTexture : register(t0, space3);
SamplerState inputSampler : register(s0, space3);

float Luma(float3 color)
{
	return dot(color, float3(0.299f, 0.587f, 0.114f));
}

float4 main(float4 position : SV_POSITION, float2 uv : TEXCOORD0) : SV_TARGET
{
	uint width, height;
	inputTexture.GetDimensions(width, height);
	const float2 texel = 1.0f / float2(width, height);
	const float4 center = inputTexture.SampleLevel(inputSampler, uv, 0.0f);
	const float nw = Luma(inputTexture.SampleLevel(inputSampler, uv + texel * float2(-1, -1), 0.0f).rgb);
	const float ne = Luma(inputTexture.SampleLevel(inputSampler, uv + texel * float2(1, -1), 0.0f).rgb);
	const float sw = Luma(inputTexture.SampleLevel(inputSampler, uv + texel * float2(-1, 1), 0.0f).rgb);
	const float se = Luma(inputTexture.SampleLevel(inputSampler, uv + texel * float2(1, 1), 0.0f).rgb);
	const float middle = Luma(center.rgb);
	const float darkest = min(middle, min(min(nw, ne), min(sw, se)));
	const float brightest = max(middle, max(max(nw, ne), max(sw, se)));
	if (brightest - darkest < max(0.0312f, brightest * 0.125f))
		return center;

	// shortcut: 고정 범위 방향 필터, 긴 경계의 품질이 부족하면 끝점 탐색을 추가한다.
	const float2 gradient = float2((sw + se) - (nw + ne), (nw + sw) - (ne + se));
	const float reduction = max((nw + ne + sw + se) * (0.25f / 8.0f), 1.0f / 128.0f);
	const float scale = min(abs(gradient.x), abs(gradient.y)) + reduction;
	const float2 span = clamp(gradient / scale, -8.0f, 8.0f) * texel;
	const float3 inner = 0.5f * (
		inputTexture.SampleLevel(inputSampler, uv - span / 6.0f, 0.0f).rgb +
		inputTexture.SampleLevel(inputSampler, uv + span / 6.0f, 0.0f).rgb);
	const float3 outer = 0.5f * inner + 0.25f * (
		inputTexture.SampleLevel(inputSampler, uv - span * 0.5f, 0.0f).rgb +
		inputTexture.SampleLevel(inputSampler, uv + span * 0.5f, 0.0f).rgb);
	const float outerLuma = Luma(outer);
	return float4(outerLuma < darkest || outerLuma > brightest ? inner : outer, center.a);
}
