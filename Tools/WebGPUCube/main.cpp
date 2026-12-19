#include "WebGPURHI.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHIShader.h"
#include "RHITexture.h"
#include <cstdio>
#include <cstring>
#include <emscripten/emscripten.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <vector>

namespace
{
	struct CubeVertex
	{
		Engine::vec3 position;
		Engine::vec3 color;
	};

	struct CubeUniforms
	{
		Engine::mat4 mvp;
	};

	struct CubeApp
	{
		Engine::WebGPURHI* rhi = nullptr;
		Engine::RHIBuffer* vertexBuffer = nullptr;
		Engine::RHIBuffer* indexBuffer = nullptr;
		Engine::RHITexture* depthTexture = nullptr;
		Engine::RHIShader* vertexShader = nullptr;
		Engine::RHIShader* pixelShader = nullptr;
		Engine::RHIPipeline* pipeline = nullptr;
		Engine::uint32 width = 800;
		Engine::uint32 height = 600;
	};

	CubeApp g_App;

	void RenderFrame(void*)
	{
		if (!g_App.rhi || !g_App.rhi->IsDeviceReady()) return;

		if (Engine::IsFailure(g_App.rhi->BeginFrame()))
		{
			std::puts("WebGPUCube: BeginFrame failed.");
			emscripten_cancel_main_loop();
			return;
		}

		const float timeSec = static_cast<float>(emscripten_get_now() * 0.001);
		Engine::mat4 model(1.0f);
		model = glm::rotate(model, timeSec * 1.1f, Engine::vec3(0.0f, 1.0f, 0.0f));
		model = glm::rotate(model, timeSec * 0.65f, Engine::vec3(1.0f, 0.0f, 0.0f));

		const Engine::mat4 view = glm::lookAt(
			Engine::vec3(0.0f, 1.4f, -3.2f),
			Engine::vec3(0.0f, 0.0f, 0.0f),
			Engine::vec3(0.0f, 1.0f, 0.0f));
		const float aspect = static_cast<float>(g_App.width) / static_cast<float>(g_App.height);
		const Engine::mat4 proj = glm::perspective(glm::radians(45.0f), aspect, 0.1f, 50.0f);

		CubeUniforms uniforms{ proj * view * model };

		g_App.rhi->BindRenderTarget(g_App.rhi->GetBackBuffer(), g_App.depthTexture);
		g_App.rhi->ClearRenderTarget(g_App.rhi->GetBackBuffer(), Engine::vec4(0.06f, 0.09f, 0.15f, 1.0f));
		g_App.rhi->ClearDepthStencil(g_App.depthTexture, 1.0f, 0);

		g_App.rhi->BindPipeline(g_App.pipeline);
		g_App.rhi->BindConstantBuffer(&uniforms, sizeof(uniforms), 0);
		g_App.rhi->BindVertexBuffers(0, &g_App.vertexBuffer, 1);
		g_App.rhi->BindIndexBuffer(g_App.indexBuffer);
		g_App.rhi->DrawIndexed(36);

		g_App.rhi->EndFrame();
	}

	bool CreateCubeResources()
	{
		static const CubeVertex vertices[] = {
			// Front (-Z, red)
			{ { -0.5f, -0.5f, -0.5f }, { 0.95f, 0.30f, 0.25f } },
			{ { -0.5f,  0.5f, -0.5f }, { 0.95f, 0.30f, 0.25f } },
			{ {  0.5f,  0.5f, -0.5f }, { 0.95f, 0.30f, 0.25f } },
			{ {  0.5f, -0.5f, -0.5f }, { 0.95f, 0.30f, 0.25f } },
			// Back (+Z, green)
			{ {  0.5f, -0.5f,  0.5f }, { 0.25f, 0.85f, 0.45f } },
			{ {  0.5f,  0.5f,  0.5f }, { 0.25f, 0.85f, 0.45f } },
			{ { -0.5f,  0.5f,  0.5f }, { 0.25f, 0.85f, 0.45f } },
			{ { -0.5f, -0.5f,  0.5f }, { 0.25f, 0.85f, 0.45f } },
			// Left (-X, blue)
			{ { -0.5f, -0.5f,  0.5f }, { 0.25f, 0.55f, 0.95f } },
			{ { -0.5f,  0.5f,  0.5f }, { 0.25f, 0.55f, 0.95f } },
			{ { -0.5f,  0.5f, -0.5f }, { 0.25f, 0.55f, 0.95f } },
			{ { -0.5f, -0.5f, -0.5f }, { 0.25f, 0.55f, 0.95f } },
			// Right (+X, yellow)
			{ {  0.5f, -0.5f, -0.5f }, { 0.95f, 0.82f, 0.22f } },
			{ {  0.5f,  0.5f, -0.5f }, { 0.95f, 0.82f, 0.22f } },
			{ {  0.5f,  0.5f,  0.5f }, { 0.95f, 0.82f, 0.22f } },
			{ {  0.5f, -0.5f,  0.5f }, { 0.95f, 0.82f, 0.22f } },
			// Top (+Y, cyan)
			{ { -0.5f,  0.5f, -0.5f }, { 0.22f, 0.86f, 0.92f } },
			{ { -0.5f,  0.5f,  0.5f }, { 0.22f, 0.86f, 0.92f } },
			{ {  0.5f,  0.5f,  0.5f }, { 0.22f, 0.86f, 0.92f } },
			{ {  0.5f,  0.5f, -0.5f }, { 0.22f, 0.86f, 0.92f } },
			// Bottom (-Y, magenta)
			{ { -0.5f, -0.5f,  0.5f }, { 0.88f, 0.34f, 0.88f } },
			{ { -0.5f, -0.5f, -0.5f }, { 0.88f, 0.34f, 0.88f } },
			{ {  0.5f, -0.5f, -0.5f }, { 0.88f, 0.34f, 0.88f } },
			{ {  0.5f, -0.5f,  0.5f }, { 0.88f, 0.34f, 0.88f } },
		};

		static const Engine::uint16 indices[] = {
			0, 1, 2, 0, 2, 3,
			4, 5, 6, 4, 6, 7,
			8, 9, 10, 8, 10, 11,
			12, 13, 14, 12, 14, 15,
			16, 17, 18, 16, 18, 19,
			20, 21, 22, 20, 22, 23
		};

		g_App.vertexBuffer = g_App.rhi->CreateVertexBuffer(
			const_cast<CubeVertex*>(vertices), sizeof(vertices), sizeof(CubeVertex));
		g_App.indexBuffer = g_App.rhi->CreateIndexBuffer(
			const_cast<Engine::uint16*>(indices), sizeof(indices), sizeof(Engine::uint16));

		RHITextureDesc depthDesc{};
		depthDesc.width = g_App.width;
		depthDesc.height = g_App.height;
		depthDesc.format = Engine::ETextureFormat::D32_FLOAT;
		depthDesc.usage = Engine::ETextureUsage::DepthStencilTarget;
		g_App.depthTexture = g_App.rhi->CreateTexture(depthDesc);

		static constexpr char kCubeWGSL[] = R"(
struct Uniforms {
	mvp : mat4x4<f32>,
};
@group(0) @binding(0) var<uniform> ubo : Uniforms;

struct VSInput {
	@location(0) pos : vec3<f32>,
	@location(1) color : vec3<f32>,
};

struct VSOutput {
	@builtin(position) pos : vec4<f32>,
	@location(0) color : vec3<f32>,
};

@vertex fn vsMain(input : VSInput) -> VSOutput {
	var out : VSOutput;
	out.pos = ubo.mvp * vec4<f32>(input.pos, 1.0);
	out.color = input.color;
	return out;
}

@fragment fn fsMain(input : VSOutput) -> @location(0) vec4<f32> {
	return vec4<f32>(input.color, 1.0);
}
)";

