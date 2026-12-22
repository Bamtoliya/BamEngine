#ifndef BAM_AMBIENT_OCCLUSION_HLSLI
#define BAM_AMBIENT_OCCLUSION_HLSLI
// 앰비언트 오클루전 공통 정의 (DirectX12 Compute 전용)
// 상수 구조는 DeferredSceneRaytracing.cpp의 AmbientOcclusionParams(176바이트)와 일치해야 한다.
#include "shading_flags.hlsli"
#include "worldPosition.hlsli"

struct AmbientOcclusionParams
{
	float4x4 PrevViewProjection; // 이전 프레임의 지터 없는 카메라
	float3 CameraPosition;
	float Radius;                // 차폐를 찾는 반경(m)
	float3 ScreenRight;          // 화면 x(NDC)가 늘어나는 월드 방향
	float PixelsPerMeter;        // 카메라 거리 1m에서 1m가 차지하는 픽셀 수
	float3 ScreenUp;             // 화면 y(NDC, 위)가 늘어나는 월드 방향
	float MaxRadiusPixels;
	float3 PrevCameraPosition;
	float Power;                 // 화면 공간 AO의 대비
	float2 PrevJitterUV;         // 이전 G-Buffer의 TAA 지터(텍스처 좌표)
	uint FrameIndex;
	uint HistoryValid;
	uint SliceCount;
	uint StepCount;
	uint RayCount;
	float MaxHistory;
	float NormalBias;
	float DistanceBiasScale;
	uint InstanceTable;          // Bindless 레이트레이싱 인스턴스 표(RTAO 알파 테스트용)
	uint HasMotionVector;        // 1이면 t19에 이번 프레임 표면 모션 벡터(_MotionVectors)가 묶여 있음
};

ConstantBuffer<AmbientOcclusionParams> gAOParams : register(b1, space3);

Texture2D gDiffuse : register(t0, space3);
Texture2D gNormal : register(t1, space3);
Texture2D<float> gDepth : register(t4, space3);

float3 LoadWorldPositionFromDepth(int3 pixel)
{
	uint w, h;
	gDepth.GetDimensions(w, h);
	const float ndcDepth = gDepth.Load(pixel);
	return ReconstructWorldPositionFromPixel(pixel.xy, 1.0f / float2(max(w, 1u), max(h, 1u)), ndcDepth);
}

static const float AO_PI = 3.14159265359f;

// 화면 공간 AO를 받을 수 있는 픽셀. 위치가 없거나 Unlit이거나 재질이 FLAG_APPLY_SSAO를 끈 픽셀은 1을 쓴다.
bool ReceivesAmbientOcclusion(int3 pixel, out float3 normal, out float3 position)
{
	normal = float3(0.0f, 1.0f, 0.0f);
	position = float3(0.0f, 0.0f, 0.0f);
	if (gDiffuse.Load(pixel).a < 0.01f)
		return false;
	const float4 normalSample = gNormal.Load(pixel);
	const uint packedData = UnpackShadingData(normalSample.a);
	if ((packedData & SHADING_MODEL_MASK) == SHADING_MODEL_UNLIT || (packedData & FLAG_APPLY_SSAO) == 0u)
		return false;
	normal = normalize(normalSample.rgb * 2.0f - 1.0f);
	position = LoadWorldPositionFromDepth(pixel);
	return true;
}

// 바람에 흔들리는 식생(잎·잔디·나뭇가지) 픽셀 여부. 정적 TLAS BLAS와의 자기 교차 및 템포럴 탈락 방지에 쓴다.
bool IsFoliageAmbientOcclusionPixel(int3 pixel)
{
	const uint packedData = UnpackShadingData(gNormal.Load(pixel).a);
	return (packedData & SHADING_MODEL_MASK) == SHADING_MODEL_SUBSURFACE ||
		(packedData & (FLAG_FOLIAGE_TRANSMISSION | FLAG_FOLIAGE_WIND)) != 0u;
}

// G-Buffer에 표면이 있는 픽셀(차폐하는 쪽은 플래그와 무관하다)
bool HasSurface(int3 pixel)
{
	return gDiffuse.Load(pixel).a >= 0.01f;
}

uint HashAO(uint value)
{
	value ^= value >> 16u;
	value *= 0x7feb352du;
	value ^= value >> 15u;
	value *= 0x846ca68bu;
	value ^= value >> 16u;
	return value;
}

float RandomAO(uint2 pixel, uint frameIndex, uint index)
{
	// IGN + R2 준난수 시공간 시퀀스로 공간 블루 노이즈 분포와 프레임 누적 수렴 속도를 높인다.
	const uint t = frameIndex & 63u;
	const float2 r2Offset = float2(0.7548776662466927f, 0.5698402909980532f) * (float)(t + index * 17u);
	const float2 p = float2(pixel) + frac(r2Offset) * 64.0f;
	const float ign = frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
	const float phi = frac(0.61803398875f * (float)(index + t * 3u));
	return frac(ign + phi);
}

// 5비트 x 5비트(0..1023) 옥타헤드럴 법선 패킹: RGBA16F 알파 채널에 손실 없이 저장·복원한다.
float PackOctNormal10(float3 n)
{
	n /= max(abs(n.x) + abs(n.y) + abs(n.z), 1e-5f);
	const float2 signOct = float2(n.x >= 0.0f ? 1.0f : -1.0f, n.y >= 0.0f ? 1.0f : -1.0f);
	float2 oct = n.z >= 0.0f ? n.xy : (1.0f - abs(n.yx)) * signOct;
	const uint2 q = uint2(round(saturate(oct * 0.5f + 0.5f) * 31.0f));
	return (float)((q.y << 5u) | q.x);
}

float3 UnpackOctNormal10(float packed)
{
	const uint code = (uint)round(clamp(packed, 0.0f, 1023.0f));
	const float2 oct = (float2(code & 31u, (code >> 5u) & 31u) / 31.0f) * 2.0f - 1.0f;
	float3 n = float3(oct.x, oct.y, 1.0f - abs(oct.x) - abs(oct.y));
	if (n.z < 0.0f)
	{
		const float2 signOct = float2(n.x >= 0.0f ? 1.0f : -1.0f, n.y >= 0.0f ? 1.0f : -1.0f);
		n.xy = (1.0f - abs(n.yx)) * signOct;
	}
	return normalize(n);
}

#endif
