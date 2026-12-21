#include "Renderer.h"
#include "RenderPass.h"
#include "RenderTargetManager.h"
#include "RHI.h"
#include "RHIAccelerationStructure.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHISampler.h"
#include "RHIShader.h"
#include "RHITexture.h"
#include "Shader.h"
#include "ShaderCompiler.h"
#include "Vertex.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#endif

using namespace Engine;

namespace
{
    constexpr int kSkipExitCode = 77;
    int g_Failures = 0;

    void Expect(bool condition, const char* message)
    {
        if (condition)
            return;
        std::fprintf(stderr, "RHIConformanceCheck failed: %s\n", message);
        ++g_Failures;
    }

    bool Near(f32 a, f32 b, f32 eps = 0.02f)
    {
        return std::abs(a - b) <= eps;
    }

    bool ColorNear(const vec4& actual, const vec4& expected, f32 eps = 0.02f)
    {
        return Near(actual.r, expected.r, eps) && Near(actual.g, expected.g, eps) &&
            Near(actual.b, expected.b, eps) && Near(actual.a, expected.a, eps);
    }

    void ExpectColor(const vec4& actual, const vec4& expected, const char* message, f32 eps = 0.02f)
    {
        if (ColorNear(actual, expected, eps))
            return;
        std::fprintf(stderr, "RHIConformanceCheck failed: %s (actual=%.3f,%.3f,%.3f,%.3f expected=%.3f,%.3f,%.3f,%.3f)\n",
            message, actual.r, actual.g, actual.b, actual.a, expected.r, expected.g, expected.b, expected.a);
        ++g_Failures;
    }

    // RHI 베이스 클래스의 미지원 선택 기능 계약(NotImplemented / false / INVALID)을 검증하는 최소 스텁
    class ContractStubRHI final : public RHI
    {
    public:
        ContractStubRHI() = default;
        ~ContractStubRHI() override = default;

    protected:
        EResult Initialize(void*) override { return EResult::Success; }

    public:
        EResult BeginFrame() override { return EResult::Success; }
        EResult EndFrame() override { return EResult::Success; }
        RHIBuffer* CreateBuffer(void*, uint32, uint32, ERHIBufferType) override { return nullptr; }
        RHIBuffer* CreateVertexBuffer(void*, uint32, uint32) override { return nullptr; }
        RHIBuffer* CreateIndexBuffer(void*, uint32, uint32) override { return nullptr; }
        RHITexture* CreateTextureFromFile(const char*) override { return nullptr; }
        RHITexture* CreateTextureFromFile(const wchar_t*) override { return nullptr; }
        RHITexture* CreateTexture(const RHITextureDesc&) override { return nullptr; }
        RHITexture* CreateTextureFromNativeHandle(void*) override { return nullptr; }
        RHIPipeline* CreatePipeline(const RHIPipelineDesc&) override { return nullptr; }
        RHISampler* CreateSampler(const SamplerDesc&) override { return nullptr; }
        RHIShader* CreateShader(const RHIShaderDesc&) override { return nullptr; }
        EResult BindRenderTarget(RHITexture*, RHITexture*) override { return EResult::Success; }
        EResult BindTextureSampler(RHITexture*, RHISampler*, uint32) override { return EResult::Success; }
        EResult BindRenderTargets(uint32, RHITexture**, RHITexture*) override { return EResult::Success; }
        EResult BindShader(RHIShader*) override { return EResult::Success; }
        EResult BindPipeline(RHIPipeline*) override { return EResult::Success; }
        EResult BindSampler(RHISampler*) override { return EResult::Success; }
        EResult ClearRenderTarget(RHITexture*, vec4) override { return EResult::Success; }
        EResult ClearDepthStencil(RHITexture*, f32, uint8) override { return EResult::Success; }
        EResult Draw(uint32) override { return EResult::Success; }
        EResult DrawIndexed(uint32) override { return EResult::Success; }
        EResult DrawInstanced(uint32, uint32, uint32, uint32) override { return EResult::Success; }
        EResult DrawIndexedInstanced(uint32, uint32, uint32, int32, uint32) override { return EResult::Success; }
        EResult DrawTexture(RHITexture*) override { return EResult::Success; }
        EResult SetClearColor(vec4) override { return EResult::Success; }
        EResult SetViewport(int32, int32, uint32, uint32) override { return EResult::Success; }
        EResult SetScissorRect(uint32, uint32, uint32, uint32) override { return EResult::Success; }
        void* GetNativeRHI() const override { return nullptr; }
        void* GetWindowHandle() const override { return nullptr; }
    };

    void CheckUnsupportedFeatureContract()
    {
        ContractStubRHI stub;
        const RHICapabilities& caps = stub.GetCapabilities();
        Expect(!caps.SupportsCompute && !caps.SupportsIndirectDraw && !caps.SupportsMeshShaders &&
            !caps.SupportsRaytracing && !caps.SupportsInlineRaytracing && !caps.SupportsDescriptorIndexing &&
            !caps.SupportsBindlessResources && !caps.SupportsInstancing && !caps.SupportsDynamicVertexBuffers &&
            !caps.SupportsStorageTextures && !caps.SupportsTextureReadback && !caps.SupportsAdvancedDeferredPasses,
            "default RHICapabilities flags must all be false");

        Expect(!stub.SupportsVSync(true), "base RHI::SupportsVSync must default to false");
        Expect(stub.SetVSync(true) == EResult::NotImplemented, "base RHI::SetVSync must return NotImplemented");
        Expect(!stub.SupportsDynamicVertexBuffers(), "base RHI::SupportsDynamicVertexBuffers must default to false");

        RHITextureDesc dummyTexDesc{};
        Expect(stub.UploadTextureData(nullptr, dummyTexDesc) == EResult::NotImplemented,
            "base RHI::UploadTextureData must return NotImplemented");
        Expect(stub.BindDepthSlice(nullptr, 0u) == EResult::NotImplemented,
            "base RHI::BindDepthSlice must return NotImplemented");
        Expect(stub.BindMaterialSampler(nullptr, 0u) == EResult::NotImplemented,
            "base RHI::BindMaterialSampler must return NotImplemented");
        Expect(stub.BindComputeStorageBuffer(nullptr, 0u) == EResult::NotImplemented,
            "base RHI::BindComputeStorageBuffer must return NotImplemented");
        Expect(stub.BindComputeStorageTexture(nullptr, 0u, 0u) == EResult::NotImplemented,
            "base RHI::BindComputeStorageTexture must return NotImplemented");
        Expect(stub.BindDynamicVertexBuffer(0u, nullptr, 0u, 0u) == EResult::NotImplemented,
            "base RHI::BindDynamicVertexBuffer must return NotImplemented");
        Expect(stub.BeginRenderPass(nullptr) == EResult::NotImplemented,
            "base RHI::BeginRenderPass must return NotImplemented");
        Expect(stub.EndRenderPass() == EResult::NotImplemented,
            "base RHI::EndRenderPass must return NotImplemented");
        Expect(stub.ClearDepthSlice(nullptr, 0u, 1.0f, 0u) == EResult::NotImplemented,
            "base RHI::ClearDepthSlice must return NotImplemented");
        Expect(stub.DrawIndexedInstancedIndirect(nullptr, 0u, 1u) == EResult::NotImplemented,
            "base RHI::DrawIndexedInstancedIndirect must return NotImplemented");
        Expect(stub.BlitTexture(nullptr, nullptr) == EResult::NotImplemented,
            "base RHI::BlitTexture must return NotImplemented");
        Expect(stub.CopyTexture(nullptr, nullptr) == EResult::NotImplemented,
            "base RHI::CopyTexture must return NotImplemented");

        vec4 pixel(0.0f);
        Expect(stub.ReadTexturePixel(nullptr, 0u, 0u, pixel) == EResult::NotImplemented,
            "base RHI::ReadTexturePixel must return NotImplemented");
        Expect(stub.ReadTexturePixels(nullptr, nullptr, 0u) == EResult::NotImplemented,
            "base RHI::ReadTexturePixels must return NotImplemented");
        Expect(stub.ResourceBarriers(nullptr, 0u) == EResult::NotImplemented,
            "base RHI::ResourceBarriers must return NotImplemented");
        Expect(stub.Dispatch(1u, 1u, 1u) == EResult::NotImplemented,
            "base RHI::Dispatch must return NotImplemented");
        Expect(stub.ResourceBarrierUAV(static_cast<RHIBuffer*>(nullptr)) == EResult::NotImplemented,
            "base RHI::ResourceBarrierUAV(buffer) must return NotImplemented");
        Expect(stub.ResourceBarrierUAV(static_cast<RHITexture*>(nullptr)) == EResult::NotImplemented,
            "base RHI::ResourceBarrierUAV(texture) must return NotImplemented");
        Expect(stub.TransitionStorageBufferToShaderRead(nullptr) == EResult::NotImplemented,
            "base RHI::TransitionStorageBufferToShaderRead must return NotImplemented");
        Expect(stub.TransitionBufferToIndirectArgument(nullptr) == EResult::NotImplemented,
            "base RHI::TransitionBufferToIndirectArgument must return NotImplemented");
        Expect(stub.CopyBufferToReadback(nullptr, nullptr, 0u) == EResult::NotImplemented,
            "base RHI::CopyBufferToReadback must return NotImplemented");
        Expect(stub.GetBindlessIndex(static_cast<RHITexture*>(nullptr)) == RHI::INVALID_BINDLESS_INDEX,
            "base RHI::GetBindlessIndex(texture) must return INVALID_BINDLESS_INDEX");
        Expect(stub.GetBindlessIndex(static_cast<RHIBuffer*>(nullptr)) == RHI::INVALID_BINDLESS_INDEX,
            "base RHI::GetBindlessIndex(buffer) must return INVALID_BINDLESS_INDEX");
        RHIRaytracingGeometryDesc dummyBlas{};
        Expect(stub.CreateBottomLevelAS(dummyBlas) == nullptr,
            "base RHI::CreateBottomLevelAS must return nullptr");
        RHIAccelerationStructure* tlas = nullptr;
        Expect(stub.BuildTopLevelAS(tlas, nullptr, 0u) == EResult::NotImplemented,
            "base RHI::BuildTopLevelAS must return NotImplemented");
        Expect(stub.BindAccelerationStructure(nullptr, 0u) == EResult::NotImplemented,
            "base RHI::BindAccelerationStructure must return NotImplemented");

        // RHI 이름 파서 및 백엔드별 셰이더 경로 선택 공용 헬퍼 계약 검증
        ERHIType parsed = ERHIType::Unknown;
        Expect(ParseRHIType("dx12", parsed) && parsed == ERHIType::DirectX12, "ParseRHIType(dx12)");
        Expect(ParseRHIType("VULKAN", parsed) && parsed == ERHIType::Vulkan, "ParseRHIType(VULKAN)");
        Expect(ParseRHIType("sdlgpu", parsed) && parsed == ERHIType::SDLGPU, "ParseRHIType(sdlgpu)");
        Expect(!ParseRHIType("opengl", parsed), "ParseRHIType must reject unknown backend");

        ShaderDesc sdesc{};
        const std::filesystem::path fakeBin = L"Engine/Shader/bin";
        PopulateShaderDescBinaryPaths(sdesc, fakeBin, L"spritePS.cso", ERHIType::DirectX12);
        Expect(sdesc.Path == sdesc.dxilPath && sdesc.dxilPath.ends_with(L"spritePS.cso"), "DX12 shader path must select .cso");
        PopulateShaderDescBinaryPaths(sdesc, fakeBin, L"spritePS.cso", ERHIType::Vulkan);
        Expect(sdesc.Path == sdesc.spirvPath && sdesc.spirvPath.ends_with(L"spritePS.spv"), "Vulkan shader path must select .spv");
        PopulateShaderDescBinaryPaths(sdesc, fakeBin, L"spritePS.cso", ERHIType::WebGPU);
        Expect(sdesc.Path == sdesc.wgslPath && sdesc.wgslPath.ends_with(L"spritePS.wgsl"), "WebGPU shader path must select .wgsl");

        // RTCS 셰이더 백엔드 지원 계약: DX12/Vulkan 지원, SDLGPU/WebGPU 차단
        Expect(ShaderCompiler::IsRaytracingShader("raytracedShadowMaskRTCS.hlsl"), "IsRaytracingShader must match *RTCS.hlsl");
        Expect(ShaderCompiler::SupportsShaderForRHI("raytracedShadowMaskRTCS.hlsl", ERHIType::DirectX12), "RTCS must be supported on DX12");
        Expect(ShaderCompiler::SupportsShaderForRHI("raytracedShadowMaskRTCS.hlsl", ERHIType::Vulkan), "RTCS must be supported on Vulkan");
        Expect(!ShaderCompiler::SupportsShaderForRHI("raytracedShadowMaskRTCS.hlsl", ERHIType::SDLGPU), "RTCS must be rejected on SDLGPU");
        Expect(!ShaderCompiler::SupportsShaderForRHI("raytracedShadowMaskRTCS.hlsl", ERHIType::WebGPU), "RTCS must be rejected on WebGPU");
    }

