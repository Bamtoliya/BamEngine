#include "gpuParticle.hlsli"

// GPU 입자 생성·적분(칸마다 한 스레드). 생성은 ParticleSystem::SpawnEffectParticle의 GPU판이고(난수는 (시드, 입자 번호) 해시라 배치는 CPU와 다르다),
// 적분은 CPU UpdateEffectComponent와 같은 식이다(중력, 바람 쪽 항력, 와류, 바닥·화면 깊이 충돌과 같은 응답).
// - 즉시 교체(Hold): 칸 i = 입자 i, 시계 0에 모두 태어난다. 풀리기 전에는 매 프레임 지금 포즈로 다시 써서 스킨드 캐릭터를 따라가고,
//   풀린 뒤에는 풀린 순간의 위치에서 적분한다. 풀리는 시각은 노이즈(UV)로 정한다(CPU 경계식과 같다).
// - 연속 방출: k번째 입자는 방출률(또는 버스트)로 정해진 시각에 태어나 칸 k mod 칸 수를 차지한다. 칸의 주인이 바뀔 때만 생성값을 쓴다.
// 정적 메시 표면 표는 바인드 포즈 면적으로 삼각형을 고른다(스킨드도 같음).

ByteAddressBuffer g_Surface : register(t6, space3);
RWStructuredBuffer<GpuParticleState> g_State : register(u0, space3);
Texture2D<float4> g_Noise : register(t0, space1);
Texture2D<float4> g_Albedo : register(t1, space1);
// 화면 깊이 충돌: 같은 장면을 그린 지난 프레임 G-Buffer(조명 패스와 같은 자리). 쓰지 않으면 비어 있다.
Texture2D<float4> g_SceneDiffuse : register(t0, space3);
Texture2D<float4> g_SceneNormal : register(t1, space3);
Texture2D<float> g_SceneDepth : register(t4, space3);

// RenderCommands.h의 GpuParticleSpawnConstants(480바이트) 뒤에 뼈 행렬(뼈마다 3×4 행 3개)이 이어진다.
cbuffer GpuParticleSpawnConstants : register(b0, space3)
{
    float4x4 World;
    float4x4 InvWorld;
    float4 Direction;
    float4 SpeedLifetime;
    float4 RotationShape;
    float4 BoxExtents;
    float4 Emission;
    float4 ReleaseTiming;
    float4 SurfaceColor;
    float4 GravityDrag;
    float4 WindStep;
    float4 CurlFloor;
    uint4 Counts;
    uint4 Control;            // x 플래그, y 방출 비율(float 비트), z 충돌 응답
    float4 Collision;         // x 반발, y 마찰, z 최소 튕김 속력, w 충돌 반경
    float4x4 CollisionViewProj; // G-Buffer를 그린 지난 프레임 카메라
    float4x4 CollisionInvViewProj; // D32_FLOAT 깊이 → 월드 좌표 복원용
    float4 CollisionCamera;   // xyz 그 카메라 위치, w 깊이 두께
    float4 Bones[768];
};

static const uint FlagWorldSpace = 1u;
static const uint FlagAlignSurface = 2u;
static const uint FlagHold = 4u;
static const uint FlagReset = 8u;
static const uint FlagNoise = 16u;
static const uint FlagAlbedo = 32u;
static const uint FlagCurl = 64u;
static const uint FlagFloor = 128u;
static const uint FlagSceneDepth = 256u;
static const uint FlagCameraWrap = 512u;
// EParticleCollisionResponse와 같은 순서
static const uint ResponseBounce = 0u;
static const uint ResponseSlide = 1u;
static const uint ResponseDie = 2u;
static const uint ResponseStop = 3u;
static const uint ShapeSphere = 1u;
static const uint ShapeBox = 2u;
static const uint ShapeMeshSurface = 3u;
static const float TwoPi = 6.28318530718f;
static const float EdgeBand = 0.05f; // ParticleSystem.cpp MeshToParticlesEdgeBand와 같아야 한다
static const uint SurfaceHeaderBytes = 16u;

uint Pcg(uint value)
{
    const uint state = value * 747796405u + 2891336453u;
    const uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// [0, 1). stream마다 다른 값이다.
float Random(uint particle, uint stream)
{
    return Pcg(Pcg(particle * 16u + stream) ^ Counts.y) * (1.0f / 4294967296.0f);
}

float3x4 BoneRows(uint bone)
{
    if (bone >= Counts.w) return float3x4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0); // 범위 밖 본은 항등(CPU·스키닝 셰이더와 같다)
    return float3x4(Bones[bone * 3u], Bones[bone * 3u + 1u], Bones[bone * 3u + 2u]);
}

