#ifndef BAM_ANISOTROPY_HLSLI
#define BAM_ANISOTROPY_HLSLI

// 이방성 셰이딩 모델(G12). G-Buffer RT5(_ShadingData, RGBA16F)의 r = 세기(-1~1), g = 접선 회전각(바퀴 수 0~1)이다.
// 회전각은 법선만으로 정하는 기준 틀(Duff 2017)에 대한 각이라 G-Buffer에 접선을 따로 두지 않는다.

static const float ANISOTROPY_TWO_PI = 6.28318530718f;

void BuildNormalBasis(float3 n, out float3 t, out float3 b)
{
    const float s = n.z >= 0.0f ? 1.0f : -1.0f;
    const float a = -1.0f / (s + n.z);
    const float c = n.x * n.y * a;
    t = float3(1.0f + s * n.x * n.x * a, s * c, -s * n.x);
    b = float3(c, s + n.y * n.y * a, -n.y);
}

// 접선(아무 길이, 법선과 직교하지 않아도 됨)을 법선 기준 틀의 회전각으로 바꾼다. 접선이 법선과 평행하면 0이다.
float EncodeAnisotropyAngle(float3 n, float3 tangent)
{
    float3 t, b;
    BuildNormalBasis(n, t, b);
    const float x = dot(tangent, t);
    const float y = dot(tangent, b);
    if (x * x + y * y < 1e-12f)
        return 0.0f;
    return frac(atan2(y, x) / ANISOTROPY_TWO_PI + 1.0f);
}

float3 DecodeAnisotropyTangent(float3 n, float angle)
{
    float3 t, b;
    BuildNormalBasis(n, t, b);
    float s, c;
    sincos(angle * ANISOTROPY_TWO_PI, s, c);
    return t * c + b * s;
}

// 접선 공간 결 방향(x = 메시 접선, y = 종법선, z = 법선)을 월드로. 메시 접선이 법선과 평행하면 법선 기준 틀을 쓴다.
float3 AnisotropyTangentToWorld(float3 direction, float3 n, float3 meshTangent)
{
    float3 t = meshTangent - dot(meshTangent, n) * n;
    float3 b;
    if (dot(t, t) > 1e-8f)
    {
        t = normalize(t);
        b = cross(n, t);
    }
    else
        BuildNormalBasis(n, t, b);
    return direction.x * t + direction.y * b + direction.z * n;
}

// 이방성 GGX 분포(Burley 2012, Filament). roughness는 지각 거칠기(α = roughness²)다. anisotropy 0이면 등방 GGX와 같다.
float DistributionGGXAnisotropic(float3 n, float3 h, float3 t, float roughness, float anisotropy)
{
    const float alpha = roughness * roughness;
    const float at = max(alpha * (1.0f + anisotropy), 0.001f);
    const float ab = max(alpha * (1.0f - anisotropy), 0.001f);
    const float3 b = cross(n, t);
    const float3 d = float3(dot(t, h) / at, dot(b, h) / ab, max(dot(n, h), 0.0f));
    const float denominator = dot(d, d);
    return 1.0f / (3.14159265359f * at * ab * denominator * denominator);
}

// 환경 반사용 굽은 법선(Filament): 결 방향으로 반사 로브가 늘어나는 근사. anisotropy 0이면 법선 그대로다.
float3 AnisotropicBentNormal(float3 n, float3 v, float3 t, float roughness, float anisotropy)
{
    if (anisotropy == 0.0f)
        return n;
    const float3 direction = anisotropy >= 0.0f ? cross(n, t) : t;
    const float3 bentTangent = cross(direction, v);
    const float3 bentNormal = cross(bentTangent, direction);
    const float bend = abs(anisotropy) * saturate(5.0f * roughness);
    const float3 result = lerp(n, bentNormal, bend);
    return dot(result, result) > 1e-8f ? normalize(result) : n;
}

#endif
