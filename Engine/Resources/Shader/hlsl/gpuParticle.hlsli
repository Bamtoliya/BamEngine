#ifndef GPU_PARTICLE_HLSLI
#define GPU_PARTICLE_HLSLI

// RenderCommands.h의 GpuParticleState(80바이트)와 같아야 한다. gpuParticleSpawnCS가 쓰고 gbufferGpuParticleVS가 읽는다.
struct GpuParticleState
{
    float3 Position;
    float Release;          // 풀리는 시각(시계 초). 음수면 멈추지 않고 Birth부터 움직인다
    float3 Velocity;
    float Lifetime;         // 0 이하면 빈 칸
    float3 Normal;          // 멈춘 동안 원판 방향(0이면 빌보드)
    float Rotation;
    float4 Tint;            // 멈춘 동안의 표면 색
    float Birth;
    float AngularVelocity;
    uint Index;             // 이 칸을 차지한 입자 번호(0xFFFFFFFF면 빈 칸)
    uint Pad;
};

static const uint GpuParticleEmptyIndex = 0xFFFFFFFFu;

#endif
