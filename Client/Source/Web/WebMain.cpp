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
#include "RHISampler.h"
#include "RHIShader.h"
#include "RHITexture.h"
#include "ReflectionRegistry.h"
#include "Renderer.h"
#include "RendererDesc.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "SkinnedMeshRendererComponent.h"
#include "SkyAtmosphereComponent.h"
#include "StaticMeshRendererComponent.h"
#include "TerrainComponent.h"
#include "TerrainDataFile.h"
#include "Texture.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "Vertex.h"
#include "WaterBodyComponent.h"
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

struct WebManifest
{
	std::string startupSceneUri;
	std::vector<std::string> paks;
};

namespace
{
	struct GBufferFrameUniforms
	{
		Engine::mat4 viewProj;
	};

	struct ObjectUniforms
	{
		Engine::mat4 world;
		Engine::vec4 baseColor;
		Engine::vec4 pbrParams; // x=roughness, y=metallic, z=hasTex, w=0
	};

	struct PointLightData
	{
		Engine::vec4 posRange;      // xyz=worldPos, w=range
		Engine::vec4 colorIntensity; // rgb=color, w=intensity
	};

	struct LightingUniforms
	{
		Engine::mat4 invViewProj;
		Engine::vec4 cameraPos;      // xyz=camPos, w=timeSec
		Engine::vec4 sunDir;         // xyz=dir, w=0
		Engine::vec4 sunColor;       // rgb=color*intensity, w=1
		Engine::vec4 skyZenith;      // rgb=zenith, w=0
		Engine::vec4 skyHorizon;     // rgb=horizon, w=0
		Engine::vec4 fogParams;      // x=density, y=startDist, z=pointLightCount, w=0
		PointLightData pointLights[8];
	};

	struct WaterUniforms
	{
		Engine::mat4 viewProj;
		Engine::vec4 cameraPos;  // xyz=camPos, w=timeSec
		Engine::vec4 sunDir;     // xyz=dir, w=0
		Engine::vec4 sunColor;   // rgb=color, w=0
		Engine::vec4 skyHorizon; // rgb=horizon, w=0
	};

	struct PostProcessUniforms
	{
		Engine::vec4 params; // x=exposure, y=gamma, z=bloomStrength, w=1/width
		Engine::vec4 texel;  // x=1/width, y=1/height, z=0, w=0
	};

	struct TerrainRenderItem
	{
		Engine::RHIBuffer* posVB = nullptr;
		Engine::RHIBuffer* matVB = nullptr;
		Engine::RHIBuffer* ib = nullptr;
		Engine::uint32 indexCount = 0;
		Engine::mat4 world{ 1.0f };
	};

	struct WebClientApp
	{
		Engine::WebGPURHI* rhi = nullptr;
		Engine::Scene* scene = nullptr;
		Engine::ResourceHandle<Engine::Mesh> fallbackCube;

		Engine::RHITexture* gbufferAlbedo = nullptr;
		Engine::RHITexture* gbufferNormal = nullptr;
		Engine::RHITexture* gbufferWorldPos = nullptr;
		Engine::RHITexture* hdrColor = nullptr;
		Engine::RHITexture* depthTexture = nullptr;
		Engine::RHISampler* linearSampler = nullptr;

		Engine::RHIShader* gbufferVS = nullptr;
		Engine::RHIShader* gbufferPS = nullptr;
		Engine::RHIPipeline* gbufferPipeline = nullptr;

		Engine::RHIShader* fullscreenVS = nullptr;
		Engine::RHIShader* lightingPS = nullptr;
		Engine::RHIPipeline* lightingPipeline = nullptr;

		Engine::RHIShader* waterVS = nullptr;
		Engine::RHIShader* waterPS = nullptr;
		Engine::RHIPipeline* waterPipeline = nullptr;

		Engine::RHIShader* postProcessPS = nullptr;
		Engine::RHIPipeline* postProcessPipeline = nullptr;

		std::vector<TerrainRenderItem> terrainMeshes;
		std::vector<TerrainRenderItem> waterMeshes;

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

