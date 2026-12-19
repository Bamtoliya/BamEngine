#if defined(__EMSCRIPTEN__)

#include "WebGPURHI.h"
#include "BuiltInPrimitiveMeshes.h"
#include "CameraComponent.h"
#include "LightComponent.h"
#include "Material.h"
#include "Mesh.h"
#include "PakArchive.h"
#include "PlatformPath.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHIShader.h"
#include "RHITexture.h"
#include "ReflectionRegistry.h"
#include "Renderer.h"
#include "RendererDesc.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "SkinnedMeshRendererComponent.h"
#include "StaticMeshRendererComponent.h"
#include "TerrainComponent.h"
#include "Texture.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "Vertex.h"
#include <archive/JsonArchive.h>
#include <glaze/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#include <filesystem>
#include <fstream>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <sstream>
#include <string>
#include <vector>

struct TerrainRenderItem
{
	Engine::RHIBuffer* posVB = nullptr;
	Engine::RHIBuffer* matVB = nullptr;
	Engine::RHIBuffer* ib = nullptr;
	Engine::uint32 indexCount = 0;
	Engine::mat4 world{ 1.0f };
};

struct WebManifest
{
	std::string startupSceneUri;
	std::vector<std::string> paks;
};

namespace
{
	struct FrameUniforms
	{
		Engine::mat4 viewProj;
		Engine::vec4 lightDir;
		Engine::vec4 lightColor;
	};

	struct ObjectUniforms
	{
		Engine::mat4 world;
		Engine::vec4 baseColor;
	};

	struct WebClientApp
	{
		Engine::WebGPURHI* rhi = nullptr;
		Engine::Scene* scene = nullptr;
		Engine::ResourceHandle<Engine::Mesh> fallbackCube;
		Engine::RHITexture* depthTexture = nullptr;
		Engine::RHIShader* vertexShader = nullptr;
		Engine::RHIShader* pixelShader = nullptr;
		Engine::RHIPipeline* pipeline = nullptr;
		std::vector<TerrainRenderItem> terrainMeshes;

		WebManifest manifest;
		std::size_t nextPakIndex = 0;

		Engine::uint32 width = 1280;
		Engine::uint32 height = 720;

		Engine::vec3 camPos{ 0.0f, 3.0f, -8.0f };
		float camYaw = 0.0f;
		float camPitch = -0.25f;
		float camFovDeg = 60.0f;
		float camNear = 0.1f;
		float camFar = 1000.0f;

		Engine::vec3 lightDir{ 0.4f, -0.8f, 0.45f };
		Engine::vec3 lightColor{ 1.0f, 0.96f, 0.90f };

		bool keyW = false;
		bool keyA = false;
		bool keyS = false;
		bool keyD = false;
		bool keyQ = false;
		bool keyE = false;
		bool keyShift = false;
		bool keyUp = false;
		bool keyDown = false;
		bool keyLeft = false;
		bool keyRight = false;
		bool mouseDragging = false;
		double lastTimeMs = 0.0;
	};

	WebClientApp g_App;

	void SetKeyState(const char* code, bool pressed)
	{
		if (!code) return;
		if (std::strcmp(code, "KeyW") == 0) g_App.keyW = pressed;
		else if (std::strcmp(code, "KeyA") == 0) g_App.keyA = pressed;
		else if (std::strcmp(code, "KeyS") == 0) g_App.keyS = pressed;
		else if (std::strcmp(code, "KeyD") == 0) g_App.keyD = pressed;
		else if (std::strcmp(code, "KeyQ") == 0) g_App.keyQ = pressed;
		else if (std::strcmp(code, "KeyE") == 0) g_App.keyE = pressed;
		else if (std::strcmp(code, "ShiftLeft") == 0 || std::strcmp(code, "ShiftRight") == 0) g_App.keyShift = pressed;
		else if (std::strcmp(code, "ArrowUp") == 0) g_App.keyUp = pressed;
		else if (std::strcmp(code, "ArrowDown") == 0) g_App.keyDown = pressed;
		else if (std::strcmp(code, "ArrowLeft") == 0) g_App.keyLeft = pressed;
		else if (std::strcmp(code, "ArrowRight") == 0) g_App.keyRight = pressed;
	}

	EM_BOOL OnKeyDown(int, const EmscriptenKeyboardEvent* e, void*)
	{
		SetKeyState(e ? e->code : nullptr, true);
		return EM_FALSE;
	}

