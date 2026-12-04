#ifndef BAM_NORMAL_MAP_DECODE_HLSLI
#define BAM_NORMAL_MAP_DECODE_HLSLI

float3 DecodeTangentNormal(float3 sampleValue, bool isBC5)
{
	float3 normal = sampleValue * 2.0f - 1.0f;
	if (isBC5)
		normal.z = sqrt(saturate(1.0f - dot(normal.xy, normal.xy)));
	return normal;
}

bool TryDecodeTangentNormal(float3 sampleValue, bool isBC5, out float3 normal)
{
	normal = DecodeTangentNormal(sampleValue, isBC5);
	return isBC5 || (sampleValue.z > 0.45f && abs(length(normal) - 1.0f) < 0.4f);
}

#endif