		Engine::vec3 sunDir{ 0.4f, -0.75f, 0.52f };
		Engine::vec3 sunColor{ 1.0f, 0.95f, 0.86f };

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
		const float speed = (g_App.keyShift ? 14.0f : 6.0f) * dt;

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
				g_App.sunDir = glm::normalize(Engine::vec3(world[2]));
			}
			g_App.sunColor = light.Color * light.Intensity;
			break;
		}
	}

	void ReleaseTerrainRenderItems(std::vector<TerrainRenderItem>& items)
	{
		for (auto& item : items)
		{
			Engine::Safe_Release(item.posVB);
			Engine::Safe_Release(item.matVB);
			Engine::Safe_Release(item.ib);
		}
		items.clear();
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

		ReleaseTerrainRenderItems(g_App.terrainMeshes);
		ReleaseTerrainRenderItems(g_App.waterMeshes);

		auto terrainView = reg.view<Engine::TransformComponent, Engine::TerrainComponent>();
		for (auto entity : terrainView)
		{
			auto& terrain = terrainView.get<Engine::TerrainComponent>(entity);
			Engine::TerrainDataFile::LoadIfChanged(terrain);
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

					Engine::vec4 color(0.30f, 0.48f, 0.24f, 1.0f);
					if (hasSplat)
					{
						const std::size_t idx = (static_cast<std::size_t>(sz) * stride + sx) * 4u;
						const float w0 = static_cast<float>(terrain.SplatData[idx + 0]) / 255.0f;
						const float w1 = static_cast<float>(terrain.SplatData[idx + 1]) / 255.0f;
						const float w2 = static_cast<float>(terrain.SplatData[idx + 2]) / 255.0f;
						const float w3 = static_cast<float>(terrain.SplatData[idx + 3]) / 255.0f;
						const float wSum = std::max(w0 + w1 + w2 + w3, 0.001f);
						const Engine::vec3 blended = (
							Engine::vec3(0.24f, 0.44f, 0.20f) * w0 +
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

			Engine::mat4 world(1.0f);
			(void)Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world);

			TerrainRenderItem item;
			item.posVB = g_App.rhi->CreateVertexBuffer(
				positions.data(), static_cast<Engine::uint32>(positions.size() * sizeof(Engine::VertexPosition)), sizeof(Engine::VertexPosition));
			item.matVB = g_App.rhi->CreateVertexBuffer(
				materials.data(), static_cast<Engine::uint32>(materials.size() * sizeof(Engine::VertexMaterial)), sizeof(Engine::VertexMaterial));
			item.ib = g_App.rhi->CreateIndexBuffer(
				indices.data(), static_cast<Engine::uint32>(indices.size() * sizeof(Engine::uint32)), sizeof(Engine::uint32));
			item.indexCount = static_cast<Engine::uint32>(indices.size());
			item.world = world;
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

			if (terrain.WaterHeightData.size() >= stride * stride)
			{
				std::vector<Engine::VertexPosition> waterPos;
				std::vector<Engine::VertexMaterial> waterMat;
				std::vector<Engine::uint32> waterIdx;
				for (Engine::uint32 gz = 0; gz + 1u < gridN; ++gz)
				{
					for (Engine::uint32 gx = 0; gx + 1u < gridN; ++gx)
					{
						const Engine::uint32 sx = std::min(gx * step, res);
						const Engine::uint32 sz = std::min(gz * step, res);
						const float wh = terrain.WaterHeightData[static_cast<std::size_t>(sz) * stride + sx];
						if (wh < 0.0f) continue;

						const float u0 = static_cast<float>(sx) / static_cast<float>(res);
						const float v0 = static_cast<float>(sz) / static_cast<float>(res);
						const float u1 = static_cast<float>(std::min((gx + 1u) * step, res)) / static_cast<float>(res);
						const float v1 = static_cast<float>(std::min((gz + 1u) * step, res)) / static_cast<float>(res);
						const float x0 = -halfW + u0 * terrain.Width;
						const float x1 = -halfW + u1 * terrain.Width;
						const float z0 = -halfL + v0 * terrain.Length;
						const float z1 = -halfL + v1 * terrain.Length;
						const float y = wh * terrain.MaxHeight;

						const Engine::uint32 baseV = static_cast<Engine::uint32>(waterPos.size());
						auto toWorldPos = [&](float lx, float ly, float lz) -> Engine::vec3
						{
							return Engine::vec3(world * Engine::vec4(lx, ly, lz, 1.0f));
						};
						waterPos.push_back({ toWorldPos(x0, y, z0) });
						waterPos.push_back({ toWorldPos(x1, y, z0) });
						waterPos.push_back({ toWorldPos(x0, y, z1) });
						waterPos.push_back({ toWorldPos(x1, y, z1) });

						const Engine::vec4 wCol(0.12f, 0.36f, 0.44f, 0.82f);
						waterMat.push_back({ Engine::vec3(0, 1, 0), Engine::vec2(u0, v0), Engine::vec3(1, 0, 0), Engine::vec3(0, 0, 1), wCol });
						waterMat.push_back({ Engine::vec3(0, 1, 0), Engine::vec2(u1, v0), Engine::vec3(1, 0, 0), Engine::vec3(0, 0, 1), wCol });
						waterMat.push_back({ Engine::vec3(0, 1, 0), Engine::vec2(u0, v1), Engine::vec3(1, 0, 0), Engine::vec3(0, 0, 1), wCol });
						waterMat.push_back({ Engine::vec3(0, 1, 0), Engine::vec2(u1, v1), Engine::vec3(1, 0, 0), Engine::vec3(0, 0, 1), wCol });

						waterIdx.push_back(baseV + 0);
						waterIdx.push_back(baseV + 2);
						waterIdx.push_back(baseV + 1);
						waterIdx.push_back(baseV + 1);
						waterIdx.push_back(baseV + 2);
						waterIdx.push_back(baseV + 3);
					}
				}

				if (!waterIdx.empty())
				{
					TerrainRenderItem wItem;
					wItem.posVB = g_App.rhi->CreateVertexBuffer(
						waterPos.data(), static_cast<Engine::uint32>(waterPos.size() * sizeof(Engine::VertexPosition)), sizeof(Engine::VertexPosition));
					wItem.matVB = g_App.rhi->CreateVertexBuffer(
						waterMat.data(), static_cast<Engine::uint32>(waterMat.size() * sizeof(Engine::VertexMaterial)), sizeof(Engine::VertexMaterial));
					wItem.ib = g_App.rhi->CreateIndexBuffer(
						waterIdx.data(), static_cast<Engine::uint32>(waterIdx.size() * sizeof(Engine::uint32)), sizeof(Engine::uint32));
					wItem.indexCount = static_cast<Engine::uint32>(waterIdx.size());
					wItem.world = world;
					if (wItem.posVB && wItem.matVB && wItem.ib)
					{
						g_App.waterMeshes.push_back(wItem);
					}
					else
					{
						Engine::Safe_Release(wItem.posVB);
						Engine::Safe_Release(wItem.matVB);
						Engine::Safe_Release(wItem.ib);
					}
				}
			}
		}

		auto waterBodyView = reg.view<Engine::TransformComponent, Engine::WaterBodyComponent>();
		for (auto entity : waterBodyView)
		{
			const auto& wb = waterBodyView.get<Engine::WaterBodyComponent>(entity);
			if (!wb.IsEnabled || wb.Extent.x <= 0.0f || wb.Extent.y <= 0.0f) continue;

			Engine::mat4 world(1.0f);
			(void)Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world);

			const Engine::uint32 gridN = std::clamp(wb.Subdivisions, 8u, 48u);
			const float halfX = wb.Extent.x * 0.5f;
			const float halfZ = wb.Extent.y * 0.5f;

			std::vector<Engine::VertexPosition> waterPos;
			std::vector<Engine::VertexMaterial> waterMat;
			std::vector<Engine::uint32> waterIdx;
			waterPos.reserve(static_cast<std::size_t>(gridN + 1u) * (gridN + 1u));
			waterMat.reserve(static_cast<std::size_t>(gridN + 1u) * (gridN + 1u));
			waterIdx.reserve(static_cast<std::size_t>(gridN) * gridN * 6u);

			const Engine::vec4 wCol(0.12f, 0.36f, 0.44f, 0.82f);
			for (Engine::uint32 gz = 0; gz <= gridN; ++gz)
			{
				const float v = static_cast<float>(gz) / static_cast<float>(gridN);
				const float lz = -halfZ + v * wb.Extent.y;
				for (Engine::uint32 gx = 0; gx <= gridN; ++gx)
				{
					const float u = static_cast<float>(gx) / static_cast<float>(gridN);
					const float lx = -halfX + u * wb.Extent.x;
					const Engine::vec3 wp = Engine::vec3(world * Engine::vec4(lx, 0.0f, lz, 1.0f));
					waterPos.push_back({ wp });
					waterMat.push_back({ Engine::vec3(0, 1, 0), Engine::vec2(u, v), Engine::vec3(1, 0, 0), Engine::vec3(0, 0, 1), wCol });
				}
			}

			const Engine::uint32 stride = gridN + 1u;
			for (Engine::uint32 gz = 0; gz < gridN; ++gz)
			{
				for (Engine::uint32 gx = 0; gx < gridN; ++gx)
				{
					const Engine::uint32 i0 = gz * stride + gx;
					const Engine::uint32 i1 = i0 + 1u;
					const Engine::uint32 i2 = (gz + 1u) * stride + gx;
					const Engine::uint32 i3 = i2 + 1u;
					waterIdx.push_back(i0);
					waterIdx.push_back(i2);
					waterIdx.push_back(i1);
					waterIdx.push_back(i1);
					waterIdx.push_back(i2);
					waterIdx.push_back(i3);
				}
			}

			TerrainRenderItem wItem;
			wItem.posVB = g_App.rhi->CreateVertexBuffer(
				waterPos.data(), static_cast<Engine::uint32>(waterPos.size() * sizeof(Engine::VertexPosition)), sizeof(Engine::VertexPosition));
			wItem.matVB = g_App.rhi->CreateVertexBuffer(
				waterMat.data(), static_cast<Engine::uint32>(waterMat.size() * sizeof(Engine::VertexMaterial)), sizeof(Engine::VertexMaterial));
			wItem.ib = g_App.rhi->CreateIndexBuffer(
				waterIdx.data(), static_cast<Engine::uint32>(waterIdx.size() * sizeof(Engine::uint32)), sizeof(Engine::uint32));
			wItem.indexCount = static_cast<Engine::uint32>(waterIdx.size());
			wItem.world = world;
			if (wItem.posVB && wItem.matVB && wItem.ib)
			{
				g_App.waterMeshes.push_back(wItem);
			}
			else
			{
				Engine::Safe_Release(wItem.posVB);
				Engine::Safe_Release(wItem.matVB);
				Engine::Safe_Release(wItem.ib);
			}
		}

		std::printf("WebClient: loaded %s (Static=%zu, Skinned=%zu, Terrain=%zu, Water=%zu)\n",
			sourceLabel, staticCount, skinnedCount, g_App.terrainMeshes.size(), g_App.waterMeshes.size());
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

	Engine::RHIShader* CreateWGSLShader(EShaderType type, const char* entryPoint, const char* code)
	{
		RHIShaderDesc desc{};
		desc.shaderType = type;
		desc.entryPoint = entryPoint;
		desc.shaderBytecode.assign(
			reinterpret_cast<const Engine::uint8*>(code),
			reinterpret_cast<const Engine::uint8*>(code) + std::strlen(code));
		return g_App.rhi->CreateShader(desc);
	}

	bool CreateRenderPipelineAndTargets()
	{
		auto createRT = [&](Engine::ETextureFormat fmt, Engine::ETextureUsage usage)
		{
			RHITextureDesc desc{};
			desc.width = g_App.width;
			desc.height = g_App.height;
			desc.format = fmt;
			desc.usage = usage;
			return g_App.rhi->CreateTexture(desc);
		};

		g_App.gbufferAlbedo = createRT(Engine::ETextureFormat::R8G8B8A8_UNORM, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler);
		g_App.gbufferNormal = createRT(Engine::ETextureFormat::R16G16B16A16_FLOAT, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler);
		g_App.gbufferWorldPos = createRT(Engine::ETextureFormat::R16G16B16A16_FLOAT, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler);
		g_App.hdrColor = createRT(Engine::ETextureFormat::R16G16B16A16_FLOAT, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler);
		g_App.depthTexture = createRT(Engine::ETextureFormat::D32_FLOAT, Engine::ETextureUsage::DepthStencilTarget);

		Engine::SamplerDesc sampDesc{};
		g_App.linearSampler = g_App.rhi->CreateSampler(sampDesc);

		static constexpr char kGBufferWGSL[] = R"(
struct FrameUniforms { viewProj : mat4x4<f32>, };
struct ObjectUniforms {
	world : mat4x4<f32>,
	baseColor : vec4<f32>,
	pbrParams : vec4<f32>,
};
@group(0) @binding(0) var<uniform> frame : FrameUniforms;
@group(0) @binding(1) var<uniform> obj : ObjectUniforms;
@group(0) @binding(2) var baseColorTex : texture_2d<f32>;
@group(0) @binding(6) var linearSampler : sampler;

struct VSInput {
	@location(0) pos : vec3<f32>,
	@location(1) normal : vec3<f32>,
	@location(2) color : vec4<f32>,
	@location(3) uv : vec2<f32>,
};
struct VSOutput {
	@builtin(position) pos : vec4<f32>,
	@location(0) worldPos : vec3<f32>,
	@location(1) worldNormal : vec3<f32>,
	@location(2) color : vec3<f32>,
	@location(3) uv : vec2<f32>,
};
struct GBufferOut {
	@location(0) albedoMetallic : vec4<f32>,
	@location(1) normalRoughness : vec4<f32>,
	@location(2) worldPosMask : vec4<f32>,
};

@vertex fn vsMain(input : VSInput) -> VSOutput {
	var out : VSOutput;
	let wp = obj.world * vec4<f32>(input.pos, 1.0);
	out.pos = frame.viewProj * wp;
	out.worldPos = wp.xyz;
	out.worldNormal = normalize((obj.world * vec4<f32>(input.normal, 0.0)).xyz);
	out.color = obj.baseColor.rgb * input.color.rgb;
	out.uv = input.uv;
	return out;
}

@fragment fn fsMain(input : VSOutput) -> GBufferOut {
	let texSample = textureSample(baseColorTex, linearSampler, input.uv).rgb;
	let albedo = input.color * texSample;
	var out : GBufferOut;
	out.albedoMetallic = vec4<f32>(albedo, obj.pbrParams.y);
	out.normalRoughness = vec4<f32>(normalize(input.worldNormal), clamp(obj.pbrParams.x, 0.05, 1.0));
	out.worldPosMask = vec4<f32>(input.worldPos, 1.0);
	return out;
}
)";

		static constexpr char kFullscreenVSWGSL[] = R"(
struct VSOut {
	@builtin(position) pos : vec4<f32>,
	@location(0) uv : vec2<f32>,
};
@vertex fn vsMain(@builtin(vertex_index) vid : u32) -> VSOut {
	var positions = array<vec2<f32>, 3>(vec2<f32>(-1.0, -1.0), vec2<f32>(-1.0, 3.0), vec2<f32>(3.0, -1.0));
	let p = positions[vid];
	var out : VSOut;
	out.pos = vec4<f32>(p, 0.0, 1.0);
	out.uv = vec2<f32>(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
	return out;
}
)";

		static constexpr char kLightingPSWGSL[] = R"(
struct PointLight {
	posRange : vec4<f32>,
	colorIntensity : vec4<f32>,
};
struct LightingUniforms {
	invViewProj : mat4x4<f32>,
	cameraPos : vec4<f32>,
	sunDir : vec4<f32>,
	sunColor : vec4<f32>,
	skyZenith : vec4<f32>,
	skyHorizon : vec4<f32>,
	fogParams : vec4<f32>,
	pointLights : array<PointLight, 8>,
};
@group(0) @binding(0) var<uniform> lightUbo : LightingUniforms;
@group(0) @binding(2) var gAlbedo : texture_2d<f32>;
@group(0) @binding(3) var gNormal : texture_2d<f32>;
@group(0) @binding(4) var gWorldPos : texture_2d<f32>;
@group(0) @binding(6) var linearSampler : sampler;

fn distributionGGX(N : vec3<f32>, H : vec3<f32>, roughness : f32) -> f32 {
	let a = roughness * roughness;
	let a2 = a * a;
	let ndoth = max(dot(N, H), 0.0);
	let denom = (ndoth * ndoth * (a2 - 1.0) + 1.0);
	return a2 / (3.14159265 * denom * denom + 0.0001);
}

fn geometrySchlick(ndotv : f32, roughness : f32) -> f32 {
	let r = roughness + 1.0;
	let k = (r * r) / 8.0;
	return ndotv / (ndotv * (1.0 - k) + k + 0.0001);
}

fn evalSky(rayDir : vec3<f32>, sunDir : vec3<f32>, sunCol : vec3<f32>, zenith : vec3<f32>, horizon : vec3<f32>) -> vec3<f32> {
	let h = clamp(rayDir.y, 0.0, 1.0);
	let skyGrad = mix(horizon, zenith, pow(h, 0.55));
	let sunCos = max(dot(normalize(rayDir), normalize(-sunDir)), 0.0);
	let sunGlow = pow(sunCos, 64.0) * 0.65 + pow(sunCos, 768.0) * 6.0;
	return skyGrad + sunCol * sunGlow;
}

@fragment fn fsMain(@location(0) uv : vec2<f32>) -> @location(0) vec4<f32> {
	let albMet = textureSample(gAlbedo, linearSampler, uv);
	let normRough = textureSample(gNormal, linearSampler, uv);
	let wpMask = textureSample(gWorldPos, linearSampler, uv);
	let ndc = vec4<f32>(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0, 1.0, 1.0);
	let farWorld = lightUbo.invViewProj * ndc;
	let rayDir = normalize(farWorld.xyz / max(farWorld.w, 0.0001) - lightUbo.cameraPos.xyz);
	let skyColor = evalSky(rayDir, lightUbo.sunDir.xyz, lightUbo.sunColor.rgb, lightUbo.skyZenith.rgb, lightUbo.skyHorizon.rgb);

	if (wpMask.a < 0.5) {
		return vec4<f32>(skyColor, 1.0);
	}
	let albedo = albMet.rgb;
	let metallic = albMet.a;
	let N = normalize(normRough.xyz);
	let roughness = clamp(normRough.a, 0.05, 1.0);
	let V = normalize(lightUbo.cameraPos.xyz - wpMask.xyz);
	let F0 = mix(vec3<f32>(0.04), albedo, metallic);

	var Lo = vec3<f32>(0.0);
	{
		let L = normalize(-lightUbo.sunDir.xyz);
		let H = normalize(V + L);
		let ndotl = max(dot(N, L), 0.0);
		let ndotv = max(dot(N, V), 0.001);
		let NDF = distributionGGX(N, H, roughness);
		let G = geometrySchlick(ndotv, roughness) * geometrySchlick(ndotl, roughness);
		let F = F0 + (vec3<f32>(1.0) - F0) * pow(clamp(1.0 - max(dot(H, V), 0.0), 0.0, 1.0), 5.0);
		let spec = (NDF * G * F) / max(4.0 * ndotv * ndotl, 0.001);
		let kD = (vec3<f32>(1.0) - F) * (1.0 - metallic);
		Lo += (kD * albedo / 3.14159265 + spec) * lightUbo.sunColor.rgb * ndotl;
	}

	let pCount = u32(lightUbo.fogParams.z);
	for (var i : u32 = 0u; i < pCount; i = i + 1u) {
		let pl = lightUbo.pointLights[i];
		let toLight = pl.posRange.xyz - wpMask.xyz;
		let dist = length(toLight);
		if (dist < pl.posRange.w && dist > 0.001) {
			let L = toLight / dist;
			let att = clamp(1.0 - dist / pl.posRange.w, 0.0, 1.0);
			let ndotl = max(dot(N, L), 0.0);
			Lo += albedo * pl.colorIntensity.rgb * (pl.colorIntensity.w * att * att * ndotl);
		}
	}

	let ambient = albedo * mix(vec3<f32>(0.14, 0.16, 0.20), lightUbo.skyHorizon.rgb * 0.45, N.y * 0.5 + 0.5);
	var color = ambient + Lo;

	let distCam = length(wpMask.xyz - lightUbo.cameraPos.xyz);
	let fogAmt = 1.0 - exp(-max(distCam - lightUbo.fogParams.y, 0.0) * lightUbo.fogParams.x);
	color = mix(color, lightUbo.skyHorizon.rgb, clamp(fogAmt, 0.0, 0.92));
	return vec4<f32>(color, 1.0);
}
)";

		static constexpr char kWaterWGSL[] = R"(