	EM_BOOL OnKeyUp(int, const EmscriptenKeyboardEvent* e, void*)
	{
		SetKeyState(e ? e->code : nullptr, false);
		return EM_FALSE;
	}

	EM_BOOL OnMouseDown(int, const EmscriptenMouseEvent* e, void*)
	{
		if (e && e->button == 0) g_App.mouseDragging = true;
		return EM_FALSE;
	}

	EM_BOOL OnMouseUp(int, const EmscriptenMouseEvent* e, void*)
	{
		if (e && e->button == 0) g_App.mouseDragging = false;
		return EM_FALSE;
	}

	EM_BOOL OnMouseMove(int, const EmscriptenMouseEvent* e, void*)
	{
		if (e && g_App.mouseDragging)
		{
			constexpr float kSensitivity = 0.0035f;
			g_App.camYaw += static_cast<float>(e->movementX) * kSensitivity;
			g_App.camPitch = std::clamp(g_App.camPitch - static_cast<float>(e->movementY) * kSensitivity, -1.45f, 1.45f);
		}
		return EM_FALSE;
	}

	void RegisterInputCallbacks()
	{
		emscripten_set_keydown_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, nullptr, true, OnKeyDown);
		emscripten_set_keyup_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, nullptr, true, OnKeyUp);
		emscripten_set_mousedown_callback("#canvas", nullptr, true, OnMouseDown);
		emscripten_set_mouseup_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, nullptr, true, OnMouseUp);
		emscripten_set_mousemove_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, nullptr, true, OnMouseMove);
	}

	Engine::vec3 GetCameraForward()
	{
		const float cosPitch = std::cos(g_App.camPitch);
		return glm::normalize(Engine::vec3(
			std::sin(g_App.camYaw) * cosPitch,
			std::sin(g_App.camPitch),
			std::cos(g_App.camYaw) * cosPitch));
	}

	void UpdateCamera(float dt)
	{
		constexpr float kTurnSpeed = 1.8f;
		if (g_App.keyLeft) g_App.camYaw -= kTurnSpeed * dt;
		if (g_App.keyRight) g_App.camYaw += kTurnSpeed * dt;
		if (g_App.keyUp) g_App.camPitch = std::clamp(g_App.camPitch + kTurnSpeed * dt, -1.45f, 1.45f);
		if (g_App.keyDown) g_App.camPitch = std::clamp(g_App.camPitch - kTurnSpeed * dt, -1.45f, 1.45f);

		const Engine::vec3 forward = GetCameraForward();
		const Engine::vec3 worldUp(0.0f, 1.0f, 0.0f);
		const Engine::vec3 right = glm::normalize(glm::cross(worldUp, forward));
		const float speed = (g_App.keyShift ? 12.0f : 5.0f) * dt;

		if (g_App.keyW) g_App.camPos += forward * speed;
		if (g_App.keyS) g_App.camPos -= forward * speed;
		if (g_App.keyD) g_App.camPos += right * speed;
		if (g_App.keyA) g_App.camPos -= right * speed;
		if (g_App.keyE) g_App.camPos += worldUp * speed;
		if (g_App.keyQ) g_App.camPos -= worldUp * speed;
	}

	void InitSceneCameraAndLight()
	{
		if (!g_App.scene) return;
		auto& reg = g_App.scene->GetRegistry();

		bool foundCam = false;
		auto camView = reg.view<Engine::CameraComponent, Engine::TransformComponent>();
		for (auto entity : camView)
		{
			const auto& cam = camView.get<Engine::CameraComponent>(entity);
			if (!foundCam || cam.IsMainCamera)
			{
				Engine::mat4 world(1.0f);
				if (!Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world))
				{
					const auto& xform = camView.get<Engine::TransformComponent>(entity);
					g_App.camPos = xform.position;
				}
				else
				{
					g_App.camPos = Engine::vec3(world[3]);
				}
				const Engine::vec3 fwd = glm::normalize(Engine::vec3(world[2]));
				g_App.camPitch = std::asin(std::clamp(fwd.y, -0.99f, 0.99f));
				g_App.camYaw = std::atan2(fwd.x, fwd.z);
				g_App.camFovDeg = std::clamp(cam.FOV, 20.0f, 120.0f);
				g_App.camNear = std::max(cam.NearPlane, 0.05f);
				g_App.camFar = std::max(cam.FarPlane, 100.0f);
				foundCam = true;
				if (cam.IsMainCamera) break;
			}
		}

		auto lightView = reg.view<Engine::LightComponent, Engine::TransformComponent>();
		for (auto entity : lightView)
		{
			const auto& light = lightView.get<Engine::LightComponent>(entity);
			if (!light.IsEnabled || light.LightType != Engine::ELightType::Directional) continue;

			Engine::mat4 world(1.0f);
			if (Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world))
			{
				g_App.lightDir = glm::normalize(Engine::vec3(world[2]));
			}
			g_App.lightColor = light.Color * light.Intensity;
			break;
		}
	}

	bool DecodeAndInstantiateScene(std::string_view jsonText, const char* sourceLabel)
	{
		archive::JsonArchive ar;
		const auto decodeRes = ar.Decode(jsonText);
		if (!decodeRes)
		{
			std::printf("WebClient: scene JSON decode failed (%s, code=%d, field=%s)\n",
				sourceLabel, static_cast<int>(decodeRes.Code), decodeRes.Field.c_str());
			return false;
		}

		const auto createRes = Engine::Scene::CreateFromArchive(ar, g_App.scene);
		if (!createRes || !g_App.scene)
		{
			std::printf("WebClient: Scene::CreateFromArchive failed (%s, code=%d, field=%s)\n",
				sourceLabel, static_cast<int>(createRes.Code), createRes.Field.c_str());
			return false;
		}

		Engine::TransformSystem::UpdateHierarchy(g_App.scene->GetRegistry());
		InitSceneCameraAndLight();

		auto& reg = g_App.scene->GetRegistry();
		auto staticView = reg.view<Engine::TransformComponent, Engine::StaticMeshRendererComponent>();
		std::size_t staticCount = 0;
		for (auto entity : staticView) { (void)entity; ++staticCount; }

		auto skinnedView = reg.view<Engine::TransformComponent, Engine::SkinnedMeshRendererComponent>();
		std::size_t skinnedCount = 0;
		for (auto entity : skinnedView) { (void)entity; ++skinnedCount; }

		for (auto& item : g_App.terrainMeshes)
		{
			Engine::Safe_Release(item.posVB);
			Engine::Safe_Release(item.matVB);
			Engine::Safe_Release(item.ib);
		}
		g_App.terrainMeshes.clear();

		auto terrainView = reg.view<Engine::TransformComponent, Engine::TerrainComponent>();
		for (auto entity : terrainView)
		{
			const auto& terrain = terrainView.get<Engine::TerrainComponent>(entity);
			const Engine::uint32 res = terrain.Resolution;
			if (res == 0 || terrain.HeightData.size() < static_cast<std::size_t>(res + 1u) * (res + 1u)) continue;

			const Engine::uint32 step = std::max(1u, res / 128u);
			const Engine::uint32 gridN = (res / step) + 1u;
			const float halfW = terrain.Width * 0.5f;
			const float halfL = terrain.Length * 0.5f;
			const std::size_t stride = static_cast<std::size_t>(res + 1u);

			auto sampleHeight = [&](Engine::uint32 gx, Engine::uint32 gz) -> float
			{
				const Engine::uint32 sx = std::min(gx * step, res);
				const Engine::uint32 sz = std::min(gz * step, res);
				return terrain.HeightData[static_cast<std::size_t>(sz) * stride + sx] * terrain.MaxHeight;
			};

			std::vector<Engine::VertexPosition> positions;
			std::vector<Engine::VertexMaterial> materials;
			positions.reserve(static_cast<std::size_t>(gridN) * gridN);
			materials.reserve(static_cast<std::size_t>(gridN) * gridN);

			const bool hasSplat = terrain.SplatData.size() >= stride * stride * 4u;
			for (Engine::uint32 gz = 0; gz < gridN; ++gz)
			{
				for (Engine::uint32 gx = 0; gx < gridN; ++gx)
				{
					const Engine::uint32 sx = std::min(gx * step, res);
					const Engine::uint32 sz = std::min(gz * step, res);
					const float u = static_cast<float>(sx) / static_cast<float>(res);
					const float v = static_cast<float>(sz) / static_cast<float>(res);
					const float px = -halfW + u * terrain.Width;
					const float pz = -halfL + v * terrain.Length;
					const float py = sampleHeight(gx, gz);
					positions.push_back({ Engine::vec3(px, py, pz) });

					const float hL = sampleHeight(gx > 0 ? gx - 1u : 0u, gz);
					const float hR = sampleHeight(gx + 1u < gridN ? gx + 1u : gridN - 1u, gz);
					const float hD = sampleHeight(gx, gz > 0 ? gz - 1u : 0u);
					const float hU = sampleHeight(gx, gz + 1u < gridN ? gz + 1u : gridN - 1u);
					const float dx = terrain.Width / static_cast<float>(gridN - 1u);
					const float dz = terrain.Length / static_cast<float>(gridN - 1u);
					const Engine::vec3 normal = glm::normalize(Engine::vec3(hL - hR, 2.0f * std::min(dx, dz), hD - hU));

					Engine::vec4 color(0.32f, 0.48f, 0.26f, 1.0f);
					if (hasSplat)
					{
						const std::size_t idx = (static_cast<std::size_t>(sz) * stride + sx) * 4u;
						const float w0 = static_cast<float>(terrain.SplatData[idx + 0]) / 255.0f;
						const float w1 = static_cast<float>(terrain.SplatData[idx + 1]) / 255.0f;
						const float w2 = static_cast<float>(terrain.SplatData[idx + 2]) / 255.0f;
						const float w3 = static_cast<float>(terrain.SplatData[idx + 3]) / 255.0f;
						const float wSum = std::max(w0 + w1 + w2 + w3, 0.001f);
						const Engine::vec3 blended = (
							Engine::vec3(0.26f, 0.44f, 0.22f) * w0 +
							Engine::vec3(0.45f, 0.43f, 0.41f) * w1 +
							Engine::vec3(0.42f, 0.32f, 0.23f) * w2 +
							Engine::vec3(0.55f, 0.52f, 0.47f) * w3) / wSum;
						color = Engine::vec4(blended, 1.0f);
					}
					materials.push_back({ normal, Engine::vec2(u, v), Engine::vec3(1, 0, 0), Engine::vec3(0, 0, 1), color });
				}
			}

			std::vector<Engine::uint32> indices;
			indices.reserve(static_cast<std::size_t>(gridN - 1u) * (gridN - 1u) * 6u);
			for (Engine::uint32 gz = 0; gz + 1u < gridN; ++gz)
			{
				for (Engine::uint32 gx = 0; gx + 1u < gridN; ++gx)
				{
					const Engine::uint32 i0 = gz * gridN + gx;
					const Engine::uint32 i1 = i0 + 1u;
					const Engine::uint32 i2 = (gz + 1u) * gridN + gx;
					const Engine::uint32 i3 = i2 + 1u;
					indices.push_back(i0);
					indices.push_back(i2);
					indices.push_back(i1);
					indices.push_back(i1);
					indices.push_back(i2);
					indices.push_back(i3);
				}
			}

			TerrainRenderItem item;
			item.posVB = g_App.rhi->CreateVertexBuffer(
				positions.data(), static_cast<Engine::uint32>(positions.size() * sizeof(Engine::VertexPosition)), sizeof(Engine::VertexPosition));
			item.matVB = g_App.rhi->CreateVertexBuffer(
				materials.data(), static_cast<Engine::uint32>(materials.size() * sizeof(Engine::VertexMaterial)), sizeof(Engine::VertexMaterial));
			item.ib = g_App.rhi->CreateIndexBuffer(
				indices.data(), static_cast<Engine::uint32>(indices.size() * sizeof(Engine::uint32)), sizeof(Engine::uint32));
			item.indexCount = static_cast<Engine::uint32>(indices.size());
			(void)Engine::TransformSystem::TryGetWorldMatrix(reg, entity, item.world);
			if (item.posVB && item.matVB && item.ib && item.indexCount > 0)
			{
				g_App.terrainMeshes.push_back(item);
			}
			else
			{
				Engine::Safe_Release(item.posVB);
				Engine::Safe_Release(item.matVB);
				Engine::Safe_Release(item.ib);
			}
		}

		std::printf("WebClient: loaded %s (Static=%zu, Skinned=%zu, Terrain=%zu)\n",
			sourceLabel, staticCount, skinnedCount, g_App.terrainMeshes.size());
		return true;
	}

	bool LoadPreloadedScene()
	{
		std::ifstream file("/assets/StartupScene.bamscene.json");
		if (!file.is_open())
		{
			std::puts("WebClient: failed to open /assets/StartupScene.bamscene.json");
			return false;
		}

		std::ostringstream ss;
		ss << file.rdbuf();
		return DecodeAndInstantiateScene(ss.str(), "StartupScene.bamscene.json");
	}

	void RenderFrame(void*);

	void FinishBootstrapAndStartLoop()
	{
		std::puts("WebClient: [5] RegisterInputCallbacks & MainLoop");
		std::fflush(stdout);
		RegisterInputCallbacks();
		std::puts("WebClient: Ready! Controls: WASD move, Q/E down/up, Shift boost, Mouse-drag or Arrows look.");
		emscripten_set_main_loop_arg(RenderFrame, nullptr, 0, false);
	}

	void FetchNextPakOrLoadScene();

	void OnPakDownloaded(void*, void* buffer, int size)
	{
		const std::string pakRel = g_App.manifest.paks[g_App.nextPakIndex];
		if (!buffer || size <= 0)
		{
			std::printf("WebClient: failed to download %s\n", pakRel.c_str());
		}
		else
		{
			std::error_code ec;
			std::filesystem::create_directories("/paks", ec);
			const std::filesystem::path memPath = std::filesystem::path("/paks") / ("pak_" + std::to_string(g_App.nextPakIndex) + ".bampak");
			std::ofstream out(memPath, std::ios::binary | std::ios::trunc);
			out.write(static_cast<const char*>(buffer), size);
			out.close();

			const auto mountRes = Engine::PakMountManager::Get().MountPak(memPath);
			std::printf("WebClient: mounted %s (%d bytes, status=%d)\n", pakRel.c_str(), size, static_cast<int>(mountRes));
			std::fflush(stdout);
		}

		++g_App.nextPakIndex;
		FetchNextPakOrLoadScene();
	}

	void OnPakDownloadError(void*)
	{
		const std::string pakRel = g_App.manifest.paks[g_App.nextPakIndex];
		std::printf("WebClient: HTTP error fetching %s\n", pakRel.c_str());
		++g_App.nextPakIndex;
		FetchNextPakOrLoadScene();
	}

	void FetchNextPakOrLoadScene()
	{
		if (g_App.nextPakIndex < g_App.manifest.paks.size())
		{
			const std::string& pakUrl = g_App.manifest.paks[g_App.nextPakIndex];
			std::printf("WebClient: fetching %s...\n", pakUrl.c_str());
			std::fflush(stdout);
			emscripten_async_wget_data(pakUrl.c_str(), nullptr, OnPakDownloaded, OnPakDownloadError);
			return;
		}

		std::vector<Engine::uint8> sceneBytes;
		if (!g_App.manifest.startupSceneUri.empty() &&
			Engine::PakMountManager::Get().TryReadBytes(g_App.manifest.startupSceneUri, sceneBytes) == Engine::EResult::Success)
		{
			const std::string_view jsonView(reinterpret_cast<const char*>(sceneBytes.data()), sceneBytes.size());
			if (!DecodeAndInstantiateScene(jsonView, g_App.manifest.startupSceneUri.c_str()))
			{
				(void)LoadPreloadedScene();
			}
		}
		else
		{
			(void)LoadPreloadedScene();
		}

		FinishBootstrapAndStartLoop();
	}

	void OnManifestDownloaded(void*, void* buffer, int size)
	{
		if (buffer && size > 0)
		{
			const std::string_view jsonView(static_cast<const char*>(buffer), static_cast<std::size_t>(size));
			if (!glz::read_json(g_App.manifest, jsonView) && !g_App.manifest.paks.empty())
			{
				g_App.nextPakIndex = 0;
				FetchNextPakOrLoadScene();
				return;
			}
		}

		(void)LoadPreloadedScene();
		FinishBootstrapAndStartLoop();
	}

	void OnManifestDownloadError(void*)
	{
		(void)LoadPreloadedScene();
		FinishBootstrapAndStartLoop();
	}

	void StartSceneBootstrap()
	{
		emscripten_async_wget_data("Config/WebManifest.json", nullptr, OnManifestDownloaded, OnManifestDownloadError);
	}

	bool CreateForwardPipeline()
	{
		RHITextureDesc depthDesc{};
		depthDesc.width = g_App.width;
		depthDesc.height = g_App.height;
		depthDesc.format = Engine::ETextureFormat::D32_FLOAT;
		depthDesc.usage = Engine::ETextureUsage::DepthStencilTarget;
		g_App.depthTexture = g_App.rhi->CreateTexture(depthDesc);

		static constexpr char kSceneWGSL[] = R"(
struct FrameUniforms {
	viewProj : mat4x4<f32>,
	lightDir : vec4<f32>,
	lightColor : vec4<f32>,
};
struct ObjectUniforms {
	world : mat4x4<f32>,
	baseColor : vec4<f32>,
};
@group(0) @binding(0) var<uniform> frame : FrameUniforms;
@group(0) @binding(1) var<uniform> obj : ObjectUniforms;
@group(0) @binding(2) var baseColorTex : texture_2d<f32>;
@group(0) @binding(3) var baseColorSampler : sampler;

struct VSInput {
	@location(0) pos : vec3<f32>,
	@location(1) normal : vec3<f32>,
	@location(2) color : vec4<f32>,
	@location(3) uv : vec2<f32>,
};

struct VSOutput {
	@builtin(position) pos : vec4<f32>,
	@location(0) worldNormal : vec3<f32>,
	@location(1) color : vec3<f32>,
	@location(2) uv : vec2<f32>,
};

@vertex fn vsMain(input : VSInput) -> VSOutput {
	var out : VSOutput;
	let worldPos = obj.world * vec4<f32>(input.pos, 1.0);
	out.pos = frame.viewProj * worldPos;
	out.worldNormal = normalize((obj.world * vec4<f32>(input.normal, 0.0)).xyz);
	out.color = obj.baseColor.rgb * input.color.rgb;
	out.uv = input.uv;
	return out;
}

@fragment fn fsMain(input : VSOutput) -> @location(0) vec4<f32> {
	let n = normalize(input.worldNormal);
	let l = normalize(-frame.lightDir.xyz);
	let ndotl = max(dot(n, l), 0.0);
	let hemi = 0.24 + 0.18 * (n.y * 0.5 + 0.5);
	let texColor = textureSample(baseColorTex, baseColorSampler, input.uv).rgb;
	let lit = input.color * texColor * (hemi + ndotl * 0.85 * frame.lightColor.rgb);
	return vec4<f32>(lit, 1.0);
}
)";

		RHIShaderDesc vsDesc{};
		vsDesc.shaderType = EShaderType::Vertex;
		vsDesc.entryPoint = "vsMain";
		vsDesc.shaderBytecode.assign(
			reinterpret_cast<const Engine::uint8*>(kSceneWGSL),
			reinterpret_cast<const Engine::uint8*>(kSceneWGSL) + std::strlen(kSceneWGSL));
		g_App.vertexShader = g_App.rhi->CreateShader(vsDesc);

		RHIShaderDesc psDesc{};
		psDesc.shaderType = EShaderType::Fragment;
		psDesc.entryPoint = "fsMain";
		psDesc.shaderBytecode = vsDesc.shaderBytecode;
		g_App.pixelShader = g_App.rhi->CreateShader(psDesc);

		Engine::InputLayoutDesc posLayout{};
		posLayout.stride = sizeof(Engine::VertexPosition);
		posLayout.inputRate = Engine::EVertexInputRate::PerVertex;
		posLayout.elements = {
			{ "POSITION", 0, 0, Engine::EVertexElementFormat::Float3, offsetof(Engine::VertexPosition, position) }
		};

		Engine::InputLayoutDesc matLayout{};
		matLayout.stride = sizeof(Engine::VertexMaterial);
		matLayout.inputRate = Engine::EVertexInputRate::PerVertex;
		matLayout.elements = {
			{ "NORMAL", 0, 1, Engine::EVertexElementFormat::Float3, offsetof(Engine::VertexMaterial, normal) },
			{ "COLOR", 0, 2, Engine::EVertexElementFormat::Float4, offsetof(Engine::VertexMaterial, color) },
			{ "TEXCOORD", 0, 3, Engine::EVertexElementFormat::Float2, offsetof(Engine::VertexMaterial, texCoord) }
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
		pipeDesc.inputLayouts.push_back(posLayout);
		pipeDesc.inputLayouts.push_back(matLayout);
		g_App.pipeline = g_App.rhi->CreatePipeline(pipeDesc);

		return g_App.depthTexture && g_App.vertexShader && g_App.pixelShader && g_App.pipeline;
	}

	Engine::vec4 EntityTint(entt::entity entity, const Engine::mat4& world)
	{
		const float sx = glm::length(Engine::vec3(world[0]));
		const float sz = glm::length(Engine::vec3(world[2]));
		if (sx >= 15.0f || sz >= 15.0f) return Engine::vec4(0.58f, 0.62f, 0.68f, 1.0f);

		const Engine::uint32 id = static_cast<Engine::uint32>(entt::to_integral(entity));
		const float r = 0.45f + 0.45f * static_cast<float>((id * 53u) % 11u) / 10.0f;
		const float g = 0.45f + 0.45f * static_cast<float>((id * 97u) % 11u) / 10.0f;
		const float b = 0.45f + 0.45f * static_cast<float>((id * 193u) % 11u) / 10.0f;
		return Engine::vec4(r, g, b, 1.0f);
	}

	void RenderFrame(void*)
	{
		if (!g_App.rhi || !g_App.rhi->IsDeviceReady()) return;

		const double nowMs = emscripten_get_now();
		const float dt = g_App.lastTimeMs > 0.0
			? std::clamp(static_cast<float>((nowMs - g_App.lastTimeMs) * 0.001), 0.0001f, 0.1f)
			: 0.016f;
		g_App.lastTimeMs = nowMs;

		UpdateCamera(dt);

		if (Engine::IsFailure(g_App.rhi->BeginFrame()))
		{
			std::puts("WebClient: BeginFrame failed.");
			emscripten_cancel_main_loop();
			return;
		}

		const Engine::vec3 forward = GetCameraForward();
		const Engine::mat4 view = glm::lookAt(g_App.camPos, g_App.camPos + forward, Engine::vec3(0.0f, 1.0f, 0.0f));
		const float aspect = static_cast<float>(g_App.width) / static_cast<float>(g_App.height);
		const Engine::mat4 proj = glm::perspective(glm::radians(g_App.camFovDeg), aspect, g_App.camNear, g_App.camFar);

		FrameUniforms frameUniforms{};
		frameUniforms.viewProj = proj * view;
		frameUniforms.lightDir = Engine::vec4(g_App.lightDir, 0.0f);
		frameUniforms.lightColor = Engine::vec4(g_App.lightColor, 1.0f);

		g_App.rhi->BindRenderTarget(g_App.rhi->GetBackBuffer(), g_App.depthTexture);
		g_App.rhi->ClearRenderTarget(g_App.rhi->GetBackBuffer(), Engine::vec4(0.16f, 0.24f, 0.36f, 1.0f));
		g_App.rhi->ClearDepthStencil(g_App.depthTexture, 1.0f, 0);

		g_App.rhi->BindPipeline(g_App.pipeline);
		g_App.rhi->BindConstantBuffer(&frameUniforms, sizeof(frameUniforms), 0);

		if (g_App.scene)
		{
			auto& reg = g_App.scene->GetRegistry();
			auto drawMesh = [&](entt::entity entity, const Engine::mat4& world, Engine::Mesh* mesh, Engine::MaterialInterface* mat)
			{
				if (!mesh) mesh = g_App.fallbackCube.Get();
				if (!mesh) return;

				Engine::RHIBuffer* posVB = mesh->GetPositionBuffer();
				Engine::RHIBuffer* matVB = mesh->GetMaterialBuffer();
				Engine::RHIBuffer* ib = mesh->GetIndexBuffer();
				const Engine::uint32 indexCount = mesh->GetIndexCount();
				if (!posVB || !matVB || !ib || indexCount == 0) return;

				Engine::vec4 baseColor = EntityTint(entity, world);
				Engine::RHITexture* albedoRhiTex = nullptr;
				if (mat)
				{
					Engine::MaterialConstants mc{};
					mat->BuildMaterialConstants(mc);

					Engine::Texture* tex = mat->GetTextureBySlot(0);
					if (!tex) tex = mat->GetTexture("AlbedoMap");
					if (!tex) tex = mat->GetTexture("BaseColorMap");
					if (tex && tex->GetRHITexture())
					{
						albedoRhiTex = tex->GetRHITexture();
						baseColor = mc.baseColor;
					}
					else if (glm::length(Engine::vec3(mc.baseColor) - Engine::vec3(1.0f)) > 0.01f)
					{
						baseColor = mc.baseColor;
					}
				}

				ObjectUniforms objUniforms{};
				objUniforms.world = world;
				objUniforms.baseColor = baseColor;

				Engine::RHIBuffer* vbs[2] = { posVB, matVB };
				g_App.rhi->BindTextureSampler(albedoRhiTex, nullptr, 0);
				g_App.rhi->BindConstantBuffer(&objUniforms, sizeof(objUniforms), 1);
				g_App.rhi->BindVertexBuffers(0, vbs, 2);
				g_App.rhi->BindIndexBuffer(ib);
				g_App.rhi->DrawIndexed(indexCount);
			};

			auto staticView = reg.view<Engine::TransformComponent, Engine::StaticMeshRendererComponent>();
			for (auto entity : staticView)
			{
				const auto& smr = staticView.get<Engine::StaticMeshRendererComponent>(entity);
				Engine::mat4 world(1.0f);
				(void)Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world);
				drawMesh(entity, world, smr.meshHandle.Get(), smr.materialHandle.Get());
			}

			auto skinnedView = reg.view<Engine::TransformComponent, Engine::SkinnedMeshRendererComponent>();
			for (auto entity : skinnedView)
			{
				const auto& sk = skinnedView.get<Engine::SkinnedMeshRendererComponent>(entity);
				Engine::mat4 world(1.0f);
				(void)Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world);
				drawMesh(entity, world, sk.meshHandle.Get(), sk.materialHandle.Get());
			}

			for (const auto& item : g_App.terrainMeshes)
			{
				ObjectUniforms objUniforms{};
				objUniforms.world = item.world;
				objUniforms.baseColor = Engine::vec4(1.0f);

				Engine::RHIBuffer* vbs[2] = { item.posVB, item.matVB };
				g_App.rhi->BindTextureSampler(nullptr, nullptr, 0);
				g_App.rhi->BindConstantBuffer(&objUniforms, sizeof(objUniforms), 1);
				g_App.rhi->BindVertexBuffers(0, vbs, 2);
				g_App.rhi->BindIndexBuffer(item.ib);
				g_App.rhi->DrawIndexed(item.indexCount);
			}
		}

		g_App.rhi->EndFrame();
	}
}