    struct ScopedTempDir
    {
        std::filesystem::path Path;
        explicit ScopedTempDir(const char* name)
        {
            std::error_code ec;
            Path = std::filesystem::temp_directory_path(ec) / name;
            std::filesystem::create_directories(Path, ec);
        }
        ~ScopedTempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(Path, ec);
        }
    };

    bool WriteTextFile(const std::filesystem::path& path, const char* content)
    {
        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open())
            return false;
        ofs.write(content, static_cast<std::streamsize>(std::strlen(content)));
        return ofs.good();
    }

    bool IsDxcMissingError(const std::string& errorMessage)
    {
        return errorMessage.find("Failed to launch DXC") != std::string::npos ||
            errorMessage.find("is not recognized as an internal or external command") != std::string::npos ||
            errorMessage.find("내부 또는 외부 명령") != std::string::npos;
    }

    RHIShader* CompileInlineShader(
        RHI* rhi,
        const std::filesystem::path& tempDir,
        const char* fileName,
        const char* hlslSource,
        EShaderType shaderType,
        ERHIType rhiType,
        bool& outCompilerMissing)
    {
        // ShaderCompiler::Compile writes to hlslPath.parent_path().parent_path()/bin/{dxil|spirv}.
        // Keeping HLSL under tempDir/hlsl ensures generated binaries are also cleaned up by ScopedTempDir.
        std::error_code ec;
        const auto hlslDir = tempDir / "hlsl";
        std::filesystem::create_directories(hlslDir, ec);
        const auto hlslPath = hlslDir / fileName;
        if (!WriteTextFile(hlslPath, hlslSource))
            return nullptr;

        const ShaderCompileResult compiled = ShaderCompiler::Compile(hlslPath, shaderType, rhiType, "main", true);
        if (!compiled.Success || compiled.Bytecode.empty())
        {
            if (ShaderCompiler::FindDxcPath().empty() || IsDxcMissingError(compiled.ErrorMessage))
                outCompilerMissing = true;
            std::fprintf(stderr, "RHIConformanceCheck: shader compile failed (%s): %s\n",
                fileName, compiled.ErrorMessage.c_str());
            return nullptr;
        }

        RHIShaderDesc desc{};
        desc.shaderType = shaderType;
        desc.entryPoint = "main";
        desc.shaderBytecode = compiled.Bytecode;
        return rhi->CreateShader(desc);
    }

#if defined(_WIN32)
    struct HiddenWin32Window
    {
        HWND Handle = nullptr;
        HINSTANCE Instance = nullptr;
        static constexpr wchar_t kClassName[] = L"BamEngine_RHIConformanceHiddenWnd";

        bool Create(uint32 width, uint32 height)
        {
            Instance = GetModuleHandleW(nullptr);
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(WNDCLASSEXW);
            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = Instance;
            wc.lpszClassName = kClassName;
            RegisterClassExW(&wc);

            Handle = CreateWindowExW(
                0, kClassName, L"RHIConformanceCheck",
                WS_POPUP, 0, 0,
                static_cast<int>(width), static_cast<int>(height),
                nullptr, nullptr, Instance, nullptr);
            return Handle != nullptr;
        }

        ~HiddenWin32Window()
        {
            if (Handle)
                DestroyWindow(Handle);
            if (Instance)
                UnregisterClassW(kClassName, Instance);
        }
    };