struct SurfaceVertex
{
    float3 Position;
    float3 Normal;
    float2 Uv;
};

// 표면 표: 헤더(삼각형 수, 정점 간격 바이트, 전체 면적, 0) → 정규화 누적 면적(삼각형 수) → 정점(삼각형 × 3).
// 정점은 위치·법선·UV(32바이트)이고 스킨드면 본 번호 4개·가중치 4개(64바이트)다.
SurfaceVertex LoadVertex(uint address, bool skinned)
{
    SurfaceVertex vertex;
    vertex.Position = asfloat(g_Surface.Load3(address));
    vertex.Normal = asfloat(g_Surface.Load3(address + 12u));
    vertex.Uv = asfloat(g_Surface.Load2(address + 24u));
    if (skinned && Counts.w > 0u)
    {
        const uint4 bones = g_Surface.Load4(address + 32u);
        const float4 weights = asfloat(g_Surface.Load4(address + 48u));
        if (weights.x + weights.y + weights.z + weights.w > 0.0001f)
        {
            const float3x4 skin = weights.x * BoneRows(bones.x) + weights.y * BoneRows(bones.y) + weights.z * BoneRows(bones.z) + weights.w * BoneRows(bones.w);
            vertex.Position = mul(skin, float4(vertex.Position, 1.0f));
            vertex.Normal = mul((float3x3)skin, vertex.Normal);
        }
    }
    return vertex;
}

bool SampleSurface(float pickRandom, float a, float b, out float3 position, out float3 normal, out float2 uv)
{
    position = 0.0f;
    normal = float3(0.0f, 1.0f, 0.0f);
    uv = 0.0f;
    const uint triangleCount = g_Surface.Load(0u);
    if (triangleCount == 0u) return false;
    const uint stride = g_Surface.Load(4u);

    // 누적 면적에서 pick보다 큰 첫 삼각형(CPU MeshSurfaceSampler의 upper_bound와 같다)
    const float pick = min(pickRandom, 0.9999999f);
    uint low = 0u, high = triangleCount;
    while (low < high)
    {
        const uint middle = (low + high) >> 1u;
        if (asfloat(g_Surface.Load(SurfaceHeaderBytes + middle * 4u)) > pick) high = middle;
        else low = middle + 1u;
    }
    const uint picked = min(low, triangleCount - 1u);
    const uint base = SurfaceHeaderBytes + triangleCount * 4u + picked * 3u * stride;
    const bool skinned = stride >= 64u;
    const SurfaceVertex v0 = LoadVertex(base, skinned);
    const SurfaceVertex v1 = LoadVertex(base + stride, skinned);
    const SurfaceVertex v2 = LoadVertex(base + stride * 2u, skinned);

    // 제곱근 방식: 삼각형 안에서 면적 균일
    const float root = sqrt(saturate(a));
    const float w1 = root * (1.0f - saturate(b));
    const float w2 = root * saturate(b);
    const float w0 = 1.0f - w1 - w2;
    position = v0.Position * w0 + v1.Position * w1 + v2.Position * w2;
    uv = v0.Uv * w0 + v1.Uv * w1 + v2.Uv * w2;
    const float3 blended = v0.Normal * w0 + v1.Normal * w1 + v2.Normal * w2;
    const float3 face = cross(v1.Position - v0.Position, v2.Position - v0.Position);
    normal = dot(blended, blended) > 1e-12f ? normalize(blended) : (dot(face, face) > 1e-24f ? normalize(face) : float3(0.0f, 1.0f, 0.0f));
    return true;
}

// CPU ParticleSurfaceEdgeFilter::Texel과 같은 최근접·Wrap 표본(샘플러 없이 Load)
float4 LoadTexel(Texture2D<float4> source, float2 uv)
{
    uint width, height;
    source.GetDimensions(width, height);
    if (width == 0u || height == 0u) return 1.0f;
    const float2 wrapped = uv - floor(uv);
    const uint2 texel = min(uint2(wrapped * float2(width, height)), uint2(width - 1u, height - 1u));
    return source.Load(int3(texel, 0));
}

