#ifndef BAM_SHADER_GRAPH_TRIPLANAR_HLSLI
#define BAM_SHADER_GRAPH_TRIPLANAR_HLSLI

// 셰이더 그래프 트라이플래너 노드(G3, 픽셀 전용).
#include "shading_flags.hlsli"
#include "normalMapDecode.hlsli"
#include "shaderGraphNodes.hlsli"

// ── 트라이플래너 ──
float3 GraphTriplanarWeights(float3 normal, float sharpness)
{
	const float3 w = pow(abs(normalize(normal)), max(sharpness, 1.0f));
	return w / max(w.x + w.y + w.z, 1e-5f);
}

// 월드 좌표를 X·Y·Z 축 평면에 투영해 세 번 샘플하고 노멀 방향으로 섞는다. 슬롯이 비면 흰색(TextureSample과 같음).
float4 GraphTriplanarSample(Texture2D tex, SamplerState samp, bool bound, float3 worldPos, float3 normal, float tiling, float sharpness)
{
	if (!bound) return float4(1.0f, 1.0f, 1.0f, 1.0f);
	const float3 w = GraphTriplanarWeights(normal, sharpness);
	const float3 p = worldPos * tiling;
	return tex.Sample(samp, p.zy) * w.x + tex.Sample(samp, p.xz) * w.y + tex.Sample(samp, p.xy) * w.z;
}

// 트라이플래너 노멀 맵(whiteout 블렌드). 출력 노드 normal 핀에 바로 연결하도록 탄젠트 공간으로 돌려준다.
float3 GraphTriplanarNormal(Texture2D tex, SamplerState samp, bool bound, bool isBC5, float3 worldPos, float3 normal, float3 tangent,
	float tiling, float sharpness)
{
	if (!bound) return float3(0.0f, 0.0f, 1.0f);
	const float3 n = normalize(normal);
	const float3 w = GraphTriplanarWeights(n, sharpness);
	const float3 p = worldPos * tiling;
	float3 nx = DecodeTangentNormal(tex.Sample(samp, p.zy).xyz, isBC5);
	float3 ny = DecodeTangentNormal(tex.Sample(samp, p.xz).xyz, isBC5);
	float3 nz = DecodeTangentNormal(tex.Sample(samp, p.xy).xyz, isBC5);
	nx = float3(nx.xy + n.zy, abs(nx.z) * n.x);
	ny = float3(ny.xy + n.xz, abs(ny.z) * n.y);
	nz = float3(nz.xy + n.xy, abs(nz.z) * n.z);
	const float3 worldNormal = normalize(nx.zyx * w.x + ny.xzy * w.y + nz.xyz * w.z);
	const float3 t = GraphWorldTangent(n, tangent);
	const float3 b = cross(n, t);
	return float3(dot(worldNormal, t), dot(worldNormal, b), dot(worldNormal, n));
}

#endif