#endif

    int RunBackendConformance(ERHIType rhiType)
    {
#if !defined(_WIN32)
        (void)rhiType;
        std::printf("RHIConformanceCheck skipped: hidden Win32/DX12 harness is Windows-only.\n");
        return kSkipExitCode;
#else
        if (rhiType != ERHIType::DirectX12 && rhiType != ERHIType::Vulkan)
        {
            std::printf("RHIConformanceCheck skipped: requested RHI backend is not yet enabled on this host.\n");
            return kSkipExitCode;
        }

        HiddenWin32Window hiddenWnd;
        if (!hiddenWnd.Create(64u, 64u))
        {
            std::printf("RHIConformanceCheck skipped: could not create hidden Win32 window.\n");
            return kSkipExitCode;
        }

        RHIDesc rhiDesc{};
        rhiDesc.windowHandle = hiddenWnd.Handle;
        rhiDesc.width = 64u;
        rhiDesc.height = 64u;
        rhiDesc.isVSync = false;

        RendererDesc rendererDesc{};
        rendererDesc.rhiType = rhiType;
        rendererDesc.rhiDesc = &rhiDesc;

        if (!Renderer::Create(&rendererDesc) || !Renderer::Get().GetRHI())
        {
            std::printf("RHIConformanceCheck skipped: GPU device initialization failed.\n");
            if (Renderer::IsCreated())
                Renderer::Destroy();
            return kSkipExitCode;
        }

        RHI* rhi = Renderer::Get().GetRHI();
        const RHICapabilities& caps = rhi->GetCapabilities();
        Expect(caps.SupportsCompute, "RHI capabilities must report SupportsCompute");
        Expect(caps.SupportsInstancing, "RHI capabilities must report SupportsInstancing");
        Expect(caps.SupportsDynamicVertexBuffers, "RHI capabilities must report SupportsDynamicVertexBuffers");
        Expect(caps.SupportsStorageTextures, "RHI capabilities must report SupportsStorageTextures");
        Expect(caps.SupportsTextureReadback, "RHI capabilities must report SupportsTextureReadback");
        Expect(!caps.AdapterName.empty(), "RHI capabilities must populate AdapterName");
        if (rhiType == ERHIType::DirectX12)
        {
            Expect(caps.SupportsAdvancedDeferredPasses, "DX12 capabilities must report SupportsAdvancedDeferredPasses");
        }

        // 1. 오프스크린 RGBA32F 렌더 타깃 및 RenderPass 생성
        // DirectX12RHI는 BeginRenderPass/EndRenderPass에서 리소스 상태 전환(COMMON/SRV <-> RENDER_TARGET)과
        // ApplyShaderResources()가 요구하는 m_CurrentRenderPass 바인딩을 일관되게 관리한다.
        if (!RenderTargetManager::IsCreated())
            RenderTargetManager::Create();

        const wstring rtName = L"ConformanceOffscreenRT";
        RenderTargetDesc rtTargetDesc{};
        rtTargetDesc.name = rtName;
        rtTargetDesc.fixedSize = true;
        rtTargetDesc.textureDesc.width = 64u;
        rtTargetDesc.textureDesc.height = 64u;
        rtTargetDesc.textureDesc.mipLevels = 1u;
        rtTargetDesc.textureDesc.format = ETextureFormat::R32G32B32A32_FLOAT;
        rtTargetDesc.textureDesc.dimension = ETextureDimension::Texture2D;
        rtTargetDesc.textureDesc.usage = ETextureUsage::RenderTarget | ETextureUsage::Sampler;
        RenderTarget* offscreenRt = RenderTargetManager::Get().CreateRenderTarget(&rtTargetDesc);
        RHITexture* rt = offscreenRt ? offscreenRt->GetTexture() : nullptr;
        Expect(rt != nullptr, "offscreen RGBA32F render target creation must succeed");

        RenderPassDesc passDesc{};
        passDesc.ID = 1u;
        passDesc.name = L"ConformanceOffscreenPass";
        passDesc.renderTargetNames.push_back(rtName);
        passDesc.loadOperation = ERenderPassLoadOperation::RPLO_Clear;
        passDesc.storeOperation = ERenderPassStoreOperation::RPSO_Store;
        passDesc.passType = ERenderPassType::Forward;
        RenderPass* pass = RenderPass::Create(&passDesc);
        Expect(pass != nullptr, "offscreen RenderPass creation must succeed");

        if (rt && pass)
        {
            // 2. 오프스크린 Clear 단언
            const vec4 clearColor(0.2f, 0.4f, 0.8f, 1.0f);
            pass->SetOverrideClearColor(clearColor);
            bool clearOk =
                IsSuccess(rhi->BeginFrame()) &&
                IsSuccess(rhi->BeginRenderPass(pass)) &&
                IsSuccess(rhi->SetViewport(0, 0, 64u, 64u)) &&
                IsSuccess(rhi->SetScissorRect(0u, 0u, 64u, 64u)) &&
                IsSuccess(rhi->EndRenderPass()) &&
                IsSuccess(rhi->EndFrame());
            Expect(clearOk, "offscreen RT clear frame must succeed");

            vec4 clearPx(0.0f);
            Expect(IsSuccess(rhi->ReadTexturePixel(rt, 32u, 32u, clearPx)), "ReadTexturePixel after clear must succeed");
            ExpectColor(clearPx, clearColor, "cleared pixel color must match (0.2, 0.4, 0.8, 1.0)");

            // 3. 셰이더 컴파일 (삼각형 Draw + 2개 인스턴스 DrawInstanced)
            const char* tempDirName = (rhiType == ERHIType::Vulkan)
                ? "BamEngine_RHIConformanceCheck_Vulkan"
                : "BamEngine_RHIConformanceCheck_DX12";
            ScopedTempDir tempDir(tempDirName);
            bool compilerMissing = false;

            const char* triVsSrc = R"HLSL(
struct VSIn { float3 pos : POSITION; };
struct VSOut { float4 pos : SV_POSITION; };
VSOut main(VSIn input)
{
    VSOut o;
    o.pos = float4(input.pos, 1.0f);
    return o;
}
)HLSL";
            const char* triPsSrc = R"HLSL(
float4 main(float4 pos : SV_POSITION) : SV_TARGET
{
    return float4(1.0f, 0.0f, 0.0f, 1.0f);
}
)HLSL";

            const char* instVsSrc = R"HLSL(
struct VSOut
{
    float4 pos : SV_POSITION;
    float4 col : COLOR0;
};
VSOut main(uint vid : SV_VertexID, uint iid : SV_InstanceID)
{
    static const float2 kTri[3] = {
        float2(-0.35f,  0.80f),
        float2( 0.35f,  0.80f),
        float2( 0.00f, -0.80f)
    };
    float xOffset = (iid == 0u) ? -0.50f : 0.50f;
    float2 p = kTri[vid % 3u] + float2(xOffset, 0.0f);
    VSOut o;
    o.pos = float4(p, 0.0f, 1.0f);
    o.col = (iid == 0u) ? float4(0.0f, 1.0f, 0.0f, 1.0f) : float4(1.0f, 1.0f, 0.0f, 1.0f);
    return o;
}
)HLSL";
            const char* instPsSrc = R"HLSL(