GpuParticleState Spawn(uint particle, float birth, uint flags)
{
    GpuParticleState state = (GpuParticleState)0;
    state.Index = particle;
    state.Birth = birth;
    state.Release = -1.0f;
    state.Lifetime = max(lerp(SpeedLifetime.z, SpeedLifetime.w, Random(particle, 0u)), 0.001f);
    state.Rotation = Random(particle, 1u) * TwoPi;
    state.AngularVelocity = lerp(RotationShape.x, RotationShape.y, Random(particle, 2u));
    state.Tint = 1.0f;

    float3 offset = 0.0f;
    float3 normal = float3(0.0f, 1.0f, 0.0f);
    float2 uv = 0.0f;
    bool onSurface = false;
    const uint shape = (uint)RotationShape.z;
    if (shape == ShapeMeshSurface)
    {
        onSurface = SampleSurface(Random(particle, 3u), Random(particle, 4u), Random(particle, 5u), offset, normal, uv);
    }
    else if (shape == ShapeSphere)
    {
        const float z = Random(particle, 3u) * 2.0f - 1.0f;
        const float angle = Random(particle, 4u) * TwoPi;
        const float ring = sqrt(max(0.0f, 1.0f - z * z));
        const float radius = max(RotationShape.w, 0.0f) * pow(Random(particle, 5u), 1.0f / 3.0f); // 부피 균일
        offset = float3(ring * cos(angle), ring * sin(angle), z) * radius;
    }
    else if (shape == ShapeBox)
    {
        offset = (float3(Random(particle, 3u), Random(particle, 4u), Random(particle, 5u)) * 2.0f - 1.0f) * max(BoxExtents.xyz, 0.0f);
    }

    // 원뿔 방향(CPU와 같은 기준축 구성)
    float3 baseDir = ((flags & FlagAlignSurface) != 0u && onSurface) ? normal : Direction.xyz;
    baseDir = dot(baseDir, baseDir) < 0.0001f ? float3(0.0f, 1.0f, 0.0f) : normalize(baseDir);
    const float3 up = abs(baseDir.y) < 0.999f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 right = normalize(cross(up, baseDir));
    const float3 realUp = cross(baseDir, right);
    const float cosTheta = lerp(cos(clamp(Direction.w, 0.0f, 3.14159265f)), 1.0f, Random(particle, 6u));
    const float sinTheta = sqrt(max(0.0f, 1.0f - cosTheta * cosTheta));
    const float phi = Random(particle, 7u) * TwoPi;
    const float3 coneDir = right * (sinTheta * cos(phi)) + realUp * (sinTheta * sin(phi)) + baseDir * cosTheta;
    const float speed = lerp(SpeedLifetime.x, SpeedLifetime.y, Random(particle, 8u));

    const bool worldSpace = (flags & FlagWorldSpace) != 0u;
    if ((flags & FlagCameraWrap) != 0u)
    {
        const float3 wrapExtents = max(BoxExtents.xyz, float3(1.0f, 1.0f, 1.0f));
        const float3 randOffset = (float3(Random(particle, 3u), Random(particle, 4u), Random(particle, 5u)) * 2.0f - 1.0f) * wrapExtents;
        state.Position = CollisionCamera.xyz + randOffset;
    }
    else
    {
        state.Position = worldSpace ? mul(World, float4(offset, 1.0f)).xyz : offset;
    }
    state.Velocity = (worldSpace ? mul((float3x3)World, coneDir) : coneDir) * speed;

    if ((flags & FlagHold) != 0u)
    {
        state.Normal = worldSpace ? normalize(mul((float3x3)World, normal)) : normal;
        state.Tint = SurfaceColor * ((flags & FlagAlbedo) != 0u ? LoadTexel(g_Albedo, uv) : 1.0f);
        const float noise = (flags & FlagNoise) != 0u ? LoadTexel(g_Noise, uv).r : frac(sin(dot(uv, float2(12.9898f, 78.233f))) * 43758.5453f);
        state.Release = ReleaseTiming.x + ReleaseTiming.y * saturate((noise * ReleaseTiming.z + EdgeBand) / (1.001f + EdgeBand));
    }
    return state;
}

