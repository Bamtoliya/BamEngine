// 지형 ColorBake(WorldEnvironmentQualityPlan.md 3절): 타일 정점마다 위에서 본 원거리 알베도를 굽는다.
// 지형 레이어 바인딩은 지형 드로우와 같다. 지형 상수만 Compute가 묶는 b0, space3(RHI CBV slot 2)으로 옮긴다.
#define TERRAIN_OBJECT_REGISTER register(b0, space3)
#include "terrainLayers.hlsli"

// 정점 (x, z)마다 uint 하나: sRGB RGBA8(R이 하위 바이트), A = 고체 비율(1 - 구멍). 배치는 높이맵과 같다(z * 폭 + x).
RWStructuredBuffer<uint> bakeOutput : register(u0, space3);

float3 BakeLinearToSRGB(float3 c)
{
	c = saturate(c);
	return lerp(1.055f * pow(c, 1.0f / 2.4f) - 0.055f, c * 12.92f, step(c, 0.0031308f));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	uint width, height;
	terrainHeightMap.GetDimensions(width, height);
	if (id.x >= width || id.y >= height || width < 2 || height < 2)
		return;

	const float maxHeight = terrainObject.HeightfieldData.x;
	const float2 spacing = max(terrainObject.HeightfieldData.yz, float2(1e-6f, 1e-6f));
	const int2 last = int2(width, height) - 1;
	const int2 index = int2(id.xy);
	const float2 uv = float2(index) / float2(last);
	const float h = terrainHeightMap.Load(int3(index, 0)) * maxHeight;
	const float3 localPos = float3((uv.x - 0.5f) * spacing.x * last.x, h, (uv.y - 0.5f) * spacing.y * last.y);

	// terrainVS와 같은 중앙 차분(타일 경계는 이웃 타일 없이 한쪽 차분).
	const int2 left = int2(max(index.x - 1, 0), index.y), right = int2(min(index.x + 1, last.x), index.y);
	const int2 down = int2(index.x, max(index.y - 1, 0)), up = int2(index.x, min(index.y + 1, last.y));
	const float slopeX = (terrainHeightMap.Load(int3(right, 0)) - terrainHeightMap.Load(int3(left, 0))) * maxHeight / (float(right.x - left.x) * spacing.x);
	const float slopeZ = (terrainHeightMap.Load(int3(up, 0)) - terrainHeightMap.Load(int3(down, 0))) * maxHeight / (float(up.y - down.y) * spacing.y);
	const float3 worldTangent = mul(terrainObject.WorldMatrix, float4(1.0f, slopeX, 0.0f, 0.0f)).xyz;
	const float3 worldBitangent = mul(terrainObject.WorldMatrix, float4(0.0f, slopeZ, 1.0f, 0.0f)).xyz;
	const float3 N = normalize(cross(worldBitangent, worldTangent));

	const float3 worldPos = mul(terrainObject.WorldMatrix, float4(localPos, 1.0f)).xyz;
	// 텍셀 한 칸을 발자국으로 삼아 레이어를 밉 필터링한다. 카메라 거리를 크게 두어 원거리 매크로를 쓰고 시차는 건너뛴다.
	const float3 worldDx = mul(terrainObject.WorldMatrix, float4(spacing.x, 0.0f, 0.0f, 0.0f)).xyz;
	const float3 worldDy = mul(terrainObject.WorldMatrix, float4(0.0f, 0.0f, spacing.y, 0.0f)).xyz;
	const TerrainPixel pixel = TerrainBeginPixelExplicit(worldPos, N, uv, worldDx, worldDy, 1.0e6f);

	// terrainPS.hlsl과 같은 순서: 칠한 레이어 합성 → 절벽 레이어(Height-Blend 일치).
	float4 color = 0.0f.xxxx;
	float3 normalTS = float3(0.0f, 0.0f, 1.0f);
	float roughness = 0.85f, metallic = 0.0f, ao = 1.0f, baseHeight = 0.5f, unusedCavity = 0.5f;
	const int cliffLayer = TerrainCliffLayerIndex();
	const float cliffWeight = TerrainCliffWeight(pixel);
	[branch] if (cliffWeight < 1.0f)
		TerrainBlendLayersPBRDetail(pixel, color, normalTS, roughness, metallic, ao, baseHeight, unusedCavity);
	[branch] if (cliffWeight > 0.0f && cliffLayer >= 0)
	{
		float4 cliffColor;
		float3 cliffNormalTS;
		float4 cliffOrmh;
		TerrainSampleCliffSurface(pixel, (uint)cliffLayer, cliffColor, cliffNormalTS, cliffOrmh);
		const float cliffBlend = TerrainComputeCliffHeightBlend(cliffWeight, baseHeight, cliffOrmh.a);
		color = lerp(color, cliffColor, cliffBlend);
	}

	const uint4 bytes = uint4(round(float4(BakeLinearToSRGB(color.rgb), 1.0f - saturate(pixel.Hole)) * 255.0f));
	bakeOutput[index.y * width + index.x] = bytes.r | (bytes.g << 8) | (bytes.b << 16) | (bytes.a << 24);
}