struct WaterUniforms {
	viewProj : mat4x4<f32>,
	cameraPos : vec4<f32>,
	sunDir : vec4<f32>,
	sunColor : vec4<f32>,
	skyHorizon : vec4<f32>,
};
@group(0) @binding(0) var<uniform> water : WaterUniforms;

struct VSInput {
	@location(0) pos : vec3<f32>,
	@location(1) normal : vec3<f32>,
	@location(2) color : vec4<f32>,
	@location(3) uv : vec2<f32>,
};
struct VSOutput {
	@builtin(position) pos : vec4<f32>,
	@location(0) worldPos : vec3<f32>,
};

@vertex fn vsMain(input : VSInput) -> VSOutput {
	var out : VSOutput;
	out.pos = water.viewProj * vec4<f32>(input.pos, 1.0);
	out.worldPos = input.pos;
	return out;
}

@fragment fn fsMain(input : VSOutput) -> @location(0) vec4<f32> {
	let t = water.cameraPos.w;
	let wx = sin(input.worldPos.x * 0.75 + t * 1.4) * 0.06 + cos(input.worldPos.z * 0.9 - t * 1.1) * 0.05;
	let wz = cos(input.worldPos.z * 0.8 + t * 1.2) * 0.06;
	let N = normalize(vec3<f32>(wx, 1.0, wz));
	let V = normalize(water.cameraPos.xyz - input.worldPos);
	let L = normalize(-water.sunDir.xyz);
	let H = normalize(V + L);
	let fresnel = 0.04 + 0.96 * pow(clamp(1.0 - max(dot(N, V), 0.0), 0.0, 1.0), 4.0);
	let spec = pow(max(dot(N, H), 0.0), 128.0) * 1.5;
	let deepCol = vec3<f32>(0.04, 0.22, 0.30);
	let col = mix(deepCol, water.skyHorizon.rgb * 0.85, fresnel) + water.sunColor.rgb * spec;
	return vec4<f32>(col, 0.78);
}
)";

		static constexpr char kPostProcessPSWGSL[] = R"(
