#pragma once

#include "Engine_API.h"
#include "Types.h"

#include <cstdint>
#include <span>
#include <vector>

namespace Engine
{
    class Mesh;

    // GPU-aligned meshlet descriptor (64 bytes, 16-byte aligned; matches visibilityBuffer.hlsli MeshletDesc).
    struct alignas(16) MeshletDesc
    {
        uint32 VertexOffset = 0u;    // Element offset into MeshletVertices (uint32)
        uint32 VertexCount = 0u;     // Local unique vertex count [1..MaxVertices]
        uint32 TriangleOffset = 0u;  // Byte offset into MeshletTriangles (uint8, 3 bytes per triangle)
        uint32 TriangleCount = 0u;   // Triangle count [1..MaxTriangles]

        vec3 BoundsCenter{ 0.0f };   // Local-space bounding sphere center
        f32 BoundsRadius = 0.0f;     // Local-space bounding sphere radius

        vec3 ConeApex{ 0.0f };       // Local-space normal cone apex for perspective backface culling
        f32 ConeCutoff = 1.0f;       // >= 1.0 disables cone culling (degenerate or wide normal spread)

        vec3 ConeAxis{ 0.0f };       // Normalized normal cone axis
        uint32 PackedConeS8 = 0u;    // [0..7]=axis.x, [8..15]=axis.y, [16..23]=axis.z, [24..31]=cutoff (SNORM8)
    };
    static_assert(sizeof(MeshletDesc) == 64, "MeshletDesc must be 64 bytes to match visibilityBuffer.hlsli");

    struct MeshletBuildOptions
    {
        uint32 MaxVertices = 64u;
        uint32 MaxTriangles = 124u;
        f32 ConeWeight = 0.25f;
        bool OptimizeMeshlets = true;
    };

    struct MeshletData
    {
        std::vector<MeshletDesc> Meshlets;
        std::vector<uint32> MeshletVertices;   // Indirection from local vertex index -> source mesh vertex index
        std::vector<uint8> MeshletTriangles;   // Micro-index buffer (3 local uint8 indices per triangle, 4-byte tail padded)
        uint32 SourceVertexCount = 0u;
        uint32 SourceTriangleCount = 0u;

        [[nodiscard]] bool IsValid() const noexcept { return !Meshlets.empty(); }

        void Clear()
        {
            Meshlets.clear();
            MeshletVertices.clear();
            MeshletTriangles.clear();
            SourceVertexCount = 0u;
            SourceTriangleCount = 0u;
        }
    };

    class ENGINE_API MeshletBuilder
    {
    public:
        static constexpr uint32 DefaultMaxVertices = 64u;
        static constexpr uint32 DefaultMaxTriangles = 124u;
        static constexpr f32 DefaultConeWeight = 0.25f;

        [[nodiscard]] static MeshletData Build(
            std::span<const vec3> positions,
            std::span<const uint32> indices,
            const MeshletBuildOptions& options = {});

        [[nodiscard]] static MeshletData BuildFromRaw(
            const void* positionData,
            uint32 vertexCount,
            uint32 positionStride,
            const void* indexData,
            uint32 indexCount,
            uint32 indexStride,
            const MeshletBuildOptions& options = {});

        [[nodiscard]] static MeshletData BuildFromMesh(
            const Mesh& mesh,
            const MeshletBuildOptions& options = {});

        // Perspective normal-cone backface culling in local mesh space (matches meshoptimizer.h & meshletCullCS.hlsl).
        [[nodiscard]] static bool IsMeshletBackfaceCulled(
            const MeshletDesc& meshlet,
            const vec3& localCameraPos) noexcept;

        // Affine-invariant world-space backface cone test (transforms camera into local space via inverse(worldMatrix)).
        [[nodiscard]] static bool IsMeshletBackfaceCulledWorld(
            const MeshletDesc& meshlet,
            const mat4& worldMatrix,
            const vec3& worldCameraPos,
            bool twoSided = false) noexcept;
    };
}
