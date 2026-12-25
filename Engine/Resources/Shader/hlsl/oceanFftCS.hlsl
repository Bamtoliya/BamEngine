// Unified Water U2: Async Compute Radix-2 Stockham 2D IFFT & Displacement/Normal/Jacobian Resolve.
// PassMode == 0: Horizontal butterfly stage (ping -> pong)
// PassMode == 1: Vertical butterfly stage (ping -> pong)
// PassMode == 2: Final spatial resolve -> Displacement (xyz, foamMask) & NormalJacobian (nx, ny, nz, jacobian)
// Compatible with Slang DXIL, SPIR-V (vulkan1.3), and WebGPU WGSL.

static const float OCEAN_IFFT_TWO_PI = 6.28318530718f;

struct OceanFftParams
{
    uint GridResolution;
    uint StageIndex;
    uint PassMode;
    float PatchSizeMeters;

    float Choppiness;
    float FoamBias;
    float InvGridArea;
    float Pad0;
};

ConstantBuffer<OceanFftParams> gFftParams : register(b0, space3);

Texture2D<float4> gInputA : register(t0, space3); // Height+SlopeX spectrum (or resolved height in PassMode 2)
Texture2D<float4> gInputB : register(t1, space3); // Choppy Dx+Dz spectrum (or resolved chop in PassMode 2)

[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gOutputA : register(u2, space3); // Butterfly ping-pong A, or Displacement (dx, dy, dz, foamMask)
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gOutputB : register(u3, space3); // Butterfly ping-pong B, or NormalJacobian (nx, ny, nz, jacobian)

float2 ComplexMulFft(float2 a, float2 b)
{
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

float4 ButterflyPair(float4 evenVal, float4 oddVal, float2 twiddle)
{
    const float2 low = evenVal.xy + ComplexMulFft(twiddle, oddVal.xy);
    const float2 high = evenVal.zw + ComplexMulFft(twiddle, oddVal.zw);
    return float4(low, high);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint N = max(gFftParams.GridResolution, 1u);
    if (dispatchId.x >= N || dispatchId.y >= N)
        return;

    if (gFftParams.PassMode < 2u)
    {
        const uint span = 1u << gFftParams.StageIndex;
        const uint block = span << 1u;
        const bool horizontal = (gFftParams.PassMode == 0u);
        const uint coord = horizontal ? dispatchId.x : dispatchId.y;

        const uint halfN = N >> 1u;
        const uint k = coord & (span - 1u);
        const uint baseIdx = (coord >> (gFftParams.StageIndex + 1u)) * span;
        const uint evenCoord = (baseIdx + k) & (N - 1u);
        const uint oddCoord = (evenCoord + halfN) & (N - 1u);

        const float angle = OCEAN_IFFT_TWO_PI * float(coord & (block - 1u)) / float(block);
        const float2 twiddle = float2(cos(angle), sin(angle));

        const int2 evenTex = horizontal ? int2(int(evenCoord), int(dispatchId.y)) : int2(int(dispatchId.x), int(evenCoord));
        const int2 oddTex = horizontal ? int2(int(oddCoord), int(dispatchId.y)) : int2(int(dispatchId.x), int(oddCoord));

        const float4 aEven = gInputA.Load(int3(evenTex, 0));
        const float4 aOdd = gInputA.Load(int3(oddTex, 0));
        const float4 bEven = gInputB.Load(int3(evenTex, 0));
        const float4 bOdd = gInputB.Load(int3(oddTex, 0));

        gOutputA[dispatchId.xy] = ButterflyPair(aEven, aOdd, twiddle);
        gOutputB[dispatchId.xy] = ButterflyPair(bEven, bOdd, twiddle);
        return;
    }

    // PassMode == 2: Resolve spatial displacement, finite-difference surface normal, Jacobian, and crest foam mask.
    const int nInt = int(N);
    const int2 p = int2(dispatchId.xy);
    const int2 pL = int2((p.x + nInt - 1) % nInt, p.y);
    const int2 pR = int2((p.x + 1) % nInt, p.y);
    const int2 pD = int2(p.x, (p.y + nInt - 1) % nInt);
    const int2 pU = int2(p.x, (p.y + 1) % nInt);

    const float signCenter = (((dispatchId.x + dispatchId.y) & 1u) != 0u) ? -1.0f : 1.0f;
    const float signNeighbor = -signCenter;
    const float normScale = max(gFftParams.InvGridArea, 1.0e-8f);

    const float hC = gInputA.Load(int3(p, 0)).x * signCenter * normScale;
    const float hL = gInputA.Load(int3(pL, 0)).x * signNeighbor * normScale;
    const float hR = gInputA.Load(int3(pR, 0)).x * signNeighbor * normScale;
    const float hD = gInputA.Load(int3(pD, 0)).x * signNeighbor * normScale;
    const float hU = gInputA.Load(int3(pU, 0)).x * signNeighbor * normScale;

    const float4 chopC = gInputB.Load(int3(p, 0)) * (signCenter * normScale);
    const float4 chopL = gInputB.Load(int3(pL, 0)) * (signNeighbor * normScale);
    const float4 chopR = gInputB.Load(int3(pR, 0)) * (signNeighbor * normScale);
    const float4 chopD = gInputB.Load(int3(pD, 0)) * (signNeighbor * normScale);
    const float4 chopU = gInputB.Load(int3(pU, 0)) * (signNeighbor * normScale);

    const float dxMeters = max(gFftParams.PatchSizeMeters / float(N), 1.0e-3f);
    const float invTwoDx = 0.5f / dxMeters;

    const float dhdx = (hR - hL) * invTwoDx;
    const float dhdz = (hU - hD) * invTwoDx;
    const float3 normal = normalize(float3(-dhdx, 1.0f, -dhdz));

    const float dDxdx = (chopR.x - chopL.x) * invTwoDx;
    const float dDzdz = (chopU.z - chopD.z) * invTwoDx;
    const float dDxdz = (chopU.x - chopD.x) * invTwoDx;
    const float jacobian = (1.0f + dDxdx) * (1.0f + dDzdz) - dDxdz * dDxdz;
    const float foamMask = saturate((gFftParams.FoamBias - jacobian) * 1.85f);

    gOutputA[dispatchId.xy] = float4(chopC.x, hC, chopC.z, foamMask);
    gOutputB[dispatchId.xy] = float4(normal, jacobian);
}