		RHIShaderDesc vsDesc{};
		vsDesc.shaderType = EShaderType::Vertex;
		vsDesc.entryPoint = "vsMain";
		vsDesc.shaderBytecode.assign(
			reinterpret_cast<const Engine::uint8*>(kCubeWGSL),
			reinterpret_cast<const Engine::uint8*>(kCubeWGSL) + std::strlen(kCubeWGSL));
		g_App.vertexShader = g_App.rhi->CreateShader(vsDesc);

		RHIShaderDesc psDesc{};
		psDesc.shaderType = EShaderType::Fragment;
		psDesc.entryPoint = "fsMain";
		psDesc.shaderBytecode = vsDesc.shaderBytecode;
		g_App.pixelShader = g_App.rhi->CreateShader(psDesc);

		Engine::InputLayoutDesc layout{};
		layout.stride = sizeof(CubeVertex);
		layout.inputRate = Engine::EVertexInputRate::PerVertex;
		layout.elements = {
			{ "POSITION", 0, 0, Engine::EVertexElementFormat::Float3, offsetof(CubeVertex, position) },
			{ "COLOR", 0, 1, Engine::EVertexElementFormat::Float3, offsetof(CubeVertex, color) }
		};

		RHIPipelineDesc pipeDesc{};
		pipeDesc.pipelineType = Engine::EPipelineType::Graphics;
		pipeDesc.cullMode = Engine::ECullMode::Back;
		pipeDesc.frontFace = Engine::EFrontFace::Clockwise;
		pipeDesc.vertexShader = g_App.vertexShader;
		pipeDesc.pixelShader = g_App.pixelShader;
		pipeDesc.colorAttachmentCount = 1;
		pipeDesc.colorAttachmentFormats[0] = g_App.rhi->GetSwapChainFormat();
		pipeDesc.depthStencilAttachmentFormat = Engine::ETextureFormat::D32_FLOAT;
		pipeDesc.depthStencilState.depthTestEnable = true;
		pipeDesc.depthStencilState.depthWriteEnable = true;
		pipeDesc.inputLayouts.push_back(layout);
		g_App.pipeline = g_App.rhi->CreatePipeline(pipeDesc);

		return g_App.vertexBuffer && g_App.indexBuffer && g_App.depthTexture &&
			g_App.vertexShader && g_App.pixelShader && g_App.pipeline;
	}
}

int main()
{
	RHIDesc desc{};
	desc.windowHandle = const_cast<char*>("#canvas");
	desc.width = g_App.width;
	desc.height = g_App.height;
	desc.isVSync = true;

	g_App.rhi = Engine::WebGPURHI::Create(&desc);
	if (!g_App.rhi)
	{
		std::puts("WebGPUCube: WebGPURHI::Create failed.");
		return 1;
	}

	g_App.rhi->SetOnDeviceReady([](bool ok)
	{
		if (!ok || !CreateCubeResources())
		{
			std::puts("WebGPUCube: initialization failed.");
			return;
		}
		emscripten_set_main_loop_arg(RenderFrame, nullptr, 0, false);
	});
	return 0;
}
