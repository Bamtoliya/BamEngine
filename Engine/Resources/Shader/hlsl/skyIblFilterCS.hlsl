#include "skyIblCube.hlsli"

TextureCube<float4> SkyCube : register(t0, space1);
TextureCube<float4> TargetCube : register(t1, space1);
SamplerState SkySampler : register(s0, space1);
[[vk::image_format("rgba16f")]]
RWTexture2DArray<float4> OutputCube : register(u2, space3);

cbuffer FilterParams : register(b0, space3)
{
    float Roughness;
    uint Diffuse;
    float Blend;
    uint Mip;
};

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint width, height, faces;
    OutputCube.GetDimensions(width, height, faces);
    if (id.x >= width || id.y >= height || id.z >= faces)
        return;

    const float3 normal = SkyIblCubeDirection(id.z, id.xy, uint2(width, height));
    if (Diffuse == 2u)
    {
        OutputCube[id] = lerp(SkyCube.SampleLevel(SkySampler, normal, Mip),
            TargetCube.SampleLevel(SkySampler, normal, Mip), Blend);
        return;
    }
    if (Diffuse == 0u && Roughness == 0.0f)
    {
        OutputCube[id] = SkyCube.SampleLevel(SkySampler, normal, 0.0f);
        return;
    }

    uint srcWidth, srcHeight, srcLevels;
    SkyCube.GetDimensions(0, srcWidth, srcHeight, srcLevels);
    const float saTexel = 4.0f * 3.14159265359f / max(6.0f * float(srcWidth) * float(srcWidth), 1.0f);

    const float3 up = abs(normal.y) < 0.99f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 tangent = normalize(cross(up, normal));
    const float3 bitangent = cross(normal, tangent);
    const float alpha2 = Roughness * Roughness * Roughness * Roughness;
    const uint sampleCount = (srcLevels > 1u) ? 128u : 64u;
    float3 color = 0.0f;
    float totalWeight = 0.0f;

    [loop] for (uint i = 0u; i < sampleCount; ++i)
    {
        const float u = (float(i) + 0.5f) / float(sampleCount);
        const float phi = float(reversebits(i)) * (6.28318530718f / 4294967296.0f);
        const float cosTheta = Diffuse != 0u ? sqrt(1.0f - u) : sqrt((1.0f - u) / (1.0f + (alpha2 - 1.0f) * u));
        const float sinTheta = sqrt(saturate(1.0f - cosTheta * cosTheta));
        const float3 direction = tangent * (cos(phi) * sinTheta) + bitangent * (sin(phi) * sinTheta) + normal * cosTheta;
        const float3 light = Diffuse != 0u ? direction : reflect(-normal, direction);
        const float weight = Diffuse != 0u ? 1.0f : saturate(dot(normal, light));
        if (weight > 0.0f)
        {
            float sampleMip = 0.0f;
            if (srcLevels > 1u)
            {
                float pdf = 1.0f;
                if (Diffuse != 0u)
                {
                    pdf = max(cosTheta / 3.14159265359f, 1e-4f);
                }
                else
                {
                    const float denom = (cosTheta * cosTheta) * (alpha2 - 1.0f) + 1.0f;
                    const float D = alpha2 / max(3.14159265359f * denom * denom, 1e-5f);
                    pdf = max(D * 0.25f, 1e-4f);
                }
                const float saSample = 1.0f / (float(sampleCount) * pdf + 1e-4f);
                sampleMip = clamp(0.5f * log2(saSample / saTexel), 0.0f, float(srcLevels - 1u));
            }
            color += SkyCube.SampleLevel(SkySampler, light, sampleMip).rgb * weight;
            totalWeight += weight;
        }
    }

    // Cosine-weighted diffuse samples already include the normalized Lambert kernel.
    OutputCube[id] = float4(color / max(totalWeight, 1e-4f), 1.0f);
}
