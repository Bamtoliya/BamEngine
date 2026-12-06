#ifndef BAM_SHADER_GRAPH_NODES_HLSLI
#define BAM_SHADER_GRAPH_NODES_HLSLI

// 셰이더 그래프 기본 노드(G3)의 공용 함수. ShaderNodeLibrary의 노드 정의가 이 파일을 include한다.
// 정점 셰이더에도 들어가므로 텍스처 샘플 함수는 shaderGraphTriplanar.hlsli(픽셀 전용 노드)에 둔다.

// ── 입력 ──
// 출력 노드의 normal 핀을 월드로 바꿀 때(ShaderGraphCompiler BuildNormalCalculationHlsl)와 같은 탄젠트.
float3 GraphWorldTangent(float3 normal, float3 tangent)
{
	const float3 n = normalize(normal);
	const float3 t = tangent - dot(tangent, n) * n;
	return dot(t, t) > 1e-6f ? normalize(t) : float3(1.0f, 0.0f, 0.0f);
}

float3 GraphWorldBitangent(float3 normal, float3 tangent)
{
	return cross(normalize(normal), GraphWorldTangent(normal, tangent));
}

// ── 노멀(탄젠트 공간) ──
// 강도 0이면 평평한 (0,0,1), 1이면 원래 노멀.
float3 GraphNormalStrength(float3 normal, float strength)
{
	return float3(normal.xy * strength, lerp(1.0f, normal.z, saturate(strength)));
}

// Reoriented Normal Mapping. detail을 base 표면 방향으로 돌려 합친다.
float3 GraphBlendNormalsRNM(float3 base, float3 detail)
{
	const float3 t = normalize(base) + float3(0.0f, 0.0f, 1.0f);
	const float3 u = normalize(detail) * float3(-1.0f, -1.0f, 1.0f);
	return normalize(t * dot(t, u) / t.z - u);
}

// ── 절차적 노이즈 (2D, 결과 약 0~1) ──
// sin 없는 해시(Dave Hoskins, "Hash without Sine").
float GraphHash12(float2 p)
{
	float3 p3 = frac(p.xyx * 0.1031f);
	p3 += dot(p3, p3.yzx + 33.33f);
	return frac((p3.x + p3.y) * p3.z);
}

float2 GraphHash22(float2 p)
{
	float3 p3 = frac(p.xyx * float3(0.1031f, 0.1030f, 0.0973f));
	p3 += dot(p3, p3.yzx + 33.33f);
	return frac((p3.xx + p3.yz) * p3.zy);
}

float GraphValueNoise(float2 p)
{
	const float2 i = floor(p);
	const float2 f = frac(p);
	const float2 u = f * f * (3.0f - 2.0f * f);
	const float a = GraphHash12(i);
	const float b = GraphHash12(i + float2(1.0f, 0.0f));
	const float c = GraphHash12(i + float2(0.0f, 1.0f));
	const float d = GraphHash12(i + float2(1.0f, 1.0f));
	return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float GraphGradientDot(float2 cell, float2 offset, float2 f)
{
	return dot(GraphHash22(cell + offset) * 2.0f - 1.0f, f - offset);
}

float GraphGradientNoise(float2 p)
{
	const float2 i = floor(p);
	const float2 f = frac(p);
	const float2 u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
	const float n = lerp(
		lerp(GraphGradientDot(i, float2(0.0f, 0.0f), f), GraphGradientDot(i, float2(1.0f, 0.0f), f), u.x),
		lerp(GraphGradientDot(i, float2(0.0f, 1.0f), f), GraphGradientDot(i, float2(1.0f, 1.0f), f), u.x), u.y);
	return saturate(n + 0.5f);
}

// 가장 가까운 특징점까지의 거리(F1).
float GraphCellularNoise(float2 p)
{
	const float2 i = floor(p);
	const float2 f = frac(p);
	float nearest = 8.0f;
	[unroll] for (int y = -1; y <= 1; ++y)
	{
		[unroll] for (int x = -1; x <= 1; ++x)
		{
			const float2 offset = float2(x, y);
			const float2 r = offset + GraphHash22(i + offset) - f;
			nearest = min(nearest, dot(r, r));
		}
	}
	return sqrt(nearest);
}

// ── 높이 블렌드 ──
// b 쪽 가중치(0~1). blend가 0이면 a, 1이면 b이고, 그 사이에서는 높이가 높은 쪽이 먼저 드러난다. contrast는 전환 폭.
float GraphHeightBlendWeight(float heightA, float heightB, float blend, float contrast)
{
	const float ha = heightA + (1.0f - saturate(blend));
	const float hb = heightB + saturate(blend);
	const float top = max(ha, hb) - max(contrast, 1e-4f);
	const float wa = max(ha - top, 0.0f);
	const float wb = max(hb - top, 0.0f);
	return wb / max(wa + wb, 1e-5f);
}

#endif
