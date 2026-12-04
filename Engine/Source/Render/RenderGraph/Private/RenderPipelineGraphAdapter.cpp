#include "RenderPipelineGraphAdapter.h"

namespace Engine
{
    namespace
    {
        RGTextureHandle ResolveInput(
            const RenderPipelinePassProfile& pass,
            const std::string& inputKey,
            const std::unordered_map<std::string, RGTextureHandle>& slots,
            std::string& outError)
        {
            const auto it = pass.Inputs.find(inputKey);
            if (it == pass.Inputs.end())
            {
                outError = "Pass '" + pass.Id + "' is missing required input '" + inputKey + "'.";
                return {};
            }
            const auto slotIt = slots.find(it->second);
            if (slotIt == slots.end() || !slotIt->second.IsValid())
            {
                outError = "Pass '" + pass.Id + "' input '" + inputKey + "' references unknown slot '" + it->second + "'.";
                return {};
            }
            return slotIt->second;
        }
    }

    RGProfileBuildResult BuildRenderGraphFromProfile(
        const RenderPipelineProfile& profile,
        std::uint32_t viewportWidth,
        std::uint32_t viewportHeight,
        RenderGraph& outGraph,
        const std::unordered_map<std::string, RenderGraph::ExecuteCallback>& passCallbacks)
    {
        RGProfileBuildResult result;
        const auto validation = ValidateRenderPipelineProfile(profile);
        if (!validation)
        {
            result.Success = false;
            result.ErrorMessage = validation.Field + ": " + validation.Message;
            return result;
        }

        outGraph.Reset();

        const std::uint32_t width = (profile.InternalWidth > 0) ? profile.InternalWidth : viewportWidth;
        const std::uint32_t height = (profile.InternalHeight > 0) ? profile.InternalHeight : viewportHeight;

        std::unordered_map<std::string, RGTextureHandle> slots;

        for (const auto& pass : profile.Passes)
        {
            RenderGraph::ExecuteCallback execCb;
            if (const auto cbIt = passCallbacks.find(pass.Id); cbIt != passCallbacks.end())
                execCb = cbIt->second;

            std::string error;

            if (pass.Type == "DirectionalShadow" || pass.Type == "PointShadow")
            {
                const std::uint32_t res = pass.Resolution.value_or(pass.Type == "DirectionalShadow" ? 4096u : 1024u);
                RGTextureHandle depth = outGraph.CreateTexture(pass.Id + ".Depth", RGTextureDesc{ res, res, 1 });
                outGraph.AddPass(pass.Id, ERGPassFlags::Graphics,
                    [&](RGPassBuilder& b) { depth = b.Write(depth, ERGResourceState::DepthWrite); },
                    std::move(execCb));
                slots[pass.Id + ".Depth"] = depth;
            }
            else if (pass.Type == "GBuffer")
            {
                RGTextureHandle gbuf = outGraph.CreateTexture(pass.Id + ".GBuffer", RGTextureDesc{ width, height, 2 });
                RGTextureHandle depth = outGraph.CreateTexture(pass.Id + ".Depth", RGTextureDesc{ width, height, 1 });
                outGraph.AddPass(pass.Id, ERGPassFlags::Graphics,
                    [&](RGPassBuilder& b)
                    {
                        gbuf = b.Write(gbuf, ERGResourceState::RenderTarget);
                        depth = b.Write(depth, ERGResourceState::DepthWrite);
                    },
                    std::move(execCb));
                slots[pass.Id + ".GBuffer"] = gbuf;
                slots[pass.Id + ".Depth"] = depth;
            }
            else if (pass.Type == "DeferredLighting")
            {
                const RGTextureHandle gbuf = ResolveInput(pass, "GBuffer", slots, error);
                if (!error.empty()) { result.Success = false; result.ErrorMessage = error; return result; }

                RGTextureHandle dirShadow{};
                if (pass.Inputs.contains("DirectionalShadow"))
                {
                    dirShadow = ResolveInput(pass, "DirectionalShadow", slots, error);
                    if (!error.empty()) { result.Success = false; result.ErrorMessage = error; return result; }
                }
                RGTextureHandle ptShadow{};
                if (pass.Inputs.contains("PointShadow"))
                {
                    ptShadow = ResolveInput(pass, "PointShadow", slots, error);
                    if (!error.empty()) { result.Success = false; result.ErrorMessage = error; return result; }
                }

                RGTextureHandle hdr = outGraph.CreateTexture(pass.Id + ".HdrColor", RGTextureDesc{ width, height, 3 });
                outGraph.AddPass(pass.Id, ERGPassFlags::Graphics,
                    [&](RGPassBuilder& b)
                    {
                        b.Read(gbuf, ERGResourceState::ShaderResource);
                        if (dirShadow.IsValid()) b.Read(dirShadow, ERGResourceState::ShaderResource);
                        if (ptShadow.IsValid()) b.Read(ptShadow, ERGResourceState::ShaderResource);
                        hdr = b.Write(hdr, ERGResourceState::RenderTarget);
                    },
                    std::move(execCb));
                slots[pass.Id + ".HdrColor"] = hdr;
            }
            else if (pass.Type == "ForwardOpaque")
            {
                RGTextureHandle color = ResolveInput(pass, "Color", slots, error);
                if (!error.empty()) { result.Success = false; result.ErrorMessage = error; return result; }
                RGTextureHandle depth = ResolveInput(pass, "Depth", slots, error);
                if (!error.empty()) { result.Success = false; result.ErrorMessage = error; return result; }

                outGraph.AddPass(pass.Id, ERGPassFlags::Graphics,
                    [&](RGPassBuilder& b)
                    {
                        color = b.ReadWrite(color, ERGResourceState::RenderTarget);
                        depth = b.ReadWrite(depth, ERGResourceState::DepthWrite);
                    },
                    std::move(execCb));
                slots[pass.Id + ".Color"] = color;
                slots[pass.Id + ".Depth"] = depth;
            }
            else if (pass.Type == "ForwardTransparent")
            {
                RGTextureHandle color = ResolveInput(pass, "Color", slots, error);
                if (!error.empty()) { result.Success = false; result.ErrorMessage = error; return result; }
                RGTextureHandle depth = ResolveInput(pass, "Depth", slots, error);
                if (!error.empty()) { result.Success = false; result.ErrorMessage = error; return result; }

                outGraph.AddPass(pass.Id, ERGPassFlags::Graphics,
                    [&](RGPassBuilder& b)
                    {
                        color = b.ReadWrite(color, ERGResourceState::RenderTarget);
                        depth = b.Read(depth, ERGResourceState::DepthRead);
                    },
                    std::move(execCb));
                slots[pass.Id + ".Color"] = color;
                slots[pass.Id + ".Depth"] = depth;
            }
            else if (pass.Type == "ScenePostProcess")
            {
                const RGTextureHandle inColor = ResolveInput(pass, "Color", slots, error);
                if (!error.empty()) { result.Success = false; result.ErrorMessage = error; return result; }

                RGTextureHandle outColor = outGraph.CreateTexture(pass.Id + ".Color", RGTextureDesc{ width, height, 4 });
                outGraph.AddPass(pass.Id, ERGPassFlags::Graphics,
                    [&](RGPassBuilder& b)
                    {
                        b.Read(inColor, ERGResourceState::ShaderResource);
                        outColor = b.Write(outColor, ERGResourceState::RenderTarget);
                    },
                    std::move(execCb));
                slots[pass.Id + ".Color"] = outColor;
            }
            else
            {
                result.Success = false;
                result.ErrorMessage = "Unsupported RenderPipelinePassProfile type: '" + pass.Type + "'.";
                return result;
            }
        }

        const auto outIt = slots.find(profile.Output);
        if (outIt == slots.end() || !outIt->second.IsValid())
        {
            result.Success = false;
            result.ErrorMessage = "Profile output '" + profile.Output + "' was not produced by any pass.";
            return result;
        }

        outGraph.MarkOutput(outIt->second);
        result.OutputHandle = outIt->second;
        result.SlotHandles = std::move(slots);
        return result;
    }
}