struct PSIn
{
    float4 pos : SV_POSITION;
    float4 col : COLOR0;
};
float4 main(PSIn input) : SV_TARGET
{
    return input.col;
}
)HLSL";

            RHIShader* triVs = CompileInlineShader(rhi, tempDir.Path, "conformanceTriVS.hlsl", triVsSrc, EShaderType::Vertex, rhiType, compilerMissing);
            RHIShader* triPs = CompileInlineShader(rhi, tempDir.Path, "conformanceTriPS.hlsl", triPsSrc, EShaderType::Fragment, rhiType, compilerMissing);
            RHIShader* instVs = CompileInlineShader(rhi, tempDir.Path, "conformanceInstVS.hlsl", instVsSrc, EShaderType::Vertex, rhiType, compilerMissing);
            RHIShader* instPs = CompileInlineShader(rhi, tempDir.Path, "conformanceInstPS.hlsl", instPsSrc, EShaderType::Fragment, rhiType, compilerMissing);

            if (compilerMissing)
            {
                Safe_Release(instPs);
                Safe_Release(instVs);
                Safe_Release(triPs);
                Safe_Release(triVs);
                Safe_Release(pass);
                if (RenderTargetManager::IsCreated())
                    RenderTargetManager::Destroy();
                Renderer::Destroy();
                std::printf("RHIConformanceCheck skipped: dxc.exe shader compiler not found.\n");
                return kSkipExitCode;
            }

            Expect(triVs && triPs && instVs && instPs, "conformance shaders must compile and create successfully");

            // 4. VertexBuffer + 삼각형 Draw(3) 픽셀 단언
            RHIPipeline* triPipe = nullptr;
            RHIBuffer* triVb = nullptr;
            if (triVs && triPs)
            {
                RHIPipelineDesc pd{};
                pd.pipelineType = EPipelineType::Graphics;
                pd.vertexShader = triVs;
                pd.pixelShader = triPs;
                pd.colorAttachmentCount = 1u;
                pd.colorAttachmentFormats[0] = ETextureFormat::R32G32B32A32_FLOAT;
                pd.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
                pd.depthStencilState.depthTestEnable = false;
                pd.depthStencilState.depthWriteEnable = false;
                pd.cullMode = ECullMode::None;
                pd.topology = ETopology::TriangleList;
                pd.inputLayouts.push_back(VertexPosition::Layout);
                triPipe = rhi->CreatePipeline(pd);
                Expect(triPipe != nullptr, "triangle graphics pipeline creation must succeed");

                VertexPosition verts[3] = {
                    VertexPosition(vec3(0.0f, 0.75f, 0.0f)),
                    VertexPosition(vec3(0.75f, -0.75f, 0.0f)),
                    VertexPosition(vec3(-0.75f, -0.75f, 0.0f))
                };
                triVb = rhi->CreateVertexBuffer(verts, static_cast<uint32>(sizeof(verts)), static_cast<uint32>(sizeof(VertexPosition)));
                Expect(triVb != nullptr, "triangle vertex buffer creation must succeed");

                if (triPipe && triVb)
                {
                    pass->SetOverrideClearColor(vec4(0.0f, 0.0f, 1.0f, 1.0f));
                    RHIBuffer* vbs[1] = { triVb };
                    bool drawOk =
                        IsSuccess(rhi->BeginFrame()) &&
                        IsSuccess(rhi->BeginRenderPass(pass)) &&
                        IsSuccess(rhi->SetViewport(0, 0, 64u, 64u)) &&
                        IsSuccess(rhi->SetScissorRect(0u, 0u, 64u, 64u)) &&
                        IsSuccess(rhi->BindPipeline(triPipe)) &&
                        IsSuccess(rhi->BindVertexBuffers(0u, vbs, 1u)) &&
                        IsSuccess(rhi->Draw(3u)) &&
                        IsSuccess(rhi->EndRenderPass()) &&
                        IsSuccess(rhi->EndFrame());
                    Expect(drawOk, "triangle draw frame must succeed");

                    vec4 centerPx(0.0f);
                    vec4 cornerPx(0.0f);
                    Expect(IsSuccess(rhi->ReadTexturePixel(rt, 32u, 32u, centerPx)), "ReadTexturePixel(center) must succeed");
                    Expect(IsSuccess(rhi->ReadTexturePixel(rt, 2u, 2u, cornerPx)), "ReadTexturePixel(corner) must succeed");
                    ExpectColor(centerPx, vec4(1.0f, 0.0f, 0.0f, 1.0f), "triangle center pixel must be red (1, 0, 0, 1)");
                    ExpectColor(cornerPx, vec4(0.0f, 0.0f, 1.0f, 1.0f), "triangle corner pixel must remain blue (0, 0, 1, 1)");
                }
            }

            // 5. 인스턴스 2개 DrawInstanced(3, 2) 픽셀 단언
            RHIPipeline* instPipe = nullptr;
            if (instVs && instPs)
            {
                RHIPipelineDesc pd{};
                pd.pipelineType = EPipelineType::Graphics;
                pd.vertexShader = instVs;
                pd.pixelShader = instPs;
                pd.colorAttachmentCount = 1u;
                pd.colorAttachmentFormats[0] = ETextureFormat::R32G32B32A32_FLOAT;
                pd.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
                pd.depthStencilState.depthTestEnable = false;
                pd.depthStencilState.depthWriteEnable = false;
                pd.cullMode = ECullMode::None;
                pd.topology = ETopology::TriangleList;
                instPipe = rhi->CreatePipeline(pd);
                Expect(instPipe != nullptr, "instanced graphics pipeline creation must succeed");

                if (instPipe)
                {
                    pass->SetOverrideClearColor(vec4(0.0f, 0.0f, 0.0f, 1.0f));
                    bool instOk =
                        IsSuccess(rhi->BeginFrame()) &&
                        IsSuccess(rhi->BeginRenderPass(pass)) &&
                        IsSuccess(rhi->SetViewport(0, 0, 64u, 64u)) &&
                        IsSuccess(rhi->SetScissorRect(0u, 0u, 64u, 64u)) &&
                        IsSuccess(rhi->BindPipeline(instPipe)) &&
                        IsSuccess(rhi->DrawInstanced(3u, 2u, 0u, 0u)) &&
                        IsSuccess(rhi->EndRenderPass()) &&
                        IsSuccess(rhi->EndFrame());
                    Expect(instOk, "instanced draw(3, 2) frame must succeed");

                    vec4 leftPx(0.0f);
                    vec4 rightPx(0.0f);
                    vec4 midPx(0.0f);
                    Expect(IsSuccess(rhi->ReadTexturePixel(rt, 16u, 24u, leftPx)), "ReadTexturePixel(left instance) must succeed");
                    Expect(IsSuccess(rhi->ReadTexturePixel(rt, 48u, 24u, rightPx)), "ReadTexturePixel(right instance) must succeed");
                    Expect(IsSuccess(rhi->ReadTexturePixel(rt, 32u, 24u, midPx)), "ReadTexturePixel(middle gap) must succeed");
                    ExpectColor(leftPx, vec4(0.0f, 1.0f, 0.0f, 1.0f), "instance 0 pixel must be green (0, 1, 0, 1)");
                    ExpectColor(rightPx, vec4(1.0f, 1.0f, 0.0f, 1.0f), "instance 1 pixel must be yellow (1, 1, 0, 1)");
                    ExpectColor(midPx, vec4(0.0f, 0.0f, 0.0f, 1.0f), "gap between instances must remain black (0, 0, 0, 1)");
                }
            }

            // 6. 동적 정점 버퍼 + CBV(space0/space2) + 텍스처/샘플러(space1) 픽셀 단언
            const char* dynVsSrc = R"HLSL(
cbuffer GlobalTint : register(b0, space0) { float4 gGlobalTint; };
cbuffer ObjectTint : register(b0, space2) { float4 gObjectTint; };
struct VSIn { float3 pos : POSITION; };
struct VSOut
{
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};
VSOut main(VSIn input)
{
    VSOut o;
    o.pos = float4(input.pos, 1.0f);
    o.uv = float2(0.5f, 0.5f);
    o.col = gGlobalTint * gObjectTint;
    return o;
}
)HLSL";
            const char* dynPsSrc = R"HLSL(
Texture2D uTex : register(t0, space1);
SamplerState uSamp : register(s0, space1);
struct PSIn
{
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};
float4 main(PSIn input) : SV_TARGET
{
    return uTex.Sample(uSamp, input.uv) * input.col;
}
)HLSL";

            RHIShader* dynVs = CompileInlineShader(rhi, tempDir.Path, "conformanceDynVS.hlsl", dynVsSrc, EShaderType::Vertex, rhiType, compilerMissing);
            RHIShader* dynPs = CompileInlineShader(rhi, tempDir.Path, "conformanceDynPS.hlsl", dynPsSrc, EShaderType::Fragment, rhiType, compilerMissing);
            Expect(dynVs && dynPs, "dynamic VB / descriptor shaders must compile and create successfully");

            RHIPipeline* dynPipe = nullptr;
            RHITexture* sampleTex = nullptr;
            RHISampler* sampleSampler = nullptr;
            if (dynVs && dynPs)
            {
                RHIPipelineDesc pd{};
                pd.pipelineType = EPipelineType::Graphics;
                pd.vertexShader = dynVs;
                pd.pixelShader = dynPs;
                pd.colorAttachmentCount = 1u;
                pd.colorAttachmentFormats[0] = ETextureFormat::R32G32B32A32_FLOAT;
                pd.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
                pd.depthStencilState.depthTestEnable = false;
                pd.depthStencilState.depthWriteEnable = false;
                pd.cullMode = ECullMode::None;
                pd.topology = ETopology::TriangleList;
                pd.inputLayouts.push_back(VertexPosition::Layout);
                dynPipe = rhi->CreatePipeline(pd);
                Expect(dynPipe != nullptr, "dynamic VB textured pipeline creation must succeed");

                uint8 texPixels[16] = {
                    204u, 102u, 255u, 255u,  204u, 102u, 255u, 255u,
                    204u, 102u, 255u, 255u,  204u, 102u, 255u, 255u
                };
                RHITextureDesc sampleDesc{};
                sampleDesc.width = 2u;
                sampleDesc.height = 2u;
                sampleDesc.mipLevels = 1u;
                sampleDesc.format = ETextureFormat::R8G8B8A8_UNORM;
                sampleDesc.dimension = ETextureDimension::Texture2D;
                sampleDesc.usage = ETextureUsage::Sampler;
                sampleDesc.data = texPixels;
                sampleDesc.dataSize = static_cast<uint32>(sizeof(texPixels));
                sampleTex = rhi->CreateTexture(sampleDesc);
                Expect(sampleTex != nullptr, "2x2 RGBA8 uploaded texture creation must succeed");

                SamplerDesc samplerDesc{};
                samplerDesc.MinFilter = ESamplerFilter::Point;
                samplerDesc.MagFilter = ESamplerFilter::Point;
                samplerDesc.MipFilter = ESamplerFilter::Point;
                sampleSampler = rhi->CreateSampler(samplerDesc);
                Expect(sampleSampler != nullptr, "point sampler creation must succeed");

                if (dynPipe && sampleTex && sampleSampler)
                {
                    const vec4 globalTint(0.5f, 1.0f, 0.5f, 1.0f);
                    const vec4 objectTint(1.0f, 0.5f, 0.5f, 1.0f);
                    VertexPosition dynVerts[3] = {
                        VertexPosition(vec3(0.0f, 0.80f, 0.0f)),
                        VertexPosition(vec3(0.80f, -0.80f, 0.0f)),
                        VertexPosition(vec3(-0.80f, -0.80f, 0.0f))
                    };
                    pass->SetOverrideClearColor(vec4(0.0f, 0.0f, 0.0f, 1.0f));
                    bool dynOk =
                        IsSuccess(rhi->BeginFrame()) &&
                        IsSuccess(rhi->BeginRenderPass(pass)) &&
                        IsSuccess(rhi->SetViewport(0, 0, 64u, 64u)) &&
                        IsSuccess(rhi->SetScissorRect(0u, 0u, 64u, 64u)) &&
                        IsSuccess(rhi->BindPipeline(dynPipe)) &&
                        IsSuccess(rhi->BindConstantBuffer(&globalTint, static_cast<uint32>(sizeof(globalTint)), 0u)) &&
                        IsSuccess(rhi->BindConstantBuffer(&objectTint, static_cast<uint32>(sizeof(objectTint)), 1u)) &&
                        IsSuccess(rhi->BindTextureSampler(sampleTex, sampleSampler, 0u)) &&
                        IsSuccess(rhi->BindDynamicVertexBuffer(0u, dynVerts, 3u, static_cast<uint32>(sizeof(VertexPosition)))) &&
                        IsSuccess(rhi->Draw(3u)) &&
                        IsSuccess(rhi->EndRenderPass()) &&
                        IsSuccess(rhi->EndFrame());
                    Expect(dynOk, "dynamic VB + CBV(space0/space2) + texture(space1) frame must succeed");

                    vec4 centerPx(0.0f);
                    Expect(IsSuccess(rhi->ReadTexturePixel(rt, 32u, 32u, centerPx)), "ReadTexturePixel(dynamic textured center) must succeed");
                    ExpectColor(centerPx, vec4(0.4f, 0.2f, 0.25f, 1.0f),
                        "dynamic VB textured pixel must match tex(0.8,0.4,1.0)*global(0.5,1,0.5)*obj(1,0.5,0.5)");
                }
            }

            // 7. IndexBuffer + BindInstanceBuffer(t0, space2) + DrawIndexedInstanced 픽셀 단언
            const char* instBufVsSrc = R"HLSL(
