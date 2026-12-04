#include "RenderGraph.h"
#include "RenderPipelineGraphAdapter.h"
#include "RGTransientResourcePool.h"

#include <iostream>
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
        return Expect(ran.size() == 7 && ran.front() == "Shadow" && ran.back() == "PostProcess",
            "Adapted profile should execute from Shadow to PostProcess");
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
}

int main()
{
    if (!TestDeferredGraphAndBarriers()) return 1;
    if (!TestUavBarrierAndNeverCull()) return 1;
    if (!TestValidationErrors()) return 1;
    if (!TestProfileAdapter()) return 1;
    if (!TestTransientResourcePool()) return 1;
    std::cout << "RenderGraphCheck passed.\n";
    return 0;
}
