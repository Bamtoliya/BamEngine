// Unified Water U2: Async Compute Ocean FFT Spectrum Evolution (JONSWAP/Phillips dispersion).
// Advances initial conjugate spectrum h0(k), h0*(-k) to time-dependent height spectrum h(k, t)
// and horizontal choppiness displacement spectra Dx(k, t), Dz(k, t).
// Compatible with Slang DXIL, SPIR-V (vulkan1.3), and WebGPU WGSL.

static const float OCEAN_FFT_TWO_PI = 6.28318530718f;

struct OceanSpectrumParams
{
    uint GridResolution;
    float PatchSizeMeters;
    float TimeSeconds;
    float Gravity;

    float Choppiness;
    float AmplitudeScale;
    float DepthMeters;
    float Pad0;
};

ConstantBuffer<OceanSpectrumParams> gSpectrumParams : register(b0, space3);

// Input initial spectrum: xy = h0(k), zw = conj(h0(-k)).
Texture2D<float4> gInitialSpectrum : register(t0, space3);

// Output time-evolved complex spectra (ping-pong inputs to oceanFftCS):
// gHeightSpectrumOut: xy = h(k, t), zw = i * kx * h(k, t) (X-slope spectrum)
// gChoppySpectrumOut: xy = Dx(k, t), zw = Dz(k, t)
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gHeightSpectrumOut : register(u2, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gChoppySpectrumOut : register(u3, space3);

float2 ComplexMul(float2 a, float2 b)
{
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint N = max(gSpectrumParams.GridResolution, 1u);
    if (dispatchId.x >= N || dispatchId.y >= N)
        return;

    const int halfN = int(N >> 1u);
    const int nx = int(dispatchId.x) - halfN;
    const int nz = int(dispatchId.y) - halfN;

    const float patch = max(gSpectrumParams.PatchSizeMeters, 1.0f);
    const float2 kVec = float2(float(nx), float(nz)) * (OCEAN_FFT_TWO_PI / patch);
    const float kLen = length(kVec);

    if (kLen < 1.0e-5f)
    {
        gHeightSpectrumOut[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        gChoppySpectrumOut[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    // Finite-depth dispersion relation: omega^2 = g * k * tanh(k * depth).
    const float kd = clamp(kLen * max(gSpectrumParams.DepthMeters, 1.0f), 0.001f, 20.0f);
    const float omega = sqrt(max(gSpectrumParams.Gravity, 0.1f) * kLen * tanh(kd));
    const float phase = omega * gSpectrumParams.TimeSeconds;
    const float cosP = cos(phase);
    const float sinP = sin(phase);

    const float4 h0Pack = gInitialSpectrum.Load(int3(dispatchId.xy, 0));
    const float2 h0 = h0Pack.xy;
    const float2 h0ConjNegK = h0Pack.zw;

    const float2 expPos = float2(cosP, sinP);
    const float2 expNeg = float2(cosP, -sinP);

    const float2 ht = (ComplexMul(h0, expPos) + ComplexMul(h0ConjNegK, expNeg)) * max(gSpectrumParams.AmplitudeScale, 0.0f);

    // Choppiness spectra: Dx = -i * (kx / |k|) * h(k, t), Dz = -i * (kz / |k|) * h(k, t).
    const float2 kDir = kVec / kLen;
    const float chop = max(gSpectrumParams.Choppiness, 0.0f);
    const float2 dxSpec = float2(ht.y * kDir.x, -ht.x * kDir.x) * chop;
    const float2 dzSpec = float2(ht.y * kDir.y, -ht.x * kDir.y) * chop;

    // oceanFftCS PassMode 2 computes normals via spatial central differences on resolved height;
    // leave unused zw channels zero to avoid high-k slope overflow inside RGBA16F butterfly stages.
    gHeightSpectrumOut[dispatchId.xy] = float4(ht, 0.0f, 0.0f);
    gChoppySpectrumOut[dispatchId.xy] = float4(dxSpec, dzSpec);
}
