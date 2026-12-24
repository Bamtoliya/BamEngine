struct PS_INPUT
{
    float4 Position : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

// 풀스크린 화면 이펙트 상수 버퍼 (b0, space3, 80바이트)
struct ScreenEffectParams
{
    float4 Color;   // rgb: 효과 색상, a: 불투명도
    float4 Timing;  // x: Intensity, y: Time, z: NormalizedAge, w: Mode (0:SpeedLines, 1:RadialBlur, 2:VignetteFlash, 3:ColorFlash)
    float4 Radial;  // xy: CenterUV, z: InnerRadius, w: OuterRadius
    float4 Motion;  // xy: Direction, z: Density, w: Speed
    float4 Extra;   // x: BlurStrength, y: AspectRatio, z: Reserved, w: Reserved
};

Texture2D inputTexture : register(t0, space3);
SamplerState inputSampler : register(s0, space3);
ConstantBuffer<ScreenEffectParams> gParams : register(b0, space3);

static const float PI = 3.14159265f;
static const float TWO_PI = 6.28318530f;

float Hash11(float p)
{
    p = frac(p * 0.1031f);
    p *= p + 33.33f;
    p *= p + p;
    return frac(p);
}

// 1개 각도 레이어의 안티앨리어싱된 방사형 속도선 마스크
float SampleSpeedLineLayer(float angle01, float dist, float density, float time, float seedOffset)
{
    float sectorF = angle01 * density;
    float sectorIdx = floor(sectorF);
    float sectorFrac = frac(sectorF) - 0.5f;

    float rndA = Hash11(sectorIdx + seedOffset);
    float rndB = Hash11(sectorIdx * 1.73f + seedOffset + 17.13f);
    float rndC = Hash11(sectorIdx * 2.41f + seedOffset + 53.7f);

    // 각 섹터의 중심 오프셋과 두께를 다르게 줘서 자연스러운 바람 줄기 분포를 만든다.
    float lineCenter = (rndA - 0.5f) * 0.36f;
    float lineHalfWidth = lerp(0.04f, 0.14f, rndB);
    float angularMask = 1.0f - smoothstep(lineHalfWidth * 0.35f, lineHalfWidth, abs(sectorFrac - lineCenter));

    // 시간에 따라 바깥쪽으로 빠르게 뻗어 나가는 스트릭 파동
    float pulse = 0.5f + 0.5f * sin(time * (1.0f + rndC * 1.4f) + rndA * TWO_PI - dist * 5.0f);
    float streakStart = lerp(gParams.Radial.z, gParams.Radial.w, rndB * 0.45f + (1.0f - pulse) * 0.25f);
    float radialMask = smoothstep(streakStart, gParams.Radial.w, dist);

    // 일부 섹터는 간헐적으로 비워 과도한 화면 가림을 방지
    float gate = smoothstep(0.25f, 0.72f, rndC + pulse * 0.35f);
    return angularMask * radialMask * gate;
}

float3 SampleRadialBlurColor(float2 uv, float2 centerUV, float distMask, float strength)
{
    float2 toCenter = centerUV - uv;
    float3 accum = float3(0.0f, 0.0f, 0.0f);
    const int kSamples = 6;
    [unroll]
    for (int i = 0; i < kSamples; ++i)
    {
        float t = (float(i) / float(kSamples - 1)) * strength * distMask;
        accum += inputTexture.Sample(inputSampler, clamp(uv + toCenter * t, 0.001f, 0.999f)).rgb;
    }
    return accum / float(kSamples);
}

float4 main(PS_INPUT input) : SV_TARGET
{
    float2 uv = input.TexCoord;
    float4 baseSample = inputTexture.Sample(inputSampler, uv);

    float intensity = max(gParams.Timing.x, 0.0f);
    if (intensity <= 0.0001f)
        return baseSample;

    float time = gParams.Timing.y;
    int mode = int(gParams.Timing.w + 0.5f);
    float2 centerUV = gParams.Radial.xy + gParams.Motion.xy * 0.15f;
    float innerRadius = gParams.Radial.z;
    float outerRadius = max(innerRadius + 0.01f, gParams.Radial.w);
    float density = max(gParams.Motion.z, 4.0f);
    float speed = gParams.Motion.w;
    float blurStrength = clamp(gParams.Extra.x, 0.0f, 1.0f);
    float aspect = max(gParams.Extra.y, 0.25f);

    float2 delta = uv - centerUV;
    float2 aspectDelta = float2(delta.x * aspect, delta.y);
    float dist = length(aspectDelta) * 2.0f;
    float edgeMask = smoothstep(innerRadius, outerRadius, dist);

    float3 outRgb = baseSample.rgb;

    if (mode == 0)
    {
        // 0: SpeedLines (바람 갈라지는 방사형 속도선 + 선택적 방사형 블러)
        if (blurStrength > 0.001f)
        {
            float blurAmount = blurStrength * 0.08f * min(intensity, 1.5f);
            float3 blurred = SampleRadialBlurColor(uv, centerUV, edgeMask, blurAmount);
            outRgb = lerp(outRgb, blurred, saturate(edgeMask * intensity * 0.75f));
        }

        float angle = atan2(aspectDelta.y, aspectDelta.x);
        float angle01 = frac(angle / TWO_PI + 1.0f);

        float primary = SampleSpeedLineLayer(angle01, dist, density, time * speed, 1.0f);
        float secondary = SampleSpeedLineLayer(angle01, dist, density * 1.65f, time * speed * 1.35f, 91.7f) * 0.65f;
        float lineMask = saturate((primary + secondary) * edgeMask * intensity * gParams.Color.a);

        // 속도선은 선명도를 살리면서 과노출을 피하도록 스크린/가산 혼합으로 합성
        outRgb = saturate(lerp(outRgb, gParams.Color.rgb, lineMask * 0.85f) + gParams.Color.rgb * (lineMask * 0.35f));
    }
    else if (mode == 1)
    {
        // 1: RadialBlur (중심 방사형 블러 + 미세 색수차)
        float blurAmount = max(blurStrength, 0.12f) * 0.14f * min(intensity, 2.0f);
        float2 toCenter = centerUV - uv;
        float3 accum = float3(0.0f, 0.0f, 0.0f);
        const int kSamples = 8;
        [unroll]
        for (int i = 0; i < kSamples; ++i)
        {
            float t = (float(i) / float(kSamples - 1)) * blurAmount * edgeMask;
            accum += inputTexture.Sample(inputSampler, clamp(uv + toCenter * t, 0.001f, 0.999f)).rgb;
        }
        float3 blurred = accum / float(kSamples);

        // 외곽 미세 색수차로 대시/충격파 느낌 보강
        float chroma = blurAmount * 0.18f * edgeMask;
        float rCh = inputTexture.Sample(inputSampler, clamp(uv - toCenter * chroma, 0.001f, 0.999f)).r;
        float bCh = inputTexture.Sample(inputSampler, clamp(uv + toCenter * chroma, 0.001f, 0.999f)).b;
        blurred = lerp(blurred, float3(rCh, blurred.g, bCh), saturate(blurStrength * 0.8f));

        outRgb = lerp(outRgb, blurred, saturate(edgeMask * intensity));
    }
    else if (mode == 2)
    {
        // 2: VignetteFlash (피격·저체력·경고 화면 테두리 비네트)
        float pulse = (abs(speed) > 0.01f) ? (0.85f + 0.15f * sin(time * speed)) : 1.0f;
        float mask = saturate(edgeMask * intensity * gParams.Color.a * pulse);
        outRgb = lerp(outRgb, gParams.Color.rgb, mask);
    }
    else
    {
        // 3: ColorFlash (섬광·임팩트 풀스크린 틴트 플래시)
        float mask = saturate(intensity * gParams.Color.a);
        outRgb = lerp(outRgb, gParams.Color.rgb, mask);
    }

    return float4(outRgb, baseSample.a);
}