struct ConformanceInstance
{
    float4 offsetScale;
    float4 color;
};
StructuredBuffer<ConformanceInstance> g_Instances : register(t0, space2);
struct VSIn { float3 pos : POSITION; };
struct VSOut
{
    float4 pos : SV_POSITION;
    float4 col : COLOR0;
};
VSOut main(VSIn input, uint iid : SV_InstanceID)
{
    ConformanceInstance inst = g_Instances[iid];
    VSOut o;
    o.pos = float4(input.pos.xy * inst.offsetScale.zw + inst.offsetScale.xy, 0.0f, 1.0f);
    o.col = inst.color;
    return o;
}
)HLSL";
            RHIShader* instBufVs = CompileInlineShader(rhi, tempDir.Path, "conformanceInstBufVS.hlsl", instBufVsSrc, EShaderType::Vertex, rhiType, compilerMissing);
            Expect(instBufVs != nullptr, "instance buffer vertex shader must compile and create successfully");

            RHIPipeline* instBufPipe = nullptr;
            RHIBuffer* quadVb = nullptr;
            RHIBuffer* quadIb = nullptr;
            if (instBufVs && instPs)
            {
                RHIPipelineDesc pd{};
                pd.pipelineType = EPipelineType::Graphics;
                pd.vertexShader = instBufVs;
                pd.pixelShader = instPs;
                pd.colorAttachmentCount = 1u;
                pd.colorAttachmentFormats[0] = ETextureFormat::R32G32B32A32_FLOAT;
                pd.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
                pd.depthStencilState.depthTestEnable = false;
                pd.depthStencilState.depthWriteEnable = false;
                pd.cullMode = ECullMode::None;
                pd.topology = ETopology::TriangleList;
                pd.inputLayouts.push_back(VertexPosition::Layout);
                instBufPipe = rhi->CreatePipeline(pd);
                Expect(instBufPipe != nullptr, "instance buffer indexed graphics pipeline creation must succeed");

                VertexPosition quadVerts[4] = {
                    VertexPosition(vec3(-0.30f,  0.50f, 0.0f)),
                    VertexPosition(vec3( 0.30f,  0.50f, 0.0f)),
                    VertexPosition(vec3( 0.30f, -0.50f, 0.0f)),
                    VertexPosition(vec3(-0.30f, -0.50f, 0.0f))
                };
                uint32 quadIndices[6] = { 0u, 1u, 2u, 0u, 2u, 3u };
                quadVb = rhi->CreateVertexBuffer(quadVerts, static_cast<uint32>(sizeof(quadVerts)), static_cast<uint32>(sizeof(VertexPosition)));
                quadIb = rhi->CreateIndexBuffer(quadIndices, static_cast<uint32>(sizeof(quadIndices)), static_cast<uint32>(sizeof(uint32)));
                Expect(quadVb && quadIb, "quad vertex and index buffer creation must succeed");

                if (instBufPipe && quadVb && quadIb)
                {
                    struct ConformanceInstanceCpu { vec4 offsetScale; vec4 color; };
                    ConformanceInstanceCpu instances[2] = {
                        { vec4(-0.50f, 0.0f, 1.0f, 1.0f), vec4(0.0f, 1.0f, 1.0f, 1.0f) },
                        { vec4( 0.50f, 0.0f, 1.0f, 1.0f), vec4(1.0f, 0.0f, 1.0f, 1.0f) }
                    };
                    RHIBuffer* vbs[1] = { quadVb };
                    pass->SetOverrideClearColor(vec4(0.0f, 0.0f, 0.0f, 1.0f));
                    bool instBufOk =
                        IsSuccess(rhi->BeginFrame()) &&
                        IsSuccess(rhi->BeginRenderPass(pass)) &&
                        IsSuccess(rhi->SetViewport(0, 0, 64u, 64u)) &&
                        IsSuccess(rhi->SetScissorRect(0u, 0u, 64u, 64u)) &&
                        IsSuccess(rhi->BindPipeline(instBufPipe)) &&
                        IsSuccess(rhi->BindVertexBuffers(0u, vbs, 1u)) &&
                        IsSuccess(rhi->BindIndexBuffer(quadIb)) &&
                        IsSuccess(rhi->BindInstanceBuffer(instances, 2u, static_cast<uint32>(sizeof(ConformanceInstanceCpu)))) &&
                        IsSuccess(rhi->DrawIndexedInstanced(6u, 2u, 0u, 0, 0u)) &&
                        IsSuccess(rhi->EndRenderPass()) &&
                        IsSuccess(rhi->EndFrame());
                    Expect(instBufOk, "BindInstanceBuffer + DrawIndexedInstanced frame must succeed");

                    vec4 leftPx(0.0f);
                    vec4 rightPx(0.0f);
                    vec4 midPx(0.0f);
                    Expect(IsSuccess(rhi->ReadTexturePixel(rt, 16u, 32u, leftPx)), "ReadTexturePixel(instBuf left) must succeed");
                    Expect(IsSuccess(rhi->ReadTexturePixel(rt, 48u, 32u, rightPx)), "ReadTexturePixel(instBuf right) must succeed");
                    Expect(IsSuccess(rhi->ReadTexturePixel(rt, 32u, 32u, midPx)), "ReadTexturePixel(instBuf mid gap) must succeed");
                    ExpectColor(leftPx, vec4(0.0f, 1.0f, 1.0f, 1.0f), "instanced quad 0 pixel must be cyan (0, 1, 1, 1)");
                    ExpectColor(rightPx, vec4(1.0f, 0.0f, 1.0f, 1.0f), "instanced quad 1 pixel must be magenta (1, 0, 1, 1)");
                    ExpectColor(midPx, vec4(0.0f, 0.0f, 0.0f, 1.0f), "gap between instanced quads must remain black (0, 0, 0, 1)");
                }
            }

            // 8. Compute Storage Buffer(u0, space3) + TransitionStorageBufferToCopySource + CopyBufferToReadback 단언
            const char* computeBufCsSrc = R"HLSL(