struct PostParams {
	params : vec4<f32>,
	texel : vec4<f32>,
};
@group(0) @binding(0) var<uniform> post : PostParams;
@group(0) @binding(2) var hdrTex : texture_2d<f32>;
@group(0) @binding(6) var linearSampler : sampler;

fn acesFilm(x : vec3<f32>) -> vec3<f32> {
	let a = 2.51;
	let b = 0.03;
	let c = 2.43;
	let d = 0.59;
	let e = 0.14;
	return clamp((x * (a * x + b)) / (x * (c * x + d) + e), vec3<f32>(0.0), vec3<f32>(1.0));
}

@fragment fn fsMain(@location(0) uv : vec2<f32>) -> @location(0) vec4<f32> {
	let hdr = textureSample(hdrTex, linearSampler, uv).rgb;
	let dx = post.texel.x * 2.5;
	let dy = post.texel.y * 2.5;
	var bloom = max(hdr - vec3<f32>(1.0), vec3<f32>(0.0));
	bloom += max(textureSample(hdrTex, linearSampler, uv + vec2<f32>(dx, 0.0)).rgb - vec3<f32>(1.0), vec3<f32>(0.0));
	bloom += max(textureSample(hdrTex, linearSampler, uv + vec2<f32>(-dx, 0.0)).rgb - vec3<f32>(1.0), vec3<f32>(0.0));
	bloom += max(textureSample(hdrTex, linearSampler, uv + vec2<f32>(0.0, dy)).rgb - vec3<f32>(1.0), vec3<f32>(0.0));
	bloom += max(textureSample(hdrTex, linearSampler, uv + vec2<f32>(0.0, -dy)).rgb - vec3<f32>(1.0), vec3<f32>(0.0));
	bloom *= 0.2 * post.params.z;

	let mapped = acesFilm((hdr + bloom) * post.params.x);
	let gamma = pow(mapped, vec3<f32>(1.0 / post.params.y));
	return vec4<f32>(gamma, 1.0);
}
)";

		g_App.gbufferVS = CreateWGSLShader(EShaderType::Vertex, "vsMain", kGBufferWGSL);
		g_App.gbufferPS = CreateWGSLShader(EShaderType::Fragment, "fsMain", kGBufferWGSL);
		g_App.fullscreenVS = CreateWGSLShader(EShaderType::Vertex, "vsMain", kFullscreenVSWGSL);
		g_App.lightingPS = CreateWGSLShader(EShaderType::Fragment, "fsMain", kLightingPSWGSL);
		g_App.waterVS = CreateWGSLShader(EShaderType::Vertex, "vsMain", kWaterWGSL);
		g_App.waterPS = CreateWGSLShader(EShaderType::Fragment, "fsMain", kWaterWGSL);
		g_App.postProcessPS = CreateWGSLShader(EShaderType::Fragment, "fsMain", kPostProcessPSWGSL);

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

		RHIPipelineDesc gbDesc{};
		gbDesc.pipelineType = Engine::EPipelineType::Graphics;
		gbDesc.cullMode = Engine::ECullMode::Back;
		gbDesc.frontFace = Engine::EFrontFace::Clockwise;
		gbDesc.vertexShader = g_App.gbufferVS;
		gbDesc.pixelShader = g_App.gbufferPS;
		gbDesc.colorAttachmentCount = 3;
		gbDesc.colorAttachmentFormats[0] = Engine::ETextureFormat::R8G8B8A8_UNORM;
		gbDesc.colorAttachmentFormats[1] = Engine::ETextureFormat::R16G16B16A16_FLOAT;
		gbDesc.colorAttachmentFormats[2] = Engine::ETextureFormat::R16G16B16A16_FLOAT;
		gbDesc.depthStencilAttachmentFormat = Engine::ETextureFormat::D32_FLOAT;
		gbDesc.depthStencilState.depthTestEnable = true;
		gbDesc.depthStencilState.depthWriteEnable = true;
		gbDesc.inputLayouts = { posLayout, matLayout };
		g_App.gbufferPipeline = g_App.rhi->CreatePipeline(gbDesc);

		RHIPipelineDesc lightDesc{};
		lightDesc.pipelineType = Engine::EPipelineType::Graphics;
		lightDesc.cullMode = Engine::ECullMode::None;
		lightDesc.vertexShader = g_App.fullscreenVS;
		lightDesc.pixelShader = g_App.lightingPS;
		lightDesc.colorAttachmentCount = 1;
		lightDesc.colorAttachmentFormats[0] = Engine::ETextureFormat::R16G16B16A16_FLOAT;
		lightDesc.depthStencilAttachmentFormat = Engine::ETextureFormat::UNKNOWN;
		lightDesc.depthStencilState.depthTestEnable = false;
		lightDesc.depthStencilState.depthWriteEnable = false;
		g_App.lightingPipeline = g_App.rhi->CreatePipeline(lightDesc);

		RHIPipelineDesc waterDesc{};
		waterDesc.pipelineType = Engine::EPipelineType::Graphics;
		waterDesc.cullMode = Engine::ECullMode::None;
		waterDesc.blendState = Engine::BlendState(Engine::EBlendMode::AlphaBlend);
		waterDesc.vertexShader = g_App.waterVS;
		waterDesc.pixelShader = g_App.waterPS;
		waterDesc.colorAttachmentCount = 1;
		waterDesc.colorAttachmentFormats[0] = Engine::ETextureFormat::R16G16B16A16_FLOAT;
		waterDesc.depthStencilAttachmentFormat = Engine::ETextureFormat::D32_FLOAT;
		waterDesc.depthStencilState.depthTestEnable = true;
		waterDesc.depthStencilState.depthWriteEnable = false;
		waterDesc.inputLayouts = { posLayout, matLayout };
		g_App.waterPipeline = g_App.rhi->CreatePipeline(waterDesc);

		RHIPipelineDesc ppDesc{};
		ppDesc.pipelineType = Engine::EPipelineType::Graphics;
		ppDesc.cullMode = Engine::ECullMode::None;
		ppDesc.vertexShader = g_App.fullscreenVS;
		ppDesc.pixelShader = g_App.postProcessPS;
		ppDesc.colorAttachmentCount = 1;
		ppDesc.colorAttachmentFormats[0] = g_App.rhi->GetSwapChainFormat();
		ppDesc.depthStencilAttachmentFormat = Engine::ETextureFormat::UNKNOWN;
		ppDesc.depthStencilState.depthTestEnable = false;
		ppDesc.depthStencilState.depthWriteEnable = false;
		g_App.postProcessPipeline = g_App.rhi->CreatePipeline(ppDesc);

		return g_App.gbufferAlbedo && g_App.gbufferNormal && g_App.gbufferWorldPos &&
			g_App.hdrColor && g_App.depthTexture && g_App.linearSampler &&
			g_App.gbufferPipeline && g_App.lightingPipeline && g_App.waterPipeline && g_App.postProcessPipeline;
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

		static bool s_LoggedFirstFrame = false;
		auto logStep = [&](const char* step)
		{
			if (!s_LoggedFirstFrame)
			{
				std::printf("WebClient: [Frame0] %s\n", step);
				std::fflush(stdout);
			}
		};

		logStep("BeginFrame");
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
		const Engine::mat4 viewProj = proj * view;

		// ── Pass 1: G-Buffer MRT ──
		logStep("Pass1(GBuffer)");
		for (Engine::uint32 s = 0; s < 4u; ++s)
		{
			g_App.rhi->BindTextureSampler(nullptr, g_App.linearSampler, s);
		}
		Engine::RHITexture* gbufferTargets[3] = { g_App.gbufferAlbedo, g_App.gbufferNormal, g_App.gbufferWorldPos };
		g_App.rhi->BindRenderTargets(3, gbufferTargets, g_App.depthTexture);
		g_App.rhi->ClearRenderTarget(g_App.gbufferAlbedo, Engine::vec4(0.0f));
		g_App.rhi->ClearDepthStencil(g_App.depthTexture, 1.0f, 0);

		GBufferFrameUniforms gbFrame{ viewProj };
		g_App.rhi->BindPipeline(g_App.gbufferPipeline);
		g_App.rhi->BindConstantBuffer(&gbFrame, sizeof(gbFrame), 0);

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
				Engine::vec4 pbrParams(0.65f, 0.0f, 0.0f, 0.0f);
				Engine::RHITexture* albedoRhiTex = nullptr;
				if (mat)
				{
					Engine::MaterialConstants mc{};
					mat->BuildMaterialConstants(mc);
					pbrParams.x = mc.roughness;
					pbrParams.y = mc.metallic;

					Engine::Texture* tex = mat->GetTextureBySlot(0);
					if (!tex) tex = mat->GetTexture("AlbedoMap");
					if (!tex) tex = mat->GetTexture("BaseColorMap");
					if (tex && tex->GetRHITexture())
					{
						albedoRhiTex = tex->GetRHITexture();
						baseColor = mc.baseColor;
						pbrParams.z = 1.0f;
					}
					else if (glm::length(Engine::vec3(mc.baseColor) - Engine::vec3(1.0f)) > 0.01f)
					{
						baseColor = mc.baseColor;
					}
				}

				ObjectUniforms objUniforms{ world, baseColor, pbrParams };
				Engine::RHIBuffer* vbs[2] = { posVB, matVB };
				g_App.rhi->BindTextureSampler(albedoRhiTex, g_App.linearSampler, 0);
				g_App.rhi->BindConstantBuffer(&objUniforms, sizeof(objUniforms), 1);
				g_App.rhi->BindVertexBuffers(0, vbs, 2);
				g_App.rhi->BindIndexBuffer(ib);
				g_App.rhi->DrawIndexed(indexCount);
			};

			auto staticView = reg.view<Engine::TransformComponent, Engine::StaticMeshRendererComponent>();
			for (auto entity : staticView)
			{
				if (reg.all_of<Engine::SkyAtmosphereComponent>(entity)) continue;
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
				ObjectUniforms objUniforms{ item.world, Engine::vec4(1.0f), Engine::vec4(0.85f, 0.0f, 0.0f, 0.0f) };
				Engine::RHIBuffer* vbs[2] = { item.posVB, item.matVB };
				g_App.rhi->BindTextureSampler(nullptr, g_App.linearSampler, 0);
				g_App.rhi->BindConstantBuffer(&objUniforms, sizeof(objUniforms), 1);
				g_App.rhi->BindVertexBuffers(0, vbs, 2);
				g_App.rhi->BindIndexBuffer(item.ib);
				g_App.rhi->DrawIndexed(item.indexCount);
			}
		}

		// ── Pass 2: Deferred PBR Lighting + Atmospheric Sky & Fog -> hdrColor ──
		logStep("Pass2(Lighting)");
		LightingUniforms lightUbo{};
		lightUbo.invViewProj = glm::inverse(viewProj);
		lightUbo.cameraPos = Engine::vec4(g_App.camPos, static_cast<float>(nowMs * 0.001));
		lightUbo.sunDir = Engine::vec4(g_App.sunDir, 0.0f);
		lightUbo.sunColor = Engine::vec4(g_App.sunColor, 1.0f);
		lightUbo.skyZenith = Engine::vec4(0.14f, 0.34f, 0.72f, 0.0f);
		lightUbo.skyHorizon = Engine::vec4(0.56f, 0.72f, 0.88f, 0.0f);
		lightUbo.fogParams = Engine::vec4(0.0045f, 35.0f, 0.0f, 0.0f);

		if (g_App.scene)
		{
			auto& reg = g_App.scene->GetRegistry();
			auto lightView = reg.view<Engine::LightComponent, Engine::TransformComponent>();
			Engine::uint32 pCount = 0;
			for (auto entity : lightView)
			{
				if (pCount >= 8u) break;
				const auto& light = lightView.get<Engine::LightComponent>(entity);
				if (!light.IsEnabled || light.LightType == Engine::ELightType::Directional) continue;
				Engine::mat4 world(1.0f);
				(void)Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world);
				lightUbo.pointLights[pCount].posRange = Engine::vec4(Engine::vec3(world[3]), std::max(light.Range, 0.1f));
				lightUbo.pointLights[pCount].colorIntensity = Engine::vec4(light.Color, light.Intensity);
				++pCount;
			}
			lightUbo.fogParams.z = static_cast<float>(pCount);
		}

		g_App.rhi->BindRenderTarget(g_App.hdrColor, nullptr);
		g_App.rhi->ClearRenderTarget(g_App.hdrColor, Engine::vec4(0.0f, 0.0f, 0.0f, 1.0f));
		g_App.rhi->BindPipeline(g_App.lightingPipeline);
		g_App.rhi->BindConstantBuffer(&lightUbo, sizeof(lightUbo), 0);
		g_App.rhi->BindTextureSampler(g_App.gbufferAlbedo, g_App.linearSampler, 0);
		g_App.rhi->BindTextureSampler(g_App.gbufferNormal, g_App.linearSampler, 1);
		g_App.rhi->BindTextureSampler(g_App.gbufferWorldPos, g_App.linearSampler, 2);
		g_App.rhi->Draw(3);

		// ── Pass 3: Forward Translucent Water -> hdrColor ──
		if (!g_App.waterMeshes.empty())
		{
			logStep("Pass3(Water)");
			WaterUniforms waterUbo{};
			waterUbo.viewProj = viewProj;
			waterUbo.cameraPos = Engine::vec4(g_App.camPos, static_cast<float>(nowMs * 0.001));
			waterUbo.sunDir = Engine::vec4(g_App.sunDir, 0.0f);
			waterUbo.sunColor = Engine::vec4(g_App.sunColor, 0.0f);
			waterUbo.skyHorizon = lightUbo.skyHorizon;

			g_App.rhi->BindRenderTarget(g_App.hdrColor, g_App.depthTexture);
			g_App.rhi->BindPipeline(g_App.waterPipeline);
			g_App.rhi->BindConstantBuffer(&waterUbo, sizeof(waterUbo), 0);
			for (const auto& wItem : g_App.waterMeshes)
			{
				Engine::RHIBuffer* vbs[2] = { wItem.posVB, wItem.matVB };
				g_App.rhi->BindVertexBuffers(0, vbs, 2);
				g_App.rhi->BindIndexBuffer(wItem.ib);
				g_App.rhi->DrawIndexed(wItem.indexCount);
			}
		}

		// ── Pass 4: HDR Bloom + ACES Tone Mapping + Gamma -> BackBuffer ──
		logStep("Pass4(PostProcess)");
		PostProcessUniforms postUbo{};
		postUbo.params = Engine::vec4(1.05f, 2.2f, 0.35f, 0.0f);
		postUbo.texel = Engine::vec4(1.0f / static_cast<float>(g_App.width), 1.0f / static_cast<float>(g_App.height), 0.0f, 0.0f);

		g_App.rhi->BindRenderTarget(g_App.rhi->GetBackBuffer(), nullptr);
		g_App.rhi->ClearRenderTarget(g_App.rhi->GetBackBuffer(), Engine::vec4(0.0f, 0.0f, 0.0f, 1.0f));
		g_App.rhi->BindPipeline(g_App.postProcessPipeline);
		g_App.rhi->BindConstantBuffer(&postUbo, sizeof(postUbo), 0);
		g_App.rhi->BindTextureSampler(g_App.hdrColor, g_App.linearSampler, 0);
		g_App.rhi->Draw(3);

		logStep("EndFrame");
		g_App.rhi->EndFrame();
		s_LoggedFirstFrame = true;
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

		std::puts("WebClient: [3] CreateDeferredPBRAndPostProcess");
		std::fflush(stdout);
		if (!CreateRenderPipelineAndTargets())
		{
			std::puts("WebClient: CreateRenderPipelineAndTargets failed.");
			return;
		}

		std::puts("WebClient: [4] StartSceneBootstrap (WebManifest / BamPak fetch)");
		std::fflush(stdout);
		StartSceneBootstrap();
	});
	return 0;
}

#endif
