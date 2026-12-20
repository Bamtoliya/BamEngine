#include "Mesh.h"
#include "MeshletBuilder.h"
#include "RenderGraph.h"
#include "VisibilityBufferRenderer.h"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace
{
    using namespace Engine;

    bool Expect(bool condition, std::string_view description)
    {
        if (!condition)
        {
            std::cerr << "[FAIL] " << description << '\n';
            return false;
        }
        std::cout << "[PASS] " << description << '\n';
        return true;
    }

    struct RawTriMesh
    {
        std::vector<vec3> Positions;
        std::vector<uint32> Indices;
    };

    // Outward-facing unit cube [-0.5, 0.5]^3 matching BuiltInPrimitiveMeshes winding (cross(p1-p0, p2-p0) = outward normal).
    RawTriMesh BuildUnitCubeMesh()
    {
        RawTriMesh mesh{};
        const std::array<vec3, 24> verts = { {
            // +Z
            { -0.5f,  0.5f,  0.5f }, {  0.5f,  0.5f,  0.5f }, {  0.5f, -0.5f,  0.5f }, { -0.5f, -0.5f,  0.5f },
            // -Z
            {  0.5f,  0.5f, -0.5f }, { -0.5f,  0.5f, -0.5f }, { -0.5f, -0.5f, -0.5f }, {  0.5f, -0.5f, -0.5f },
            // +Y
            { -0.5f,  0.5f, -0.5f }, {  0.5f,  0.5f, -0.5f }, {  0.5f,  0.5f,  0.5f }, { -0.5f,  0.5f,  0.5f },
            // -Y
            { -0.5f, -0.5f,  0.5f }, {  0.5f, -0.5f,  0.5f }, {  0.5f, -0.5f, -0.5f }, { -0.5f, -0.5f, -0.5f },
            // +X
            {  0.5f,  0.5f,  0.5f }, {  0.5f,  0.5f, -0.5f }, {  0.5f, -0.5f, -0.5f }, {  0.5f, -0.5f,  0.5f },
            // -X
            { -0.5f,  0.5f, -0.5f }, { -0.5f,  0.5f,  0.5f }, { -0.5f, -0.5f,  0.5f }, { -0.5f, -0.5f, -0.5f }
        } };
        mesh.Positions.assign(verts.begin(), verts.end());
        mesh.Indices.reserve(36u);
        for (uint32 face = 0u; face < 6u; ++face)
        {
            const uint32 s = face * 4u;
            mesh.Indices.push_back(s + 0u); mesh.Indices.push_back(s + 2u); mesh.Indices.push_back(s + 1u);
            mesh.Indices.push_back(s + 0u); mesh.Indices.push_back(s + 3u); mesh.Indices.push_back(s + 2u);
        }
        return mesh;
    }

    // Outward-facing UV sphere with slices * stacks * 2 triangles (non-degenerate polar caps).
    RawTriMesh BuildUvSphereMesh(uint32 slices, uint32 stacks, f32 radius = 1.0f)
    {
        RawTriMesh mesh{};
        mesh.Positions.reserve(static_cast<sizet>(stacks + 1u) * (slices + 1u));
        for (uint32 st = 0u; st <= stacks; ++st)
        {
            const f32 v = static_cast<f32>(st) / static_cast<f32>(stacks);
            const f32 phi = v * glm::pi<f32>();
            const f32 y = std::cos(phi) * radius;
            const f32 sinPhi = std::sin(phi) * radius;
            for (uint32 sl = 0u; sl <= slices; ++sl)
            {
                const f32 u = static_cast<f32>(sl) / static_cast<f32>(slices);
                const f32 theta = u * glm::two_pi<f32>();
                const f32 x = sinPhi * std::cos(theta);
                const f32 z = sinPhi * std::sin(theta);
                mesh.Positions.emplace_back(x, y, z);
            }
        }

        const uint32 ringStride = slices + 1u;
        for (uint32 st = 0u; st < stacks; ++st)
        {
            for (uint32 sl = 0u; sl < slices; ++sl)
            {
                const uint32 i00 = st * ringStride + sl;
                const uint32 i10 = i00 + 1u;
                const uint32 i01 = (st + 1u) * ringStride + sl;
                const uint32 i11 = i01 + 1u;

                // Ensure outward normal: cross(p1 - p0, p2 - p0) points along +radial.
                if (st > 0u)
                {
                    const vec3 n = glm::cross(mesh.Positions[i10] - mesh.Positions[i00], mesh.Positions[i01] - mesh.Positions[i00]);
                    const vec3 c = mesh.Positions[i00] + mesh.Positions[i10] + mesh.Positions[i01];
                    if (glm::dot(n, c) >= 0.0f)
                    {
                        mesh.Indices.push_back(i00); mesh.Indices.push_back(i10); mesh.Indices.push_back(i01);
                    }
                    else
                    {
                        mesh.Indices.push_back(i00); mesh.Indices.push_back(i01); mesh.Indices.push_back(i10);
                    }
                }
                if (st + 1u < stacks)
                {
                    const vec3 n = glm::cross(mesh.Positions[i10] - mesh.Positions[i11], mesh.Positions[i01] - mesh.Positions[i11]);
                    const vec3 c = mesh.Positions[i11] + mesh.Positions[i10] + mesh.Positions[i01];
                    if (glm::dot(n, c) >= 0.0f)
                    {
                        mesh.Indices.push_back(i11); mesh.Indices.push_back(i10); mesh.Indices.push_back(i01);
                    }
                    else
                    {
                        mesh.Indices.push_back(i11); mesh.Indices.push_back(i01); mesh.Indices.push_back(i10);
                    }
                }
            }
        }
        return mesh;
    }

    // Planar grid on z = 0 facing +Z (all triangle normals = (0, 0, +1)).
    RawTriMesh BuildPlanarGridMesh(uint32 cols, uint32 rows, f32 size = 4.0f)
    {
        RawTriMesh mesh{};
        mesh.Positions.reserve(static_cast<sizet>(cols + 1u) * (rows + 1u));
        for (uint32 y = 0u; y <= rows; ++y)
        {
            const f32 fy = (static_cast<f32>(y) / static_cast<f32>(rows) - 0.5f) * size;
            for (uint32 x = 0u; x <= cols; ++x)
            {
                const f32 fx = (static_cast<f32>(x) / static_cast<f32>(cols) - 0.5f) * size;
                mesh.Positions.emplace_back(fx, fy, 0.0f);
            }
        }
        const uint32 stride = cols + 1u;
        for (uint32 y = 0u; y < rows; ++y)
        {
            for (uint32 x = 0u; x < cols; ++x)
            {
                const uint32 a = y * stride + x;
                const uint32 b = a + 1u;
                const uint32 c = (y + 1u) * stride + x;
                const uint32 d = c + 1u;
                // cross(b - a, d - a) = (+x) x (+x + y) = +Z
                mesh.Indices.push_back(a); mesh.Indices.push_back(b); mesh.Indices.push_back(d);
                mesh.Indices.push_back(a); mesh.Indices.push_back(d); mesh.Indices.push_back(c);
            }
        }
        return mesh;
    }

    std::tuple<uint32, uint32, uint32> CanonicalTriangle(uint32 a, uint32 b, uint32 c)
    {
        // Preserve orientation (cyclic rotations only) so winding is also verified.
        if (a <= b && a <= c) return { a, b, c };
        if (b <= a && b <= c) return { b, c, a };
        return { c, a, b };
    }

    bool VerifyMeshletCoverageAndBounds(const RawTriMesh& src, const MeshletData& data, std::string_view label)
    {
        bool ok = true;
        const uint32 expectedTris = static_cast<uint32>(src.Indices.size() / 3u);
        ok &= Expect(data.IsValid(), std::string(label) + ": meshlet build produced non-empty MeshletData");
        ok &= Expect(data.SourceTriangleCount == expectedTris, std::string(label) + ": SourceTriangleCount matches input");
        ok &= Expect((data.MeshletTriangles.size() % 4u) == 0u, std::string(label) + ": MeshletTriangles tail is 4-byte aligned");

        std::map<std::tuple<uint32, uint32, uint32>, int32> triBalance;
        for (uint32 t = 0u; t < expectedTris; ++t)
        {
            const auto key = CanonicalTriangle(src.Indices[t * 3u], src.Indices[t * 3u + 1u], src.Indices[t * 3u + 2u]);
            triBalance[key] += 1;
        }

        uint32 totalMeshletTris = 0u;
        bool limitsValid = true;
        bool boundsEncloseAll = true;
        bool indicesInRange = true;

        for (const MeshletDesc& m : data.Meshlets)
        {
            if (m.VertexCount == 0u || m.VertexCount > MeshletBuilder::DefaultMaxVertices ||
                m.TriangleCount == 0u || m.TriangleCount > MeshletBuilder::DefaultMaxTriangles)
                limitsValid = false;

            if (static_cast<sizet>(m.VertexOffset) + m.VertexCount > data.MeshletVertices.size() ||
                static_cast<sizet>(m.TriangleOffset) + static_cast<sizet>(m.TriangleCount) * 3u > data.MeshletTriangles.size())
            {
                indicesInRange = false;
                continue;
            }

            // Bounding sphere encloses every local vertex of the meshlet
            for (uint32 lv = 0u; lv < m.VertexCount; ++lv)
            {
                const uint32 gv = data.MeshletVertices[m.VertexOffset + lv];
                if (gv >= src.Positions.size())
                {
                    indicesInRange = false;
                    continue;
                }
                const f32 dist = glm::distance(src.Positions[gv], m.BoundsCenter);
                if (dist > m.BoundsRadius + 1.0e-3f)
                    boundsEncloseAll = false;
            }

            for (uint32 t = 0u; t < m.TriangleCount; ++t)
            {
                const uint8 l0 = data.MeshletTriangles[m.TriangleOffset + t * 3u + 0u];
                const uint8 l1 = data.MeshletTriangles[m.TriangleOffset + t * 3u + 1u];
                const uint8 l2 = data.MeshletTriangles[m.TriangleOffset + t * 3u + 2u];
                if (l0 >= m.VertexCount || l1 >= m.VertexCount || l2 >= m.VertexCount)
                {
                    indicesInRange = false;
                    continue;
                }
                const uint32 g0 = data.MeshletVertices[m.VertexOffset + l0];
                const uint32 g1 = data.MeshletVertices[m.VertexOffset + l1];
                const uint32 g2 = data.MeshletVertices[m.VertexOffset + l2];
                const auto key = CanonicalTriangle(g0, g1, g2);
                triBalance[key] -= 1;
                ++totalMeshletTris;
            }
        }

        bool exactCoverage = (totalMeshletTris == expectedTris);
        for (const auto& [tri, count] : triBalance)
        {
            if (count != 0)
            {
                exactCoverage = false;
                break;
            }
        }

        ok &= Expect(limitsValid, std::string(label) + ": all meshlets obey maxVertices=64, maxTriangles=124");
        ok &= Expect(indicesInRange, std::string(label) + ": all local and global meshlet indices are in bounds");
        ok &= Expect(exactCoverage, std::string(label) + ": 100% triangle & winding coverage (zero dropped/duplicated)");
        ok &= Expect(boundsEncloseAll, std::string(label) + ": every meshlet bounding sphere encloses all its vertices");
        return ok;
    }

    // -------------------------------------------------------------------------
    // Test 1: MeshletBuilder + Mesh::GetMeshletData + Backface Cone Culling
    // -------------------------------------------------------------------------
    bool TestMeshletBuilderAndConeCulling()
    {
        bool ok = true;

        // 1A. Cube mesh
        const RawTriMesh cube = BuildUnitCubeMesh();
        const MeshletData cubeMeshlets = MeshletBuilder::Build(cube.Positions, cube.Indices);
        ok &= VerifyMeshletCoverageAndBounds(cube, cubeMeshlets, "Cube");

        // 1B. Multi-meshlet UV Sphere (32x16 -> 960 tris -> >= 8 meshlets)
        const RawTriMesh sphere = BuildUvSphereMesh(32u, 16u, 1.0f);
        const MeshletData sphereMeshlets = MeshletBuilder::Build(sphere.Positions, sphere.Indices);
        ok &= VerifyMeshletCoverageAndBounds(sphere, sphereMeshlets, "UVSphere(32x16)");
        ok &= Expect(sphereMeshlets.Meshlets.size() >= 8u,
            "UVSphere(32x16) splits into multiple meshlets (" + std::to_string(sphereMeshlets.Meshlets.size()) + ")");

        // 1C. Verify zero false-negative backface cone culling on closed UV sphere
        const vec3 sphereCam(0.0f, 0.0f, 10.0f);
        uint32 sphereCulled = 0u;
        bool sphereFalseNegative = false;
        for (const MeshletDesc& m : sphereMeshlets.Meshlets)
        {
            if (!MeshletBuilder::IsMeshletBackfaceCulled(m, sphereCam))
                continue;
            ++sphereCulled;
            for (uint32 t = 0u; t < m.TriangleCount; ++t)
            {
                const uint32 g0 = sphereMeshlets.MeshletVertices[m.VertexOffset + sphereMeshlets.MeshletTriangles[m.TriangleOffset + t * 3u + 0u]];
                const uint32 g1 = sphereMeshlets.MeshletVertices[m.VertexOffset + sphereMeshlets.MeshletTriangles[m.TriangleOffset + t * 3u + 1u]];
                const uint32 g2 = sphereMeshlets.MeshletVertices[m.VertexOffset + sphereMeshlets.MeshletTriangles[m.TriangleOffset + t * 3u + 2u]];
                const vec3 p0 = sphere.Positions[g0];
                const vec3 p1 = sphere.Positions[g1];
                const vec3 p2 = sphere.Positions[g2];
                const vec3 triN = glm::cross(p1 - p0, p2 - p0);
                // Front-facing triangle has dot(triN, p0 - cam) < 0.
                if (glm::dot(triN, p0 - sphereCam) < -1.0e-4f)
                    sphereFalseNegative = true;
            }
        }
        ok &= Expect(!sphereFalseNegative, "UVSphere cone culling has zero false negatives against front-facing triangles");
        ok &= Expect(sphereCulled > 0u && sphereCulled < sphereMeshlets.Meshlets.size(),
            "UVSphere cone culling rejects back-hemisphere meshlets (" + std::to_string(sphereCulled) + "/" +
            std::to_string(sphereMeshlets.Meshlets.size()) + ")");

        // 1D. Planar grid (+Z normals): 0 culled from front, 100% culled from back, non-uniform scale & two-sided invariant
        const RawTriMesh plane = BuildPlanarGridMesh(16u, 16u, 4.0f);
        const MeshletData planeMeshlets = MeshletBuilder::Build(plane.Positions, plane.Indices);
        ok &= VerifyMeshletCoverageAndBounds(plane, planeMeshlets, "PlanarGrid(16x16)");
        ok &= Expect(planeMeshlets.Meshlets.size() >= 4u, "PlanarGrid(16x16) splits into multiple meshlets");

        uint32 frontCulled = 0u;
        uint32 backCulled = 0u;
        uint32 nonUniformBackCulled = 0u;
        uint32 twoSidedBackCulled = 0u;
        const mat4 nonUniformWorld = glm::translate(mat4(1.0f), vec3(2.0f, -1.0f, 3.0f)) *
            glm::scale(mat4(1.0f), vec3(3.0f, 0.4f, 2.5f));
        for (const MeshletDesc& m : planeMeshlets.Meshlets)
        {
            if (MeshletBuilder::IsMeshletBackfaceCulled(m, vec3(0.0f, 0.0f, 10.0f)))
                ++frontCulled;
            if (MeshletBuilder::IsMeshletBackfaceCulled(m, vec3(0.0f, 0.0f, -10.0f)))
                ++backCulled;
            if (MeshletBuilder::IsMeshletBackfaceCulledWorld(m, nonUniformWorld, vec3(2.0f, -1.0f, -10.0f), false))
                ++nonUniformBackCulled;
            if (MeshletBuilder::IsMeshletBackfaceCulledWorld(m, nonUniformWorld, vec3(2.0f, -1.0f, -10.0f), true))
                ++twoSidedBackCulled;
        }
        ok &= Expect(frontCulled == 0u, "PlanarGrid front camera culls 0 meshlets");
        ok &= Expect(backCulled == planeMeshlets.Meshlets.size(), "PlanarGrid back camera culls 100% of meshlets");
        ok &= Expect(nonUniformBackCulled == planeMeshlets.Meshlets.size(), "Affine-invariant world cone culling holds under non-uniform scale");
        ok &= Expect(twoSidedBackCulled == 0u, "Two-sided flag disables backface cone culling");

        // 1E. Headless Engine::Mesh::GetMeshletData() integration
        std::vector<VertexPosition> meshPos;
        meshPos.reserve(cube.Positions.size());
        for (const vec3& p : cube.Positions)
            meshPos.push_back({ p });

        MeshCreateDesc meshDesc{};
        meshDesc.Streams[static_cast<uint32>(EMeshStream::Position)] = {
            meshPos.data(), static_cast<uint32>(meshPos.size()), static_cast<uint32>(sizeof(VertexPosition))
        };
        meshDesc.IndexData = const_cast<uint32*>(cube.Indices.data());
        meshDesc.IndexCount = static_cast<uint32>(cube.Indices.size());
        meshDesc.IndexStride = static_cast<uint32>(sizeof(uint32));

        Mesh* engineMesh = Mesh::Create(&meshDesc);
        ok &= Expect(engineMesh != nullptr, "Headless Mesh::Create succeeds for Meshlet integration");
        if (engineMesh)
        {
            const MeshletData& cached1 = engineMesh->GetMeshletData();
            const MeshletData& cached2 = engineMesh->GetMeshletData();
            ok &= Expect(cached1.IsValid() && cached1.SourceTriangleCount == 12u, "Mesh::GetMeshletData builds valid cached meshlets");
            ok &= Expect(&cached1 == &cached2 && cached1.Meshlets.size() == cached2.Meshlets.size(),
                "Mesh::GetMeshletData reuses versioned cache on repeated calls");
            engineMesh->Free();
            delete engineMesh;
        }

        return ok;
    }

    // Software depth rasterizer helper for an axis-aligned rectangular wall in world space (Standard-Z [0..1]).
    void RasterizeWallDepth(
        uint32 width,
        uint32 height,
        const mat4& viewProj,
        const vec3& wallMin,
        const vec3& wallMax,
        std::vector<f32>& depthBuffer)
    {
        // Project wall front face corners (min Z face closest to camera at z = -10).
        const f32 zFace = wallMin.z;
        const std::array<vec3, 4> corners = { {
            { wallMin.x, wallMin.y, zFace },
            { wallMax.x, wallMin.y, zFace },
            { wallMax.x, wallMax.y, zFace },
            { wallMin.x, wallMax.y, zFace }
        } };

        vec2 minUV(1.0f);
        vec2 maxUV(0.0f);
        f32 wallNdcZ = 1.0f;
        for (const vec3& c : corners)
        {
            const vec4 clip = viewProj * vec4(c, 1.0f);
            const vec3 ndc = vec3(clip) / clip.w;
            const vec2 uv(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
            minUV = glm::min(minUV, uv);
            maxUV = glm::max(maxUV, uv);
            wallNdcZ = (std::min)(wallNdcZ, ndc.z);
        }

        const int32 x0 = std::clamp(static_cast<int32>(std::ceil(minUV.x * static_cast<f32>(width))), 0, static_cast<int32>(width) - 1);
        const int32 x1 = std::clamp(static_cast<int32>(std::floor(maxUV.x * static_cast<f32>(width))) - 1, 0, static_cast<int32>(width) - 1);
        const int32 y0 = std::clamp(static_cast<int32>(std::ceil(minUV.y * static_cast<f32>(height))), 0, static_cast<int32>(height) - 1);
        const int32 y1 = std::clamp(static_cast<int32>(std::floor(maxUV.y * static_cast<f32>(height))) - 1, 0, static_cast<int32>(height) - 1);

        for (int32 y = y0; y <= y1; ++y)
        {
            for (int32 x = x0; x <= x1; ++x)
            {
                f32& dst = depthBuffer[static_cast<sizet>(y) * width + static_cast<sizet>(x)];
                dst = (std::min)(dst, wallNdcZ);
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Conservative Hi-Z Pyramid + 2-Pass Hi-Z Occlusion Culling
    // -------------------------------------------------------------------------
    bool TestTwoPassHiZOcclusion()
    {
        bool ok = true;

        // 2A. Non-power-of-two odd-dimension Hi-Z pyramid conservativeness (160x90 -> odd dims 20x11, 10x5, 5x2)
        {
            constexpr uint32 W = 160u;
            constexpr uint32 H = 90u;
            std::vector<f32> depth(static_cast<sizet>(W) * H, 0.25f);
            // Put far-depth holes on odd trailing borders to verify odd-edge max propagation
            depth[static_cast<sizet>(H - 1u) * W + (W - 1u)] = 0.95f;
            depth[static_cast<sizet>(21u) * W + 19u] = 0.85f;

            HiZPyramid hiz;
            hiz.BuildFromDepthBuffer(W, H, depth);
            ok &= Expect(hiz.IsValid() && hiz.GetMipCount() == HiZPyramid::ComputeMipCount(W, H) && hiz.GetMipCount() == 8u,
                "Hi-Z pyramid on 160x90 builds 8 mip levels down to 1x1");
            ok &= Expect(hiz.GetWidth(hiz.GetMipCount() - 1u) == 1u && hiz.GetHeight(hiz.GetMipCount() - 1u) == 1u,
                "Hi-Z top mip is 1x1");
            ok &= Expect(hiz.SampleTexel(0u, 0u, hiz.GetMipCount() - 1u) >= 0.95f - 1.0e-6f,
                "Hi-Z odd-dimension border texel (159,89)=0.95 propagates conservatively to 1x1 top mip");

            bool conservativeAllMips = true;
            for (uint32 m = 1u; m < hiz.GetMipCount(); ++m)
            {
                const uint32 sw = hiz.GetWidth(m - 1u);
                const uint32 sh = hiz.GetHeight(m - 1u);
                const uint32 dw = hiz.GetWidth(m);
                const uint32 dh = hiz.GetHeight(m);
                for (uint32 y = 0u; y < dh; ++y)
                {
                    const uint32 yEnd = (y + 1u == dh) ? sh : (std::min)(y * 2u + 2u, sh);
                    for (uint32 x = 0u; x < dw; ++x)
                    {
                        const uint32 xEnd = (x + 1u == dw) ? sw : (std::min)(x * 2u + 2u, sw);
                        const f32 parentVal = hiz.SampleTexel(x, y, m);
                        for (uint32 sy = y * 2u; sy < yEnd; ++sy)
                        {
                            for (uint32 sx = x * 2u; sx < xEnd; ++sx)
                            {
                                if (parentVal + 1.0e-6f < hiz.SampleTexel(sx, sy, m - 1u))
                                    conservativeAllMips = false;
                            }
                        }
                    }
                }
            }
            ok &= Expect(conservativeAllMips, "Hi-Z mip hierarchy satisfies parent >= max(children) across all odd/even mips");
        }

        // 2B. 2-Pass Hi-Z Occlusion Culling Scenario
        {
            constexpr uint32 W = 160u;
            constexpr uint32 H = 90u;
            const vec3 camPos(0.0f, 0.0f, -10.0f);
            const mat4 view = glm::lookAtLH(camPos, vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f));
            const mat4 proj = glm::perspectiveFovLH_ZO(glm::radians(60.0f), static_cast<f32>(W), static_cast<f32>(H), 0.1f, 100.0f);
            const mat4 viewProj = proj * view;

            // Previous frame wall covered x in [-7.0, +1.5], y in [-4.0, +4.0] at z = -4 (full screen height so mip-5 has no top/bottom sky bleed).
            // Current frame wall shrunk to x in [-1.5, +1.5], y in [-4.0, +4.0] at z = -4 (shadow at z=+2: x in [-3.0, +3.0]).
            std::vector<f32> prevDepth(static_cast<sizet>(W) * H, 1.0f);
            std::vector<f32> currDepth(static_cast<sizet>(W) * H, 1.0f);
            RasterizeWallDepth(W, H, viewProj, vec3(-7.0f, -4.0f, -4.0f), vec3(1.5f, 4.0f, -3.9f), prevDepth);
            RasterizeWallDepth(W, H, viewProj, vec3(-1.5f, -4.0f, -4.0f), vec3(1.5f, 4.0f, -3.9f), currDepth);

            HiZPyramid prevHiZ;
            HiZPyramid currHiZ;
            prevHiZ.BuildFromDepthBuffer(W, H, prevDepth);
            currHiZ.BuildFromDepthBuffer(W, H, currDepth);

            const RawTriMesh cube = BuildUnitCubeMesh();
            const MeshletData cubeMeshlets = MeshletBuilder::Build(cube.Positions, cube.Indices);
            const uint32 meshletCount = static_cast<uint32>(cubeMeshlets.Meshlets.size());

            // 6 test instances (0=Front, 1=Beside, 2=PeekingEdge, 3=HiddenBehindWall, 4=Disoccluded, 5=OutOfFrustum)
            const std::array<vec3, 6> positions = { {
                {  0.0f, 0.0f, -6.0f },  // 0: In front of wall -> Visible Pass 1
                {  6.5f, 0.0f,  2.0f },  // 1: Beside wall      -> Visible Pass 1
                {  3.2f, 0.0f,  2.0f },  // 2: Peeking edge     -> Visible Pass 1 (zero false negative!)
                {  0.0f, 0.0f,  2.0f },  // 3: Behind wall      -> Deferred Pass 1 -> Culled Pass 2
                { -6.0f, 0.0f,  2.0f },  // 4: Disoccluded      -> Deferred Pass 1 -> Rescued Pass 2!
                {  0.0f, 0.0f, -25.0f }  // 5: Behind camera    -> Frustum-culled Pass 1 (not in Pass 2)
            } };

            std::vector<GpuVisibilityInstance> instances;
            std::vector<MeshletCullCandidate> candidates;
            for (uint32 i = 0u; i < positions.size(); ++i)
            {
                const mat4 world = glm::translate(mat4(1.0f), positions[i]);
                instances.push_back(VisibilityBufferRenderer::MakeInstance(world, i, 0u, meshletCount));
                for (uint32 m = 0u; m < meshletCount; ++m)
                    candidates.push_back(MeshletCullCandidate{ i, m, 0u, 0u });
            }

            VisibilityBufferRenderer renderer;
            const TwoPassCullOutput pass1 = renderer.EvaluatePass1CPU(
                candidates, instances, cubeMeshlets.Meshlets, viewProj, viewProj, camPos, &prevHiZ,
                false, true, 1.0e-5f);
            const TwoPassCullOutput pass2 = renderer.EvaluatePass2CPU(
                pass1.Pass2Candidates, instances, cubeMeshlets.Meshlets, viewProj, currHiZ,
                true, 1.0e-5f);

            auto hasInstance = [](const std::vector<VisibleMeshletCommand>& list, uint32 instId) -> bool
            {
                return std::any_of(list.begin(), list.end(), [&](const VisibleMeshletCommand& c) { return c.InstanceId == instId; });
            };
            auto hasCandidate = [](const std::vector<MeshletCullCandidate>& list, uint32 instId) -> bool
            {
                return std::any_of(list.begin(), list.end(), [&](const MeshletCullCandidate& c) { return c.InstanceId == instId; });
            };

            ok &= Expect(hasInstance(pass1.VisibleMeshlets, 0u), "2-Pass Hi-Z: front-of-wall instance is visible in Pass 1");
            ok &= Expect(hasInstance(pass1.VisibleMeshlets, 1u), "2-Pass Hi-Z: beside-wall instance is visible in Pass 1");
            ok &= Expect(hasInstance(pass1.VisibleMeshlets, 2u), "2-Pass Hi-Z: edge-peeking instance is visible in Pass 1 (zero false negative)");
            ok &= Expect(!hasInstance(pass1.VisibleMeshlets, 3u) && hasCandidate(pass1.Pass2Candidates, 3u),
                "2-Pass Hi-Z: hidden-behind-wall instance is deferred to Pass 2 candidates");
            ok &= Expect(!hasInstance(pass2.VisibleMeshlets, 3u) && pass2.Stats.HiZCulledCount >= meshletCount,
                "2-Pass Hi-Z: hidden-behind-wall instance remains occluded and culled in Pass 2");
            ok &= Expect(!hasInstance(pass1.VisibleMeshlets, 4u) && hasCandidate(pass1.Pass2Candidates, 4u),
                "2-Pass Hi-Z: previously occluded instance is queued for Pass 2 disocclusion re-test");
            ok &= Expect(hasInstance(pass2.VisibleMeshlets, 4u),
                "2-Pass Hi-Z: newly disoccluded instance is rescued in Pass 2 (zero false negative!)");
            ok &= Expect(!hasInstance(pass1.VisibleMeshlets, 5u) && !hasCandidate(pass1.Pass2Candidates, 5u) &&
                pass1.Stats.FrustumCulledCount >= meshletCount,
                "2-Pass Hi-Z: out-of-frustum instance is culled in Pass 1 and never queued for Pass 2");
        }

        return ok;
    }

    // -------------------------------------------------------------------------
    // Test 3: Visibility ID 32-bit/64-bit Pack/Unpack & RenderGraph 2.0 Registration
    // -------------------------------------------------------------------------
    bool TestVisibilityIdAndRenderGraph()
    {
        bool ok = true;

        // 3A. 32-bit Visibility ID round-trip & empty sentinel
        {
            const VisibilityId empty32 = UnpackVisibilityId(0u);
            ok &= Expect(!empty32.Valid, "32-bit Visibility ID sentinel 0u unpacks as invalid");

            struct Case32 { uint32 inst, meshlet, tri; };
            const std::array<Case32, 6> cases = { {
                { 0u, 0u, 0u },
                { 1u, 2u, 3u },
                { 42u, 511u, 123u },
                { kVisibilityId32InstanceMask, 0u, 0u },
                { 0u, kVisibilityId32MeshletMask, kVisibilityId32TriangleMask },
                { kVisibilityId32InstanceMask, kVisibilityId32MeshletMask, kVisibilityId32TriangleMask }
            } };
            bool all32Ok = true;
            for (const Case32& c : cases)
            {
                const uint32 packed = PackVisibilityId(c.inst, c.meshlet, c.tri);
                uint32 ui = 0u, um = 0u, ut = 0u;
                const bool valid = UnpackVisibilityId(packed, ui, um, ut);
                if (packed == 0u || !valid || ui != c.inst || um != c.meshlet || ut != c.tri)
                    all32Ok = false;
            }
            ok &= Expect(all32Ok, "32-bit PackVisibilityId/UnpackVisibilityId round-trips all boundary values losslessly");
        }

        // 3B. 64-bit Visibility ID round-trip & empty sentinel
        {
            const VisibilityId empty64 = UnpackVisibilityId64(0ull);
            ok &= Expect(!empty64.Valid, "64-bit Visibility ID sentinel 0ull unpacks as invalid");

            struct Case64 { uint32 inst, meshlet, tri; };
            const std::array<Case64, 6> cases = { {
                { 0u, 0u, 0u },
                { 100000u, 500000u, 123u },
                { 0x12345678u, 0x00ABCDEFu, 64u },
                { UINT32_MAX, 0u, 0u },
                { 0u, kVisibilityId64MeshletMask, kVisibilityId64TriangleMask },
                { UINT32_MAX, kVisibilityId64MeshletMask, kVisibilityId64TriangleMask }
            } };
            bool all64Ok = true;
            for (const Case64& c : cases)
            {
                const uint64 packed = PackVisibilityId64(c.inst, c.meshlet, c.tri);
                uint32 ui = 0u, um = 0u, ut = 0u;
                const bool valid = UnpackVisibilityId64(packed, ui, um, ut);
                if (packed == 0ull || !valid || ui != c.inst || um != c.meshlet || ut != c.tri)
                    all64Ok = false;
            }
            ok &= Expect(all64Ok, "64-bit PackVisibilityId64/UnpackVisibilityId64 round-trips all boundary values losslessly");
        }

        // 3C. RenderGraph 2.0 ScheduleVisibilityBufferPasses + AsyncCompute Hi-Z + Execute order
        {
            RenderGraph rg;
            const uint16 hizMips = static_cast<uint16>(HiZPyramid::ComputeMipCount(1280u, 720u));
            RGTextureHandle prevHiZ = rg.ImportTexture("PrevFrameHiZ", RGTextureDesc{ 1280u, 720u, 12u, hizMips, 1u },
                ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
            RGBufferHandle candidates = rg.ImportBuffer("MeshletCandidates", RGBufferDesc{ 65536ull * 16ull, 16u },
                ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
            RGBufferHandle instances = rg.ImportBuffer("VisibilityInstances", RGBufferDesc{ 4096ull * 160ull, 160u },
                ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
            RGBufferHandle meshlets = rg.ImportBuffer("MeshletDescs", RGBufferDesc{ 65536ull * 64ull, 64u },
                ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
            RGBufferHandle vertices = rg.ImportBuffer("VisibilityVertices", RGBufferDesc{ 1048576ull * 48ull, 48u },
                ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
            RGBufferHandle materials = rg.ImportBuffer("VisibilityMaterials", RGBufferDesc{ 1024ull * 48ull, 48u },
                ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
            RGTextureHandle backbuffer = rg.ImportTexture("Backbuffer", RGTextureDesc{ 1280u, 720u, 4u, 1u, 1u },
                ERGResourceState::Common, ERGResourceState::Present);

            std::vector<std::string> execLog;
            VisibilityBufferGraphDesc graphDesc{};
            graphDesc.ViewportWidth = 1280u;
            graphDesc.ViewportHeight = 720u;
            graphDesc.PreviousHiZ = prevHiZ;
            graphDesc.CandidateBuffer = candidates;
            graphDesc.InstanceBuffer = instances;
            graphDesc.MeshletBuffer = meshlets;
            graphDesc.VertexBuffer = vertices;
            graphDesc.MaterialBuffer = materials;
            graphDesc.EnablePass2Disocclusion = true;
            graphDesc.BuildPostPass2HiZ = true;
            graphDesc.OnCullPass1 = [&](const RGPassContext&) { execLog.emplace_back("VisBuf_CullPass1"); };
            graphDesc.OnRasterPass1 = [&](const RGPassContext&) { execLog.emplace_back("VisBuf_RasterPass1"); };
            graphDesc.OnHiZBuildPass1 = [&](const RGPassContext&) { execLog.emplace_back("VisBuf_HiZBuildPass1"); };
            graphDesc.OnCullPass2 = [&](const RGPassContext&) { execLog.emplace_back("VisBuf_CullPass2"); };
            graphDesc.OnRasterPass2 = [&](const RGPassContext&) { execLog.emplace_back("VisBuf_RasterPass2"); };
            graphDesc.OnHiZBuildPostPass2 = [&](const RGPassContext&) { execLog.emplace_back("VisBuf_HiZBuildPostPass2"); };
            graphDesc.OnMaterialResolve = [&](const RGPassContext&) { execLog.emplace_back("VisBuf_MaterialResolve"); };

            const VisibilityBufferGraphHandles handles = ScheduleVisibilityBufferPasses(rg, graphDesc);

            rg.AddPass("DeferredLighting", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
            {
                b.Read(handles.GBufferDiffuse, ERGResourceState::ShaderResource);
                b.Read(handles.GBufferNormal, ERGResourceState::ShaderResource);
                b.Read(handles.GBufferPBR, ERGResourceState::ShaderResource);
                b.Read(handles.GBufferEmission, ERGResourceState::ShaderResource);
                backbuffer = b.Write(backbuffer, ERGResourceState::RenderTarget);
            }, [&](const RGPassContext&) { execLog.emplace_back("DeferredLighting"); });
            rg.MarkOutput(backbuffer);

            const RGCompileResult compiled = rg.Compile();
            ok &= Expect(static_cast<bool>(compiled), "VisibilityBuffer RenderGraph compiles cleanly: " + compiled.ErrorMessage);
            if (!compiled)
                return false;

            const RGDebugSnapshot& snap = rg.GetDebugSnapshot();
            const VisibilityBufferOrderReport report = ValidateVisibilityBufferPassOrder(snap, handles);
            ok &= Expect(report.Valid, "VisibilityBuffer pass ordering report valid: " + report.Diagnostics);
            ok &= Expect(report.HiZOnAsyncCompute && snap.AsyncComputePassCount == 2u,
                "Hi-Z Pass-1 & Post-Pass-2 downsample passes schedule onto AsyncCompute queue");
            ok &= Expect(snap.OverlappingAsyncPassCount >= 1u,
                "Post-Pass-2 AsyncCompute Hi-Z overlaps with Direct MaterialResolve/DeferredLighting");

            bool hasDirectToAsync = false;
            bool hasAsyncToDirect = false;
            for (const auto& sync : snap.CrossQueueSyncs)
            {
                if (sync.SourceQueue == ERGQueueType::Direct && sync.TargetQueue == ERGQueueType::AsyncCompute)
                    hasDirectToAsync = true;
                if (sync.SourceQueue == ERGQueueType::AsyncCompute && sync.TargetQueue == ERGQueueType::Direct)
                    hasAsyncToDirect = true;
            }
            ok &= Expect(hasDirectToAsync && hasAsyncToDirect,
                "RenderGraph inserts both Direct->AsyncCompute and AsyncCompute->Direct fences for Hi-Z");

            rg.Execute();
            auto idxOf = [&](std::string_view name) -> int32
            {
                for (sizet i = 0u; i < execLog.size(); ++i)
                    if (execLog[i] == name)
                        return static_cast<int32>(i);
                return -1;
            };
            const int32 iC1 = idxOf("VisBuf_CullPass1");
            const int32 iR1 = idxOf("VisBuf_RasterPass1");
            const int32 iH1 = idxOf("VisBuf_HiZBuildPass1");
            const int32 iC2 = idxOf("VisBuf_CullPass2");
            const int32 iR2 = idxOf("VisBuf_RasterPass2");
            const int32 iRes = idxOf("VisBuf_MaterialResolve");
            const int32 iLit = idxOf("DeferredLighting");
            ok &= Expect(iC1 >= 0 && iR1 > iC1 && iH1 > iR1 && iC2 > iH1 && iR2 > iC2 && iRes > iR2 && iLit > iRes,
                "Runtime Execute strictly follows Cull1 -> Raster1 -> HiZ1 -> Cull2 -> Raster2 -> Resolve -> Lighting");

            const RGCompileResult fallback = rg.Compile(RGCompileOptions{ false });
            ok &= Expect(static_cast<bool>(fallback) && rg.GetDebugSnapshot().AsyncComputePassCount == 0u &&
                rg.GetDebugSnapshot().CrossQueueSyncs.empty(),
                "AllowAsyncCompute=false cleanly falls back to Direct queue with 0 cross-queue fences");
        }

        return ok;
    }
}

int main()
{
    std::cout << "=== MeshletVisibilityCheck (Stage 4 Step 1: Q6-A) ===\n";
    bool allPassed = true;
    allPassed &= TestMeshletBuilderAndConeCulling();
    allPassed &= TestTwoPassHiZOcclusion();
    allPassed &= TestVisibilityIdAndRenderGraph();

    if (!allPassed)
    {
        std::cerr << "MeshletVisibilityCheck FAILED.\n";
        return 1;
    }

    std::cout << "MeshletVisibilityCheck PASSED.\n";
    return 0;
}
