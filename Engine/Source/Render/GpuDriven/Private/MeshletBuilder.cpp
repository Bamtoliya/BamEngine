#include "MeshletBuilder.h"
#include "Mesh.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Engine
{
    namespace
    {
        uint32 PackSnorm8Cone(const signed char axis[3], signed char cutoff) noexcept
        {
            return static_cast<uint32>(static_cast<uint8>(axis[0])) |
                (static_cast<uint32>(static_cast<uint8>(axis[1])) << 8u) |
                (static_cast<uint32>(static_cast<uint8>(axis[2])) << 16u) |
                (static_cast<uint32>(static_cast<uint8>(cutoff)) << 24u);
        }

        bool MeshletIsFiniteVec3(const vec3& v) noexcept
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }
    }

    MeshletData MeshletBuilder::Build(
        std::span<const vec3> positions,
        std::span<const uint32> indices,
        const MeshletBuildOptions& options)
    {
        MeshletData result{};
        const uint32 vertexCount = static_cast<uint32>(positions.size());
        const uint32 rawTriCount = static_cast<uint32>(indices.size() / 3u);
        if (vertexCount < 3u || rawTriCount == 0u)
            return result;

        std::vector<uint32> validIndices;
        validIndices.reserve(static_cast<sizet>(rawTriCount) * 3u);
        for (uint32 t = 0u; t < rawTriCount; ++t)
        {
            const uint32 i0 = indices[static_cast<sizet>(t) * 3u + 0u];
            const uint32 i1 = indices[static_cast<sizet>(t) * 3u + 1u];
            const uint32 i2 = indices[static_cast<sizet>(t) * 3u + 2u];
            if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount)
                continue;
            if (!MeshletIsFiniteVec3(positions[i0]) || !MeshletIsFiniteVec3(positions[i1]) || !MeshletIsFiniteVec3(positions[i2]))
                continue;
            validIndices.push_back(i0);
            validIndices.push_back(i1);
            validIndices.push_back(i2);
        }

        if (validIndices.empty())
            return result;

        const uint32 maxVertices = std::clamp(options.MaxVertices, 3u, 256u);
        const uint32 maxTriangles = std::clamp(options.MaxTriangles, 1u, 512u);
        const f32 coneWeight = std::isfinite(options.ConeWeight) ? std::clamp(options.ConeWeight, 0.0f, 1.0f) : DefaultConeWeight;

        const sizet maxMeshlets = meshopt_buildMeshletsBound(validIndices.size(), maxVertices, maxTriangles);
        if (maxMeshlets == 0u)
            return result;

        std::vector<meshopt_Meshlet> rawMeshlets(maxMeshlets);
        const sizet paddedTriStride = (static_cast<sizet>(maxTriangles) * 3u + 3u) & ~static_cast<sizet>(3u);
        const sizet maxVertexEntries = (std::max)(validIndices.size(), maxMeshlets * static_cast<sizet>(maxVertices));
        const sizet maxTriangleBytes = (std::max)(validIndices.size(), maxMeshlets * paddedTriStride);

        result.MeshletVertices.resize(maxVertexEntries);
        result.MeshletTriangles.resize(maxTriangleBytes);

        const sizet meshletCount = meshopt_buildMeshlets(
            rawMeshlets.data(),
            result.MeshletVertices.data(),
            result.MeshletTriangles.data(),
            validIndices.data(),
            validIndices.size(),
            reinterpret_cast<const float*>(positions.data()),
            positions.size(),
            sizeof(vec3),
            maxVertices,
            maxTriangles,
            coneWeight);

        if (meshletCount == 0u)
        {
            result.Clear();
            return result;
        }

        const meshopt_Meshlet& last = rawMeshlets[meshletCount - 1u];
        result.MeshletVertices.resize(static_cast<sizet>(last.vertex_offset) + last.vertex_count);
        const sizet exactTriBytes = static_cast<sizet>(last.triangle_offset) + static_cast<sizet>(last.triangle_count) * 3u;
        // Pad micro-index byte stream to 4-byte boundary so GPU ByteAddressBuffer.Load never reads past end.
        const sizet paddedTriBytes = (exactTriBytes + 3u) & ~static_cast<sizet>(3u);
        result.MeshletTriangles.resize(paddedTriBytes, 0u);

        result.Meshlets.resize(meshletCount);
        result.SourceVertexCount = vertexCount;
        result.SourceTriangleCount = static_cast<uint32>(validIndices.size() / 3u);

        for (sizet i = 0u; i < meshletCount; ++i)
        {
            const meshopt_Meshlet& m = rawMeshlets[i];
            uint32* vertPtr = result.MeshletVertices.data() + m.vertex_offset;
            uint8* triPtr = result.MeshletTriangles.data() + m.triangle_offset;

            if (options.OptimizeMeshlets)
                meshopt_optimizeMeshlet(vertPtr, triPtr, m.triangle_count, m.vertex_count);

            const meshopt_Bounds bounds = meshopt_computeMeshletBounds(
                vertPtr,
                triPtr,
                m.triangle_count,
                reinterpret_cast<const float*>(positions.data()),
                positions.size(),
                sizeof(vec3));

            MeshletDesc& desc = result.Meshlets[i];
            desc.VertexOffset = m.vertex_offset;
            desc.VertexCount = m.vertex_count;
            desc.TriangleOffset = m.triangle_offset;
            desc.TriangleCount = m.triangle_count;
            desc.BoundsCenter = vec3(bounds.center[0], bounds.center[1], bounds.center[2]);
            desc.BoundsRadius = std::isfinite(bounds.radius) && bounds.radius >= 0.0f ? bounds.radius : 0.0f;
            desc.ConeApex = vec3(bounds.cone_apex[0], bounds.cone_apex[1], bounds.cone_apex[2]);
            desc.ConeCutoff = std::isfinite(bounds.cone_cutoff) ? bounds.cone_cutoff : 1.0f;
            desc.ConeAxis = vec3(bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2]);
            desc.PackedConeS8 = PackSnorm8Cone(bounds.cone_axis_s8, bounds.cone_cutoff_s8);
        }

        return result;
    }

    MeshletData MeshletBuilder::BuildFromRaw(
        const void* positionData,
        uint32 vertexCount,
        uint32 positionStride,
        const void* indexData,
        uint32 indexCount,
        uint32 indexStride,
        const MeshletBuildOptions& options)
    {
        if (!positionData || vertexCount < 3u || positionStride < sizeof(vec3))
            return {};

        std::vector<vec3> positions(vertexCount);
        const uint8* posBytes = static_cast<const uint8*>(positionData);
        for (uint32 i = 0u; i < vertexCount; ++i)
            std::memcpy(&positions[i], posBytes + static_cast<sizet>(i) * positionStride, sizeof(vec3));

        std::vector<uint32> indices;
        if (indexData && indexCount >= 3u)
        {
            if (indexStride != sizeof(uint16) && indexStride != sizeof(uint32))
                return {};
            indices.resize(indexCount);
            const uint8* idxBytes = static_cast<const uint8*>(indexData);
            if (indexStride == sizeof(uint32))
            {
                std::memcpy(indices.data(), idxBytes, static_cast<sizet>(indexCount) * sizeof(uint32));
            }
            else
            {
                for (uint32 i = 0u; i < indexCount; ++i)
                {
                    uint16 idx16 = 0u;
                    std::memcpy(&idx16, idxBytes + static_cast<sizet>(i) * sizeof(uint16), sizeof(uint16));
                    indices[i] = idx16;
                }
            }
        }
        else
        {
            const uint32 triVertexCount = (vertexCount / 3u) * 3u;
            indices.resize(triVertexCount);
            for (uint32 i = 0u; i < triVertexCount; ++i)
                indices[i] = i;
        }

        return Build(positions, indices, options);
    }

    MeshletData MeshletBuilder::BuildFromMesh(const Mesh& mesh, const MeshletBuildOptions& options)
    {
        if (mesh.GetTopology() != ETopology::TriangleList)
            return {};

        const uint32 vertexCount = mesh.GetStreamCount(EMeshStream::Position);
        const uint32 positionStride = mesh.GetStreamStride(EMeshStream::Position);
        const auto& rawPositions = mesh.GetRawStreamData(EMeshStream::Position);
        if (vertexCount < 3u || positionStride < sizeof(vec3) ||
            rawPositions.size() < static_cast<sizet>(vertexCount) * positionStride)
            return {};

        const uint32 indexCount = mesh.GetIndexCount();
        const uint32 indexStride = mesh.GetIndexStride();
        const auto& rawIndices = mesh.GetRawIndexData();
        const bool hasIndexed = indexCount >= 3u &&
            (indexStride == sizeof(uint16) || indexStride == sizeof(uint32)) &&
            rawIndices.size() >= static_cast<sizet>(indexCount) * indexStride;

        return BuildFromRaw(
            rawPositions.data(),
            vertexCount,
            positionStride,
            hasIndexed ? rawIndices.data() : nullptr,
            hasIndexed ? indexCount : 0u,
            hasIndexed ? indexStride : 0u,
            options);
    }

    bool MeshletBuilder::IsMeshletBackfaceCulled(const MeshletDesc& meshlet, const vec3& localCameraPos) noexcept
    {
        if (!std::isfinite(meshlet.ConeCutoff) || meshlet.ConeCutoff >= 1.0f)
            return false;
        if (!MeshletIsFiniteVec3(meshlet.ConeApex) || !MeshletIsFiniteVec3(meshlet.ConeAxis) || !MeshletIsFiniteVec3(localCameraPos))
            return false;

        const vec3 viewFromCamera = meshlet.ConeApex - localCameraPos;
        const f32 distSq = glm::dot(viewFromCamera, viewFromCamera);
        if (!(distSq > 1.0e-12f))
            return false;

        return glm::dot(viewFromCamera, meshlet.ConeAxis) >= meshlet.ConeCutoff * std::sqrt(distSq);
    }

    bool MeshletBuilder::IsMeshletBackfaceCulledWorld(
        const MeshletDesc& meshlet,
        const mat4& worldMatrix,
        const vec3& worldCameraPos,
        bool twoSided) noexcept
    {
        if (twoSided || !std::isfinite(meshlet.ConeCutoff) || meshlet.ConeCutoff >= 1.0f)
            return false;

        const f32 det = glm::determinant(mat3(worldMatrix));
        if (!std::isfinite(det) || std::abs(det) < 1.0e-12f)
            return false;

        const mat4 invWorld = glm::inverse(worldMatrix);
        const vec3 localCameraPos = vec3(invWorld * vec4(worldCameraPos, 1.0f));
        return IsMeshletBackfaceCulled(meshlet, localCameraPos);
    }
}
