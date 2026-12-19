#include "BoundingBox.h"
#include "RenderGraph.h"
#include "VirtualShadowMapManager.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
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

    // -------------------------------------------------------------------------
    // Test 1: 16K Page Table Addressing & Directional Clipmap Texel-Snapped
    //         Level Selection Across 256m+ Scene (Zero Seam / Zero Popping)
    // -------------------------------------------------------------------------
    bool Test16KAddressingAndDirectionalClipmaps()
    {
        bool ok = true;

        // 1A. 16K virtual address space constants & bit-packing round-trips
        ok &= Expect(
            VSM_PAGE_SIZE == 128u && VSM_PAGE_TABLE_DIM == 128u &&
            VSM_VIRTUAL_RES == 16384u && VSM_PAGES_PER_MAP == 16384u,
            "16K VSM address space constants match 128x128 pages of 128x128 texels");

        {
            const uint32 packed = PackVSMPageState(
                1337u,
                VSM_PAGE_FLAG_VALID | VSM_PAGE_FLAG_STATIC_CACHED | VSM_PAGE_FLAG_REQUESTED);
            ok &= Expect(
                IsVSMPageValid(packed) && IsVSMPageStaticCached(packed) &&
                UnpackVSMPagePhysicalIndex(packed) == 1337u,
                "VSM page-table state pack/unpack round-trips cleanly");

            const uint32 packedXY = PackVSMPhysicalAtlasXY(45u, 27u);
            uint16 ux = 0u, uy = 0u;
            UnpackVSMPhysicalAtlasXY(packedXY, ux, uy);
            ok &= Expect(ux == 45u && uy == 27u, "Physical atlas XY pack/unpack round-trips cleanly");

            ok &= Expect(
                WrapVSMPageCoord(-1) == 127u && WrapVSMPageCoord(-128) == 0u && WrapVSMPageCoord(129) == 1u,
                "Toroidal page-coordinate wrap handles negative and positive offsets modulo 128");
        }

        // 1B. Directional clipmap coverage across 256m+ scene (0.5m .. 340m)
        VirtualShadowMapConfig cfg{};
        cfg.MaxPhysicalPages = 2048u;
        cfg.ClipmapLevelCount = 7u;      // 16m .. 1024m full width -> 512m radius (> 256m!)
        cfg.ClipmapBaseWorldExtent = 16.0f;
        cfg.ClipmapFootprintScale = 0.75f;

        VirtualShadowMapManager vsm;
        ok &= Expect(IsSuccess(vsm.Initialize(cfg)), "VirtualShadowMapManager initializes with 7 clipmaps & 2048 physical pages");

        VSMDirectionalLightDesc sun{};
        sun.Direction = glm::normalize(vec3(0.35f, -0.85f, 0.40f));
        sun.ShadowStrength = 1.0f;
        sun.Enabled = true;

        const vec3 cam0(0.0f, 5.0f, 0.0f);
        vsm.BeginFrame(1u);
        vsm.UpdateDirectionalClipmaps(sun, cam0);

        const auto levels = vsm.GetClipmapLevels();
        bool powerOfTwoTexels = (levels.size() == 7u);
        for (uint32 l = 1u; l < levels.size(); ++l)
        {
            const f32 ratio = levels[l].ResolutionParams.y / levels[l - 1u].ResolutionParams.y;
            if (std::abs(ratio - 2.0f) > 1.0e-5f)
                powerOfTwoTexels = false;
        }
        ok &= Expect(powerOfTwoTexels, "Clipmap levels maintain exact 2:1 world-space texel alignment across all 7 levels");

        // Sample points from 0.5m out to 340m (well beyond 256m requirement)
        const std::array<f32, 10> distances = { { 0.5f, 3.0f, 8.0f, 18.0f, 36.0f, 70.0f, 130.0f, 200.0f, 265.0f, 340.0f } };
        bool allCovered = true;
        bool monotonicLevels = true;
        uint32 prevLevel = 0u;
        uint32 maxObservedLevel = 0u;
        for (f32 dist : distances)
        {
            const vec3 worldPt = cam0 + vec3(dist, -5.0f, 0.0f);
            const VSMClipmapSelection sel = vsm.SelectDirectionalClipmap(worldPt, cam0);
            if (!sel.Valid || sel.Depth < 0.0f || sel.Depth > 1.0f)
                allCovered = false;
            if (sel.LevelIndex < prevLevel)
                monotonicLevels = false;
            prevLevel = sel.LevelIndex;
            maxObservedLevel = (std::max)(maxObservedLevel, sel.LevelIndex);
        }
        ok &= Expect(allCovered, "Directional clipmaps seamlessly cover 0.5m..340m (256m+ scene) with zero coverage gaps");
        ok &= Expect(monotonicLevels && maxObservedLevel >= 5u,
            "Directional clipmap level selection increases monotonically with distance across 256m+");

        // 1C. World-space page-aligned texel snapping: zero swimming / zero popping under camera motion
        const std::array<vec3, 3> fixedPoints = { {
            {  1.73f, 0.25f, -2.14f },
            { -4.60f, 1.10f,  3.80f },
            { 14.20f, 0.00f,  9.50f }
        } };
        const std::array<uint32, 3> testLevels = { { 0u, 1u, 2u } };

        std::array<VSMClipmapSelection, 3> baselineSel{};
        for (uint32 i = 0u; i < 3u; ++i)
            baselineSel[i] = vsm.ProjectToClipmapLevel(testLevels[i], fixedPoints[i]);

        // Move camera through sub-page and multi-page offsets
        const std::array<vec3, 4> camOffsets = { {
            {  0.03f,  0.01f, -0.02f }, // Sub-page shift (page offsets identical)
            {  0.41f, -0.15f,  0.29f }, // Multi-page shift in level 0/1
            { -1.87f,  0.40f,  2.13f }, // Multi-page shift across all 3 levels
            {  3.52f, -0.80f, -1.94f }  // Larger motion
        } };

        bool wrappedCoordsInvariant = true;
        bool subTexelInvariant = true;
        bool depthInvariant = true;

        for (uint32 step = 0u; step < camOffsets.size(); ++step)
        {
            vsm.BeginFrame(2u + step);
            vsm.UpdateDirectionalClipmaps(sun, cam0 + camOffsets[step]);
            for (uint32 i = 0u; i < 3u; ++i)
            {
                const VSMClipmapSelection cur = vsm.ProjectToClipmapLevel(testLevels[i], fixedPoints[i]);
                if (!cur.Valid || !baselineSel[i].Valid)
                {
                    wrappedCoordsInvariant = false;
                    continue;
                }
                if (cur.WrappedPageX != baselineSel[i].WrappedPageX || cur.WrappedPageY != baselineSel[i].WrappedPageY)
                    wrappedCoordsInvariant = false;

                const vec2 baseFrac = baselineSel[i].VirtualTexelCoord - glm::floor(baselineSel[i].VirtualTexelCoord);
                const vec2 curFrac = cur.VirtualTexelCoord - glm::floor(cur.VirtualTexelCoord);
                const vec2 fracDiff = glm::abs(curFrac - baseFrac);
                // Handle wrap-around near 0.0 / 1.0 boundary
                const f32 errX = (std::min)(fracDiff.x, 1.0f - fracDiff.x);
                const f32 errY = (std::min)(fracDiff.y, 1.0f - fracDiff.y);
                if (errX > 1.0e-2f || errY > 1.0e-2f)
                    subTexelInvariant = false;

                if (std::abs(cur.Depth - baselineSel[i].Depth) > 1.0e-4f)
                    depthInvariant = false;
            }
        }
        ok &= Expect(wrappedCoordsInvariant, "World-space toroidal page coordinates stay invariant across sub-page and multi-page camera motion");
        ok &= Expect(subTexelInvariant, "Page-aligned texel snapping keeps fractional sub-texel coordinates invariant (zero shimmer/popping)");
        ok &= Expect(depthInvariant, "Light-space depth stays invariant across camera motion (zero depth popping)");

        return ok;
    }

    // -------------------------------------------------------------------------
    // Test 2: 8+ Simultaneous Dynamic Local Lights + Directional Clipmaps,
    //         Bounded Physical Page Pool, LRU Eviction & Strict Budget Cap
    // -------------------------------------------------------------------------
    bool TestMultiLightLRUEvictionAndBudget()
    {
        bool ok = true;

        constexpr uint32 kPoolBudget = 128u; // Tight physical pool to force LRU eviction cleanly
        VirtualShadowMapConfig cfg{};
        cfg.MaxPhysicalPages = kPoolBudget;
        cfg.ClipmapLevelCount = 5u;
        cfg.ClipmapBaseWorldExtent = 16.0f;

        VirtualShadowMapManager vsm;
        ok &= Expect(IsSuccess(vsm.Initialize(cfg)), "VirtualShadowMapManager initializes with bounded pool (128 physical pages)");

        VSMDirectionalLightDesc sun{};
        sun.Direction = glm::normalize(vec3(0.25f, -0.90f, 0.35f));
        sun.Enabled = true;

        // 10 simultaneous dynamic local lights: 6 Spot lights + 4 Point lights (4 * 6 + 6 = 30 local virtual maps!)
        std::vector<VSMLocalLightDesc> lights;
        lights.reserve(10u);
        for (uint32 i = 0u; i < 6u; ++i)
        {
            const f32 x = -25.0f + static_cast<f32>(i) * 10.0f;
            VSMLocalLightDesc spot{};
            spot.LightId = 100u + i;
            spot.LightType = VSM_LIGHT_TYPE_SPOT;
            spot.Position = vec3(x, 8.0f, 0.0f);
            spot.Direction = vec3(0.0f, -1.0f, 0.0f);
            spot.Range = 22.0f;
            spot.SpotInnerAngleDeg = 25.0f;
            spot.SpotOuterAngleDeg = 45.0f;
            spot.IsDynamic = true;
            lights.push_back(spot);
        }
        for (uint32 i = 0u; i < 4u; ++i)
        {
            const f32 x = -15.0f + static_cast<f32>(i) * 10.0f;
            VSMLocalLightDesc point{};
            point.LightId = 200u + i;
            point.LightType = VSM_LIGHT_TYPE_POINT;
            point.Position = vec3(x, 4.0f, 12.0f);
            point.Range = 18.0f;
            point.IsDynamic = true;
            lights.push_back(point);
        }

        // Frame 1: mark pages across directional clipmaps + all 10 local lights (about ~90 pages < 128 budget)
        const vec3 cam1(0.0f, 6.0f, -15.0f);
        vsm.BeginFrame(1u);
        vsm.UpdateDirectionalClipmaps(sun, cam1);
        vsm.UpdateLocalLights(lights);

        ok &= Expect(vsm.GetLocalLights().size() == 10u,
            "VSM registers 10 simultaneous dynamic local lights (6 Spot + 4 6-face Point >= 8 required)");
        ok &= Expect(vsm.GetFrameStats().ActiveVirtualMaps == 5u + 6u + 4u * 6u,
            "Active virtual maps equals 5 clipmaps + 6 spot + 24 point faces (35 virtual maps)");

        // Sample ground points beneath every spot and point light (Frame 1 working set)
        std::vector<vec3> frame1Points;
        for (uint32 i = 0u; i < 6u; ++i)
        {
            const f32 x = -25.0f + static_cast<f32>(i) * 10.0f;
            for (int dx = -1; dx <= 1; ++dx)
                frame1Points.emplace_back(x + static_cast<f32>(dx) * 1.5f, 0.0f, 0.0f);
        }
        for (uint32 i = 0u; i < 4u; ++i)
        {
            const f32 x = -15.0f + static_cast<f32>(i) * 10.0f;
            frame1Points.emplace_back(x + 2.0f, 4.0f, 12.0f);
            frame1Points.emplace_back(x - 2.0f, 4.0f, 12.0f);
            frame1Points.emplace_back(x, 4.0f, 14.0f);
            frame1Points.emplace_back(x, 2.0f, 12.0f);
        }

        // Also test depth-buffer CPU marking path (matching vsmMarkPagesCS.hlsl)
        const mat4 camView = glm::lookAtLH(cam1, vec3(0.0f, 0.0f, 6.0f), vec3(0.0f, 1.0f, 0.0f));
        const mat4 camProj = glm::perspectiveFovLH_ZO(glm::radians(60.0f), 16.0f, 16.0f, 0.1f, 200.0f);
        const mat4 invViewProj = glm::inverse(camProj * camView);
        std::vector<f32> smallDepth(16u * 16u, 0.75f);
        vsm.MarkRequestedPagesCPU(16u, 16u, smallDepth, invViewProj, cam1);
        vsm.MarkRequestedPagesCPU(frame1Points, cam1);
        vsm.AllocateRequestedPages();

        const VSMFrameStats stats1 = vsm.GetFrameStats();
        ok &= Expect(
            stats1.AllocatedPhysicalPages > 0u && stats1.AllocatedPhysicalPages <= kPoolBudget &&
            stats1.AllocatedPhysicalPages + stats1.FreePhysicalPages == kPoolBudget,
            "Frame 1 allocations stay within bounded physical pool (Allocated=" +
            std::to_string(stats1.AllocatedPhysicalPages) + "/" + std::to_string(kPoolBudget) + ")");
        vsm.MarkDirtyPagesRendered();

        // Remember a Frame-1-only page that will NOT be touched in Frame 2 (candidate for LRU eviction)
        // and a hot page that WILL be touched in Frame 2 (must stay resident).
        const uint32 spot0Vm = vsm.GetLocalLights()[0].VirtualMapInfo[0];
        const uint32 spot1Vm = vsm.GetLocalLights()[1].VirtualMapInfo[0];

        // Mark explicit known pages in Frame 1B so we know exact LRU ordering
        vsm.BeginFrame(2u);
        vsm.UpdateDirectionalClipmaps(sun, cam1);
        vsm.UpdateLocalLights(lights);
        vsm.MarkPage(spot0Vm, 10u, 10u); // Oldest page (Frame 2)
        vsm.AllocateRequestedPages();
        vsm.MarkDirtyPagesRendered();

        vsm.BeginFrame(3u);
        vsm.UpdateDirectionalClipmaps(sun, cam1);
        vsm.UpdateLocalLights(lights);
        vsm.MarkPage(spot1Vm, 20u, 20u); // Newer hot page (Frame 3)
        // Request 115 fresh pages on spot lights so total exceeds 128 and triggers LRU eviction of Frame 1/2 pages!
        for (uint32 p = 0u; p < 115u; ++p)
            vsm.MarkPage(spot1Vm, p % VSM_PAGE_TABLE_DIM, 30u + (p / VSM_PAGE_TABLE_DIM));
        vsm.AllocateRequestedPages();

        const VSMFrameStats stats3 = vsm.GetFrameStats();
        ok &= Expect(stats3.EvictedPagesThisFrame > 0u,
            "LRU evicts unreferenced older pages when physical pool fills (Evicted=" +
            std::to_string(stats3.EvictedPagesThisFrame) + ")");
        ok &= Expect(
            stats3.AllocatedPhysicalPages <= kPoolBudget &&
            stats3.AllocatedPhysicalPages + stats3.FreePhysicalPages == kPoolBudget,
            "Strict physical pool budget holds after LRU eviction (Allocated <= MaxPhysicalPages)");

        const VSMPageTableEntry* hotEntry = vsm.GetPageTableEntry(spot1Vm, 20u, 20u);
        ok &= Expect(hotEntry != nullptr && IsVSMPageValid(hotEntry->PackedState),
            "Hot page referenced in current frame remains resident while older pages are evicted");
        vsm.MarkDirtyPagesRendered();

        // Frame 4: Single-frame oversubscription stress test (request kPoolBudget + 80 unique pages in 1 frame)
        vsm.BeginFrame(4u);
        vsm.UpdateDirectionalClipmaps(sun, cam1);
        vsm.UpdateLocalLights(lights);
        for (uint32 p = 0u; p < kPoolBudget + 80u; ++p)
            vsm.MarkPage(spot0Vm, p % VSM_PAGE_TABLE_DIM, 60u + (p / VSM_PAGE_TABLE_DIM));
        vsm.AllocateRequestedPages();

        const VSMFrameStats stats4 = vsm.GetFrameStats();
        ok &= Expect(
            stats4.AllocatedPhysicalPages == kPoolBudget &&
            stats4.FreePhysicalPages == 0u &&
            stats4.BudgetDeniedPagesThisFrame == 80u,
            "Single-frame oversubscription strictly caps Allocated==MaxPhysicalPages and denies excess cleanly");

        return ok;
    }

    // -------------------------------------------------------------------------
    // Test 3: Dynamic Object Movement InvalidateWorldBounds Partial Invalidation
    //         (Preserving Static Cached Pages)
    // -------------------------------------------------------------------------
    bool TestDynamicPartialInvalidation()
    {
        bool ok = true;

        VirtualShadowMapConfig cfg{};
        cfg.MaxPhysicalPages = 1024u;
        cfg.ClipmapLevelCount = 6u;
        cfg.ClipmapBaseWorldExtent = 16.0f;

        VirtualShadowMapManager vsm;
        ok &= Expect(IsSuccess(vsm.Initialize(cfg)), "VSM initializes with 1024 physical pages for partial invalidation test");

        VSMDirectionalLightDesc sun{};
        sun.Direction = glm::normalize(vec3(0.0f, -1.0f, 0.2f));
        sun.Enabled = true;

        // Also include 2 local spot lights: one illuminating dynamic object, one illuminating distant static landmark
        std::vector<VSMLocalLightDesc> lights(2u);
        lights[0].LightId = 1u;
        lights[0].LightType = VSM_LIGHT_TYPE_SPOT;
        lights[0].Position = vec3(0.0f, 10.0f, 0.0f);
        lights[0].Direction = vec3(0.0f, -1.0f, 0.0f);
        lights[0].Range = 20.0f;
        lights[0].SpotOuterAngleDeg = 45.0f;

        lights[1].LightId = 2u;
        lights[1].LightType = VSM_LIGHT_TYPE_SPOT;
        lights[1].Position = vec3(55.0f, 10.0f, 55.0f);
        lights[1].Direction = vec3(0.0f, -1.0f, 0.0f);
        lights[1].Range = 20.0f;
        lights[1].SpotOuterAngleDeg = 45.0f;

        const vec3 camPos(0.0f, 12.0f, -20.0f);

        // Static landmarks far from origin + dynamic object near origin
        const std::array<vec3, 4> staticLandmarks = { {
            { -55.0f, 0.0f, -55.0f },
            {  55.0f, 0.0f, -55.0f },
            { -55.0f, 0.0f,  55.0f },
            {  55.0f, 0.0f,  55.0f }
        } };
        const std::array<vec3, 4> dynamicSamples = { {
            {  0.0f, 0.5f,  0.0f },
            {  0.8f, 0.5f,  0.2f },
            {  1.4f, 0.5f,  0.0f },
            { -0.4f, 0.5f, -0.3f }
        } };

        // Frame 1: populate & rasterize all pages so they become STATIC_CACHED
        vsm.BeginFrame(1u);
        vsm.UpdateDirectionalClipmaps(sun, camPos);
        vsm.UpdateLocalLights(lights);
        vsm.MarkRequestedPagesCPU(staticLandmarks, camPos);
        vsm.MarkRequestedPagesCPU(dynamicSamples, camPos);
        vsm.AllocateRequestedPages();
        const uint32 initialAllocated = vsm.GetFrameStats().AllocatedPhysicalPages;
        vsm.MarkDirtyPagesRendered();

        ok &= Expect(
            initialAllocated > 0u &&
            vsm.GetFrameStats().StaticCachedPhysicalPages == initialAllocated &&
            vsm.GetFrameStats().DirtyPagesToRender == 0u,
            "Frame 1 rasterization promotes all resident pages to STATIC_CACHED (" +
            std::to_string(initialAllocated) + " pages)");

        // Frame 2: static camera & no dynamic motion -> 100% cache hit, 0 dirty pages
        vsm.BeginFrame(2u);
        vsm.UpdateDirectionalClipmaps(sun, camPos);
        vsm.UpdateLocalLights(lights);
        vsm.MarkRequestedPagesCPU(staticLandmarks, camPos);
        vsm.MarkRequestedPagesCPU(dynamicSamples, camPos);
        vsm.AllocateRequestedPages();

        const VSMFrameStats stats2 = vsm.GetFrameStats();
        ok &= Expect(
            stats2.DirtyPagesToRender == 0u &&
            stats2.CachedPageHitsThisFrame == stats2.RequestedPagesThisFrame &&
            stats2.NewlyAllocatedPagesThisFrame == 0u,
            "Frame 2 static scene achieves 100% VSM cache hit with 0 dirty pages");

        // Frame 3: dynamic object moves from (0, 0.5, 0) to (1.2, 0.5, 0.0)
        vsm.BeginFrame(3u);
        vsm.UpdateDirectionalClipmaps(sun, camPos);
        vsm.UpdateLocalLights(lights);

        const BoundingBox oldBounds(vec3(-0.75f, 0.0f, -0.75f), vec3(0.75f, 1.5f, 0.75f));
        const BoundingBox newBounds(vec3(0.45f, 0.0f, -0.75f), vec3(1.95f, 1.5f, 0.75f));
        const VSMInvalidationStats invOld = vsm.InvalidateWorldBounds(oldBounds);
        const VSMInvalidationStats invNew = vsm.InvalidateWorldBounds(newBounds);
        const uint32 totalInvalidated = invOld.InvalidatedPageCount + invNew.InvalidatedPageCount;

        ok &= Expect(
            totalInvalidated > 0u && invNew.PreservedStaticPageCount > 0u &&
            totalInvalidated < initialAllocated,
            "InvalidateWorldBounds partially invalidates only overlapping pages (Invalidated=" +
            std::to_string(totalInvalidated) + ", PreservedStatic=" +
            std::to_string(invNew.PreservedStaticPageCount) + ")");

        // Explicitly inspect every static landmark's directional clipmap page: MUST remain STATIC_CACHED!
        bool allStaticLandmarksPreserved = true;
        for (const vec3& landmark : staticLandmarks)
        {
            const VSMClipmapSelection sel = vsm.SelectDirectionalClipmap(landmark, camPos);
            const VSMPageTableEntry* entry = vsm.GetPageTableEntry(sel.VirtualMapId, sel.WrappedPageX, sel.WrappedPageY);
            if (!sel.Valid || !entry || !IsVSMPageStaticCached(entry->PackedState))
                allStaticLandmarksPreserved = false;
        }
        ok &= Expect(allStaticLandmarksPreserved,
            "All distant static landmark pages remain STATIC_CACHED (untouched by dynamic object invalidation)");

        // Re-mark and allocate Frame 3: only invalidated pages enter DirtyPagesToRender; static pages are cache hits!
        vsm.MarkRequestedPagesCPU(staticLandmarks, camPos);
        vsm.MarkRequestedPagesCPU(dynamicSamples, camPos);
        vsm.AllocateRequestedPages();

        const VSMFrameStats stats3 = vsm.GetFrameStats();
        ok &= Expect(
            stats3.DirtyPagesToRender == totalInvalidated &&
            stats3.CachedPageHitsThisFrame > 0u &&
            stats3.NewlyAllocatedPagesThisFrame == 0u,
            "Frame 3 re-renders ONLY invalidated dynamic pages while reusing physical pages and hitting static cache");

        return ok;
    }

    // -------------------------------------------------------------------------
    // Test 4: RenderGraph 2.0 ScheduleVSMPasses Ordering & AsyncCompute
    // -------------------------------------------------------------------------
    bool TestRenderGraphVSMIntegration()
    {
        bool ok = true;

        RenderGraph rg;
        RGTextureHandle sceneDepth = rg.CreateTexture("SceneDepth", RGTextureDesc{ 1280u, 720u, 11u, 1u, 1u });
        RGTextureHandle sceneNormal = rg.CreateTexture("SceneNormal", RGTextureDesc{ 1280u, 720u, 13u, 1u, 1u });
        RGBufferHandle lightBuffer = rg.ImportBuffer("SceneLights", RGBufferDesc{ 1024ull * 80ull, 80u },
            ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
        RGTextureHandle physicalPool = rg.ImportTexture("VSM_PersistentPhysicalPool", RGTextureDesc{ 8192u, 4096u, 11u, 1u, 1u },
            ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
        RGTextureHandle backbuffer = rg.ImportTexture("Backbuffer", RGTextureDesc{ 1280u, 720u, 4u, 1u, 1u },
            ERGResourceState::Common, ERGResourceState::Present);

        std::vector<std::string> execLog;

        // Upstream Direct DepthPrePass producing SceneDepth
        rg.AddPass("DepthPrePass", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            sceneDepth = b.Write(sceneDepth, ERGResourceState::DepthWrite);
        }, [&](const RGPassContext&) { execLog.emplace_back("DepthPrePass"); });

        // Independent Direct G-Buffer Normal pass that can overlap with AsyncCompute VSM_MarkPages
        rg.AddPass("GBufferNormals", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            b.Read(sceneDepth, ERGResourceState::DepthRead);
            sceneNormal = b.Write(sceneNormal, ERGResourceState::RenderTarget);
        }, [&](const RGPassContext&) { execLog.emplace_back("GBufferNormals"); });

        VSMGraphDesc vsmDesc{};
        vsmDesc.ViewportWidth = 1280u;
        vsmDesc.ViewportHeight = 720u;
        vsmDesc.MaxPhysicalPages = 2048u;
        vsmDesc.ActiveVirtualMaps = 35u;
        vsmDesc.SceneDepth = sceneDepth;
        vsmDesc.SceneNormal = sceneNormal;
        vsmDesc.LightBuffer = lightBuffer;
        vsmDesc.ExternalPhysicalPagePool = physicalPool;
        vsmDesc.OnMarkPages = [&](const RGPassContext&) { execLog.emplace_back("VSM_MarkPages"); };
        vsmDesc.OnAllocatePages = [&](const RGPassContext&) { execLog.emplace_back("VSM_AllocatePages"); };
        vsmDesc.OnRenderDirtyPages = [&](const RGPassContext&) { execLog.emplace_back("VSM_RenderDirtyPages"); };
        vsmDesc.OnResolveShadow = [&](const RGPassContext&) { execLog.emplace_back("VSM_ResolveShadow"); };

        const VSMGraphHandles vsmHandles = ScheduleVSMPasses(rg, vsmDesc);

        rg.AddPass("DeferredLighting", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            b.Read(sceneNormal, ERGResourceState::ShaderResource);
            b.Read(vsmHandles.ShadowMask, ERGResourceState::ShaderResource);
            backbuffer = b.Write(backbuffer, ERGResourceState::RenderTarget);
        }, [&](const RGPassContext&) { execLog.emplace_back("DeferredLighting"); });
        rg.MarkOutput(backbuffer);

        const RGCompileResult compiled = rg.Compile();
        ok &= Expect(static_cast<bool>(compiled), "VSM RenderGraph compiles cleanly: " + compiled.ErrorMessage);
        if (!compiled)
            return false;

        const RGDebugSnapshot& snap = rg.GetDebugSnapshot();
        const VSMOrderReport report = ValidateVSMPassOrder(snap, vsmHandles);
        ok &= Expect(report.Valid, "VSM pass ordering valid: " + report.Diagnostics);
        ok &= Expect(report.MarkPagesOnAsyncCompute && snap.AsyncComputePassCount == 1u,
            "VSM_MarkPages schedules onto AsyncCompute queue");
        ok &= Expect(snap.OverlappingAsyncPassCount >= 1u,
            "AsyncCompute VSM_MarkPages overlaps with Direct GBufferNormals pass");

        bool hasDirectToAsync = false;
        bool hasAsyncToDirect = false;
        for (const RGFenceSync& sync : snap.CrossQueueSyncs)
        {
            if (sync.SourceQueue == ERGQueueType::Direct && sync.TargetQueue == ERGQueueType::AsyncCompute)
                hasDirectToAsync = true;
            if (sync.SourceQueue == ERGQueueType::AsyncCompute && sync.TargetQueue == ERGQueueType::Direct)
                hasAsyncToDirect = true;
        }
        ok &= Expect(hasDirectToAsync && hasAsyncToDirect,
            "RenderGraph inserts both Direct->AsyncCompute and AsyncCompute->Direct fences around VSM_MarkPages");

        rg.Execute();
        auto idxOf = [&](std::string_view name) -> int32
        {
            for (sizet i = 0u; i < execLog.size(); ++i)
                if (execLog[i] == name)
                    return static_cast<int32>(i);
            return -1;
        };
        const int32 iDepth = idxOf("DepthPrePass");
        const int32 iMark = idxOf("VSM_MarkPages");
        const int32 iAlloc = idxOf("VSM_AllocatePages");
        const int32 iRender = idxOf("VSM_RenderDirtyPages");
        const int32 iResolve = idxOf("VSM_ResolveShadow");
        const int32 iLit = idxOf("DeferredLighting");
        ok &= Expect(
            iDepth >= 0 && iMark > iDepth && iAlloc > iMark &&
            iRender > iAlloc && iResolve > iRender && iLit > iResolve,
            "Runtime Execute strictly follows DepthPrePass -> VSM_MarkPages -> VSM_AllocatePages -> VSM_RenderDirtyPages -> VSM_ResolveShadow -> DeferredLighting");

        const RGCompileResult fallback = rg.Compile(RGCompileOptions{ false });
        ok &= Expect(
            static_cast<bool>(fallback) &&
            rg.GetDebugSnapshot().AsyncComputePassCount == 0u &&
            rg.GetDebugSnapshot().CrossQueueSyncs.empty(),
            "AllowAsyncCompute=false cleanly falls back VSM_MarkPages to Direct queue with 0 cross-queue fences");

        return ok;
    }
}

int main()
{
    std::cout << "=== VSMCheck (Stage 4 Step 2: Q6-B Virtual Shadow Maps) ===\n";
    bool allPassed = true;
    allPassed &= Test16KAddressingAndDirectionalClipmaps();
    allPassed &= TestMultiLightLRUEvictionAndBudget();
    allPassed &= TestDynamicPartialInvalidation();
    allPassed &= TestRenderGraphVSMIntegration();

    if (!allPassed)
    {
        std::cerr << "VSMCheck FAILED.\n";
        return 1;
    }

    std::cout << "VSMCheck PASSED.\n";
    return 0;
}