int main()
{
	emscripten_set_canvas_element_size("#canvas", static_cast<int>(g_App.width), static_cast<int>(g_App.height));
	Engine::PlatformPath::SetProjectRoot("/assets");
	Engine::PlatformPath::SetEngineRoot("/assets");

	if (!Engine::ReflectionRegistry::Create())
	{
		std::puts("WebClient: ReflectionRegistry::Create failed.");
		return 1;
	}

	RHIDesc rhiDesc{};
	rhiDesc.windowHandle = const_cast<char*>("#canvas");
	rhiDesc.width = g_App.width;
	rhiDesc.height = g_App.height;
	rhiDesc.isVSync = true;

	Engine::RendererDesc rendererDesc{};
	rendererDesc.rhiType = Engine::ERHIType::WebGPU;
	rendererDesc.rhiDesc = &rhiDesc;

	auto* renderer = Engine::Renderer::Create(&rendererDesc);
	if (!renderer || !renderer->GetRHI())
	{
		std::puts("WebClient: Renderer::Create(WebGPU) failed.");
		return 1;
	}

	g_App.rhi = static_cast<Engine::WebGPURHI*>(renderer->GetRHI());
	g_App.rhi->SetOnDeviceReady([](bool ok)
	{
		if (!ok)
		{
			std::puts("WebClient: WebGPU device ready failed.");
			return;
		}

		std::puts("WebClient: [1] ResourceManager::Create");
		std::fflush(stdout);
		if (!Engine::ResourceManager::Create())
		{
			std::puts("WebClient: ResourceManager::Create failed.");
			return;
		}

		std::puts("WebClient: [2] RegisterBuiltInPrimitiveMeshes");
		std::fflush(stdout);
		auto& rm = Engine::ResourceManager::Get();
		Engine::RegisterBuiltInPrimitiveMeshes(rm);
		Engine::MaterialDesc defaultMatDesc{};
		if (auto* defaultMat = Engine::Material::Create(&defaultMatDesc))
		{
			rm.AddResource<Engine::Material>(L"Engine://Material/DefaultMaterial.bammat.json", defaultMat);
		}
		g_App.fallbackCube = rm.GetResourceHandle<Engine::Mesh>(L"CubeMesh");

		std::puts("WebClient: [3] CreateForwardPipeline");
		std::fflush(stdout);
		if (!CreateForwardPipeline())
		{
			std::puts("WebClient: CreateForwardPipeline failed.");
			return;
		}

		std::puts("WebClient: [4] StartSceneBootstrap (WebManifest / BamPak fetch)");
		std::fflush(stdout);
		StartSceneBootstrap();
	});
	return 0;
}

#endif