// ParticleSystem.cpp FastHash3D·Noise3D·ComputeCurlNoise3D와 같은 식(정수 곱은 32비트로 감긴다)
float FastHash3D(int x, int y, int z)
{
    int n = asint((uint)x * 374761393u + (uint)y * 668265263u + (uint)z * 3266489917u);
    n = (n ^ (n >> 13)) * 1274126177;
    return (float)(n & 0x7fffffff) / (float)0x7fffffff;
}

float Fade(float t)
{
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

float Grad(int h, float gx, float gy, float gz)
{
    const int n = h & 15;
    const float a = n < 8 ? gx : gy;
    const float b = n < 4 ? gy : (n == 12 || n == 14 ? gx : gz);
    return ((n & 1) == 0 ? a : -a) + ((n & 2) == 0 ? b : -b);
}

int NoiseHash(int x, int y, int z, int seed)
{
    return (int)(FastHash3D(x + seed, y + seed * 31, z + seed * 67) * 255.0f);
}

float Noise3D(float3 p, int seed)
{
    const float3 cell = floor(p);
    const int xi = (int)cell.x, yi = (int)cell.y, zi = (int)cell.z;
    const float3 f = p - cell;
    const float u = Fade(f.x), v = Fade(f.y), w = Fade(f.z);
    const float x00 = lerp(Grad(NoiseHash(xi, yi, zi, seed), f.x, f.y, f.z), Grad(NoiseHash(xi + 1, yi, zi, seed), f.x - 1.0f, f.y, f.z), u);
    const float x10 = lerp(Grad(NoiseHash(xi, yi + 1, zi, seed), f.x, f.y - 1.0f, f.z), Grad(NoiseHash(xi + 1, yi + 1, zi, seed), f.x - 1.0f, f.y - 1.0f, f.z), u);
    const float x01 = lerp(Grad(NoiseHash(xi, yi, zi + 1, seed), f.x, f.y, f.z - 1.0f), Grad(NoiseHash(xi + 1, yi, zi + 1, seed), f.x - 1.0f, f.y, f.z - 1.0f), u);
    const float x11 = lerp(Grad(NoiseHash(xi, yi + 1, zi + 1, seed), f.x, f.y - 1.0f, f.z - 1.0f), Grad(NoiseHash(xi + 1, yi + 1, zi + 1, seed), f.x - 1.0f, f.y - 1.0f, f.z - 1.0f), u);
    return lerp(lerp(x00, x10, v), lerp(x01, x11, v), w);
}

float3 CurlNoise(float3 position, float frequency, float strength)
{
    const float3 p = position * frequency;
    const float eps = 0.05f;
    const float invTwoEps = 1.0f / (2.0f * eps);
    const float3 dx = float3(eps, 0.0f, 0.0f), dy = float3(0.0f, eps, 0.0f), dz = float3(0.0f, 0.0f, eps);
    const float curlX = (Noise3D(p + dy, 203) - Noise3D(p - dy, 203)) * invTwoEps - (Noise3D(p + dz, 101) - Noise3D(p - dz, 101)) * invTwoEps;
    const float curlY = (Noise3D(p + dz, 0) - Noise3D(p - dz, 0)) * invTwoEps - (Noise3D(p + dx, 203) - Noise3D(p - dx, 203)) * invTwoEps;
    const float curlZ = (Noise3D(p + dx, 101) - Noise3D(p - dx, 101)) * invTwoEps - (Noise3D(p + dy, 0) - Noise3D(p - dy, 0)) * invTwoEps;
    return float3(curlX, curlY, curlZ) * strength;
}

// 화면 깊이 충돌: next가 지난 프레임에 보이던 표면 바로 뒤(반경 + 두께 안)에 있고 표면 쪽으로 움직이면 그 표면에 닿은 것으로 본다.
// 화면 밖·하늘·가려진 표면 뒤는 판정하지 않으므로 입자가 통과한다.
bool FindSceneDepthHit(float3 next, float3 moveVelocity, out float3 hitPoint, out float3 normal)
{
    hitPoint = next;
    normal = float3(0.0f, 1.0f, 0.0f);
    const float4 clip = mul(CollisionViewProj, float4(next, 1.0f));
    if (clip.w <= 0.0f) return false;
    const float2 uv = clip.xy / clip.w * float2(0.5f, -0.5f) + 0.5f;
    if (any(uv < 0.0f) || any(uv >= 1.0f)) return false;
    uint width, height;
    g_SceneDepth.GetDimensions(width, height);
    const int3 pixel = int3(int2(uv * float2(width, height)), 0);
    if (g_SceneDiffuse.Load(pixel).a < 0.01f) return false; // 하늘(조명 패스와 같은 판정)
    const float ndcDepth = g_SceneDepth.Load(pixel);
    if (ndcDepth >= 0.99999f) return false;
    const float3 encoded = g_SceneNormal.Load(pixel).xyz * 2.0f - 1.0f;
    if (dot(encoded, encoded) < 1e-4f) return false;
    normal = normalize(encoded);
    if (dot(moveVelocity, normal) >= 0.0f) return false; // 표면에서 멀어지는 중
    const float2 pixelUV = (float2(pixel.xy) + 0.5f) / float2(max(width, 1u), max(height, 1u));
    const float4 surfaceH = mul(CollisionInvViewProj, float4(pixelUV * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), ndcDepth, 1.0f));
    const float3 surface = surfaceH.xyz / max(abs(surfaceH.w), 1e-6f);
    const float3 ray = surface - CollisionCamera.xyz;
    const float rayLength = length(ray);
    if (rayLength <= 1e-4f) return false;
    const float behind = dot(next - surface, ray / rayLength) + Collision.w; // 반경만큼 앞에서 닿는다
    if (behind <= 0.0f || behind > Collision.w + CollisionCamera.w) return false;
    hitPoint = surface + normal * Collision.w;
    return true;
}