cbuffer ComputeParams : register(b0, space3) { uint4 gScale; };
RWStructuredBuffer<uint> gOutBuf : register(u0, space3);
[numthreads(4, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    gOutBuf[tid.x] = (tid.x + 1u) * 10u * gScale.x;
}
)HLSL";
            RHIShader* computeBufCs = CompileInlineShader(rhi, tempDir.Path, "conformanceBufCS.hlsl", computeBufCsSrc, EShaderType::Compute, rhiType, compilerMissing);
            Expect(computeBufCs != nullptr, "compute buffer shader must compile and create successfully");

            RHIPipeline* computeBufPipe = nullptr;
            RHIBuffer* storageBuf = nullptr;
            RHIBuffer* readbackBuf = nullptr;
            if (computeBufCs)
            {
                RHIPipelineDesc cpd{};
                cpd.pipelineType = EPipelineType::Compute;
                cpd.computeShader = computeBufCs;
                computeBufPipe = rhi->CreatePipeline(cpd);
                Expect(computeBufPipe != nullptr, "compute buffer pipeline creation must succeed");

                constexpr uint32 kBufBytes = sizeof(uint32) * 4u;
                storageBuf = rhi->CreateBuffer(nullptr, kBufBytes, sizeof(uint32), ERHIBufferType::Storage);
                readbackBuf = rhi->CreateBuffer(nullptr, kBufBytes, sizeof(uint32), ERHIBufferType::Readback);
                Expect(storageBuf && readbackBuf, "compute storage and readback buffer creation must succeed");

                if (computeBufPipe && storageBuf && readbackBuf)
                {
                    const uint32 scaleParams[4] = { 3u, 0u, 0u, 0u };
                    bool csBufOk =
                        IsSuccess(rhi->BeginFrame()) &&
                        IsSuccess(rhi->BindPipeline(computeBufPipe)) &&
                        IsSuccess(rhi->BindConstantBuffer(scaleParams, static_cast<uint32>(sizeof(scaleParams)), 2u)) &&
                        IsSuccess(rhi->BindComputeStorageBuffer(storageBuf, 0u)) &&
                        IsSuccess(rhi->Dispatch(1u, 1u, 1u)) &&
                        IsSuccess(rhi->TransitionStorageBufferToCopySource(storageBuf)) &&
                        IsSuccess(rhi->CopyBufferToReadback(storageBuf, readbackBuf, kBufBytes)) &&
                        IsSuccess(rhi->EndFrame());
                    Expect(csBufOk, "compute buffer dispatch + copy to readback frame must succeed");

                    // 동일 큐 동기화: ReadTexturePixel이 큐 완료를 대기하므로 readbackBuf 읽기 전 GPU 완료가 보장된다.
                    vec4 syncPx(0.0f);
                    Expect(IsSuccess(rhi->ReadTexturePixel(rt, 0u, 0u, syncPx)), "ReadTexturePixel queue sync after compute readback must succeed");

                    const auto* mapped = static_cast<const uint32*>(readbackBuf->GetMappedPointer());
                    Expect(mapped != nullptr, "readback buffer mapped pointer must be valid");
                    if (mapped)
                    {
                        const bool valuesOk = (mapped[0] == 30u && mapped[1] == 60u && mapped[2] == 90u && mapped[3] == 120u);
                        if (!valuesOk)
                        {
                            std::fprintf(stderr, "RHIConformanceCheck failed: compute buffer readback mismatch (actual=%u,%u,%u,%u expected=30,60,90,120)\n",
                                mapped[0], mapped[1], mapped[2], mapped[3]);
                            ++g_Failures;
                        }
                    }

                    // 타일 광원 목록처럼 다음 프레임에 같은 버퍼를 두 뷰가 차례로 쓴다.
                    const RHI::RHIResourceBarrier write{ nullptr, storageBuf, ERHIResourceState::UnorderedAccess };
                    const RHI::RHIResourceBarrier read{ nullptr, storageBuf, ERHIResourceState::ShaderResource };
                    if (csBufOk && IsSuccess(rhi->BeginFrame()))
                    {
                        bool ok = IsSuccess(rhi->BindPipeline(computeBufPipe));
                        for (uint32 view = 1; ok && view <= 2; ++view)
                        {
                            const uint32 params[4] = { view, 0u, 0u, 0u };
                            ok = IsSuccess(rhi->ResourceBarriers(&write, 1)) &&
                                IsSuccess(rhi->BindConstantBuffer(params, sizeof(params), 2)) &&
                                IsSuccess(rhi->BindComputeStorageBuffer(storageBuf, 0)) &&
                                IsSuccess(rhi->Dispatch(1, 1, 1)) && IsSuccess(rhi->ResourceBarriers(&read, 1));
                        }
                        ok = ok && IsSuccess(rhi->TransitionStorageBufferToCopySource(storageBuf)) &&
                            IsSuccess(rhi->CopyBufferToReadback(storageBuf, readbackBuf, kBufBytes));
                        const bool submitted = IsSuccess(rhi->EndFrame());
                        Expect(ok && submitted && IsSuccess(rhi->ReadTexturePixel(rt, 0u, 0u, syncPx)) &&
                            mapped && mapped[0] == 20u && mapped[3] == 80u, "second view must overwrite the shared storage buffer");
                    }
                    else if (csBufOk)
                        Expect(false, "second storage buffer frame must begin");
                }
            }

            // 9. Compute RWTexture2D(u2, space3) + ResourceBarrierUAV + 동일 RenderPass 내 Graphics 샘플링(t0, space3) 단언
            const char* computeTexCsSrc = R"HLSL(
cbuffer ComputeFill : register(b0, space3) { float4 gFillColor; };
RWTexture2D<float4> gOutTex : register(u2, space3);
[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    gOutTex[tid.xy] = gFillColor;
}
)HLSL";
            const char* blitVsSrc = R"HLSL(
struct VSOut
{
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};
VSOut main(uint vid : SV_VertexID)
{
    static const float2 kPos[3] = { float2(-1.0f, 1.0f), float2(3.0f, 1.0f), float2(-1.0f, -3.0f) };
    static const float2 kUv[3]  = { float2(0.0f, 0.0f),  float2(2.0f, 0.0f), float2(0.0f, 2.0f) };
    VSOut o;
    o.pos = float4(kPos[vid], 0.0f, 1.0f);
    o.uv = kUv[vid];
    return o;
}
)HLSL";
            const char* blitPsSrc = R"HLSL(
