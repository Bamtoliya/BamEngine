#include "RenderGraph.h"
#include "RenderPipelineGraphAdapter.h"
#include "RGTransientResourcePool.h"
#include "RGTransientHeapAllocator.h"
#include "RGGpuTransientPool.h"
#include "RHITexture.h"

#include <array>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    bool Expect(bool condition, std::string_view description)
    {
        if (!condition)
            std::cerr << "[FAIL] " << description << '\n';
        return condition;
    }

    bool TestDeferredGraphAndBarriers()
    {
        using namespace Engine;
        RenderGraph rg;

        RGTextureHandle gbuffer = rg.CreateTexture("GBuffer", RGTextureDesc{ 1280, 720, 1 });
        RGTextureHandle depth = rg.CreateTexture("Depth", RGTextureDesc{ 1280, 720, 2 });
        RGTextureHandle hdr = rg.CreateTexture("HdrColor", RGTextureDesc{ 1280, 720, 3 });
        RGTextureHandle backbuffer = rg.ImportTexture("Backbuffer", RGTextureDesc{ 1280, 720, 4 },
            ERGResourceState::Present, ERGResourceState::Present);

        std::vector<std::string> executed;

        const auto pGeo = rg.AddPass("Geometry", ERGPassFlags::Graphics,
            [&](RGPassBuilder& b)
            {
                gbuffer = b.Write(gbuffer, ERGResourceState::RenderTarget);
                depth = b.Write(depth, ERGResourceState::DepthWrite);
            },
            [&](const RGPassContext&) { executed.push_back("Geometry"); });

        const auto pUnused = rg.AddPass("UnusedDebug", ERGPassFlags::Graphics,
            [&](RGPassBuilder& b)
            {
                auto tmp = b.CreateTexture("UnusedTmp", RGTextureDesc{ 64, 64, 1 });
                tmp = b.Write(tmp, ERGResourceState::RenderTarget);
            },
            [&](const RGPassContext&) { executed.push_back("UnusedDebug"); });

        const auto pLight = rg.AddPass("DeferredLighting", ERGPassFlags::Graphics,
            [&](RGPassBuilder& b)
            {
                b.Read(gbuffer, ERGResourceState::ShaderResource);
                b.Read(depth, ERGResourceState::DepthRead);
                hdr = b.Write(hdr, ERGResourceState::RenderTarget);
            },
            [&](const RGPassContext&) { executed.push_back("DeferredLighting"); });

        const auto pOpaque = rg.AddPass("ForwardOpaque", ERGPassFlags::Graphics,
            [&](RGPassBuilder& b)
            {
                hdr = b.ReadWrite(hdr, ERGResourceState::RenderTarget);
                depth = b.ReadWrite(depth, ERGResourceState::DepthWrite);
            },
            [&](const RGPassContext&) { executed.push_back("ForwardOpaque"); });

        const auto pPost = rg.AddPass("PostProcess", ERGPassFlags::Graphics,
            [&](RGPassBuilder& b)
            {
                b.Read(hdr, ERGResourceState::ShaderResource);
                backbuffer = b.Write(backbuffer, ERGResourceState::RenderTarget);
            },
            [&](const RGPassContext&) { executed.push_back("PostProcess"); });

        rg.MarkOutput(backbuffer);

        const auto compileRes = rg.Compile();
        if (!Expect(static_cast<bool>(compileRes), "Deferred graph should compile: " + compileRes.ErrorMessage))
            return false;

        const auto& snap = rg.GetDebugSnapshot();
        if (!Expect(snap.ExecutionOrder.size() == 4, "Exactly 4 passes should survive culling"))
            return false;
        if (!Expect(snap.Passes[pUnused].Culled, "UnusedDebug pass should be culled"))
            return false;
        if (!Expect(snap.ExecutionOrder[0] == pGeo && snap.ExecutionOrder[1] == pLight &&
            snap.ExecutionOrder[2] == pOpaque && snap.ExecutionOrder[3] == pPost,
            "Execution order should match Geometry -> Lighting -> Opaque -> PostProcess"))
            return false;

        // Lifetime check: GBuffer used only in exec 0..1, Depth in 0..2, Hdr in 1..3
        if (!Expect(snap.Textures[gbuffer.Index].FirstUseExecutionIndex == 0 &&
            snap.Textures[gbuffer.Index].LastUseExecutionIndex == 1,
            "GBuffer lifetime should be [0, 1]"))
            return false;
        if (!Expect(snap.Textures[hdr.Index].FirstUseExecutionIndex == 1 &&
            snap.Textures[hdr.Index].LastUseExecutionIndex == 3,
            "HdrColor lifetime should be [1, 3]"))
            return false;

        // Epilogue barrier: Backbuffer must transition RenderTarget -> Present
        if (!Expect(snap.EpilogueBarriers.size() == 1 &&
            snap.EpilogueBarriers[0].ResourceIndex == backbuffer.Index &&
            snap.EpilogueBarriers[0].Before == ERGResourceState::RenderTarget &&
            snap.EpilogueBarriers[0].After == ERGResourceState::Present,
            "Epilogue barrier should transition Backbuffer from RenderTarget to Present"))
            return false;

        std::size_t barrierBatches = 0;
        rg.Execute([&](std::span<const RGResourceBarrier> barriers)
        {
            if (!barriers.empty()) ++barrierBatches;
        });

        if (!Expect(executed.size() == 4 && executed[0] == "Geometry" && executed[3] == "PostProcess",
            "Execute should invoke surviving passes in order"))
            return false;
        if (!Expect(barrierBatches >= 4, "Execute should emit pre-pass and epilogue barrier batches"))
            return false;

        return true;
    }

    bool TestUavBarrierAndNeverCull()
    {
        using namespace Engine;
        RenderGraph rg;

        RGBufferHandle buf = rg.CreateBuffer("Particles", RGBufferDesc{ 4096, 64 });
        bool sideEffectRan = false;

        rg.AddPass("SimEmit", ERGPassFlags::Compute,
            [&](RGPassBuilder& b)
            {
                buf = b.Write(buf, ERGResourceState::UnorderedAccess);
            });

        const auto pUpdate = rg.AddPass("SimUpdate", ERGPassFlags::Compute | ERGPassFlags::NeverCull,
            [&](RGPassBuilder& b)
            {
                buf = b.ReadWrite(buf, ERGResourceState::UnorderedAccess);
            },
            [&](const RGPassContext&) { sideEffectRan = true; });

        const auto res = rg.Compile();
        if (!Expect(static_cast<bool>(res), "UAV compute chain should compile"))
            return false;

        const auto& snap = rg.GetDebugSnapshot();
        if (!Expect(snap.ExecutionOrder.size() == 2, "NeverCull pass and its dependency should both survive"))
            return false;

        const auto& updateBarriers = snap.Passes[pUpdate].PreBarriers;
        if (!Expect(updateBarriers.size() == 1 && updateBarriers[0].IsUAV && !updateBarriers[0].IsTexture,
            "Consecutive UAV writes should emit a UAV barrier on buffer"))
            return false;

        rg.Execute();
        return Expect(sideEffectRan, "NeverCull pass callback should execute");
    }

    bool TestIndependentTextureAndBufferUsage()
    {
        using namespace Engine;
        using State = ERGResourceState;
        RenderGraph rg;
        auto color = rg.ImportTexture("Color", RGTextureDesc{ 64, 64, 1 }, State::Present, State::Present);
        auto data = rg.ImportBuffer("Data", RGBufferDesc{ 1024, 16 }, State::Common, State::Common);
        auto unused = rg.CreateBuffer("Unused", RGBufferDesc{ 256, 16 });
        rg.AddPass("Discarded", ERGPassFlags::Compute,
            [&](RGPassBuilder& b) { unused = b.Write(unused, State::UnorderedAccess); });
        rg.AddPass("Generate", ERGPassFlags::Compute,
            [&](RGPassBuilder& b) { data = b.Write(data, State::UnorderedAccess); });
        rg.AddPass("Draw", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            b.Read(data, State::ShaderResource);
            color = b.Write(color, State::RenderTarget);
        });

        const std::vector<RGResourceBarrier> expected = {
            { true, color.Index, State::RenderTarget, State::Present, false },
            { false, data.Index, State::ShaderResource, State::Common, false }
        };
        for (int iteration = 0; iteration < 2; ++iteration)
        {
            if (!Expect(rg.Compile().Success, "Mixed graph must compile on every invocation"))
                return false;
            const auto& snap = rg.GetDebugSnapshot();
            if (!Expect(snap.Textures.size() == 1 && snap.Buffers.size() == 2 &&
                snap.ExecutionOrder.size() == 2, "Only live accesses should count toward lifetimes"))
                return false;
            const auto& texture = snap.Textures[color.Index];
            const auto& buffer = snap.Buffers[data.Index];
            const auto& culled = snap.Buffers[unused.Index];
            if (!Expect(texture.FirstUseExecutionIndex == 1 && texture.LastUseExecutionIndex == 1 &&
                buffer.FirstUseExecutionIndex == 0 && buffer.LastUseExecutionIndex == 1 &&
                culled.FirstUseExecutionIndex == -1 && culled.LastUseExecutionIndex == -1,
                "Texture and buffer lifetimes must be independent even at the same resource index"))
                return false;
            if (!Expect(snap.EpilogueBarriers == expected, "Recompile must rebuild both final transitions exactly once"))
                return false;
        }
        return true;
    }

    bool TestReadersBeforeOverwrite()
    {
        using namespace Engine;
        using State = ERGResourceState;
        RenderGraph rg;
        auto data = rg.ImportBuffer("Data", RGBufferDesc{ 256, 16 }, State::Common, State::Common);
        auto color = rg.ImportTexture("Color", RGTextureDesc{ 64, 64, 1 }, State::Common, State::Common);
        const auto first = rg.AddPass("First", ERGPassFlags::Compute, [&](RGPassBuilder& b)
        {
            b.Read(data);
            b.Read(data);
        });
        rg.AddPass("OtherPool", ERGPassFlags::Graphics, [&](RGPassBuilder& b) { b.Read(color); });
        const auto second = rg.AddPass("Second", ERGPassFlags::Compute, [&](RGPassBuilder& b) { b.Read(data); });
        const auto update = rg.AddPass("Update", ERGPassFlags::Compute,
            [&](RGPassBuilder& b) { data = b.ReadWrite(data); });
        rg.AddPass("Tail", ERGPassFlags::Compute, [&](RGPassBuilder& b) { b.Read(data); });

        if (!Expect(data.Version == 1 && rg.Compile(), "ReadWrite must advance one version without a cycle"))
            return false;
        const std::vector<std::uint32_t> expected{ first, second, update };
        return Expect(rg.GetDebugSnapshot().ExecutionOrder == expected,
            "Only readers of the overwritten buffer version must survive before Update");
    }

    bool TestVersionLimit()
    {
        using namespace Engine;
        constexpr auto limit = (std::numeric_limits<std::uint16_t>::max)();
        RenderGraph rg;
        auto data = rg.CreateBuffer("Counter", RGBufferDesc{ 4, 4 });
        rg.AddPass("Fill", ERGPassFlags::Compute, [&](RGPassBuilder& b)
        {
            for (std::uint32_t i = 0; i < limit; ++i)
                data = b.Write(data);
        });
        if (!Expect(data.Version == limit, "Last representable version must be writable"))
            return false;

        rg.AddPass("Overflow", ERGPassFlags::Compute, [&](RGPassBuilder& b) { data = b.ReadWrite(data); });
        const auto result = rg.Compile();
        return Expect(!result && data.Version == limit &&
            result.ErrorMessage == "Pass 'Overflow' exceeded version limit of buffer 'Counter'.",
            "An overflowing write must fail without wrapping to version zero");
    }

    bool TestValidationErrors()
    {
        using namespace Engine;

        // 1. Read-before-write on transient texture
        {
            RenderGraph rg;
            RGTextureHandle tex = rg.CreateTexture("Uninitialized", RGTextureDesc{ 64, 64, 1 });
            rg.AddPass("BadRead", ERGPassFlags::Graphics,
                [&](RGPassBuilder& b) { b.Read(tex, ERGResourceState::ShaderResource); });
            const auto res = rg.Compile();
            if (!Expect(!res, "Read-before-write on transient resource must fail"))
                return false;
        }

        // 2. Use-after-overwrite (stale version handle)
        {
            RenderGraph rg;
            RGTextureHandle tex = rg.CreateTexture("Color", RGTextureDesc{ 64, 64, 1 });
            RGTextureHandle v1{};
            rg.AddPass("Write1", ERGPassFlags::Graphics,
                [&](RGPassBuilder& b) { v1 = b.Write(tex, ERGResourceState::RenderTarget); });
            rg.AddPass("Write2", ERGPassFlags::Graphics,
                [&](RGPassBuilder& b) { tex = b.Write(v1, ERGResourceState::RenderTarget); });
            rg.AddPass("ReadStale", ERGPassFlags::Graphics,
                [&](RGPassBuilder& b) { b.Read(v1, ERGResourceState::ShaderResource); });
            const auto res = rg.Compile();
            if (!Expect(!res, "Reading overwritten version handle must fail"))
                return false;
        }

        // 3. Invalid handle
        {
            RenderGraph rg;
            rg.AddPass("InvalidHandle", ERGPassFlags::Graphics,
                [&](RGPassBuilder& b) { b.Read(RGTextureHandle{}, ERGResourceState::ShaderResource); });
            const auto res = rg.Compile();
            if (!Expect(!res, "Invalid handle must fail"))
                return false;
        }

        // Reject future versions without advancing the resource or masking the first error.
        {
            RenderGraph rg;
            auto data = rg.CreateBuffer("Data", RGBufferDesc{ 64, 4 });
            auto future = data;
            future.Version = 1;
            rg.AddPass("Future", ERGPassFlags::Compute, [&](RGPassBuilder& b)
            {
                future = b.Write(future);
                b.Read(RGBufferHandle{});
                data = b.Write(data);
            });
            const auto result = rg.Compile();
            if (!Expect(!result && future.Version == 1 && data.Version == 1 &&
                result.ErrorMessage == "Pass 'Future' referenced future version of buffer 'Data'.",
                "Future buffer version must preserve the first setup error and current version"))
                return false;
        }

        return true;
    }
    bool TestProfileAdapter()
    {
        using namespace Engine;
        RenderPipelineProfile profile;
        profile.Passes = {
            RenderPipelinePassProfile{ "Shadow", "DirectionalShadow", {}, 4096 },
            RenderPipelinePassProfile{ "PointShadow", "PointShadow", {}, 1024 },
            RenderPipelinePassProfile{ "Geometry", "GBuffer", {}, std::nullopt },
            RenderPipelinePassProfile{ "Lighting", "DeferredLighting", {
                { "GBuffer", "Geometry.GBuffer" },
                { "DirectionalShadow", "Shadow.Depth" },
                { "PointShadow", "PointShadow.Depth" }
            }, std::nullopt },
            RenderPipelinePassProfile{ "Opaque", "ForwardOpaque", {
                { "Color", "Lighting.HdrColor" },
                { "Depth", "Geometry.Depth" }
            }, std::nullopt },
            RenderPipelinePassProfile{ "Transparent", "ForwardTransparent", {
                { "Color", "Opaque.Color" },
                { "Depth", "Opaque.Depth" }
            }, std::nullopt },
            RenderPipelinePassProfile{ "PostProcess", "ScenePostProcess", {
                { "Color", "Transparent.Color" }
            }, std::nullopt }
        };
        profile.Output = "PostProcess.Color";

        RenderGraph rg;
        std::vector<std::string> ran;
        std::unordered_map<std::string, RenderGraph::ExecuteCallback> cbs;
        for (const auto& p : profile.Passes)
            cbs[p.Id] = [&, id = p.Id](const RGPassContext&) { ran.push_back(id); };

        const auto buildRes = BuildRenderGraphFromProfile(profile, 1920, 1080, rg, cbs);
        if (!Expect(static_cast<bool>(buildRes), "Profile adapter should build graph: " + buildRes.ErrorMessage))
            return false;

        const auto compileRes = rg.Compile();
        if (!Expect(static_cast<bool>(compileRes), "Adapted profile graph should compile: " + compileRes.ErrorMessage))
            return false;

        const auto& snap = rg.GetDebugSnapshot();
        if (!Expect(snap.ExecutionOrder.size() == 7, "All 7 Deferred profile passes should survive"))
            return false;

        rg.Execute();
        if (!Expect(ran.size() == 7 && ran.front() == "Shadow" && ran.back() == "PostProcess",
            "Adapted profile should execute from Shadow to PostProcess"))
            return false;

        const auto hasSlot = [&](std::string_view name, std::uint32_t width, std::uint32_t height)
        {
            const auto& snapshot = rg.GetDebugSnapshot();
            const auto plan = BuildTransientAllocationPlan(snapshot);
            for (const auto& texture : snapshot.Textures)
            {
                if (texture.Name != name) continue;
                const auto slot = plan.TextureToSlot.at(texture.Index);
                if (slot < 0) return false;
                const auto& desc = plan.TextureSlots.at(static_cast<std::size_t>(slot)).Desc;
                return desc.Width == width && desc.Height == height;
            }
            return false;
        };
        if (!Expect(hasSlot("Geometry.GBuffer", 1920, 1080), "GBuffer must follow the initial output size"))
            return false;
        profile.InternalWidth = 640;
        profile.InternalHeight = 360;
        return Expect(BuildRenderGraphFromProfile(profile, 1280, 720, rg) && rg.Compile() &&
            hasSlot("Geometry.GBuffer", 640, 360) && hasSlot("Shadow.Depth", 4096, 4096),
            "Rebuilt plan must use the internal scene size and preserve the fixed shadow size");
    }

    class PoolTestTexture final : public Engine::RHITexture
    {
    public:
        PoolTestTexture(const RHITextureDesc& desc, int& destroyed) : m_Destroyed(destroyed)
        {
            ApplyCommonTextureDesc(desc);
        }
        ~PoolTestTexture() override { ++m_Destroyed; }
        void* GetNativeHandle() const override { return nullptr; }
        void SetNativeHandle(void*) override {}

    private:
        int& m_Destroyed;
    };

    bool TestGpuPoolAcquisitionFailure()
    {
        using namespace Engine;
        RGTransientAllocationPlan plan;
        plan.TextureSlots = { { RGTextureDesc{ 64, 64, 3 } }, { RGTextureDesc{ 32, 32, 1 } } };
        plan.TextureToSlot = { 1, -1, 0, 1 };

        int attempts = 0;
        int destroyed = 0;
        RGGpuTransientPool pool;
        const auto createTexture = [&](const RHITextureDesc& desc) -> RHITexture*
        {
            if (++attempts == 2)
                return nullptr;
            return new PoolTestTexture(desc, destroyed);
        };

        pool.BeginFrame(10);
        if (!Expect(!pool.AcquireForPlan(plan, createTexture) && attempts == 2 &&
            pool.GetCachedTextureCount() == 1 && destroyed == 0,
            "Failure on slot 1 should keep the first texture cached"))
            return false;
        if (!Expect(!pool.GetTextureForLogicalResource(0) && !pool.GetTextureForLogicalResource(2) &&
            !pool.GetTextureForLogicalResource(3), "A failed plan must not expose partial bindings"))
            return false;

        if (!Expect(pool.AcquireForPlan(plan, createTexture) && attempts == 3 && pool.GetCachedTextureCount() == 2,
            "Same-frame retry should create only the missing slot"))
            return false;
        const auto* depth = pool.GetTextureForLogicalResource(0);
        const auto* color = pool.GetTextureForLogicalResource(2);
        if (!Expect(depth && color && depth->GetWidth() == 32 && color->GetWidth() == 64 &&
            pool.GetTextureForLogicalResource(3) == depth && !pool.GetTextureForLogicalResource(1) &&
            !pool.GetTextureForLogicalResource(4), "Retry should publish the exact logical-to-slot mapping"))
            return false;

        // A later failed request must not recycle resources already submitted in this frame.
        for (int retry = 0; retry < 2; ++retry)
        {
            if (!Expect(!pool.AcquireForPlan(plan, {}) && !pool.GetTextureForLogicalResource(0) &&
                !pool.GetTextureForLogicalResource(2) && pool.GetCachedTextureCount() == 2,
                "Rollback must preserve previously acquired slots and hide stale bindings"))
                return false;
        }

        pool.BeginFrame(13);
        pool.TrimUnused(3);
        if (!Expect(!pool.GetTextureForLogicalResource(0) && pool.GetCachedTextureCount() == 2 && destroyed == 0,
            "Frame start clears bindings but trim keeps textures at the idle limit"))
            return false;
        pool.BeginFrame(14);
        pool.TrimUnused(3);
        if (!Expect(pool.GetCachedTextureCount() == 0 && destroyed == 2,
            "Trim must destroy each expired physical texture once"))
            return false;

        if (!Expect(pool.AcquireForPlan(plan, createTexture) && attempts == 5, "Trimmed slots must be recreated"))
            return false;
        pool.ReleaseAll();
        return Expect(pool.GetCachedTextureCount() == 0 && destroyed == 4 && !pool.GetTextureForLogicalResource(2),
            "ReleaseAll must clear bindings and destroy each cached texture once");
    }

    bool TestTransientResourcePool()
    {
        using namespace Engine;
        RenderGraph rg;

        const RGTextureDesc desc{ 1280, 720, 3 };
        RGTextureHandle tA = rg.CreateTexture("TempA", desc);
        RGTextureHandle tB = rg.CreateTexture("TempB", desc);
        RGTextureHandle tC = rg.CreateTexture("TempC", desc);
        RGTextureHandle tD = rg.CreateTexture("TempD", desc);
        RGTextureHandle out = rg.ImportTexture("Final", desc, ERGResourceState::Common, ERGResourceState::Present);

        rg.AddPass("P0", ERGPassFlags::Graphics, [&](RGPassBuilder& b) { tA = b.Write(tA, ERGResourceState::RenderTarget); });
        rg.AddPass("P1", ERGPassFlags::Graphics, [&](RGPassBuilder& b) { b.Read(tA); tB = b.Write(tB, ERGResourceState::RenderTarget); });
        rg.AddPass("P2", ERGPassFlags::Graphics, [&](RGPassBuilder& b) { b.Read(tB); tC = b.Write(tC, ERGResourceState::RenderTarget); });
        rg.AddPass("P3", ERGPassFlags::Graphics, [&](RGPassBuilder& b) { b.Read(tC); tD = b.Write(tD, ERGResourceState::RenderTarget); });
        rg.AddPass("P4", ERGPassFlags::Graphics, [&](RGPassBuilder& b) { b.Read(tD); out = b.Write(out, ERGResourceState::RenderTarget); });
        rg.MarkOutput(out);

        const auto res = rg.Compile();
        if (!Expect(static_cast<bool>(res), "Ping-pong graph should compile"))
            return false;

        const auto plan = BuildTransientAllocationPlan(rg.GetDebugSnapshot());
        if (!Expect(plan.Stats.LogicalTextureCount == 4, "4 logical transient textures expected"))
            return false;
        if (!Expect(plan.Stats.PhysicalTextureSlotCount == 2, "4 chained textures should alias into 2 physical slots"))
            return false;
        if (!Expect(plan.Stats.ReusedTextureCount == 2, "2 textures should reuse earlier slots"))
            return false;
        if (!Expect(plan.TextureToSlot[tA.Index] == plan.TextureToSlot[tC.Index], "TempA and TempC should share slot 0"))
            return false;
        if (!Expect(plan.TextureToSlot[tB.Index] == plan.TextureToSlot[tD.Index], "TempB and TempD should share slot 1"))
            return false;
        if (!Expect(plan.TextureToSlot[out.Index] == -1, "Imported texture should not occupy transient pool slot"))
            return false;

        const std::uint64_t expectedOne = 1280ull * 720ull * 8ull;
        if (!Expect(plan.Stats.LogicalTextureBytes == expectedOne * 4ull &&
            plan.Stats.PhysicalTextureBytes == expectedOne * 2ull &&
            plan.Stats.SavedTextureBytes == expectedOne * 2ull,
            "Transient pool VRAM byte estimate should report 50% savings"))
            return false;

        return true;
    }

    bool TestTransientHeapAliasingMultiPassDeferred()
    {
        using namespace Engine;
        RenderGraph rg;

        // Multi-pass 1920x1080 deferred + post-process graph with mixed formats & resolutions.
        RGTextureHandle shadowAtlas = rg.CreateTexture("ShadowAtlas", RGTextureDesc{ 2048, 2048, 1 });
        RGTextureHandle gbufAlbedo = rg.CreateTexture("GBufferAlbedo", RGTextureDesc{ 1920, 1080, 2 });
        RGTextureHandle gbufNormal = rg.CreateTexture("GBufferNormal", RGTextureDesc{ 1920, 1080, 3 });
        RGTextureHandle sceneDepth = rg.CreateTexture("SceneDepth", RGTextureDesc{ 1920, 1080, 1 });
        RGTextureHandle hdrColor = rg.CreateTexture("HdrColor", RGTextureDesc{ 1920, 1080, 3 });
        RGTextureHandle ssrColor = rg.CreateTexture("SsrColor", RGTextureDesc{ 1920, 1080, 3 });
        RGTextureHandle postColorA = rg.CreateTexture("PostColorA", RGTextureDesc{ 1920, 1080, 3 });
        RGTextureHandle bloomDown = rg.CreateTexture("BloomDown", RGTextureDesc{ 960, 540, 3 });
        RGTextureHandle postColorB = rg.CreateTexture("PostColorB", RGTextureDesc{ 1920, 1080, 3 });
        RGTextureHandle bloomBlur = rg.CreateTexture("BloomBlur", RGTextureDesc{ 960, 540, 3 });
        RGTextureHandle tonemapTemp = rg.CreateTexture("ToneMapTemp", RGTextureDesc{ 1920, 1080, 2 });
        RGTextureHandle backbuffer = rg.ImportTexture("Backbuffer", RGTextureDesc{ 1920, 1080, 4 },
            ERGResourceState::Common, ERGResourceState::Present);

        RGBufferHandle clusterLightBuf = rg.CreateBuffer("ClusterLightBuf", RGBufferDesc{ 2ull * 1024ull * 1024ull, 16u });
        RGBufferHandle histogramBuf = rg.CreateBuffer("PostHistogramBuf", RGBufferDesc{ 2ull * 1024ull * 1024ull, 4u });

        rg.AddPass("ShadowPass", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            shadowAtlas = b.Write(shadowAtlas, ERGResourceState::DepthWrite);
            clusterLightBuf = b.Write(clusterLightBuf, ERGResourceState::UnorderedAccess);
        });

        rg.AddPass("GBufferPass", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            gbufAlbedo = b.Write(gbufAlbedo, ERGResourceState::RenderTarget);
            gbufNormal = b.Write(gbufNormal, ERGResourceState::RenderTarget);
            sceneDepth = b.Write(sceneDepth, ERGResourceState::DepthWrite);
        });

        rg.AddPass("DeferredLighting", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            b.Read(shadowAtlas, ERGResourceState::ShaderResource);
            b.Read(gbufAlbedo, ERGResourceState::ShaderResource);
            b.Read(gbufNormal, ERGResourceState::ShaderResource);
            b.Read(sceneDepth, ERGResourceState::DepthRead);
            b.Read(clusterLightBuf, ERGResourceState::ShaderResource);
            hdrColor = b.Write(hdrColor, ERGResourceState::RenderTarget);
        });

        rg.AddPass("SSRPass", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            b.Read(sceneDepth, ERGResourceState::DepthRead);
            b.Read(hdrColor, ERGResourceState::ShaderResource);
            ssrColor = b.Write(ssrColor, ERGResourceState::RenderTarget);
        });

        rg.AddPass("ReflectionComposite", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            b.Read(hdrColor, ERGResourceState::ShaderResource);
            b.Read(ssrColor, ERGResourceState::ShaderResource);
            postColorA = b.Write(postColorA, ERGResourceState::RenderTarget);
        });

        rg.AddPass("BloomDownsample", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            b.Read(postColorA, ERGResourceState::ShaderResource);
            bloomDown = b.Write(bloomDown, ERGResourceState::RenderTarget);
            postColorB = b.Write(postColorB, ERGResourceState::RenderTarget);
            histogramBuf = b.Write(histogramBuf, ERGResourceState::UnorderedAccess);
        });

        rg.AddPass("BloomBlurPass", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            b.Read(bloomDown, ERGResourceState::ShaderResource);
            b.Read(histogramBuf, ERGResourceState::ShaderResource);
            bloomBlur = b.Write(bloomBlur, ERGResourceState::RenderTarget);
        });

        rg.AddPass("ToneMapPass", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            b.Read(postColorB, ERGResourceState::ShaderResource);
            b.Read(bloomBlur, ERGResourceState::ShaderResource);
            tonemapTemp = b.Write(tonemapTemp, ERGResourceState::RenderTarget);
        });

        rg.AddPass("FinalBlit", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            b.Read(tonemapTemp, ERGResourceState::ShaderResource);
            backbuffer = b.Write(backbuffer, ERGResourceState::RenderTarget);
        });

        rg.MarkOutput(backbuffer);

        const auto compileRes = rg.Compile();
        if (!Expect(static_cast<bool>(compileRes), "Multi-pass deferred graph should compile: " + compileRes.ErrorMessage))
            return false;

        const auto& snap = rg.GetDebugSnapshot();
        const auto plan = RGTransientHeapAllocator::BuildPlan(snap);

        if (!Expect(snap.TransientHeapStats.UnaliasedBytes == plan.Stats.UnaliasedBytes &&
            snap.TransientHeapStats.PeakAliasedBytes == plan.Stats.PeakAliasedBytes,
            "Snapshot TransientHeapStats must match RGTransientHeapAllocator::BuildPlan"))
            return false;

        if (!Expect(plan.Stats.UnaliasedBytes > 0ull && plan.Stats.PeakAliasedBytes < plan.Stats.UnaliasedBytes,
            "PeakAliasedBytes must be strictly smaller than UnaliasedBytes"))
            return false;

        if (!Expect(plan.Stats.ReductionPercent >= 30.0,
            "Multi-pass deferred/post-process graph must achieve >= 30% transient VRAM reduction"))
            return false;

        if (!Expect(plan.Stats.SavedBytes == plan.Stats.UnaliasedBytes - plan.Stats.PeakAliasedBytes,
            "SavedBytes must equal UnaliasedBytes - PeakAliasedBytes"))
            return false;

        if (!Expect(plan.Stats.AliasedResourceCount >= 4u,
            "Mixed-format RTs and transient UAV buffers should reuse aliased heap memory"))
            return false;

        // Buffer aliasing check: ClusterLightBuf [0,2] and PostHistogramBuf [3,4] must share offset 0.
        const std::int32_t bufAllocA = plan.BufferToAllocation[clusterLightBuf.Index];
        const std::int32_t bufAllocB = plan.BufferToAllocation[histogramBuf.Index];
        if (!Expect(bufAllocA >= 0 && bufAllocB >= 0 &&
            plan.Allocations[static_cast<std::size_t>(bufAllocA)].HeapOffset ==
            plan.Allocations[static_cast<std::size_t>(bufAllocB)].HeapOffset,
            "Non-overlapping transient UAV buffers should alias to the same heap offset"))
            return false;

        // Hazard-free memory interval invariant: no two lifetime-overlapping allocations in the same heap may overlap bytes.
        for (std::size_t i = 0; i < plan.Allocations.size(); ++i)
        {
            for (std::size_t j = i + 1; j < plan.Allocations.size(); ++j)
            {
                const auto& a = plan.Allocations[i];
                const auto& b = plan.Allocations[j];
                if (a.HeapIndex != b.HeapIndex)
                    continue;
                const bool timeOverlap = (a.FirstPass <= b.LastPass) && (b.FirstPass <= a.LastPass);
                const bool byteOverlap = (a.HeapOffset < b.HeapOffset + b.SizeBytes) &&
                    (b.HeapOffset < a.HeapOffset + a.SizeBytes);
                if (!Expect(!(timeOverlap && byteOverlap),
                    "Lifetime-overlapping transient allocations must never overlap in physical heap bytes"))
                    return false;
            }
        }

        if (!Expect(!plan.AliasingBarriers.empty(), "Aliased allocations must produce aliasing barriers"))
            return false;
        for (const auto& ab : plan.AliasingBarriers)
        {
            if (!Expect(ab.BeforeLastPass < ab.AfterFirstPass,
                "Aliasing barrier producer must finish strictly before consumer starts"))
                return false;
        }

        return true;
    }

    bool TestAsyncComputeSchedulingAndCrossQueueFences()
    {
        using namespace Engine;

        // 1. Valid Direct + AsyncCompute graph with overlap and cross-queue fence signal/wait
        {
            RenderGraph rg;
            RGTextureHandle gbuffer = rg.CreateTexture("GBuffer", RGTextureDesc{ 1280, 720, 2 });
            RGTextureHandle depth = rg.CreateTexture("Depth", RGTextureDesc{ 1280, 720, 1 });
            RGTextureHandle shadowMap = rg.CreateTexture("ShadowMap", RGTextureDesc{ 2048, 2048, 1 });
            RGTextureHandle ssao = rg.CreateTexture("SSAO", RGTextureDesc{ 1280, 720, 2 });
            RGTextureHandle clouds = rg.CreateTexture("VolumetricClouds", RGTextureDesc{ 640, 360, 3 });
            RGTextureHandle hdr = rg.CreateTexture("HdrColor", RGTextureDesc{ 1280, 720, 3 });
            RGTextureHandle backbuffer = rg.ImportTexture("Backbuffer", RGTextureDesc{ 1280, 720, 4 },
                ERGResourceState::Common, ERGResourceState::Present);

            std::vector<std::pair<std::string, ERGQueueType>> executed;

            const auto pGBuffer = rg.AddPass("GBuffer", ERenderGraphPassFlags::Graphics,
                [&](RGPassBuilder& b)
                {
                    gbuffer = b.Write(gbuffer, ERGResourceState::RenderTarget);
                    depth = b.Write(depth, ERGResourceState::DepthWrite);
                },
                [&](const RGPassContext& ctx) { executed.emplace_back("GBuffer", ctx.Queue); });

            const auto pShadow = rg.AddPass("ShadowMap", ERenderGraphPassFlags::Graphics,
                [&](RGPassBuilder& b)
                {
                    shadowMap = b.Write(shadowMap, ERGResourceState::DepthWrite);
                },
                [&](const RGPassContext& ctx) { executed.emplace_back("ShadowMap", ctx.Queue); });

            const auto pSSAO = rg.AddPass("SSAO_Async", ERenderGraphPassFlags::Compute | ERenderGraphPassFlags::AsyncCompute,
                [&](RGPassBuilder& b)
                {
                    b.Read(depth, ERGResourceState::ShaderResource);
                    ssao = b.Write(ssao, ERGResourceState::UnorderedAccess);
                },
                [&](const RGPassContext& ctx) { executed.emplace_back("SSAO_Async", ctx.Queue); });

            const auto pClouds = rg.AddPass("Clouds_PreferAsync", ERenderGraphPassFlags::Compute | ERenderGraphPassFlags::PreferAsyncCompute,
                [&](RGPassBuilder& b)
                {
                    clouds = b.Write(clouds, ERGResourceState::UnorderedAccess);
                },
                [&](const RGPassContext& ctx) { executed.emplace_back("Clouds_PreferAsync", ctx.Queue); });

            const auto pLighting = rg.AddPass("DeferredLighting", ERenderGraphPassFlags::Graphics,
                [&](RGPassBuilder& b)
                {
                    b.Read(gbuffer, ERGResourceState::ShaderResource);
                    b.Read(depth, ERGResourceState::DepthRead);
                    b.Read(shadowMap, ERGResourceState::ShaderResource);
                    b.Read(ssao, ERGResourceState::ShaderResource);
                    b.Read(clouds, ERGResourceState::ShaderResource);
                    hdr = b.Write(hdr, ERGResourceState::RenderTarget);
                },
                [&](const RGPassContext& ctx) { executed.emplace_back("DeferredLighting", ctx.Queue); });

            const auto pPost = rg.AddPass("PostProcess", ERenderGraphPassFlags::Graphics,
                [&](RGPassBuilder& b)
                {
                    b.Read(hdr, ERGResourceState::ShaderResource);
                    backbuffer = b.Write(backbuffer, ERGResourceState::RenderTarget);
                },
                [&](const RGPassContext& ctx) { executed.emplace_back("PostProcess", ctx.Queue); });

            rg.MarkOutput(backbuffer);

            const auto res = rg.Compile();
            if (!Expect(static_cast<bool>(res), "AsyncCompute graph should compile: " + res.ErrorMessage))
                return false;

            const auto& snap = rg.GetDebugSnapshot();
            if (!Expect(snap.AsyncComputePassCount == 2u, "Exactly 2 passes should be scheduled on AsyncCompute"))
                return false;
            if (!Expect(snap.OverlappingAsyncPassCount >= 1u,
                "Independent AsyncCompute passes should overlap with Direct passes"))
                return false;
            if (!Expect(snap.Passes[pGBuffer].Queue == ERGQueueType::Direct &&
                snap.Passes[pShadow].Queue == ERGQueueType::Direct &&
                snap.Passes[pSSAO].Queue == ERGQueueType::AsyncCompute &&
                snap.Passes[pClouds].Queue == ERGQueueType::AsyncCompute &&
                snap.Passes[pLighting].Queue == ERGQueueType::Direct &&
                snap.Passes[pPost].Queue == ERGQueueType::Direct,
                "Pass queue assignments must match AsyncCompute / PreferAsyncCompute / Direct flags"))
                return false;

            // Cross-queue fences: Direct->AsyncCompute (GBuffer -> SSAO) and AsyncCompute->Direct (latest compute -> Lighting).
            if (!Expect(snap.Passes[pGBuffer].PostFenceSignals.size() == 1u &&
                snap.Passes[pSSAO].PreFenceWaits.size() == 1u &&
                snap.Passes[pSSAO].PreFenceWaits[0].SourceQueue == ERGQueueType::Direct &&
                snap.Passes[pSSAO].PreFenceWaits[0].TargetQueue == ERGQueueType::AsyncCompute,
                "Direct->AsyncCompute edge must emit exactly one Signal/Wait fence pair"))
                return false;

            if (!Expect(snap.Passes[pLighting].PreFenceWaits.size() == 1u &&
                snap.Passes[pLighting].PreFenceWaits[0].SourceQueue == ERGQueueType::AsyncCompute &&
                snap.Passes[pLighting].PreFenceWaits[0].TargetQueue == ERGQueueType::Direct,
                "Multiple AsyncCompute predecessors feeding Direct must coalesce to a single latest Wait"))
                return false;

            if (!Expect(snap.Passes[pPost].PreFenceWaits.empty() && snap.Passes[pPost].PostFenceSignals.empty(),
                "Same-queue Direct->Direct transition must not emit cross-queue fences"))
                return false;

            // Simulate execution and verify every Wait observes a previously signaled fence value (zero race/deadlock).
            std::array<std::uint64_t, 3> signaledFenceValues = { 0ull, 0ull, 0ull };
            std::uint32_t waitCount = 0u;
            std::uint32_t signalCount = 0u;
            bool fenceOrderValid = true;
            rg.Execute(
                {},
                [&](const RGFenceSync& waitSync)
                {
                    ++waitCount;
                    const std::size_t srcIdx = static_cast<std::size_t>(waitSync.SourceQueue);
                    if (signaledFenceValues[srcIdx] < waitSync.FenceValue)
                        fenceOrderValid = false;
                },
                [&](const RGFenceSync& signalSync)
                {
                    ++signalCount;
                    const std::size_t srcIdx = static_cast<std::size_t>(signalSync.SourceQueue);
                    if (signalSync.FenceValue <= signaledFenceValues[srcIdx])
                        fenceOrderValid = false;
                    signaledFenceValues[srcIdx] = signalSync.FenceValue;
                });

            if (!Expect(fenceOrderValid && waitCount == 2u && signalCount == 2u && executed.size() == 6u,
                "Cross-queue fence Signal must strictly precede Wait with monotonic fence values"))
                return false;

            // Aliasing safety across overlapping queues: SSAO/Clouds must not overlap ShadowMap in heap memory.
            const auto plan = RGTransientHeapAllocator::BuildPlan(snap);
            const std::int32_t shadowAllocIdx = plan.TextureToAllocation[shadowMap.Index];
            const std::int32_t ssaoAllocIdx = plan.TextureToAllocation[ssao.Index];
            if (shadowAllocIdx >= 0 && ssaoAllocIdx >= 0)
            {
                const auto& a = plan.Allocations[static_cast<std::size_t>(shadowAllocIdx)];
                const auto& b = plan.Allocations[static_cast<std::size_t>(ssaoAllocIdx)];
                if (a.HeapIndex == b.HeapIndex)
                {
                    const bool byteOverlap = (a.HeapOffset < b.HeapOffset + b.SizeBytes) &&
                        (b.HeapOffset < a.HeapOffset + a.SizeBytes);
                    if (!Expect(!byteOverlap,
                        "Overlapping AsyncCompute resource must not alias with concurrently executing Direct resource"))
                        return false;
                }
            }

            // Fallback check: disabling AllowAsyncCompute routes all passes to Direct with 0 cross-queue fences.
            const auto fallbackRes = rg.Compile(RGCompileOptions{ false });
            if (!Expect(static_cast<bool>(fallbackRes) &&
                rg.GetDebugSnapshot().AsyncComputePassCount == 0u &&
                rg.GetDebugSnapshot().CrossQueueSyncs.empty(),
                "AllowAsyncCompute=false must gracefully fall back to Direct queue with 0 cross-queue fences"))
                return false;
        }

        // 2. Validation check: strict AsyncCompute pass writing RenderTarget must fail Compile
        {
            RenderGraph rg;
            RGTextureHandle color = rg.CreateTexture("BadAsyncRT", RGTextureDesc{ 64, 64, 2 });
            rg.AddPass("InvalidAsyncRT", ERenderGraphPassFlags::AsyncCompute | ERenderGraphPassFlags::NeverCull,
                [&](RGPassBuilder& b) { color = b.Write(color, ERGResourceState::RenderTarget); });
            const auto res = rg.Compile();
            if (!Expect(!res, "Strict AsyncCompute pass writing RenderTarget must fail validation"))
                return false;
        }

        return true;
    }
}

int main()
{
    if (!TestDeferredGraphAndBarriers()) return 1;
    if (!TestUavBarrierAndNeverCull()) return 1;
    if (!TestIndependentTextureAndBufferUsage()) return 1;
    if (!TestReadersBeforeOverwrite()) return 1;
    if (!TestVersionLimit()) return 1;
    if (!TestValidationErrors()) return 1;
    if (!TestProfileAdapter()) return 1;
    if (!TestTransientResourcePool()) return 1;
    if (!TestGpuPoolAcquisitionFailure()) return 1;
    if (!TestTransientHeapAliasingMultiPassDeferred()) return 1;
    if (!TestAsyncComputeSchedulingAndCrossQueueFences()) return 1;
    std::cout << "RenderGraphCheck passed.\n";
    return 0;
}