// CPU UpdateEffectComponent의 충돌 응답과 같은 식. stepVelocity·next·hitPoint는 월드이고, 속도는 시뮬레이션 공간으로 돌려 쓴다. 지우면 false.
bool RespondToCollision(inout GpuParticleState p, inout float3 next, float3 hitPoint, float3 normal, float hitFraction, float3 stepVelocity, float dt, bool worldSpace)
{
    const uint response = Control.z;
    if (response == ResponseDie)
    {
        p.Lifetime = 0.0f; // Index는 두어 연속 방출이 같은 입자를 다시 만들지 않게 한다
        return false;
    }
    if (response == ResponseStop)
    {
        p.Velocity = 0.0f;
        next = hitPoint;
        return true;
    }
    const float vn = dot(stepVelocity, normal);
    if (response == ResponseBounce)
    {
        next = hitPoint;
        if (vn < 0.0f)
        {
            float bounce = -vn * Collision.x;
            if (bounce < Collision.z) bounce = 0.0f;
            const float3 velocity = (stepVelocity - vn * normal) * saturate(1.0f - Collision.y) + bounce * normal;
            p.Velocity = worldSpace ? velocity : mul((float3x3)InvWorld, velocity);
            next = hitPoint + velocity * dt * (1.0f - hitFraction);
        }
        return true;
    }
    // ResponseSlide: 충돌 뒤 남은 시간만큼 면을 따라 움직인다(바닥에 붙어 hitFraction이 0이어도 미끄러진다).
    float3 velocity = stepVelocity;
    if (vn < 0.0f)
    {
        velocity = (stepVelocity - vn * normal) * saturate(1.0f - Collision.y * dt);
        p.Velocity = worldSpace ? velocity : mul((float3x3)InvWorld, velocity);
    }
    next = hitPoint + velocity * dt * (1.0f - hitFraction);
    return true;
}