Texture2D gPassTex : register(t0, space3);
SamplerState gPassSamp : register(s0, space3);
struct PSIn
{
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};
float4 main(PSIn input) : SV_TARGET
{
    return gPassTex.Sample(gPassSamp, input.uv);
}
)HLSL";

            RHIShader* computeTexCs = CompileInlineShader(rhi, tempDir.Path, "conformanceTexCS.hlsl", computeTexCsSrc, EShaderType::Compute, rhiType, compilerMissing);
            RHIShader* blitVs = CompileInlineShader(rhi, tempDir.Path, "conformanceBlitVS.hlsl", blitVsSrc, EShaderType::Vertex, rhiType, compilerMissing);
            RHIShader* blitPs = CompileInlineShader(rhi, tempDir.Path, "conformanceBlitPS.hlsl", blitPsSrc, EShaderType::Fragment, rhiType, compilerMissing);
            Expect(computeTexCs && blitVs && blitPs, "compute storage texture and pass blit shaders must compile and create successfully");

            RHIPipeline* computeTexPipe = nullptr;
            RHIPipeline* blitPipe = nullptr;
            RHITexture* storageTex = nullptr;
            if (computeTexCs && blitVs && blitPs && sampleSampler)
            {
                RHIPipelineDesc cpd{};
                cpd.pipelineType = EPipelineType::Compute;
                cpd.computeShader = computeTexCs;
                computeTexPipe = rhi->CreatePipeline(cpd);
                Expect(computeTexPipe != nullptr, "compute storage texture pipeline creation must succeed");

                RHIPipelineDesc gpd{};
                gpd.pipelineType = EPipelineType::Graphics;
                gpd.vertexShader = blitVs;
                gpd.pixelShader = blitPs;
                gpd.colorAttachmentCount = 1u;
                gpd.colorAttachmentFormats[0] = ETextureFormat::R32G32B32A32_FLOAT;
                gpd.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
                gpd.depthStencilState.depthTestEnable = false;
                gpd.depthStencilState.depthWriteEnable = false;
                gpd.cullMode = ECullMode::None;
                gpd.topology = ETopology::TriangleList;
                blitPipe = rhi->CreatePipeline(gpd);
                Expect(blitPipe != nullptr, "pass blit graphics pipeline creation must succeed");

                RHITextureDesc stDesc{};
                stDesc.width = 64u;
                stDesc.height = 64u;
                stDesc.mipLevels = 1u;
                stDesc.format = ETextureFormat::R32G32B32A32_FLOAT;
                stDesc.dimension = ETextureDimension::Texture2D;
                stDesc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
                storageTex = rhi->CreateTexture(stDesc);
                Expect(storageTex != nullptr, "64x64 RGBA32F ComputeReadWrite storage texture creation must succeed");

                if (computeTexPipe && blitPipe && storageTex)
                {
                    const vec4 fillColor(0.25f, 0.75f, 0.50f, 1.0f);
                    pass->SetOverrideClearColor(vec4(0.0f, 0.0f, 0.0f, 1.0f));
                    bool csTexOk =
                        IsSuccess(rhi->BeginFrame()) &&
                        IsSuccess(rhi->BeginRenderPass(pass)) &&
                        IsSuccess(rhi->BindPipeline(computeTexPipe)) &&
                        IsSuccess(rhi->BindConstantBuffer(&fillColor, static_cast<uint32>(sizeof(fillColor)), 2u)) &&
                        IsSuccess(rhi->BindComputeStorageTexture(storageTex, 0u, 0u)) &&
                        IsSuccess(rhi->Dispatch(8u, 8u, 1u)) &&
                        IsSuccess(rhi->ResourceBarrierUAV(storageTex)) &&
                        IsSuccess(rhi->BindPipeline(blitPipe)) &&
                        IsSuccess(rhi->SetViewport(0, 0, 64u, 64u)) &&
                        IsSuccess(rhi->SetScissorRect(0u, 0u, 64u, 64u)) &&
                        IsSuccess(rhi->BindTextureSampler(storageTex, sampleSampler, MAX_MATERIAL_TEXTURE_SLOTS)) &&
                        IsSuccess(rhi->Draw(3u)) &&
                        IsSuccess(rhi->EndRenderPass()) &&
                        IsSuccess(rhi->EndFrame());
                    Expect(csTexOk, "mid-RenderPass compute RWTexture2D -> Graphics pass SRV sampling frame must succeed");

                    vec4 blittedPx(0.0f);
                    Expect(IsSuccess(rhi->ReadTexturePixel(rt, 32u, 32u, blittedPx)), "ReadTexturePixel(compute blitted center) must succeed");
                    ExpectColor(blittedPx, fillColor, "compute-written storage texture blitted pixel must match (0.25, 0.75, 0.50, 1.0)");
                }
            }

            // 10. 4d Bindless (space4 Texture2D[] + s0, space5 ByteAddressBuffer[]) 단언
            if (caps.SupportsBindlessResources && sampleTex && storageBuf && readbackBuf)
            {
                const char* bindlessCsSrc = R"HLSL(
Texture2D<float4> gBindlessTextures[] : register(t0, space4);
SamplerState gBindlessSampler : register(s0, space4);
ByteAddressBuffer gBindlessBuffers[] : register(t0, space5);
cbuffer BindlessParams : register(b0, space3)
{
    uint TexIndex;
    uint BufIndex;
    uint2 Pad;
};
RWStructuredBuffer<uint> gOut : register(u0, space3);
[numthreads(1, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    float4 texel = gBindlessTextures[TexIndex].SampleLevel(gBindlessSampler, float2(0.5f, 0.5f), 0.0f);
    uint2 vals = gBindlessBuffers[BufIndex].Load2(0u);
    gOut[0] = (uint)round(texel.r * 255.0f);
    gOut[1] = (uint)round(texel.g * 255.0f);
    gOut[2] = vals.x;
    gOut[3] = vals.y;
}
)HLSL";
                RHIShader* bindlessCs = CompileInlineShader(rhi, tempDir.Path, "conformanceBindlessCS.hlsl", bindlessCsSrc, EShaderType::Compute, rhiType, compilerMissing);
                Expect(bindlessCs != nullptr, "bindless compute shader must compile and create successfully");

                RHIPipeline* bindlessPipe = nullptr;
                RHIBuffer* bindlessSrcBuf = nullptr;
                if (bindlessCs)
                {
                    RHIPipelineDesc bpd{};
                    bpd.pipelineType = EPipelineType::Compute;
                    bpd.computeShader = bindlessCs;
                    bindlessPipe = rhi->CreatePipeline(bpd);
                    Expect(bindlessPipe != nullptr, "bindless compute pipeline creation must succeed");

                    const uint32 srcData[4] = { 777u, 1337u, 0u, 0u };
                    bindlessSrcBuf = rhi->CreateVertexBuffer(const_cast<uint32*>(srcData), static_cast<uint32>(sizeof(srcData)), sizeof(uint32));
                    Expect(bindlessSrcBuf != nullptr, "bindless vertex source buffer creation must succeed");

                    if (bindlessPipe && bindlessSrcBuf)
                    {
                        uint32 texIdx = RHI::INVALID_BINDLESS_INDEX;
                        uint32 peekIdx = RHI::INVALID_BINDLESS_INDEX;
                        uint32 bufIdx = RHI::INVALID_BINDLESS_INDEX;
                        bool bindlessOk = IsSuccess(rhi->BeginFrame());
                        if (bindlessOk)
                        {
                            texIdx = rhi->GetBindlessIndex(sampleTex);
                            peekIdx = rhi->PeekBindlessIndex(sampleTex);
                            bufIdx = rhi->GetBindlessIndex(bindlessSrcBuf);
                            const uint32 params[4] = { texIdx, bufIdx, 0u, 0u };
                            bindlessOk =
                                (texIdx != RHI::INVALID_BINDLESS_INDEX) &&
                                (peekIdx == texIdx) &&
                                (bufIdx != RHI::INVALID_BINDLESS_INDEX) &&
                                IsSuccess(rhi->BindPipeline(bindlessPipe)) &&
                                IsSuccess(rhi->BindConstantBuffer(params, static_cast<uint32>(sizeof(params)), 2u)) &&
                                IsSuccess(rhi->BindComputeStorageBuffer(storageBuf, 0u)) &&
                                IsSuccess(rhi->Dispatch(1u, 1u, 1u)) &&
                                IsSuccess(rhi->TransitionStorageBufferToCopySource(storageBuf)) &&
                                IsSuccess(rhi->CopyBufferToReadback(storageBuf, readbackBuf, static_cast<uint32>(sizeof(uint32) * 4u))) &&
                                IsSuccess(rhi->EndFrame());
                        }
                        Expect(bindlessOk, "bindless space4/space5 compute dispatch frame must succeed");

                        vec4 syncPx(0.0f);
                        Expect(IsSuccess(rhi->ReadTexturePixel(rt, 0u, 0u, syncPx)), "ReadTexturePixel queue sync after bindless dispatch must succeed");
                        const auto* mapped = static_cast<const uint32*>(readbackBuf->GetMappedPointer());
                        Expect(mapped != nullptr, "bindless readback mapped pointer must be valid");
                        if (mapped)
                        {
                            // sampleTex는 Check 6의 (204, 102, 255, 255)
                            const bool valuesOk = (mapped[0] == 204u && mapped[1] == 102u && mapped[2] == 777u && mapped[3] == 1337u);
                            if (!valuesOk)
                            {
                                std::fprintf(stderr, "RHIConformanceCheck failed: bindless readback mismatch (actual=%u,%u,%u,%u expected=204,102,777,1337)\n",
                                    mapped[0], mapped[1], mapped[2], mapped[3]);
                                ++g_Failures;
                            }
                        }
                    }
                }
                Safe_Release(bindlessSrcBuf);
                Safe_Release(bindlessPipe);
                Safe_Release(bindlessCs);
            }

            // 11. 4d Inline RayQuery (BLAS 빌드 + TLAS 빌드 + UpdateBottomLevelAS refit + 빈 TLAS) 단언
            if (caps.SupportsInlineRaytracing && storageBuf && readbackBuf)
            {
                const char* rayQueryCsSrc = R"HLSL(
RaytracingAccelerationStructure gSceneTLAS : register(t13, space3);
RWStructuredBuffer<uint> gOut : register(u0, space3);
[numthreads(1, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    RayDesc ray0;
    ray0.Origin = float3(0.0f, 0.0f, -2.0f);
    ray0.Direction = float3(0.0f, 0.0f, 1.0f);
    ray0.TMin = 0.01f;
    ray0.TMax = 100.0f;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q0;
    q0.TraceRayInline(gSceneTLAS, RAY_FLAG_NONE, 0xFFu, ray0);
    q0.Proceed();
    const bool hit0 = (q0.CommittedStatus() == COMMITTED_TRIANGLE_HIT);

    RayDesc ray1;
    ray1.Origin = float3(5.0f, 0.0f, -2.0f);
    ray1.Direction = float3(0.0f, 0.0f, 1.0f);
    ray1.TMin = 0.01f;
    ray1.TMax = 100.0f;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q1;
    q1.TraceRayInline(gSceneTLAS, RAY_FLAG_NONE, 0xFFu, ray1);
    q1.Proceed();
    const bool hit1 = (q1.CommittedStatus() == COMMITTED_TRIANGLE_HIT);

    gOut[0] = hit0 ? 1u : 0u;
    gOut[1] = hit0 ? q0.CommittedInstanceID() : 0xFFFFFFFFu;
    gOut[2] = hit1 ? 1u : 0u;
    gOut[3] = hit1 ? q1.CommittedInstanceID() : 0xFFFFFFFFu;
}
)HLSL";
                RHIShader* rtCs = CompileInlineShader(rhi, tempDir.Path, "conformanceRayQueryRTCS.hlsl", rayQueryCsSrc, EShaderType::Compute, rhiType, compilerMissing);
                Expect(rtCs != nullptr, "inline RayQuery RTCS shader must compile and create successfully");

                RHIPipeline* rtPipe = nullptr;
                RHIBuffer* rtTriVb = nullptr;
                RHIBuffer* rtMovedVb = nullptr;
                RHIAccelerationStructure* blas = nullptr;
                RHIAccelerationStructure* tlas = nullptr;

                if (rtCs)
                {
                    RHIPipelineDesc rpd{};
                    rpd.pipelineType = EPipelineType::Compute;
                    rpd.computeShader = rtCs;
                    rtPipe = rhi->CreatePipeline(rpd);
                    Expect(rtPipe != nullptr, "inline RayQuery compute pipeline creation must succeed");

                    const vec3 initialVerts[3] = { vec3(-1.0f, -1.0f, 1.0f), vec3(1.0f, -1.0f, 1.0f), vec3(0.0f, 1.0f, 1.0f) };
                    const vec3 movedVerts[3] = { vec3(4.0f, -1.0f, 1.0f), vec3(6.0f, -1.0f, 1.0f), vec3(5.0f, 1.0f, 1.0f) };
                    rtTriVb = rhi->CreateVertexBuffer(const_cast<vec3*>(initialVerts), static_cast<uint32>(sizeof(initialVerts)), sizeof(vec3));
                    rtMovedVb = rhi->CreateVertexBuffer(const_cast<vec3*>(movedVerts), static_cast<uint32>(sizeof(movedVerts)), sizeof(vec3));
                    Expect(rtTriVb && rtMovedVb, "raytracing triangle vertex buffers creation must succeed");

                    if (rtPipe && rtTriVb && rtMovedVb)
                    {
                        // 11a. 초기 BLAS + TLAS (instanceID = 42): ray0 hit, ray1 miss
                        RHIRaytracingGeometryDesc geomDesc{};
                        geomDesc.positionBuffer = rtTriVb;
                        geomDesc.vertexCount = 3u;
                        geomDesc.vertexStride = sizeof(vec3);
                        geomDesc.allowUpdate = true;

                        bool rtInitOk = IsSuccess(rhi->BeginFrame());
                        if (rtInitOk)
                        {
                            blas = rhi->CreateBottomLevelAS(geomDesc);
                            RHIRaytracingInstanceDesc inst{};
                            inst.worldMatrix = mat4(1.0f);
                            inst.bottomLevel = blas;
                            inst.instanceID = 42u;
                            inst.instanceMask = 0xFFu;
                            rtInitOk =
                                (blas != nullptr) &&
                                IsSuccess(rhi->BuildTopLevelAS(tlas, &inst, 1u)) &&
                                (tlas != nullptr) &&
                                IsSuccess(rhi->BindPipeline(rtPipe)) &&
                                IsSuccess(rhi->BindAccelerationStructure(tlas, MAX_MATERIAL_TEXTURE_SLOTS + 13u)) &&
                                IsSuccess(rhi->BindComputeStorageBuffer(storageBuf, 0u)) &&
                                IsSuccess(rhi->Dispatch(1u, 1u, 1u)) &&
                                IsSuccess(rhi->TransitionStorageBufferToCopySource(storageBuf)) &&
                                IsSuccess(rhi->CopyBufferToReadback(storageBuf, readbackBuf, static_cast<uint32>(sizeof(uint32) * 4u))) &&
                                IsSuccess(rhi->EndFrame());
                        }
                        Expect(rtInitOk, "initial BLAS/TLAS build and RayQuery dispatch frame must succeed");

                        vec4 syncPx(0.0f);
                        Expect(IsSuccess(rhi->ReadTexturePixel(rt, 0u, 0u, syncPx)), "ReadTexturePixel queue sync after initial RayQuery must succeed");
                        const auto* mapped = static_cast<const uint32*>(readbackBuf->GetMappedPointer());
                        if (mapped)
                        {
                            const bool hitOk = (mapped[0] == 1u && mapped[1] == 42u && mapped[2] == 0u && mapped[3] == 0xFFFFFFFFu);
                            if (!hitOk)
                            {
                                std::fprintf(stderr, "RHIConformanceCheck failed: RayQuery initial hit mismatch (actual=%u,%u,%u,%u expected=1,42,0,4294967295)\n",
                                    mapped[0], mapped[1], mapped[2], mapped[3]);
                                ++g_Failures;
                            }
                        }

                        // 11b. UpdateBottomLevelAS refit + TLAS 재빌드 (instanceID = 99): ray0 miss, ray1 hit
                        if (blas && tlas)
                        {
                            RHIRaytracingGeometryDesc movedGeom = geomDesc;
                            movedGeom.positionBuffer = rtMovedVb;
                            RHIRaytracingInstanceDesc movedInst{};
                            movedInst.worldMatrix = mat4(1.0f);
                            movedInst.bottomLevel = blas;
                            movedInst.instanceID = 99u;
                            movedInst.instanceMask = 0xFFu;

                            const bool rtRefitOk =
                                IsSuccess(rhi->BeginFrame()) &&
                                IsSuccess(rhi->UpdateBottomLevelAS(blas, movedGeom)) &&
                                IsSuccess(rhi->BuildTopLevelAS(tlas, &movedInst, 1u)) &&
                                IsSuccess(rhi->BindPipeline(rtPipe)) &&
                                IsSuccess(rhi->BindAccelerationStructure(tlas, MAX_MATERIAL_TEXTURE_SLOTS + 13u)) &&
                                IsSuccess(rhi->BindComputeStorageBuffer(storageBuf, 0u)) &&
                                IsSuccess(rhi->Dispatch(1u, 1u, 1u)) &&
                                IsSuccess(rhi->TransitionStorageBufferToCopySource(storageBuf)) &&
                                IsSuccess(rhi->CopyBufferToReadback(storageBuf, readbackBuf, static_cast<uint32>(sizeof(uint32) * 4u))) &&
                                IsSuccess(rhi->EndFrame());
                            Expect(rtRefitOk, "BLAS refit + TLAS rebuild and RayQuery dispatch frame must succeed");

                            Expect(IsSuccess(rhi->ReadTexturePixel(rt, 0u, 0u, syncPx)), "ReadTexturePixel queue sync after refit RayQuery must succeed");
                            if (mapped)
                            {
                                const bool refitOk = (mapped[0] == 0u && mapped[1] == 0xFFFFFFFFu && mapped[2] == 1u && mapped[3] == 99u);
                                if (!refitOk)
                                {
                                    std::fprintf(stderr, "RHIConformanceCheck failed: RayQuery refit hit mismatch (actual=%u,%u,%u,%u expected=0,4294967295,1,99)\n",
                                        mapped[0], mapped[1], mapped[2], mapped[3]);
                                    ++g_Failures;
                                }
                            }

                            // 11c. 0-instance 빈 TLAS: 두 광선 모두 miss
                            const bool rtEmptyOk =
                                IsSuccess(rhi->BeginFrame()) &&
                                IsSuccess(rhi->BuildTopLevelAS(tlas, nullptr, 0u)) &&
                                IsSuccess(rhi->BindPipeline(rtPipe)) &&
                                IsSuccess(rhi->BindAccelerationStructure(tlas, MAX_MATERIAL_TEXTURE_SLOTS + 13u)) &&
                                IsSuccess(rhi->BindComputeStorageBuffer(storageBuf, 0u)) &&
                                IsSuccess(rhi->Dispatch(1u, 1u, 1u)) &&
                                IsSuccess(rhi->TransitionStorageBufferToCopySource(storageBuf)) &&
                                IsSuccess(rhi->CopyBufferToReadback(storageBuf, readbackBuf, static_cast<uint32>(sizeof(uint32) * 4u))) &&
                                IsSuccess(rhi->EndFrame());
                            Expect(rtEmptyOk, "empty 0-instance TLAS build and RayQuery dispatch frame must succeed");

                            Expect(IsSuccess(rhi->ReadTexturePixel(rt, 0u, 0u, syncPx)), "ReadTexturePixel queue sync after empty TLAS RayQuery must succeed");
                            if (mapped)
                            {
                                const bool emptyOk = (mapped[0] == 0u && mapped[1] == 0xFFFFFFFFu && mapped[2] == 0u && mapped[3] == 0xFFFFFFFFu);
                                if (!emptyOk)
                                {
                                    std::fprintf(stderr, "RHIConformanceCheck failed: RayQuery empty TLAS mismatch (actual=%u,%u,%u,%u expected=0,4294967295,0,4294967295)\n",
                                        mapped[0], mapped[1], mapped[2], mapped[3]);
                                    ++g_Failures;
                                }
                            }
                        }
                    }
                }
                Safe_Release(tlas);
                Safe_Release(blas);
                Safe_Release(rtMovedVb);
                Safe_Release(rtTriVb);
                Safe_Release(rtPipe);
                Safe_Release(rtCs);
            }

            Safe_Release(storageTex);
            Safe_Release(blitPipe);
            Safe_Release(computeTexPipe);
            Safe_Release(blitPs);
            Safe_Release(blitVs);
            Safe_Release(computeTexCs);
            Safe_Release(readbackBuf);
            Safe_Release(storageBuf);
            Safe_Release(computeBufPipe);
            Safe_Release(computeBufCs);
            Safe_Release(quadIb);
            Safe_Release(quadVb);
            Safe_Release(instBufPipe);
            Safe_Release(instBufVs);
            Safe_Release(sampleSampler);
            Safe_Release(sampleTex);
            Safe_Release(dynPipe);
            Safe_Release(dynPs);
            Safe_Release(dynVs);
            Safe_Release(instPipe);
            Safe_Release(triVb);
            Safe_Release(triPipe);
            Safe_Release(instPs);
            Safe_Release(instVs);
            Safe_Release(triPs);
            Safe_Release(triVs);
        }

        Safe_Release(pass);
        if (RenderTargetManager::IsCreated())
            RenderTargetManager::Destroy();
        Renderer::Destroy();
        return (g_Failures == 0) ? 0 : 1;
#endif
    }
}

int main(int argc, char** argv)
{
    ERHIType targetRhi = DefaultHostRHIType();
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (std::strcmp(argv[i], "--rhi") == 0)
        {
            ERHIType parsed = ERHIType::Unknown;
            if (!ParseRHIType(argv[i + 1], parsed))
            {
                std::fprintf(stderr, "RHIConformanceCheck: unknown --rhi value '%s'\n", argv[i + 1]);
                return 1;
            }
            targetRhi = parsed;
        }
    }

    CheckUnsupportedFeatureContract();
    if (g_Failures != 0)
    {
        std::fprintf(stderr, "RHIConformanceCheck failed during unsupported contract check (%d error(s)).\n", g_Failures);
        return 1;
    }

    const int result = RunBackendConformance(targetRhi);
    if (result == kSkipExitCode)
        return kSkipExitCode;
    if (result != 0 || g_Failures != 0)
    {
        std::fprintf(stderr, "RHIConformanceCheck failed with %d error(s).\n", g_Failures);
        return 1;
    }

    const char* backendLabel = (targetRhi == ERHIType::Vulkan) ? "Vulkan" : "DX12";
    std::printf("RHIConformanceCheck (%s) passed.\n", backendLabel);
    return 0;
}