// 이번 단계(시계 clock - dt ~ clock) 중 입자가 움직인 구간만큼 CPU 적분(UpdateEffectComponent)과 같은 순서로 적분한다.
// 멈춘 입자는 움직이지 않고, 이번 단계 안에서 태어나거나 풀린 입자는 그 순간부터만 적분한다.
void Integrate(inout GpuParticleState p, float clock, uint flags)
{
    if (p.Lifetime <= 0.0f) return;
    const float start = p.Release >= 0.0f ? p.Release : p.Birth;
    const float dt = clamp(clock - max(start, clock - WindStep.w), 0.0f, WindStep.w);
    const float age = clock - start;
    if (dt <= 0.0f || age >= p.Lifetime) return;

    p.Velocity += GravityDrag.xyz * dt;
    if (GravityDrag.w > 0.0f) p.Velocity += (WindStep.xyz - p.Velocity) * saturate(GravityDrag.w * dt);

    const bool worldSpace = (flags & FlagWorldSpace) != 0u;
    const float3 previous = worldSpace ? p.Position : mul(World, float4(p.Position, 1.0f)).xyz;
    float3 moveVelocity = worldSpace ? p.Velocity : mul((float3x3)World, p.Velocity);
    if ((flags & FlagCurl) != 0u)
    {
        const float scroll = age * CurlFloor.z;
        moveVelocity += CurlNoise(previous + float3(0.3f, 0.15f, 0.2f) * scroll, CurlFloor.y, CurlFloor.x);
    }
    float3 next = previous + moveVelocity * dt;
    float3 hitPoint = next;
    float3 normal = float3(0.0f, 1.0f, 0.0f);
    float hitFraction = 0.0f; // 화면 깊이는 닿은 순간을 모르므로 단계 처음에 닿은 것으로 본다
    bool hit = false;
    if ((flags & FlagFloor) != 0u && next.y < CurlFloor.w && (previous.y >= CurlFloor.w || moveVelocity.y < 0.0f))
    {
        const float dy = next.y - previous.y;
        hitFraction = abs(dy) > 0.0001f ? saturate((CurlFloor.w - previous.y) / dy) : 0.0f;
        hitPoint = lerp(previous, next, hitFraction);
        hitPoint.y = CurlFloor.w;
        hit = true;
    }
    else if ((flags & FlagSceneDepth) != 0u)
    {
        hit = FindSceneDepthHit(next, moveVelocity, hitPoint, normal);
    }
    if (hit && !RespondToCollision(p, next, hitPoint, normal, hitFraction, moveVelocity, dt, worldSpace)) return;
    if ((flags & FlagCameraWrap) != 0u)
    {
        const float3 extents = max(BoxExtents.xyz, float3(1.0f, 1.0f, 1.0f));
        const float3 span = extents * 2.0f;
        const float3 rel = next - CollisionCamera.xyz + extents;
        next = CollisionCamera.xyz - extents + (rel - floor(rel / span) * span);
    }
    p.Position = worldSpace ? next : mul(InvWorld, float4(next, 1.0f)).xyz;
}

[numthreads(64, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint slot = dispatchId.x;
    if (slot >= Counts.x) return;
    const uint flags = Control.x;
    const bool reset = (flags & FlagReset) != 0u;
    const float clock = ReleaseTiming.w;
    GpuParticleState state = g_State[slot];

    if ((flags & FlagHold) == 0u)
    {
        // 지금 시계까지 태어난 입자 수. 방출률이 있으면 방출률, 없으면 버스트(간격마다 Counts.z개)
        const float end = Emission.y >= 0.0f ? min(clock, Emission.y) : clock;
        const float elapsed = end - Emission.x;
        uint born = 0u;
        if (elapsed > 0.0f)
        {
            if (Emission.z > 0.0f) born = (uint)floor(elapsed * Emission.z);
            else if (Counts.z > 0u && Emission.w > 0.0f) born = (uint)floor(elapsed / Emission.w) * Counts.z;
        }
        if (born <= slot)
        {
            if (reset || state.Index != GpuParticleEmptyIndex)
            {
                GpuParticleState empty = (GpuParticleState)0;
                empty.Index = GpuParticleEmptyIndex;
                g_State[slot] = empty;
            }
            return;
        }
        // 이 칸의 가장 최근 주인. 칸이 모자라면 오래된 입자를 덮어쓴다(CPU는 maxParticles에서 생성을 멈춘다).
        const uint particle = slot + Counts.x * ((born - 1u - slot) / Counts.x);
        if (reset || state.Index != particle)
        {
            const float birth = Emission.z > 0.0f ? Emission.x + (particle + 1u) / Emission.z : Emission.x + (particle / Counts.z + 1u) * Emission.w;
            state = Spawn(particle, birth, flags);
            // 방출 비율(Control.y): 솎아낸 입자는 빈 칸으로 두되 Index는 남겨 같은 입자를 다시 판정하지 않는다.
            if (Random(particle, 9u) >= asfloat(Control.y)) state.Lifetime = 0.0f;
        }
    }
    // 즉시 교체: 풀리기 전에는 지금 포즈로 다시 쓴다(추종). 풀린 뒤에는 남은 위치에서 적분한다.
    else if (reset || state.Index != slot || clock < state.Release)
    {
        state = Spawn(slot, 0.0f, flags);
    }

    Integrate(state, clock, flags);
    g_State[slot] = state;
}
