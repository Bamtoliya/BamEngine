#if defined(__EMSCRIPTEN__)

#include "WebGPURHI.h"
#include "BuiltInPrimitiveMeshes.h"
#include "CameraComponent.h"
#include "FlagComponent.h"
#include "FluidSmokeVolumeComponent.h"
#include "LightComponent.h"
#include "LocalFogVolumeComponent.h"
#include "Material.h"
#include "Mesh.h"
#include "Model.h"
#include "PakArchive.h"
#include "ParticleFluidVolumeComponent.h"
#include "PlatformPath.h"
#include "PostProcessComponent.h"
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
#include "TerrainLayerAsset.h"
#include "TerrainUtility.h"
#include "Texture.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "Vertex.h"
#include "VolumetricCloudComponent.h"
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

struct WebPPParams
{
	float FogDensity = 0.025f;
	float FogHeight = 0.0f;
	float HeightFalloff = 0.15f;
	float MaxDistance = 80.0f;
	float SunScattering = 0.35f;
	std::vector<float> FogColor;
	float Exposure = 1.0f;
	float Gamma = 2.2f;
	float Intensity = 1.0f;
};

struct WebPPEffect
{
	bool Enabled = false;
	std::string Name;
	WebPPParams Parameters;
};

struct WebPPSettings
{
	std::vector<WebPPEffect> Effects;
};

namespace
{
	struct GBufferFrameUniforms
	{
		Engine::mat4 viewProj;
		Engine::vec4 cameraPos; // xyz=camPos, w=timeSec
	};

	struct ShadowFrameUniforms
	{
		Engine::mat4 lightViewProj;
	};

	struct ShadowObjectUniforms
	{
		Engine::mat4 world;
	};

	struct ObjectUniforms
	{
		Engine::mat4 world;
		Engine::vec4 baseColor;
		Engine::vec4 pbrParams; // x=roughness, y=metallic, z=hasTex, w=alphaCutout
	};

	struct TerrainUniforms
	{
		Engine::mat4 world;
		Engine::vec4 layerTiling;
		Engine::vec4 layerHasTex;
	};

	struct PointLightData
	{
		Engine::vec4 posRange;      // xyz=worldPos, w=range
		Engine::vec4 colorIntensity; // rgb=color, w=intensity
	};

	struct FogVolumeData
	{
		Engine::vec4 posRadius;    // xyz=worldPos, w=radius
		Engine::vec4 colorDensity; // rgb=color, w=density
	};

	struct LightingUniforms
	{
		Engine::mat4 invViewProj;
		Engine::mat4 lightViewProj;
		Engine::vec4 cameraPos;       // xyz=camPos, w=timeSec
		Engine::vec4 sunDir;          // xyz=dir, w=0
		Engine::vec4 sunColor;        // rgb=color*intensity, w=1
		Engine::vec4 skyZenith;       // rgb=zenith, w=0
		Engine::vec4 skyHorizon;      // rgb=horizon, w=0
		Engine::vec4 fogParams;       // x=aerialDensity, y=aerialStartDist, z=pointLightCount, w=fogVolumeCount
		Engine::vec4 cloudParams;     // x=coverage, y=density, z=windSpeed, w=detailErosion
		Engine::vec4 cloudAltitude;   // x=bottomAlt, y=layerHeight, z=0, w=0
		Engine::vec4 heightFogColor;  // rgb=linearFogColor, w=sunScattering
		Engine::vec4 heightFogParams; // x=fogDensity, y=fogHeight, z=heightFalloff, w=maxDistance
		PointLightData pointLights[8];
		FogVolumeData fogVolumes[4];
	};

	struct WaterUniforms
	{
		Engine::mat4 viewProj;
		Engine::mat4 lightViewProj;
		Engine::vec4 cameraPos;       // xyz=camPos, w=timeSec
		Engine::vec4 sunDir;          // xyz=dir, w=0
		Engine::vec4 sunColor;        // rgb=color, w=0
		Engine::vec4 skyHorizon;      // rgb=horizon, w=0
		Engine::vec4 fogParams;       // x=aerialDensity, y=aerialStartDist, z=0, w=0
		Engine::vec4 screenTexel;     // x=1/width, y=1/height, z=0, w=0
		Engine::vec4 heightFogColor;  // rgb=linearFogColor, w=sunScattering
		Engine::vec4 heightFogParams; // x=fogDensity, y=fogHeight, z=heightFalloff, w=maxDistance
	};

	struct WaterfallUniforms
	{
		Engine::mat4 viewProj;
		Engine::vec4 cameraPos;   // xyz=camPos, w=timeSec
		Engine::vec4 sunColor;    // rgb=color, w=scrollSpeed
		Engine::vec4 liquidColor; // rgb=liquidTint, w=opacity
		Engine::vec4 skyHorizon;  // rgb=horizon, w=0
		Engine::vec4 fogParams;   // x=density, y=startDist, z=0, w=0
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
		Engine::RHITexture* layerAlbedos[4] = { nullptr, nullptr, nullptr, nullptr };
		Engine::vec4 layerTiling{ 8.0f, 8.0f, 8.0f, 8.0f };
		Engine::vec4 layerHasTex{ 0.0f, 0.0f, 0.0f, 0.0f };
	};

	struct FoliageInstanceData
	{
		Engine::vec4 col0;
		Engine::vec4 col1;
		Engine::vec4 col2;
		Engine::vec4 col3;
		Engine::vec4 tintWind; // rgb=tint, w=windStrength
	};

	struct InstancedDrawBatch
	{
		Engine::Mesh* mesh = nullptr;
		Engine::MaterialInterface* mat = nullptr;
		Engine::RHIBuffer* instanceVB = nullptr;
		Engine::uint32 instanceCount = 0;
		bool doubleSided = false;
		bool alphaCutout = false;
		bool castShadow = true;
		bool isGrass = false;
		bool ownsMesh = false;
	};

	struct WaterfallRenderItem
	{
		Engine::RHIBuffer* posVB = nullptr;
		Engine::RHIBuffer* matVB = nullptr;
		Engine::RHIBuffer* ib = nullptr;
		Engine::uint32 indexCount = 0;
		Engine::vec3 liquidColor{ 0.12f, 0.42f, 0.52f };
		float opacity = 0.76f;
		float scrollSpeed = 2.8f;
	};

	struct WebClientApp
	{
		Engine::WebGPURHI* rhi = nullptr;
		Engine::Scene* scene = nullptr;
		Engine::ResourceHandle<Engine::Mesh> fallbackCube;

		Engine::RHITexture* shadowColor = nullptr;
		Engine::RHITexture* shadowDepth = nullptr;
		Engine::RHITexture* gbufferAlbedo = nullptr;
		Engine::RHITexture* gbufferNormal = nullptr;
		Engine::RHITexture* gbufferWorldPos = nullptr;
		Engine::RHITexture* hdrColor = nullptr;
		Engine::RHITexture* depthTexture = nullptr;
		Engine::RHISampler* linearSampler = nullptr;
		Engine::RHISampler* anisoWrapSampler = nullptr;

		Engine::RHIShader* shadowVS = nullptr;
		Engine::RHIShader* shadowPS = nullptr;
		Engine::RHIPipeline* shadowPipeline = nullptr;

		Engine::RHIShader* instancedShadowVS = nullptr;
		Engine::RHIPipeline* instancedShadowPipeline = nullptr;

		Engine::RHIShader* gbufferVS = nullptr;
		Engine::RHIShader* gbufferPS = nullptr;
		Engine::RHIPipeline* gbufferPipeline = nullptr;
		Engine::RHIPipeline* gbufferDoubleSidedPipeline = nullptr;

		Engine::RHIShader* instancedGBufferVS = nullptr;
		Engine::RHIShader* instancedGBufferPS = nullptr;
		Engine::RHIPipeline* instancedGBufferPipeline = nullptr;
		Engine::RHIPipeline* instancedGBufferDoubleSidedPipeline = nullptr;

		Engine::RHIShader* terrainGBufferVS = nullptr;
		Engine::RHIShader* terrainGBufferPS = nullptr;
		Engine::RHIPipeline* terrainGBufferPipeline = nullptr;

		Engine::RHIShader* fullscreenVS = nullptr;
		Engine::RHIShader* lightingPS = nullptr;
		Engine::RHIPipeline* lightingPipeline = nullptr;

		Engine::RHIShader* waterVS = nullptr;
		Engine::RHIShader* waterPS = nullptr;
		Engine::RHIPipeline* waterPipeline = nullptr;

		Engine::RHIShader* waterfallVS = nullptr;
		Engine::RHIShader* waterfallPS = nullptr;
		Engine::RHIPipeline* waterfallPipeline = nullptr;

		Engine::RHIShader* postProcessPS = nullptr;
		Engine::RHIPipeline* postProcessPipeline = nullptr;

		std::vector<TerrainRenderItem> terrainMeshes;
		std::vector<TerrainRenderItem> waterMeshes;
		std::vector<InstancedDrawBatch> instancedBatches;
		std::vector<WaterfallRenderItem> waterfallMeshes;
		Engine::vec3 sceneCenter{ 0.0f, 0.0f, 0.0f };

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

		Engine::vec3 sunDir{ -0.839f, -0.472f, 0.272f };
		Engine::vec3 sunColor{ 2.35f, 2.05f, 1.82f };
		Engine::vec3 skyZenith{ 0.055f, 0.125f, 0.195f };
		Engine::vec3 skyHorizon{ 0.165f, 0.215f, 0.235f };
		Engine::vec4 cloudParams{ 0.50f, 0.15f, 35.0f, 0.80f };
		Engine::vec4 cloudAltitude{ 1500.0f, 2500.0f, 0.0f, 0.0f };
		bool heightFogEnabled = true;
		Engine::vec3 heightFogColorSrgb{ 0.67f, 0.75f, 0.81f };
		float heightFogDensity = 0.025f;
		float heightFogHeight = 0.0f;
		float heightFogFalloff = 0.15f;
		float heightFogMaxDist = 80.0f;
		float heightFogSunScattering = 0.35f;
		float ppExposure = 1.0f;
		float ppGamma = 2.2f;
		float ppBloomStrength = 0.0f;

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

	bool IsEntityActiveAndVisible(const entt::registry& reg, entt::entity entity)
	{
		if (const auto* flag = reg.try_get<Engine::FlagComponent>(entity))
		{
			return flag->IsActiveInHierarchy() && flag->IsVisibleInHierarchy();
		}
		return true;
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

		bool sunFromSky = false;
		auto skyView = reg.view<Engine::SkyAtmosphereComponent>();
		for (auto entity : skyView)
		{
			if (!IsEntityActiveAndVisible(reg, entity)) continue;
			const auto& sky = skyView.get<Engine::SkyAtmosphereComponent>(entity);
			if (!sky.IsEnabled) continue;
			auto toLinear = [](const Engine::vec3& c)
			{
				return Engine::vec3(
					std::pow(std::max(c.r, 0.0f), 2.2f),
					std::pow(std::max(c.g, 0.0f), 2.2f),
					std::pow(std::max(c.b, 0.0f), 2.2f));
			};
			g_App.skyZenith = toLinear(sky.ZenithColor) * 0.32f;
			g_App.skyHorizon = toLinear(sky.HorizonColor) * 0.34f;
			const Engine::vec3 toSun = sky.GetSunDirection();
			if (toSun.y > 0.05f)
			{
				g_App.sunDir = -toSun;
				sunFromSky = true;
			}
			break;
		}

		auto cloudView = reg.view<Engine::VolumetricCloudComponent>();
		for (auto entity : cloudView)
		{
			if (!IsEntityActiveAndVisible(reg, entity)) continue;
			const auto& cl = cloudView.get<Engine::VolumetricCloudComponent>(entity);
			if (!cl.IsEnabled) continue;
			g_App.cloudParams = Engine::vec4(cl.CloudCoverage, cl.CloudDensity, cl.WindSpeed, cl.DetailErosionStrength);
			g_App.cloudAltitude = Engine::vec4(cl.LayerBottomAltitude, cl.LayerHeight, 0.0f, 0.0f);
			break;
		}

		auto ppView = reg.view<Engine::PostProcessComponent>();
		for (auto entity : ppView)
		{
			if (!IsEntityActiveAndVisible(reg, entity)) continue;
			const auto& pp = ppView.get<Engine::PostProcessComponent>(entity);
			if (!pp.IsEnabled || pp.PipelineSettings.empty()) continue;
			WebPPSettings settings{};
			if (!glz::read<glz::opts{.error_on_unknown_keys = false}>(settings, pp.PipelineSettings))
			{
				for (const auto& eff : settings.Effects)
				{
					if (eff.Name == "Volumetric Atmosphere")
					{
						g_App.heightFogEnabled = eff.Enabled;
						g_App.heightFogDensity = eff.Parameters.FogDensity;
						g_App.heightFogHeight = eff.Parameters.FogHeight;
						g_App.heightFogFalloff = eff.Parameters.HeightFalloff;
						g_App.heightFogMaxDist = eff.Parameters.MaxDistance;
						g_App.heightFogSunScattering = eff.Parameters.SunScattering;
						if (eff.Parameters.FogColor.size() >= 3u)
						{
							g_App.heightFogColorSrgb = Engine::vec3(
								eff.Parameters.FogColor[0], eff.Parameters.FogColor[1], eff.Parameters.FogColor[2]);
						}
					}
					else if (eff.Name == "Tone Mapping (ACES)" && eff.Enabled)
					{
						g_App.ppExposure = eff.Parameters.Exposure;
						g_App.ppGamma = eff.Parameters.Gamma;
					}
					else if (eff.Name == "Bloom")
					{
						g_App.ppBloomStrength = eff.Enabled ? (eff.Parameters.Intensity * 0.25f) : 0.0f;
					}
				}
			}
			break;
		}

		auto lightView = reg.view<Engine::LightComponent, Engine::TransformComponent>();
		for (auto entity : lightView)
		{
			if (!IsEntityActiveAndVisible(reg, entity)) continue;
			const auto& light = lightView.get<Engine::LightComponent>(entity);
			if (!light.IsEnabled || light.LightType != Engine::ELightType::Directional) continue;

			if (!sunFromSky)
			{
				Engine::mat4 world(1.0f);
				if (Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world))
				{
					Engine::vec3 dir = glm::normalize(Engine::vec3(world[2]));
					if (dir.y > 0.15f) dir = -dir;
					if (dir.y > -0.25f)
					{
						dir.y = -0.45f;
						dir = glm::normalize(dir);
					}
					g_App.sunDir = dir;
				}
			}
			g_App.sunColor = light.Color * std::clamp(light.Intensity * 2.15f, 1.9f, 2.85f);
			break;
		}
	}

	Engine::mat4 BuildFoliageLocalMatrix(const Engine::TerrainFoliageInstance& inst)
	{
		Engine::vec3 up = inst.LocalNormal;
		const float upLenSq = glm::dot(up, up);
		up = upLenSq > 1e-6f ? (up * glm::inversesqrt(upLenSq)) : Engine::vec3(0.0f, 1.0f, 0.0f);

		const Engine::vec3 refForward(std::sin(inst.Yaw), 0.0f, std::cos(inst.Yaw));
		Engine::vec3 right = glm::cross(up, refForward);
		const float rightLenSq = glm::dot(right, right);
		if (rightLenSq < 1e-6f) right = Engine::vec3(1.0f, 0.0f, 0.0f);
		else right *= glm::inversesqrt(rightLenSq);
		const Engine::vec3 forward = glm::normalize(glm::cross(right, up));

		Engine::mat4 m(1.0f);
		m[0] = Engine::vec4(right * inst.Scale, 0.0f);
		m[1] = Engine::vec4(up * inst.Scale, 0.0f);
		m[2] = Engine::vec4(forward * inst.Scale, 0.0f);
		m[3] = Engine::vec4(inst.LocalPosition, 1.0f);
		return m;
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

	void ReleaseInstancedBatches(std::vector<InstancedDrawBatch>& batches)
	{
		for (auto& b : batches)
		{
			Engine::Safe_Release(b.instanceVB);
			if (b.ownsMesh && b.mesh)
			{
				b.mesh->Free();
				delete b.mesh;
				b.mesh = nullptr;
			}
		}
		batches.clear();
	}

	void ReleaseWaterfalls(std::vector<WaterfallRenderItem>& items)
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
		ReleaseInstancedBatches(g_App.instancedBatches);
		ReleaseWaterfalls(g_App.waterfallMeshes);

		Engine::vec3 centerAccum(0.0f);
		std::size_t centerCount = 0;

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

					Engine::vec4 splatWeights(1.0f, 0.0f, 0.0f, 0.0f);
					if (hasSplat)
					{
						const std::size_t idx = (static_cast<std::size_t>(sz) * stride + sx) * 4u;
						const float w0 = static_cast<float>(terrain.SplatData[idx + 0]) / 255.0f;
						const float w1 = static_cast<float>(terrain.SplatData[idx + 1]) / 255.0f;
						const float w2 = static_cast<float>(terrain.SplatData[idx + 2]) / 255.0f;
						const float w3 = static_cast<float>(terrain.SplatData[idx + 3]) / 255.0f;
						const float wSum = std::max(w0 + w1 + w2 + w3, 0.001f);
						splatWeights = Engine::vec4(w0, w1, w2, w3) / wSum;
					}
					materials.push_back({ normal, Engine::vec2(u, v), Engine::vec3(1, 0, 0), Engine::vec3(0, 0, 1), splatWeights });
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
			centerAccum += Engine::vec3(world[3]);
			++centerCount;

			TerrainRenderItem item;
			item.posVB = g_App.rhi->CreateVertexBuffer(
				positions.data(), static_cast<Engine::uint32>(positions.size() * sizeof(Engine::VertexPosition)), sizeof(Engine::VertexPosition));
			item.matVB = g_App.rhi->CreateVertexBuffer(
				materials.data(), static_cast<Engine::uint32>(materials.size() * sizeof(Engine::VertexMaterial)), sizeof(Engine::VertexMaterial));
			item.ib = g_App.rhi->CreateIndexBuffer(
				indices.data(), static_cast<Engine::uint32>(indices.size() * sizeof(Engine::uint32)), sizeof(Engine::uint32));
			item.indexCount = static_cast<Engine::uint32>(indices.size());
			item.world = world;
			for (Engine::uint32 li = 0; li < 4u && li < terrain.Layers.size(); ++li)
			{
				if (const auto* layerAsset = terrain.Layers[li].Layer.Get())
				{
					const auto& settings = layerAsset->GetSettings();
					item.layerTiling[li] = std::max(settings.Tiling, 0.25f);
					if (Engine::Texture* tex = settings.Albedo.Get())
					{
						if (tex->GetRHITexture())
						{
							item.layerAlbedos[li] = tex->GetRHITexture();
							item.layerHasTex[li] = 1.0f;
						}
					}
				}
			}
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

			// ── Exact PC Foliage Placement + GPU Instancing ──
			const Engine::vec4 fullRect(0.0f, 0.0f, terrain.Width, terrain.Length);
			std::vector<Engine::TerrainFoliageInstance> tileInstances;
			if (!terrain.FoliageLayers.empty() && Engine::TerrainUtility::GenerateFoliageInstances(terrain, tileInstances, &fullRect))
			{
				std::vector<std::vector<const Engine::TerrainFoliageInstance*>> byLayer(terrain.FoliageLayers.size());
				for (const auto& inst : tileInstances)
				{
					if (inst.LayerIndex < byLayer.size())
					{
						byLayer[inst.LayerIndex].push_back(&inst);
					}
				}

				auto pushInstancedBatch = [&](Engine::Mesh* mesh, Engine::MaterialInterface* mat, const std::vector<FoliageInstanceData>& data,
					bool doubleSided, bool alphaCutout, bool castShadow, bool isGrass, bool ownsMesh)
				{
					if (!mesh || data.empty())
					{
						if (ownsMesh && mesh) { mesh->Free(); delete mesh; }
						return;
					}
					Engine::RHIBuffer* instVB = g_App.rhi->CreateVertexBuffer(
						const_cast<FoliageInstanceData*>(data.data()),
						static_cast<Engine::uint32>(data.size() * sizeof(FoliageInstanceData)),
						static_cast<Engine::uint32>(sizeof(FoliageInstanceData)));
					if (!instVB)
					{
						if (ownsMesh && mesh) { mesh->Free(); delete mesh; }
						return;
					}
					InstancedDrawBatch batch{};
					batch.mesh = mesh;
					batch.mat = mat;
					batch.instanceVB = instVB;
					batch.instanceCount = static_cast<Engine::uint32>(data.size());
					batch.doubleSided = doubleSided;
					batch.alphaCutout = alphaCutout;
					batch.castShadow = castShadow;
					batch.isGrass = isGrass;
					batch.ownsMesh = ownsMesh;
					g_App.instancedBatches.push_back(batch);
				};

				for (std::size_t li = 0; li < terrain.FoliageLayers.size(); ++li)
				{
					const auto& fl = terrain.FoliageLayers[li];
					const auto& layerInsts = byLayer[li];
					if (!fl.Enabled || layerInsts.empty()) continue;

					if (Engine::Model* model = fl.ModelHandle.Get())
					{
						std::vector<Engine::ModelRenderPart> parts;
						if (Engine::IsFailure(model->BuildRenderParts(parts)) || parts.empty()) continue;

						for (const auto& part : parts)
						{
							Engine::Mesh* partMesh = part.MeshHandle.Get();
							if (!partMesh) continue;
							Engine::MaterialInterface* partMat = part.MaterialHandle.Get();
							const bool masked = (partMat && partMat->GetBlendMode() == Engine::EBlendMode::Masked);
							const float windStr = (fl.EnableTreeWind && masked) ? 0.14f : 0.0f;

							std::vector<FoliageInstanceData> instData;
							instData.reserve(layerInsts.size());
							for (const auto* inst : layerInsts)
							{
								const Engine::mat4 m = world * BuildFoliageLocalMatrix(*inst) * part.ModelLocalTransform;
								const float bright = 1.0f + (std::sin(inst->Yaw * 7.13f) * fl.ClumpBrightnessVariation);
								instData.push_back({ m[0], m[1], m[2], m[3], Engine::vec4(bright, bright, bright, windStr) });
							}
							pushInstancedBatch(partMesh, partMat, instData, masked, masked, fl.CastShadows, false, false);
						}
					}
					else if (fl.CardPreset != Engine::ETerrainFoliageCardPreset::None)
					{
						Engine::Mesh* cardMesh = Engine::TerrainUtility::CreateFoliageCardMesh(fl.CardPreset);
						if (!cardMesh) continue;
						Engine::MaterialInterface* cardMat = fl.MaterialHandle.Get();
						const bool masked = (cardMat && cardMat->GetBlendMode() == Engine::EBlendMode::Masked);

						// Keep full-tile coverage evenly distributed while capping per-tile grass instances for smooth 60fps
						const std::size_t strideStep = layerInsts.size() > 28000u ? ((layerInsts.size() + 27999u) / 28000u) : 1u;
						std::vector<FoliageInstanceData> instData;
						instData.reserve((layerInsts.size() + strideStep - 1u) / strideStep);
						for (std::size_t k = 0; k < layerInsts.size(); k += strideStep)
						{
							const auto* inst = layerInsts[k];
							const Engine::mat4 m = world * BuildFoliageLocalMatrix(*inst);
							const float hashV = std::sin(inst->LocalPosition.x * 0.73f + inst->LocalPosition.z * 1.17f);
							const float bright = 1.0f + hashV * fl.ClumpBrightnessVariation;
							const float dry = (0.5f + 0.5f * std::cos(inst->LocalPosition.x * 0.41f - inst->LocalPosition.z * 0.89f)) * fl.ClumpDryness;
							const Engine::vec3 tint = glm::mix(Engine::vec3(1.0f), Engine::vec3(1.18f, 1.04f, 0.72f), dry) * bright;
							instData.push_back({ m[0], m[1], m[2], m[3], Engine::vec4(tint, 0.22f) });
						}
						pushInstancedBatch(cardMesh, cardMat, instData, true, masked, false, true, true);
					}
				}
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

		auto fluidView = reg.view<Engine::TransformComponent, Engine::ParticleFluidVolumeComponent>();
		for (auto entity : fluidView)
		{
			if (!IsEntityActiveAndVisible(reg, entity)) continue;
			const auto& pf = fluidView.get<Engine::ParticleFluidVolumeComponent>(entity);
			if (!pf.IsEnabled) continue;

			Engine::mat4 world(1.0f);
			(void)Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world);

			const Engine::vec3 emitCenter = pf.EmitterOffset;
			const float halfWidth = std::max(pf.EmitterHalfExtents.x, 0.5f);
			const Engine::vec3 v0 = pf.InitialVelocity;
			const float fallHeight = std::max(pf.EmitterOffset.y + pf.BoundsHalfExtents.y * 0.35f, 4.0f);
			const float maxT = std::sqrt(2.0f * fallHeight / 9.81f);

			constexpr Engine::uint32 segU = 12u;
			constexpr Engine::uint32 segV = 20u;
			std::vector<Engine::VertexPosition> wfPos;
			std::vector<Engine::VertexMaterial> wfMat;
			std::vector<Engine::uint32> wfIdx;
			wfPos.reserve((segU + 1u) * (segV + 1u));
			wfMat.reserve((segU + 1u) * (segV + 1u));
			wfIdx.reserve(segU * segV * 6u);

			for (Engine::uint32 iv = 0; iv <= segV; ++iv)
			{
				const float v = static_cast<float>(iv) / static_cast<float>(segV);
				const float t = v * maxT;
				const Engine::vec3 spine = emitCenter + v0 * t + Engine::vec3(0.0f, -0.5f * 9.81f * t * t, 0.0f);
				const float spread = 1.0f + v * 0.45f;
				for (Engine::uint32 iu = 0; iu <= segU; ++iu)
				{
					const float u = static_cast<float>(iu) / static_cast<float>(segU);
					const float xOff = (u * 2.0f - 1.0f) * halfWidth * spread;
					const float bulge = std::sin(u * 3.14159265f) * 0.35f;
					const Engine::vec3 localP = spine + Engine::vec3(xOff, 0.0f, bulge);
					const Engine::vec3 wp = Engine::vec3(world * Engine::vec4(localP, 1.0f));
					wfPos.push_back({ wp });
					wfMat.push_back({ Engine::vec3(0, 0, 1), Engine::vec2(u, v), Engine::vec3(1, 0, 0), Engine::vec3(0, 1, 0), Engine::vec4(1.0f) });
				}
			}

			const Engine::uint32 rowStride = segU + 1u;
			for (Engine::uint32 iv = 0; iv < segV; ++iv)
			{
				for (Engine::uint32 iu = 0; iu < segU; ++iu)
				{
					const Engine::uint32 i0 = iv * rowStride + iu;
					const Engine::uint32 i1 = i0 + 1u;
					const Engine::uint32 i2 = (iv + 1u) * rowStride + iu;
					const Engine::uint32 i3 = i2 + 1u;
					wfIdx.push_back(i0);
					wfIdx.push_back(i2);
					wfIdx.push_back(i1);
					wfIdx.push_back(i1);
					wfIdx.push_back(i2);
					wfIdx.push_back(i3);
				}
			}

			WaterfallRenderItem wfItem;
			wfItem.posVB = g_App.rhi->CreateVertexBuffer(
				wfPos.data(), static_cast<Engine::uint32>(wfPos.size() * sizeof(Engine::VertexPosition)), sizeof(Engine::VertexPosition));
			wfItem.matVB = g_App.rhi->CreateVertexBuffer(
				wfMat.data(), static_cast<Engine::uint32>(wfMat.size() * sizeof(Engine::VertexMaterial)), sizeof(Engine::VertexMaterial));
			wfItem.ib = g_App.rhi->CreateIndexBuffer(
				wfIdx.data(), static_cast<Engine::uint32>(wfIdx.size() * sizeof(Engine::uint32)), sizeof(Engine::uint32));
			wfItem.indexCount = static_cast<Engine::uint32>(wfIdx.size());
			wfItem.liquidColor = pf.LiquidColor;
			wfItem.opacity = pf.CoreSheetOpacity;
			wfItem.scrollSpeed = pf.CoreSheetScrollSpeed;
			if (wfItem.posVB && wfItem.matVB && wfItem.ib)
			{
				g_App.waterfallMeshes.push_back(wfItem);
			}
			else
			{
				Engine::Safe_Release(wfItem.posVB);
				Engine::Safe_Release(wfItem.matVB);
				Engine::Safe_Release(wfItem.ib);
			}
		}

		g_App.sceneCenter = centerCount > 0 ? (centerAccum / static_cast<float>(centerCount)) : Engine::vec3(0.0f);

		std::size_t totalInstances = 0;
		for (const auto& b : g_App.instancedBatches) totalInstances += b.instanceCount;

		std::printf("WebClient: loaded %s (Static=%zu, Skinned=%zu, Terrain=%zu, Water=%zu, Waterfalls=%zu, InstBatches=%zu, Instances=%zu)\n",
			sourceLabel, staticCount, skinnedCount, g_App.terrainMeshes.size(), g_App.waterMeshes.size(),
			g_App.waterfallMeshes.size(), g_App.instancedBatches.size(), totalInstances);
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
		auto createRTSize = [&](Engine::uint32 w, Engine::uint32 h, Engine::ETextureFormat fmt, Engine::ETextureUsage usage)
		{
			RHITextureDesc desc{};
			desc.width = w;
			desc.height = h;
			desc.format = fmt;
			desc.usage = usage;
			return g_App.rhi->CreateTexture(desc);
		};
		auto createRT = [&](Engine::ETextureFormat fmt, Engine::ETextureUsage usage)
		{
			return createRTSize(g_App.width, g_App.height, fmt, usage);
		};

		g_App.shadowColor = createRTSize(2048u, 2048u, Engine::ETextureFormat::R16G16B16A16_FLOAT, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler);
		g_App.shadowDepth = createRTSize(2048u, 2048u, Engine::ETextureFormat::D32_FLOAT, Engine::ETextureUsage::DepthStencilTarget);
		g_App.gbufferAlbedo = createRT(Engine::ETextureFormat::R8G8B8A8_UNORM, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler);
		g_App.gbufferNormal = createRT(Engine::ETextureFormat::R16G16B16A16_FLOAT, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler);
		g_App.gbufferWorldPos = createRT(Engine::ETextureFormat::R16G16B16A16_FLOAT, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler);
		g_App.hdrColor = createRT(Engine::ETextureFormat::R16G16B16A16_FLOAT, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler);
		g_App.depthTexture = createRT(Engine::ETextureFormat::D32_FLOAT, Engine::ETextureUsage::DepthStencilTarget);

		Engine::SamplerDesc sampDesc{};
		sampDesc.AddressU = Engine::ESamplerAddressMode::Clamp;
		sampDesc.AddressV = Engine::ESamplerAddressMode::Clamp;
		sampDesc.AddressW = Engine::ESamplerAddressMode::Clamp;
		g_App.linearSampler = g_App.rhi->CreateSampler(sampDesc);

		Engine::SamplerDesc anisoDesc{};
		anisoDesc.AddressU = Engine::ESamplerAddressMode::Wrap;
		anisoDesc.AddressV = Engine::ESamplerAddressMode::Wrap;
		anisoDesc.AddressW = Engine::ESamplerAddressMode::Wrap;
		anisoDesc.MaxAnisotropy = 8u;
		g_App.anisoWrapSampler = g_App.rhi->CreateSampler(anisoDesc);

		static constexpr char kShadowWGSL[] = R"(
struct ShadowFrameUniforms { lightViewProj : mat4x4<f32>, };
struct ShadowObjectUniforms { world : mat4x4<f32>, };
@group(0) @binding(0) var<uniform> sFrame : ShadowFrameUniforms;
@group(0) @binding(1) var<uniform> sObj : ShadowObjectUniforms;

struct VSInput {
	@location(0) pos : vec3<f32>,
	@location(1) normal : vec3<f32>,
	@location(2) color : vec4<f32>,
	@location(3) uv : vec2<f32>,
};
struct VSOutput {
	@builtin(position) pos : vec4<f32>,
	@location(0) depth : f32,
};

@vertex fn vsMain(input : VSInput) -> VSOutput {
	var out : VSOutput;
	let clipPos = sFrame.lightViewProj * (sObj.world * vec4<f32>(input.pos, 1.0));
	out.pos = clipPos;
	out.depth = clipPos.z / max(clipPos.w, 0.0001);
	return out;
}

@fragment fn fsMain(input : VSOutput) -> @location(0) vec4<f32> {
	return vec4<f32>(input.depth, 0.0, 0.0, 1.0);
}
)";

		static constexpr char kTerrainGBufferWGSL[] = R"(
struct FrameUniforms {
	viewProj : mat4x4<f32>,
	cameraPos : vec4<f32>,
};
struct TerrainUniforms {
	world : mat4x4<f32>,
	layerTiling : vec4<f32>,
	layerHasTex : vec4<f32>,
};
@group(0) @binding(0) var<uniform> frame : FrameUniforms;
@group(0) @binding(1) var<uniform> terr : TerrainUniforms;
@group(0) @binding(2) var layerTex0 : texture_2d<f32>;
@group(0) @binding(3) var layerTex1 : texture_2d<f32>;
@group(0) @binding(4) var layerTex2 : texture_2d<f32>;
@group(0) @binding(5) var layerTex3 : texture_2d<f32>;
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
	@location(2) splatWeights : vec4<f32>,
};
struct GBufferOut {
	@location(0) albedoMetallic : vec4<f32>,
	@location(1) normalRoughness : vec4<f32>,
	@location(2) worldPosMask : vec4<f32>,
};

@vertex fn vsMain(input : VSInput) -> VSOutput {
	var out : VSOutput;
	let wp = terr.world * vec4<f32>(input.pos, 1.0);
	out.pos = frame.viewProj * wp;
	out.worldPos = wp.xyz;
	out.worldNormal = normalize((terr.world * vec4<f32>(input.normal, 0.0)).xyz);
	out.splatWeights = input.color;
	return out;
}

@fragment fn fsMain(input : VSOutput) -> GBufferOut {
	let xz = input.worldPos.xz;
	let s0 = pow(max(textureSample(layerTex0, linearSampler, xz / max(terr.layerTiling.x, 0.25)).rgb, vec3<f32>(0.0)), vec3<f32>(2.2));
	let s1 = pow(max(textureSample(layerTex1, linearSampler, xz / max(terr.layerTiling.y, 0.25)).rgb, vec3<f32>(0.0)), vec3<f32>(2.2));
	let s2 = pow(max(textureSample(layerTex2, linearSampler, xz / max(terr.layerTiling.z, 0.25)).rgb, vec3<f32>(0.0)), vec3<f32>(2.2));
	let s3 = pow(max(textureSample(layerTex3, linearSampler, xz / max(terr.layerTiling.w, 0.25)).rgb, vec3<f32>(0.0)), vec3<f32>(2.2));

	let c0 = select(vec3<f32>(0.08, 0.22, 0.05), s0, terr.layerHasTex.x > 0.5);
	let c1 = select(vec3<f32>(0.28, 0.23, 0.14), s1, terr.layerHasTex.y > 0.5);
	let c2 = select(vec3<f32>(0.18, 0.17, 0.15), s2, terr.layerHasTex.z > 0.5);
	let c3 = select(vec3<f32>(0.14, 0.09, 0.05), s3, terr.layerHasTex.w > 0.5);

	let w = input.splatWeights;
	let wSum = max(w.x + w.y + w.z + w.w, 0.001);
	let albedo = (c0 * w.x + c1 * w.y + c2 * w.z + c3 * w.w) / wSum;

	var out : GBufferOut;
	out.albedoMetallic = vec4<f32>(albedo, 0.0);
	out.normalRoughness = vec4<f32>(normalize(input.worldNormal), 0.88);
	out.worldPosMask = vec4<f32>(input.worldPos, 1.0);
	return out;
}
)";

		static constexpr char kGBufferWGSL[] = R"(
struct FrameUniforms {
	viewProj : mat4x4<f32>,
	cameraPos : vec4<f32>,
};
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
	var wp = obj.world * vec4<f32>(input.pos, 1.0);
	if (obj.pbrParams.w > 0.5) {
		let tipWeight = clamp(1.0 - input.uv.y, 0.0, 1.0);
		let t = frame.cameraPos.w;
		let sway = sin(wp.x * 0.65 + wp.z * 0.45 + t * 2.1) * 0.09 + cos(wp.z * 1.1 - t * 1.7) * 0.04;
		wp.x += sway * tipWeight * tipWeight;
		wp.z += sway * 0.5 * tipWeight * tipWeight;
	}
	out.pos = frame.viewProj * wp;
	out.worldPos = wp.xyz;
	out.worldNormal = normalize((obj.world * vec4<f32>(input.normal, 0.0)).xyz);
	out.color = obj.baseColor.rgb * input.color.rgb;
	out.uv = input.uv;
	return out;
}

@fragment fn fsMain(input : VSOutput, @builtin(front_facing) isFrontFace : bool) -> GBufferOut {
	let texSample = textureSampleBias(baseColorTex, linearSampler, input.uv, -0.75);
	var texRgb = texSample.rgb;
	if (obj.pbrParams.w > 0.5) {
		let dist = length(input.worldPos - frame.cameraPos.xyz);
		let cutoff = mix(0.32, 0.12, clamp((dist - 18.0) / 70.0, 0.0, 1.0));
		if (texSample.a < cutoff) {
			discard;
		}
		texRgb = clamp(texSample.rgb / max(texSample.a, 0.28), vec3<f32>(0.0), vec3<f32>(1.0));
	}
	let texLinear = pow(max(texRgb, vec3<f32>(0.0)), vec3<f32>(2.2));
	let albedo = input.color * texLinear;
	var N = normalize(input.worldNormal);
	if (!isFrontFace) {
		N = -N;
	}
	var out : GBufferOut;
	out.albedoMetallic = vec4<f32>(albedo, obj.pbrParams.y);
	out.normalRoughness = vec4<f32>(N, clamp(obj.pbrParams.x, 0.05, 1.0));
	out.worldPosMask = vec4<f32>(input.worldPos, 1.0);
	return out;
}
)";

		static constexpr char kInstancedShadowWGSL[] = R"(
struct ShadowFrameUniforms { lightViewProj : mat4x4<f32>, };
@group(0) @binding(0) var<uniform> sFrame : ShadowFrameUniforms;

struct VSInput {
	@location(0) pos : vec3<f32>,
	@location(1) normal : vec3<f32>,
	@location(2) color : vec4<f32>,
	@location(3) uv : vec2<f32>,
	@location(4) instCol0 : vec4<f32>,
	@location(5) instCol1 : vec4<f32>,
	@location(6) instCol2 : vec4<f32>,
	@location(7) instCol3 : vec4<f32>,
	@location(8) instTint : vec4<f32>,
};
struct VSOutput {
	@builtin(position) pos : vec4<f32>,
	@location(0) depth : f32,
};

@vertex fn vsMain(input : VSInput) -> VSOutput {
	var out : VSOutput;
	let worldMat = mat4x4<f32>(input.instCol0, input.instCol1, input.instCol2, input.instCol3);
	let clipPos = sFrame.lightViewProj * (worldMat * vec4<f32>(input.pos, 1.0));
	out.pos = clipPos;
	out.depth = clipPos.z / max(clipPos.w, 0.0001);
	return out;
}
)";

		static constexpr char kInstancedGBufferWGSL[] = R"(
struct FrameUniforms {
	viewProj : mat4x4<f32>,
	cameraPos : vec4<f32>,
};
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
	@location(4) instCol0 : vec4<f32>,
	@location(5) instCol1 : vec4<f32>,
	@location(6) instCol2 : vec4<f32>,
	@location(7) instCol3 : vec4<f32>,
	@location(8) instTint : vec4<f32>,
};
struct VSOutput {
	@builtin(position) pos : vec4<f32>,
	@location(0) worldPos : vec3<f32>,
	@location(1) worldNormal : vec3<f32>,
	@location(2) color : vec3<f32>,
	@location(3) uv : vec2<f32>,
	@location(4) tipWeight : f32,
};
struct GBufferOut {
	@location(0) albedoMetallic : vec4<f32>,
	@location(1) normalRoughness : vec4<f32>,
	@location(2) worldPosMask : vec4<f32>,
};

@vertex fn vsMain(input : VSInput) -> VSOutput {
	var out : VSOutput;
	let worldMat = mat4x4<f32>(input.instCol0, input.instCol1, input.instCol2, input.instCol3);
	var wp = worldMat * vec4<f32>(input.pos, 1.0);
	let windStr = input.instTint.w;
	let tipWeight = clamp(input.color.a, 0.0, 1.0);
	if (windStr > 0.001) {
		let t = frame.cameraPos.w;
		let sway = (sin(wp.x * 0.55 + wp.z * 0.38 + t * 2.2) * 0.7 + cos(wp.z * 1.15 - t * 1.8) * 0.3) * windStr;
		wp.x += sway * tipWeight * tipWeight;
		wp.z += sway * 0.45 * tipWeight * tipWeight;
	}
	out.pos = frame.viewProj * wp;
	out.worldPos = wp.xyz;
	out.worldNormal = normalize((worldMat * vec4<f32>(input.normal, 0.0)).xyz);
	out.color = obj.baseColor.rgb * input.color.rgb * input.instTint.rgb;
	out.uv = input.uv;
	out.tipWeight = tipWeight;
	return out;
}

@fragment fn fsMain(input : VSOutput, @builtin(front_facing) isFrontFace : bool) -> GBufferOut {
	// Negative mip bias preserves crisp foliage silhouette & prevents distant mip alpha erosion
	let texSample = textureSampleBias(baseColorTex, linearSampler, input.uv, -1.15);
	let isGrass = obj.pbrParams.z > 1.5;
	var texRgb = texSample.rgb;
	if (obj.pbrParams.w > 0.5) {
		let dist = length(input.worldPos - frame.cameraPos.xyz);
		let cutoff = mix(0.32, 0.10, clamp((dist - 18.0) / 70.0, 0.0, 1.0));
		if (texSample.a < cutoff) {
			discard;
		}
		// Un-premultiply dark background bleed in distant leaf mipmaps so distant canopies stay green
		texRgb = clamp(texSample.rgb / max(texSample.a, 0.28), vec3<f32>(0.0), vec3<f32>(1.0));
	}
	let texLinear = pow(max(texRgb, vec3<f32>(0.0)), vec3<f32>(2.2));
	var albedo = input.color * texLinear;
	var N = normalize(input.worldNormal);
	if (!isFrontFace) {
		N = -N;
	}
	if (isGrass) {
		// PC foliageCard.hlsli: BlendGrassCardRoot AO + muted natural olive-sage tone + upward normal preservation
		let h = clamp(input.tipWeight, 0.0, 1.0);
		let rootAO = mix(0.35, 1.0, smoothstep(0.0, 0.65, h));
		let rootBlend = 1.0 - smoothstep(0.0, 0.42, h);
		let rootSoil = vec3<f32>(0.065, 0.082, 0.042);
		let luma = dot(albedo, vec3<f32>(0.2126, 0.7152, 0.0722));
		albedo = mix(vec3<f32>(luma * 0.92, luma * 0.98, luma * 0.76), albedo, 0.58);
		albedo = mix(albedo, rootSoil, rootBlend * 0.62) * rootAO;
		N = normalize(mix(N, vec3<f32>(0.0, 1.0, 0.0), 0.55));
	} else if (obj.pbrParams.w > 0.5) {
		// Soften leaf normals slightly upward to mimic spherical canopy shading & avoid harsh dark facets
		N = normalize(mix(N, vec3<f32>(0.0, 1.0, 0.0), 0.35));
		let luma = dot(albedo, vec3<f32>(0.2126, 0.7152, 0.0722));
		albedo = mix(vec3<f32>(luma * 0.96, luma * 1.02, luma * 0.84), albedo, 0.78);
	}
	var out : GBufferOut;
	out.albedoMetallic = vec4<f32>(albedo, obj.pbrParams.y);
	out.normalRoughness = vec4<f32>(N, clamp(obj.pbrParams.x, 0.05, 1.0));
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
struct FogVolume {
	posRadius : vec4<f32>,
	colorDensity : vec4<f32>,
};
struct LightingUniforms {
	invViewProj : mat4x4<f32>,
	lightViewProj : mat4x4<f32>,
	cameraPos : vec4<f32>,
	sunDir : vec4<f32>,
	sunColor : vec4<f32>,
	skyZenith : vec4<f32>,
	skyHorizon : vec4<f32>,
	fogParams : vec4<f32>,
	cloudParams : vec4<f32>,
	cloudAltitude : vec4<f32>,
	heightFogColor : vec4<f32>,
	heightFogParams : vec4<f32>,
	pointLights : array<PointLight, 8>,
	fogVolumes : array<FogVolume, 4>,
};
@group(0) @binding(0) var<uniform> lightUbo : LightingUniforms;
@group(0) @binding(2) var gAlbedo : texture_2d<f32>;
@group(0) @binding(3) var gNormal : texture_2d<f32>;
@group(0) @binding(4) var gWorldPos : texture_2d<f32>;
@group(0) @binding(5) var shadowMap : texture_2d<f32>;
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

fn hash31(p : vec3<f32>) -> f32 {
	var q = fract(p * vec3<f32>(0.1031, 0.1030, 0.0973));
	q += dot(q, q.yxz + 33.33);
	return fract((q.x + q.y) * q.z);
}

fn noise3D(p : vec3<f32>) -> f32 {
	let i = floor(p);
	let f = fract(p);
	let u = f * f * (3.0 - 2.0 * f);
	let n000 = hash31(i + vec3<f32>(0.0, 0.0, 0.0));
	let n100 = hash31(i + vec3<f32>(1.0, 0.0, 0.0));
	let n010 = hash31(i + vec3<f32>(0.0, 1.0, 0.0));
	let n110 = hash31(i + vec3<f32>(1.0, 1.0, 0.0));
	let n001 = hash31(i + vec3<f32>(0.0, 0.0, 1.0));
	let n101 = hash31(i + vec3<f32>(1.0, 0.0, 1.0));
	let n011 = hash31(i + vec3<f32>(0.0, 1.0, 1.0));
	let n111 = hash31(i + vec3<f32>(1.0, 1.0, 1.0));
	let nx00 = mix(n000, n100, u.x);
	let nx10 = mix(n010, n110, u.x);
	let nx01 = mix(n001, n101, u.x);
	let nx11 = mix(n011, n111, u.x);
	return mix(mix(nx00, nx10, u.y), mix(nx01, nx11, u.y), u.z);
}

fn fbm3D(p : vec3<f32>) -> f32 {
	var v = 0.0;
	var amp = 0.52;
	var q = p;
	for (var i : i32 = 0; i < 3; i = i + 1) {
		v += amp * noise3D(q);
		q = q * 2.04 + vec3<f32>(13.1, 7.7, 19.3);
		amp *= 0.48;
	}
	return v;
}

fn hgPhase(cosTheta : f32, g : f32) -> f32 {
	let g2 = g * g;
	return (1.0 - g2) / (12.56637 * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 0.001), 1.5));
}

fn sampleCloudDensity(pos : vec3<f32>, altMin : f32, altMax : f32, coverage : f32, erosion : f32, windOff : vec3<f32>) -> f32 {
	let h = clamp((pos.y - altMin) / max(altMax - altMin, 1.0), 0.0, 1.0);
	let heightGrad = smoothstep(0.0, 0.14, h) * (1.0 - smoothstep(0.58, 1.0, h));
	if (heightGrad <= 0.001) { return 0.0; }
	// Cumulus-proportioned 3D frequency so clouds billow vertically instead of flat sheets
	let p = (pos + windOff) * vec3<f32>(0.00022, 0.00046, 0.00022);
	let baseShape = fbm3D(p);
	let thresh = mix(0.66, 0.34, clamp(coverage, 0.0, 1.0));
	var d = smoothstep(thresh, thresh + 0.30, baseShape * heightGrad * 1.48);
	if (d > 0.001) {
		let det = noise3D((pos + windOff * 1.35) * vec3<f32>(0.00085, 0.0012, 0.00085));
		d = clamp(d - det * erosion * 0.28 * (1.0 - d), 0.0, 1.0);
	}
	return d;
}

fn evalSky(camPos : vec3<f32>, rayDir : vec3<f32>, sunDir : vec3<f32>, sunCol : vec3<f32>, zenith : vec3<f32>, horizon : vec3<f32>, timeSec : f32) -> vec3<f32> {
	let dir = normalize(rayDir);
	let toSun = normalize(-sunDir);
	let h = clamp(dir.y, 0.0, 1.0);
	let sunCos = max(dot(dir, toSun), 0.0);

	// PC physical Rayleigh/Mie slate-blue zenith + muted teal-grey left horizon + warm afternoon sunset right horizon
	let slateZenith = mix(vec3<f32>(0.045, 0.115, 0.195), zenith, 0.35);
	let mutedHoriz = mix(vec3<f32>(0.155, 0.210, 0.220), horizon, 0.30);
	let warmSunset = vec3<f32>(0.54, 0.45, 0.31);
	let sunHorizWeight = pow(sunCos, 1.65) * (1.0 - smoothstep(0.0, 0.42, h));
	let horizCol = mix(mutedHoriz, warmSunset, sunHorizWeight * 0.88);
	var skyGrad = mix(horizCol, slateZenith, pow(h, 0.48));
	let sunDisc = smoothstep(0.99945, 0.99980, sunCos) * 14.0;
	let mieHalo = pow(sunCos, 6.0) * 0.09 + pow(sunCos, 64.0) * 0.45;
	skyGrad += sunCol * (mieHalo + sunDisc);

	// 14-step 3D Volumetric Cloud Raymarch matching PC VolumetricCloudComponent
	let altMin = lightUbo.cloudAltitude.x;
	let altMax = altMin + max(lightUbo.cloudAltitude.y, 500.0);
	let coverage = lightUbo.cloudParams.x;
	let densityScale = max(lightUbo.cloudParams.y, 0.05);
	if (dir.y > 0.03 && coverage > 0.02) {
		let tMin = max((altMin - camPos.y) / dir.y, 0.0);
		let tMax = min((altMax - camPos.y) / dir.y, 24000.0);
		if (tMax > tMin) {
			let steps = 14;
			let dt = (tMax - tMin) / f32(steps);
			let windOff = vec3<f32>(1.0, 0.0, 0.35) * (timeSec * lightUbo.cloudParams.z * 0.8);
			let phase = mix(hgPhase(sunCos, 0.52), hgPhase(sunCos, -0.22), 0.40);
			var trans = 1.0;
			var lightEnergy = vec3<f32>(0.0);
			let horizonFade = smoothstep(0.03, 0.20, dir.y);

			for (var i : i32 = 0; i < steps; i = i + 1) {
				let t = tMin + (f32(i) + 0.5) * dt;
				let p = camPos + dir * t;
				let d = sampleCloudDensity(p, altMin, altMax, coverage, lightUbo.cloudParams.w, windOff) * horizonFade;
				if (d > 0.002) {
					var sunOptDepth = 0.0;
					for (var j : i32 = 1; j <= 3; j = j + 1) {
						let sp = p + toSun * (f32(j) * 280.0);
						sunOptDepth += sampleCloudDensity(sp, altMin, altMax, coverage, lightUbo.cloudParams.w, windOff);
					}
					let sunTrans = exp(-sunOptDepth * 1.45);
					let powder = 1.0 - exp(-d * 2.2);
					let hFrac = clamp((p.y - altMin) / max(altMax - altMin, 1.0), 0.0, 1.0);
					let ambCloud = mix(vec3<f32>(0.18, 0.22, 0.25), vec3<f32>(0.50, 0.54, 0.57), hFrac);
					let scatter = sunCol * (sunTrans * (0.28 + phase * 0.95) * (0.45 + 0.55 * powder)) + ambCloud;
					let sigma = d * densityScale * 0.0062 * dt;
					let stepAlpha = 1.0 - exp(-sigma);
					lightEnergy += trans * scatter * stepAlpha;
					trans *= (1.0 - stepAlpha);
					if (trans < 0.02) { break; }
				}
			}
			// Soft aerial blend on distant low-elevation clouds
			let cloudBlend = mix(lightEnergy + skyGrad * trans, horizCol, (1.0 - horizonFade) * 0.35);
			skyGrad = cloudBlend;
		}
	}
	return skyGrad;
}

fn applyHeightFog(baseCol : vec3<f32>, camPos : vec3<f32>, rayDir : vec3<f32>, distCam : f32, sunDir : vec3<f32>, sunCol : vec3<f32>, fogCol : vec3<f32>, sunScatter : f32, fogParams : vec4<f32>, aerialParams : vec2<f32>) -> vec3<f32> {
	var col = baseCol;
	let fogDensity = fogParams.x;
	let fogHeight = fogParams.y;
	let heightFalloff = fogParams.z;
	let maxDist = fogParams.w;

	if (fogDensity > 0.00001 && maxDist > 0.1) {
		let distLimit = min(distCam, maxDist);
		let toSun = normalize(-sunDir);
		let cosTheta = dot(rayDir, toSun);
		let g = 0.62;
		let phase = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * cosTheta, 0.05), 1.5);
		let sunTerm = sunCol * (phase * sunScatter * 0.16);
		let ambTerm = fogCol * 0.64;

		var trans = 1.0;
		var scatter = vec3<f32>(0.0);
		var prevT = 0.0;
		let steps = 8;
		for (var i : i32 = 0; i < steps; i = i + 1) {
			let f = f32(i + 1) / f32(steps);
			let endT = distLimit * (f * f);
			let midT = 0.5 * (prevT + endT);
			let sp = camPos + rayDir * midT;
			let hExp = clamp((fogHeight - sp.y) * heightFalloff, -16.0, 8.0);
			let d = min(fogDensity * exp(hExp), 2.0);
			let segT = exp(-d * (endT - prevT));
			scatter += trans * (1.0 - segT) * (ambTerm + sunTerm);
			trans *= segT;
			prevT = endT;
		}
		col = col * trans + scatter;
	}

	// Aerial Perspective haze (PC SkyAtmosphere EnableAerialPerspective)
	let aerialAmt = 1.0 - exp(-max(distCam - aerialParams.y, 0.0) * aerialParams.x);
	let hazeCol = mix(fogCol * 0.70, vec3<f32>(0.34, 0.36, 0.33), 0.35);
	col = mix(col, hazeCol, clamp(aerialAmt, 0.0, 0.62));
	return col;
}

fn applyLocalFogVolumes(baseCol : vec3<f32>, camPos : vec3<f32>, rayDir : vec3<f32>, maxDist : f32, timeSec : f32) -> vec3<f32> {
	let vCount = u32(lightUbo.fogParams.w);
	if (vCount == 0u) { return baseCol; }
	var col = baseCol;
	for (var i : u32 = 0u; i < vCount; i = i + 1u) {
		let vol = lightUbo.fogVolumes[i];
		let oc = camPos - vol.posRadius.xyz;
		let r = vol.posRadius.w;
		let b = dot(oc, rayDir);
		let c = dot(oc, oc) - r * r;
		let disc = b * b - c;
		if (disc > 0.0) {
			let sq = sqrt(disc);
			let t0 = max(-b - sq, 0.0);
			let t1 = min(-b + sq, maxDist);
			if (t1 > t0) {
				let steps = 6;
				let dt = (t1 - t0) / f32(steps);
				var accum = 0.0;
				for (var s : i32 = 0; s < steps; s = s + 1) {
					let p = camPos + rayDir * (t0 + (f32(s) + 0.5) * dt);
					let distN = length(p - vol.posRadius.xyz) / max(r, 0.01);
					let edge = pow(clamp(1.0 - distN, 0.0, 1.0), 1.4);
					let n = fbm3D(p * 0.45 + vec3<f32>(-timeSec * 0.35, -timeSec * 0.25, -timeSec * 0.15));
					accum += edge * smoothstep(0.28, 0.78, n) * vol.colorDensity.w * dt * 0.24;
				}
				let alpha = clamp(1.0 - exp(-accum), 0.0, 0.78);
				col = mix(col, vol.colorDensity.rgb, alpha);
			}
		}
	}
	return col;
}

@fragment fn fsMain(@location(0) uv : vec2<f32>) -> @location(0) vec4<f32> {
	let albMet = textureSample(gAlbedo, linearSampler, uv);
	let normRough = textureSample(gNormal, linearSampler, uv);
	let wpMask = textureSample(gWorldPos, linearSampler, uv);
	let ndc = vec4<f32>(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0, 1.0, 1.0);
	let farWorld = lightUbo.invViewProj * ndc;
	let rayDir = normalize(farWorld.xyz / max(farWorld.w, 0.0001) - lightUbo.cameraPos.xyz);
	let skyColor = evalSky(lightUbo.cameraPos.xyz, rayDir, lightUbo.sunDir.xyz, lightUbo.sunColor.rgb, lightUbo.skyZenith.rgb, lightUbo.skyHorizon.rgb, lightUbo.cameraPos.w);

	if (wpMask.a < 0.5) {
		let skyWithFog = applyLocalFogVolumes(skyColor, lightUbo.cameraPos.xyz, rayDir, 1000.0, lightUbo.cameraPos.w);
		return vec4<f32>(skyWithFog, 1.0);
	}
	let albedo = albMet.rgb;
	let metallic = albMet.a;
	let N = normalize(normRough.xyz);
	let roughness = clamp(normRough.a, 0.05, 1.0);
	let V = normalize(lightUbo.cameraPos.xyz - wpMask.xyz);
	let F0 = mix(vec3<f32>(0.04), albedo, metallic);

	var shadowFactor = 1.0;
	{
		let lightClip = lightUbo.lightViewProj * vec4<f32>(wpMask.xyz, 1.0);
		let lightNdc = lightClip.xyz / max(lightClip.w, 0.0001);
		let suv = vec2<f32>(lightNdc.x * 0.5 + 0.5, 0.5 - lightNdc.y * 0.5);
		if (suv.x > 0.01 && suv.x < 0.99 && suv.y > 0.01 && suv.y < 0.99 && lightNdc.z > 0.0 && lightNdc.z < 1.0) {
			let bias = max(0.0010 * (1.0 - max(dot(N, normalize(-lightUbo.sunDir.xyz)), 0.0)), 0.0003);
			let texel = 1.0 / 2048.0;
			var occ = 0.0;
			for (var sy : i32 = -1; sy <= 1; sy = sy + 1) {
				for (var sx : i32 = -1; sx <= 1; sx = sx + 1) {
					let sd = textureSampleLevel(shadowMap, linearSampler, suv + vec2<f32>(f32(sx), f32(sy)) * texel, 0.0).r;
					if (lightNdc.z - bias > sd) {
						occ += 1.0;
					}
				}
			}
			shadowFactor = 1.0 - (occ / 9.0) * 0.85;
		}
	}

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
		Lo += (kD * albedo / 3.14159265 + spec) * lightUbo.sunColor.rgb * ndotl * shadowFactor;

		// Foliage / grass subsurface wrap & backlight transmission
		if (roughness > 0.65) {
			let wrap = clamp((dot(N, L) + 0.50) / 1.50, 0.0, 1.0);
			let back = pow(clamp(dot(V, -L), 0.0, 1.0), 3.0);
			Lo += albedo * lightUbo.sunColor.rgb * (wrap * 0.14 + back * 0.22) * mix(0.45, 1.0, shadowFactor);
		}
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

	// Dynamic Sky IBL Hemisphere Ambient (matching PC EnableDynamicSkyIBL=true)
	let skyAmb = mix(vec3<f32>(0.11, 0.13, 0.10), vec3<f32>(0.34, 0.39, 0.42), N.y * 0.5 + 0.5);
	let ambient = albedo * skyAmb;
	var color = ambient + Lo;

	let distCam = length(wpMask.xyz - lightUbo.cameraPos.xyz);
	color = applyHeightFog(color, lightUbo.cameraPos.xyz, rayDir, distCam, lightUbo.sunDir.xyz, lightUbo.sunColor.rgb, lightUbo.heightFogColor.rgb, lightUbo.heightFogColor.w, lightUbo.heightFogParams, lightUbo.fogParams.xy);
	color = applyLocalFogVolumes(color, lightUbo.cameraPos.xyz, rayDir, distCam, lightUbo.cameraPos.w);
	return vec4<f32>(color, 1.0);
}
)";

		static constexpr char kWaterWGSL[] = R"(
struct WaterUniforms {
	viewProj : mat4x4<f32>,
	lightViewProj : mat4x4<f32>,
	cameraPos : vec4<f32>,
	sunDir : vec4<f32>,
	sunColor : vec4<f32>,
	skyHorizon : vec4<f32>,
	fogParams : vec4<f32>,
	screenTexel : vec4<f32>,
	heightFogColor : vec4<f32>,
	heightFogParams : vec4<f32>,
};
@group(0) @binding(0) var<uniform> water : WaterUniforms;
@group(0) @binding(2) var gWorldPos : texture_2d<f32>;
@group(0) @binding(3) var gAlbedo : texture_2d<f32>;
@group(0) @binding(4) var shadowMap : texture_2d<f32>;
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
};

@vertex fn vsMain(input : VSInput) -> VSOutput {
	var out : VSOutput;
	out.pos = water.viewProj * vec4<f32>(input.pos, 1.0);
	out.worldPos = input.pos;
	return out;
}

fn evalCaustics(xz : vec2<f32>, t : f32) -> f32 {
	let p1 = xz * 0.85 + vec2<f32>(t * 0.45, -t * 0.35);
	let p2 = xz * 1.15 + vec2<f32>(-t * 0.38, t * 0.52);
	let c1 = abs(sin(p1.x + sin(p1.y * 1.3)) + cos(p1.y + cos(p1.x * 1.1)));
	let c2 = abs(sin(p2.x * 1.2 - cos(p2.y)) + cos(p2.y * 1.4 + sin(p2.x)));
	let ridge = 1.0 - clamp(min(c1, c2) * 0.55, 0.0, 1.0);
	return pow(ridge, 3.0);
}

fn waterHash(p : vec2<f32>) -> f32 {
	let q = fract(p * vec2<f32>(127.1, 311.7));
	let r = q + dot(q, q + 34.23);
	return fract(r.x * r.y);
}

fn waterNoise(p : vec2<f32>) -> f32 {
	let i = floor(p);
	let f = fract(p);
	let u = f * f * (3.0 - 2.0 * f);
	let a = waterHash(i);
	let b = waterHash(i + vec2<f32>(1.0, 0.0));
	let c = waterHash(i + vec2<f32>(0.0, 1.0));
	let d = waterHash(i + vec2<f32>(1.0, 1.0));
	return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

fn waterHeight(p : vec2<f32>, t : f32) -> f32 {
	let h1 = waterNoise(p * 1.6 + vec2<f32>(t * 0.32, -t * 0.24)) * 0.55;
	let h2 = waterNoise(p * 3.8 + vec2<f32>(-t * 0.44, t * 0.36)) * 0.30;
	let h3 = waterNoise(p * 8.5 + vec2<f32>(t * 0.58, t * 0.48)) * 0.15;
	return h1 + h2 + h3;
}

@fragment fn fsMain(input : VSOutput) -> @location(0) vec4<f32> {
	let t = water.cameraPos.w;
	let p = input.worldPos.xz;
	let eps = 0.08;
	let hc = waterHeight(p, t);
	let hx = waterHeight(p + vec2<f32>(eps, 0.0), t);
	let hz = waterHeight(p + vec2<f32>(0.0, eps), t);
	// Calm lake micro-ripples matching PC WaterBodyComponent (UseOceanWaves = false)
	let N = normalize(vec3<f32>((hc - hx) * 0.24, 1.0, (hc - hz) * 0.24));
	let V = normalize(water.cameraPos.xyz - input.worldPos);
	let L = normalize(-water.sunDir.xyz);
	let H = normalize(V + L);

	// Directional shadow on lake surface (hillside & shoreline tree shadows)
	var shadowFactor = 1.0;
	{
		let lightClip = water.lightViewProj * vec4<f32>(input.worldPos, 1.0);
		let lightNdc = lightClip.xyz / max(lightClip.w, 0.0001);
		let suv = vec2<f32>(lightNdc.x * 0.5 + 0.5, 0.5 - lightNdc.y * 0.5);
		if (suv.x > 0.01 && suv.x < 0.99 && suv.y > 0.01 && suv.y < 0.99 && lightNdc.z > 0.0 && lightNdc.z < 1.0) {
			let texel = 1.0 / 2048.0;
			var occ = 0.0;
			for (var sy : i32 = -1; sy <= 1; sy = sy + 1) {
				for (var sx : i32 = -1; sx <= 1; sx = sx + 1) {
					let sd = textureSampleLevel(shadowMap, linearSampler, suv + vec2<f32>(f32(sx), f32(sy)) * texel, 0.0).r;
					if (lightNdc.z - 0.0008 > sd) {
						occ += 1.0;
					}
				}
			}
			shadowFactor = 1.0 - (occ / 9.0) * 0.55;
		}
	}

	let screenUV = clamp(input.pos.xy * water.screenTexel.xy, vec2<f32>(0.001), vec2<f32>(0.999));
	let bedWp = textureSampleLevel(gWorldPos, linearSampler, screenUV, 0.0);
	let bedAlb = textureSampleLevel(gAlbedo, linearSampler, screenUV, 0.0).rgb;
	let waterDepth = select(8.0, max(input.worldPos.y - bedWp.y, 0.0), bedWp.a > 0.5);

	// Beer-Lambert depth absorption + underwater caustics + calm sky-lit scatter
	let absorb = exp(-vec3<f32>(0.42, 0.19, 0.13) * waterDepth);
	let caust = evalCaustics(bedWp.xz, t) * exp(-waterDepth * 0.28) * 0.48 * shadowFactor;
	let bedLit = bedAlb * (0.28 + max(L.y, 0.1) * water.sunColor.rgb * 0.42 * shadowFactor) + water.sunColor.rgb * caust * bedAlb;
	let deepCol = vec3<f32>(0.065, 0.115, 0.145) * mix(0.65, 1.0, shadowFactor);
	let refracted = mix(deepCol, bedLit, absorb);

	let fresnel = 0.04 + 0.96 * pow(clamp(1.0 - max(dot(N, V), 0.0), 0.0, 1.0), 4.0);
	let R = reflect(-V, N);
	let skyRefl = mix(vec3<f32>(0.24, 0.30, 0.35), vec3<f32>(0.18, 0.25, 0.32), clamp(R.y, 0.0, 1.0)) * mix(0.70, 1.0, shadowFactor);
	let spec = pow(max(dot(N, H), 0.0), 160.0) * 0.55 * shadowFactor;
	let foam = smoothstep(0.24, 0.02, waterDepth) * (0.35 + 0.45 * sin(p.x * 2.1 + p.y * 1.7 + t * 1.8));

	var col = mix(refracted, skyRefl, clamp(fresnel * 0.85 + 0.22, 0.0, 0.92)) + water.sunColor.rgb * spec;
	col = mix(col, vec3<f32>(0.58, 0.65, 0.70), clamp(foam * 0.30, 0.0, 0.35));

	// Apply same Volumetric Atmosphere Height Fog + Aerial Perspective as terrain & trees
	let toFrag = input.worldPos - water.cameraPos.xyz;
	let distCam = length(toFrag);
	let rayDir = toFrag / max(distCam, 0.0001);
	let fogDensity = water.heightFogParams.x;
	let fogHeight = water.heightFogParams.y;
	let heightFalloff = water.heightFogParams.z;
	let maxDist = water.heightFogParams.w;
	if (fogDensity > 0.00001 && maxDist > 0.1) {
		let distLimit = min(distCam, maxDist);
		let cosTheta = dot(rayDir, L);
		let g = 0.62;
		let phase = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * cosTheta, 0.05), 1.5);
		let sunTerm = water.sunColor.rgb * (phase * water.heightFogColor.w * 0.16);
		let ambTerm = water.heightFogColor.rgb * 0.64;
		var trans = 1.0;
		var scatter = vec3<f32>(0.0);
		var prevT = 0.0;
		for (var i : i32 = 0; i < 8; i = i + 1) {
			let f = f32(i + 1) / 8.0;
			let endT = distLimit * (f * f);
			let sp = water.cameraPos.xyz + rayDir * (0.5 * (prevT + endT));
			let hExp = clamp((fogHeight - sp.y) * heightFalloff, -16.0, 8.0);
			let d = min(fogDensity * exp(hExp), 2.0);
			let segT = exp(-d * (endT - prevT));
			scatter += trans * (1.0 - segT) * (ambTerm + sunTerm);
			trans *= segT;
			prevT = endT;
		}
		col = col * trans + scatter;
	}
	let aerialAmt = 1.0 - exp(-max(distCam - water.fogParams.y, 0.0) * water.fogParams.x);
	let hazeCol = mix(water.heightFogColor.rgb * 0.70, vec3<f32>(0.34, 0.36, 0.33), 0.35);
	col = mix(col, hazeCol, clamp(aerialAmt, 0.0, 0.62));

	let shoreAlpha = smoothstep(0.0, 0.08, waterDepth);
	return vec4<f32>(col, mix(0.45, 0.96, shoreAlpha));
}
)";

		static constexpr char kWaterfallWGSL[] = R"(
struct WaterfallUniforms {
	viewProj : mat4x4<f32>,
	cameraPos : vec4<f32>,
	sunColor : vec4<f32>,
	liquidColor : vec4<f32>,
	skyHorizon : vec4<f32>,
	fogParams : vec4<f32>,
};
@group(0) @binding(0) var<uniform> wf : WaterfallUniforms;

struct VSInput {
	@location(0) pos : vec3<f32>,
	@location(1) normal : vec3<f32>,
	@location(2) color : vec4<f32>,
	@location(3) uv : vec2<f32>,
};
struct VSOutput {
	@builtin(position) pos : vec4<f32>,
	@location(0) worldPos : vec3<f32>,
	@location(1) uv : vec2<f32>,
};

@vertex fn vsMain(input : VSInput) -> VSOutput {
	var out : VSOutput;
	out.pos = wf.viewProj * vec4<f32>(input.pos, 1.0);
	out.worldPos = input.pos;
	out.uv = input.uv;
	return out;
}

fn wfHash(p : vec2<f32>) -> f32 {
	let q = fract(p * vec2<f32>(127.1, 311.7));
	let r = q + dot(q, q + 34.23);
	return fract(r.x * r.y);
}

fn wfNoise(p : vec2<f32>) -> f32 {
	let i = floor(p);
	let f = fract(p);
	let u = f * f * (3.0 - 2.0 * f);
	return mix(mix(wfHash(i), wfHash(i + vec2<f32>(1.0, 0.0)), u.x),
	           mix(wfHash(i + vec2<f32>(0.0, 1.0)), wfHash(i + vec2<f32>(1.0, 1.0)), u.x), u.y);
}

@fragment fn fsMain(input : VSOutput) -> @location(0) vec4<f32> {
	let t = wf.cameraPos.w * wf.sunColor.w;
	let flowUV1 = vec2<f32>(input.uv.x * 7.0, input.uv.y * 5.0 - t * 0.9);
	let flowUV2 = vec2<f32>(input.uv.x * 14.0 + 3.1, input.uv.y * 9.0 - t * 1.45);
	let streaks = wfNoise(flowUV1) * 0.6 + wfNoise(flowUV2) * 0.4;
	let foamMask = smoothstep(0.32, 0.78, streaks + input.uv.y * 0.25);
	let edgeFade = smoothstep(0.0, 0.18, input.uv.x) * smoothstep(1.0, 0.82, input.uv.x);
	let topFade = smoothstep(0.0, 0.08, input.uv.y);
	let foamCol = vec3<f32>(0.78, 0.84, 0.88) * (0.65 + wf.sunColor.rgb * 0.14);
	var col = mix(wf.liquidColor.rgb * 0.45, foamCol, foamMask);
	let distCam = length(input.worldPos - wf.cameraPos.xyz);
	let fogAmt = 1.0 - exp(-max(distCam - wf.fogParams.y, 0.0) * wf.fogParams.x);
	col = mix(col, wf.skyHorizon.rgb, clamp(fogAmt, 0.0, 0.52));
	let alpha = clamp((0.45 + 0.55 * foamMask) * wf.liquidColor.w * edgeFade * topFade, 0.0, 0.92);
	return vec4<f32>(col, alpha);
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

		g_App.shadowVS = CreateWGSLShader(EShaderType::Vertex, "vsMain", kShadowWGSL);
		g_App.shadowPS = CreateWGSLShader(EShaderType::Fragment, "fsMain", kShadowWGSL);
		g_App.instancedShadowVS = CreateWGSLShader(EShaderType::Vertex, "vsMain", kInstancedShadowWGSL);
		g_App.terrainGBufferVS = CreateWGSLShader(EShaderType::Vertex, "vsMain", kTerrainGBufferWGSL);
		g_App.terrainGBufferPS = CreateWGSLShader(EShaderType::Fragment, "fsMain", kTerrainGBufferWGSL);
		g_App.gbufferVS = CreateWGSLShader(EShaderType::Vertex, "vsMain", kGBufferWGSL);
		g_App.gbufferPS = CreateWGSLShader(EShaderType::Fragment, "fsMain", kGBufferWGSL);
		g_App.instancedGBufferVS = CreateWGSLShader(EShaderType::Vertex, "vsMain", kInstancedGBufferWGSL);
		g_App.instancedGBufferPS = CreateWGSLShader(EShaderType::Fragment, "fsMain", kInstancedGBufferWGSL);
		g_App.fullscreenVS = CreateWGSLShader(EShaderType::Vertex, "vsMain", kFullscreenVSWGSL);
		g_App.lightingPS = CreateWGSLShader(EShaderType::Fragment, "fsMain", kLightingPSWGSL);
		g_App.waterVS = CreateWGSLShader(EShaderType::Vertex, "vsMain", kWaterWGSL);
		g_App.waterPS = CreateWGSLShader(EShaderType::Fragment, "fsMain", kWaterWGSL);
		g_App.waterfallVS = CreateWGSLShader(EShaderType::Vertex, "vsMain", kWaterfallWGSL);
		g_App.waterfallPS = CreateWGSLShader(EShaderType::Fragment, "fsMain", kWaterfallWGSL);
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

		Engine::InputLayoutDesc instLayout{};
		instLayout.stride = sizeof(FoliageInstanceData);
		instLayout.inputRate = Engine::EVertexInputRate::PerInstance;
		instLayout.elements = {
			{ "INST_C0", 0, 4, Engine::EVertexElementFormat::Float4, offsetof(FoliageInstanceData, col0) },
			{ "INST_C1", 0, 5, Engine::EVertexElementFormat::Float4, offsetof(FoliageInstanceData, col1) },
			{ "INST_C2", 0, 6, Engine::EVertexElementFormat::Float4, offsetof(FoliageInstanceData, col2) },
			{ "INST_C3", 0, 7, Engine::EVertexElementFormat::Float4, offsetof(FoliageInstanceData, col3) },
			{ "INST_TINT", 0, 8, Engine::EVertexElementFormat::Float4, offsetof(FoliageInstanceData, tintWind) }
		};

		RHIPipelineDesc shDesc{};
		shDesc.pipelineType = Engine::EPipelineType::Graphics;
		shDesc.cullMode = Engine::ECullMode::None;
		shDesc.vertexShader = g_App.shadowVS;
		shDesc.pixelShader = g_App.shadowPS;
		shDesc.colorAttachmentCount = 1;
		shDesc.colorAttachmentFormats[0] = Engine::ETextureFormat::R16G16B16A16_FLOAT;
		shDesc.depthStencilAttachmentFormat = Engine::ETextureFormat::D32_FLOAT;
		shDesc.depthStencilState.depthTestEnable = true;
		shDesc.depthStencilState.depthWriteEnable = true;
		shDesc.inputLayouts = { posLayout, matLayout };
		g_App.shadowPipeline = g_App.rhi->CreatePipeline(shDesc);

		shDesc.vertexShader = g_App.instancedShadowVS;
		shDesc.inputLayouts = { posLayout, matLayout, instLayout };
		g_App.instancedShadowPipeline = g_App.rhi->CreatePipeline(shDesc);

		RHIPipelineDesc terrDesc{};
		terrDesc.pipelineType = Engine::EPipelineType::Graphics;
		terrDesc.cullMode = Engine::ECullMode::Back;
		terrDesc.frontFace = Engine::EFrontFace::Clockwise;
		terrDesc.vertexShader = g_App.terrainGBufferVS;
		terrDesc.pixelShader = g_App.terrainGBufferPS;
		terrDesc.colorAttachmentCount = 3;
		terrDesc.colorAttachmentFormats[0] = Engine::ETextureFormat::R8G8B8A8_UNORM;
		terrDesc.colorAttachmentFormats[1] = Engine::ETextureFormat::R16G16B16A16_FLOAT;
		terrDesc.colorAttachmentFormats[2] = Engine::ETextureFormat::R16G16B16A16_FLOAT;
		terrDesc.depthStencilAttachmentFormat = Engine::ETextureFormat::D32_FLOAT;
		terrDesc.depthStencilState.depthTestEnable = true;
		terrDesc.depthStencilState.depthWriteEnable = true;
		terrDesc.inputLayouts = { posLayout, matLayout };
		g_App.terrainGBufferPipeline = g_App.rhi->CreatePipeline(terrDesc);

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

		gbDesc.cullMode = Engine::ECullMode::None;
		g_App.gbufferDoubleSidedPipeline = g_App.rhi->CreatePipeline(gbDesc);

		RHIPipelineDesc instGbDesc = gbDesc;
		instGbDesc.cullMode = Engine::ECullMode::Back;
		instGbDesc.vertexShader = g_App.instancedGBufferVS;
		instGbDesc.pixelShader = g_App.instancedGBufferPS;
		instGbDesc.inputLayouts = { posLayout, matLayout, instLayout };
		g_App.instancedGBufferPipeline = g_App.rhi->CreatePipeline(instGbDesc);

		instGbDesc.cullMode = Engine::ECullMode::None;
		g_App.instancedGBufferDoubleSidedPipeline = g_App.rhi->CreatePipeline(instGbDesc);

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

		RHIPipelineDesc wfDesc = waterDesc;
		wfDesc.vertexShader = g_App.waterfallVS;
		wfDesc.pixelShader = g_App.waterfallPS;
		g_App.waterfallPipeline = g_App.rhi->CreatePipeline(wfDesc);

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

		return g_App.shadowColor && g_App.shadowDepth &&
			g_App.gbufferAlbedo && g_App.gbufferNormal && g_App.gbufferWorldPos &&
			g_App.hdrColor && g_App.depthTexture && g_App.linearSampler && g_App.anisoWrapSampler &&
			g_App.shadowPipeline && g_App.instancedShadowPipeline &&
			g_App.terrainGBufferPipeline &&
			g_App.gbufferPipeline && g_App.gbufferDoubleSidedPipeline &&
			g_App.instancedGBufferPipeline && g_App.instancedGBufferDoubleSidedPipeline &&
			g_App.lightingPipeline && g_App.waterPipeline && g_App.waterfallPipeline &&
			g_App.postProcessPipeline;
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

		const Engine::vec3 sunL = glm::normalize(g_App.sunDir);
		const Engine::vec3 lightUp = std::abs(sunL.y) > 0.95f ? Engine::vec3(0.0f, 0.0f, 1.0f) : Engine::vec3(0.0f, 1.0f, 0.0f);
		const Engine::mat4 lightView = glm::lookAt(g_App.sceneCenter - sunL * 140.0f, g_App.sceneCenter, lightUp);
		const Engine::mat4 lightProj = glm::orthoRH_ZO(-105.0f, 105.0f, -105.0f, 105.0f, 1.0f, 320.0f);
		const Engine::mat4 lightViewProj = lightProj * lightView;

		// ── Pass 0: Directional Shadow Map ──
		logStep("Pass0(Shadow)");
		for (Engine::uint32 s = 0; s < 4u; ++s)
		{
			g_App.rhi->BindTextureSampler(nullptr, g_App.linearSampler, s);
		}
		g_App.rhi->SetViewport(0, 0, 2048u, 2048u);
		g_App.rhi->BindRenderTarget(g_App.shadowColor, g_App.shadowDepth);
		g_App.rhi->ClearRenderTarget(g_App.shadowColor, Engine::vec4(1.0f));
		g_App.rhi->ClearDepthStencil(g_App.shadowDepth, 1.0f, 0);
		{
			ShadowFrameUniforms shFrame{ lightViewProj };
			g_App.rhi->BindPipeline(g_App.shadowPipeline);
			g_App.rhi->BindConstantBuffer(&shFrame, sizeof(shFrame), 0);

			auto drawShadowMesh = [&](const Engine::mat4& world, Engine::Mesh* mesh)
			{
				if (!mesh) return;
				Engine::RHIBuffer* posVB = mesh->GetPositionBuffer();
				Engine::RHIBuffer* matVB = mesh->GetMaterialBuffer();
				Engine::RHIBuffer* ib = mesh->GetIndexBuffer();
				const Engine::uint32 indexCount = mesh->GetIndexCount();
				if (!posVB || !matVB || !ib || indexCount == 0) return;
				ShadowObjectUniforms shObj{ world };
				Engine::RHIBuffer* vbs[2] = { posVB, matVB };
				g_App.rhi->BindConstantBuffer(&shObj, sizeof(shObj), 1);
				g_App.rhi->BindVertexBuffers(0, vbs, 2);
				g_App.rhi->BindIndexBuffer(ib);
				g_App.rhi->DrawIndexed(indexCount);
			};

			if (g_App.scene)
			{
				auto& reg = g_App.scene->GetRegistry();
				auto staticView = reg.view<Engine::TransformComponent, Engine::StaticMeshRendererComponent>();
				for (auto entity : staticView)
				{
					if (!IsEntityActiveAndVisible(reg, entity) || reg.all_of<Engine::SkyAtmosphereComponent>(entity)) continue;
					const auto& smr = staticView.get<Engine::StaticMeshRendererComponent>(entity);
					Engine::mat4 world(1.0f);
					(void)Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world);
					drawShadowMesh(world, smr.meshHandle.Get());
				}
			}
			for (const auto& item : g_App.terrainMeshes)
			{
				ShadowObjectUniforms shObj{ item.world };
				Engine::RHIBuffer* vbs[2] = { item.posVB, item.matVB };
				g_App.rhi->BindConstantBuffer(&shObj, sizeof(shObj), 1);
				g_App.rhi->BindVertexBuffers(0, vbs, 2);
				g_App.rhi->BindIndexBuffer(item.ib);
				g_App.rhi->DrawIndexed(item.indexCount);
			}
			if (!g_App.instancedBatches.empty())
			{
				g_App.rhi->BindPipeline(g_App.instancedShadowPipeline);
				g_App.rhi->BindConstantBuffer(&shFrame, sizeof(shFrame), 0);
				for (const auto& b : g_App.instancedBatches)
				{
					if (!b.castShadow || !b.mesh || !b.instanceVB || b.instanceCount == 0u) continue;
					Engine::RHIBuffer* posVB = b.mesh->GetPositionBuffer();
					Engine::RHIBuffer* matVB = b.mesh->GetMaterialBuffer();
					Engine::RHIBuffer* ib = b.mesh->GetIndexBuffer();
					const Engine::uint32 indexCount = b.mesh->GetIndexCount();
					if (!posVB || !matVB || !ib || indexCount == 0u) continue;
					Engine::RHIBuffer* vbs[3] = { posVB, matVB, b.instanceVB };
					g_App.rhi->BindVertexBuffers(0, vbs, 3);
					g_App.rhi->BindIndexBuffer(ib);
					g_App.rhi->DrawIndexedInstanced(indexCount, b.instanceCount);
				}
			}
		}

		// ── Pass 1: G-Buffer MRT ──
		logStep("Pass1(GBuffer)");
		g_App.rhi->SetViewport(0, 0, g_App.width, g_App.height);
		for (Engine::uint32 s = 0; s < 4u; ++s)
		{
			g_App.rhi->BindTextureSampler(nullptr, g_App.linearSampler, s);
		}
		Engine::RHITexture* gbufferTargets[3] = { g_App.gbufferAlbedo, g_App.gbufferNormal, g_App.gbufferWorldPos };
		g_App.rhi->BindRenderTargets(3, gbufferTargets, g_App.depthTexture);
		g_App.rhi->ClearRenderTarget(g_App.gbufferAlbedo, Engine::vec4(0.0f));
		g_App.rhi->ClearDepthStencil(g_App.depthTexture, 1.0f, 0);

		GBufferFrameUniforms gbFrame{ viewProj, Engine::vec4(g_App.camPos, static_cast<float>(nowMs * 0.001)) };
		g_App.rhi->BindPipeline(g_App.gbufferPipeline);
		g_App.rhi->BindConstantBuffer(&gbFrame, sizeof(gbFrame), 0);

		if (g_App.scene)
		{
			auto& reg = g_App.scene->GetRegistry();
			auto drawMesh = [&](entt::entity entity, const Engine::mat4& world, Engine::Mesh* mesh, Engine::MaterialInterface* mat, bool forceDoubleSided, bool forceAlphaCutout)
			{
				if (!mesh) mesh = g_App.fallbackCube.Get();
				if (!mesh) return;

				Engine::RHIBuffer* posVB = mesh->GetPositionBuffer();
				Engine::RHIBuffer* matVB = mesh->GetMaterialBuffer();
				Engine::RHIBuffer* ib = mesh->GetIndexBuffer();
				const Engine::uint32 indexCount = mesh->GetIndexCount();
				if (!posVB || !matVB || !ib || indexCount == 0) return;

				Engine::vec4 baseColor = entity != entt::null ? EntityTint(entity, world) : Engine::vec4(1.0f);
				Engine::vec4 pbrParams(0.65f, 0.0f, 0.0f, forceAlphaCutout ? 1.0f : 0.0f);
				Engine::RHITexture* albedoRhiTex = nullptr;
				bool doubleSided = forceDoubleSided;
				if (mat)
				{
					Engine::MaterialConstants mc{};
					mat->BuildMaterialConstants(mc);
					pbrParams.x = mc.roughness;
					pbrParams.y = mc.metallic;
					if (mat->GetBlendMode() == Engine::EBlendMode::Masked)
					{
						pbrParams.w = 1.0f;
						doubleSided = true;
					}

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
				g_App.rhi->BindPipeline(doubleSided ? g_App.gbufferDoubleSidedPipeline : g_App.gbufferPipeline);
				g_App.rhi->BindTextureSampler(albedoRhiTex, g_App.anisoWrapSampler, 0);
				g_App.rhi->BindConstantBuffer(&objUniforms, sizeof(objUniforms), 1);
				g_App.rhi->BindVertexBuffers(0, vbs, 2);
				g_App.rhi->BindIndexBuffer(ib);
				g_App.rhi->DrawIndexed(indexCount);
			};

			auto staticView = reg.view<Engine::TransformComponent, Engine::StaticMeshRendererComponent>();
			for (auto entity : staticView)
			{
				if (!IsEntityActiveAndVisible(reg, entity) || reg.all_of<Engine::SkyAtmosphereComponent>(entity)) continue;
				const auto& smr = staticView.get<Engine::StaticMeshRendererComponent>(entity);
				Engine::mat4 world(1.0f);
				(void)Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world);
				drawMesh(entity, world, smr.meshHandle.Get(), smr.materialHandle.Get(), false, false);
			}

			auto skinnedView = reg.view<Engine::TransformComponent, Engine::SkinnedMeshRendererComponent>();
			for (auto entity : skinnedView)
			{
				const auto& sk = skinnedView.get<Engine::SkinnedMeshRendererComponent>(entity);
				Engine::mat4 world(1.0f);
				(void)Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world);
				drawMesh(entity, world, sk.meshHandle.Get(), sk.materialHandle.Get(), false, false);
			}

			if (!g_App.instancedBatches.empty())
			{
				for (const auto& b : g_App.instancedBatches)
				{
					if (!b.mesh || !b.instanceVB || b.instanceCount == 0u) continue;
					Engine::RHIBuffer* posVB = b.mesh->GetPositionBuffer();
					Engine::RHIBuffer* matVB = b.mesh->GetMaterialBuffer();
					Engine::RHIBuffer* ib = b.mesh->GetIndexBuffer();
					const Engine::uint32 indexCount = b.mesh->GetIndexCount();
					if (!posVB || !matVB || !ib || indexCount == 0u) continue;

					Engine::vec4 baseColor = b.isGrass ? Engine::vec4(0.055f, 0.24f, 0.06f, 1.0f) : Engine::vec4(1.0f);
					Engine::vec4 pbrParams(b.isGrass ? 0.85f : 0.72f, 0.0f, 0.0f, b.alphaCutout ? 1.0f : 0.0f);
					Engine::RHITexture* albedoRhiTex = nullptr;
					bool doubleSided = b.doubleSided;

					if (b.mat)
					{
						Engine::MaterialConstants mc{};
						b.mat->BuildMaterialConstants(mc);
						pbrParams.x = b.isGrass ? std::max(mc.roughness, 0.82f) : mc.roughness;
						pbrParams.y = mc.metallic;
						if (b.mat->GetBlendMode() == Engine::EBlendMode::Masked)
						{
							pbrParams.w = 1.0f;
							doubleSided = true;
						}
						Engine::Texture* tex = b.mat->GetTextureBySlot(0);
						if (!tex) tex = b.mat->GetTexture("AlbedoMap");
						if (!tex) tex = b.mat->GetTexture("BaseColorMap");
						if (tex && tex->GetRHITexture())
						{
							albedoRhiTex = tex->GetRHITexture();
							baseColor = mc.baseColor;
							pbrParams.z = b.isGrass ? 3.0f : 1.0f;
						}
						else
						{
							baseColor = mc.baseColor;
							pbrParams.z = b.isGrass ? 2.0f : 0.0f;
						}
					}
					else if (b.isGrass)
					{
						pbrParams.z = 2.0f;
					}

					ObjectUniforms objUniforms{ Engine::mat4(1.0f), baseColor, pbrParams };
					Engine::RHIBuffer* vbs[3] = { posVB, matVB, b.instanceVB };
					g_App.rhi->BindPipeline(doubleSided ? g_App.instancedGBufferDoubleSidedPipeline : g_App.instancedGBufferPipeline);
					g_App.rhi->BindTextureSampler(albedoRhiTex, g_App.anisoWrapSampler, 0);
					g_App.rhi->BindConstantBuffer(&objUniforms, sizeof(objUniforms), 1);
					g_App.rhi->BindVertexBuffers(0, vbs, 3);
					g_App.rhi->BindIndexBuffer(ib);
					g_App.rhi->DrawIndexedInstanced(indexCount, b.instanceCount);
				}
			}

			if (!g_App.terrainMeshes.empty())
			{
				g_App.rhi->BindPipeline(g_App.terrainGBufferPipeline);
				for (const auto& item : g_App.terrainMeshes)
				{
					TerrainUniforms terrUniforms{ item.world, item.layerTiling, item.layerHasTex };
					Engine::RHIBuffer* vbs[2] = { item.posVB, item.matVB };
					for (Engine::uint32 li = 0; li < 4u; ++li)
					{
						g_App.rhi->BindTextureSampler(item.layerAlbedos[li], g_App.anisoWrapSampler, li);
					}
					g_App.rhi->BindConstantBuffer(&terrUniforms, sizeof(terrUniforms), 1);
					g_App.rhi->BindVertexBuffers(0, vbs, 2);
					g_App.rhi->BindIndexBuffer(item.ib);
					g_App.rhi->DrawIndexed(item.indexCount);
				}
			}
		}

		// ── Pass 2: Deferred PBR Lighting + Atmospheric Sky & Fog -> hdrColor ──
		logStep("Pass2(Lighting)");
		auto toLinearSrgb3 = [](const Engine::vec3& c) -> Engine::vec3
		{
			return Engine::vec3(
				std::pow(std::max(c.r, 0.0f), 2.2f),
				std::pow(std::max(c.g, 0.0f), 2.2f),
				std::pow(std::max(c.b, 0.0f), 2.2f));
		};

		LightingUniforms lightUbo{};
		lightUbo.invViewProj = glm::inverse(viewProj);
		lightUbo.lightViewProj = lightViewProj;
		lightUbo.cameraPos = Engine::vec4(g_App.camPos, static_cast<float>(nowMs * 0.001));
		lightUbo.sunDir = Engine::vec4(g_App.sunDir, 0.0f);
		lightUbo.sunColor = Engine::vec4(g_App.sunColor, 1.0f);
		lightUbo.skyZenith = Engine::vec4(g_App.skyZenith, 0.0f);
		lightUbo.skyHorizon = Engine::vec4(g_App.skyHorizon, 0.0f);
		lightUbo.fogParams = Engine::vec4(0.0042f, 22.0f, 0.0f, 0.0f);
		lightUbo.cloudParams = g_App.cloudParams;
		lightUbo.cloudAltitude = g_App.cloudAltitude;
		lightUbo.heightFogColor = Engine::vec4(toLinearSrgb3(g_App.heightFogColorSrgb), g_App.heightFogSunScattering);
		lightUbo.heightFogParams = g_App.heightFogEnabled
			? Engine::vec4(g_App.heightFogDensity, g_App.heightFogHeight, g_App.heightFogFalloff, g_App.heightFogMaxDist)
			: Engine::vec4(0.0f, 0.0f, 0.15f, 0.0f);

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

			auto toLinear3 = [](const Engine::vec3& c) -> Engine::vec3
			{
				return Engine::vec3(
					std::pow(std::max(c.r, 0.0f), 2.2f),
					std::pow(std::max(c.g, 0.0f), 2.2f),
					std::pow(std::max(c.b, 0.0f), 2.2f));
			};

			Engine::uint32 fvCount = 0;
			auto fogView = reg.view<Engine::TransformComponent, Engine::LocalFogVolumeComponent>();
			for (auto entity : fogView)
			{
				if (fvCount >= 4u) break;
				if (!IsEntityActiveAndVisible(reg, entity)) continue;
				const auto& fv = fogView.get<Engine::LocalFogVolumeComponent>(entity);
				if (!fv.IsEnabled || fv.Radius <= 0.05f || fv.Density <= 0.001f) continue;
				Engine::mat4 world(1.0f);
				(void)Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world);
				const float maxScale = std::max({ glm::length(Engine::vec3(world[0])), glm::length(Engine::vec3(world[1])), glm::length(Engine::vec3(world[2])) });
				lightUbo.fogVolumes[fvCount].posRadius = Engine::vec4(Engine::vec3(world[3]), fv.Radius * std::max(maxScale, 0.01f));
				lightUbo.fogVolumes[fvCount].colorDensity = Engine::vec4(toLinear3(fv.FogColor), fv.Density);
				++fvCount;
			}

			auto smokeView = reg.view<Engine::TransformComponent, Engine::FluidSmokeVolumeComponent>();
			for (auto entity : smokeView)
			{
				if (fvCount >= 4u) break;
				if (!IsEntityActiveAndVisible(reg, entity)) continue;
				const auto& sv = smokeView.get<Engine::FluidSmokeVolumeComponent>(entity);
				if (!sv.IsEnabled || sv.DensityScale <= 0.001f) continue;
				Engine::mat4 world(1.0f);
				(void)Engine::TransformSystem::TryGetWorldMatrix(reg, entity, world);
				const float maxScale = std::max({ glm::length(Engine::vec3(world[0])), glm::length(Engine::vec3(world[1])), glm::length(Engine::vec3(world[2])) });
				const float radius = std::max({ sv.BoundsHalfExtents.x, sv.BoundsHalfExtents.y, sv.BoundsHalfExtents.z }) * std::max(maxScale, 0.01f);
				lightUbo.fogVolumes[fvCount].posRadius = Engine::vec4(Engine::vec3(world[3]), std::max(radius, 0.5f));
				lightUbo.fogVolumes[fvCount].colorDensity = Engine::vec4(toLinear3(sv.FogColor), sv.DensityScale * 0.45f);
				++fvCount;
			}
			lightUbo.fogParams.w = static_cast<float>(fvCount);
		}

		g_App.rhi->BindRenderTarget(g_App.hdrColor, nullptr);
		g_App.rhi->ClearRenderTarget(g_App.hdrColor, Engine::vec4(0.0f, 0.0f, 0.0f, 1.0f));
		g_App.rhi->BindPipeline(g_App.lightingPipeline);
		g_App.rhi->BindConstantBuffer(&lightUbo, sizeof(lightUbo), 0);
		g_App.rhi->BindTextureSampler(g_App.gbufferAlbedo, g_App.linearSampler, 0);
		g_App.rhi->BindTextureSampler(g_App.gbufferNormal, g_App.linearSampler, 1);
		g_App.rhi->BindTextureSampler(g_App.gbufferWorldPos, g_App.linearSampler, 2);
		g_App.rhi->BindTextureSampler(g_App.shadowColor, g_App.linearSampler, 3);
		g_App.rhi->Draw(3);

		// ── Pass 3: Forward Translucent Water -> hdrColor ──
		if (!g_App.waterMeshes.empty())
		{
			logStep("Pass3(Water)");
			WaterUniforms waterUbo{};
			waterUbo.viewProj = viewProj;
			waterUbo.lightViewProj = lightViewProj;
			waterUbo.cameraPos = Engine::vec4(g_App.camPos, static_cast<float>(nowMs * 0.001));
			waterUbo.sunDir = Engine::vec4(g_App.sunDir, 0.0f);
			waterUbo.sunColor = Engine::vec4(g_App.sunColor, 0.0f);
			waterUbo.skyHorizon = lightUbo.skyHorizon;
			waterUbo.fogParams = lightUbo.fogParams;
			waterUbo.screenTexel = Engine::vec4(1.0f / static_cast<float>(g_App.width), 1.0f / static_cast<float>(g_App.height), 0.0f, 0.0f);
			waterUbo.heightFogColor = lightUbo.heightFogColor;
			waterUbo.heightFogParams = lightUbo.heightFogParams;

			g_App.rhi->BindRenderTarget(g_App.hdrColor, g_App.depthTexture);
			g_App.rhi->BindPipeline(g_App.waterPipeline);
			g_App.rhi->BindConstantBuffer(&waterUbo, sizeof(waterUbo), 0);
			g_App.rhi->BindTextureSampler(g_App.gbufferWorldPos, g_App.linearSampler, 0);
			g_App.rhi->BindTextureSampler(g_App.gbufferAlbedo, g_App.linearSampler, 1);
			g_App.rhi->BindTextureSampler(g_App.shadowColor, g_App.linearSampler, 2);
			for (const auto& wItem : g_App.waterMeshes)
			{
				Engine::RHIBuffer* vbs[2] = { wItem.posVB, wItem.matVB };
				g_App.rhi->BindVertexBuffers(0, vbs, 2);
				g_App.rhi->BindIndexBuffer(wItem.ib);
				g_App.rhi->DrawIndexed(wItem.indexCount);
			}
		}

		if (!g_App.waterfallMeshes.empty())
		{
			logStep("Pass3b(Waterfall)");
			g_App.rhi->BindRenderTarget(g_App.hdrColor, g_App.depthTexture);
			g_App.rhi->BindPipeline(g_App.waterfallPipeline);
			g_App.rhi->BindTextureSampler(nullptr, g_App.linearSampler, 0);
			g_App.rhi->BindTextureSampler(nullptr, g_App.linearSampler, 1);

			for (const auto& wfItem : g_App.waterfallMeshes)
			{
				const Engine::vec3 linLiquid(
					std::pow(std::max(wfItem.liquidColor.r, 0.0f), 2.2f),
					std::pow(std::max(wfItem.liquidColor.g, 0.0f), 2.2f),
					std::pow(std::max(wfItem.liquidColor.b, 0.0f), 2.2f));
				WaterfallUniforms wfUbo{};
				wfUbo.viewProj = viewProj;
				wfUbo.cameraPos = Engine::vec4(g_App.camPos, static_cast<float>(nowMs * 0.001));
				wfUbo.sunColor = Engine::vec4(g_App.sunColor, wfItem.scrollSpeed);
				wfUbo.liquidColor = Engine::vec4(linLiquid, wfItem.opacity);
				wfUbo.skyHorizon = lightUbo.skyHorizon;
				wfUbo.fogParams = lightUbo.fogParams;

				Engine::RHIBuffer* vbs[2] = { wfItem.posVB, wfItem.matVB };
				g_App.rhi->BindConstantBuffer(&wfUbo, sizeof(wfUbo), 0);
				g_App.rhi->BindVertexBuffers(0, vbs, 2);
				g_App.rhi->BindIndexBuffer(wfItem.ib);
				g_App.rhi->DrawIndexed(wfItem.indexCount);
			}
		}

		// ── Pass 4: HDR Bloom + ACES Tone Mapping + Gamma -> BackBuffer ──
		logStep("Pass4(PostProcess)");
		PostProcessUniforms postUbo{};
		postUbo.params = Engine::vec4(g_App.ppExposure, g_App.ppGamma, g_App.ppBloomStrength, 0.0f);
		postUbo.texel = Engine::vec4(1.0f / static_cast<float>(g_App.width), 1.0f / static_cast<float>(g_App.height), 0.0f, 0.0f);

		g_App.rhi->BindRenderTarget(g_App.rhi->GetBackBuffer(), nullptr);
		g_App.rhi->ClearRenderTarget(g_App.rhi->GetBackBuffer(), Engine::vec4(0.0f, 0.0f, 0.0f, 1.0f));
		g_App.rhi->BindPipeline(g_App.postProcessPipeline);
		g_App.rhi->BindConstantBuffer(&postUbo, sizeof(postUbo), 0);
		g_App.rhi->BindTextureSampler(g_App.hdrColor, g_App.linearSampler, 0);
		for (Engine::uint32 s = 1; s < 4u; ++s)
		{
			g_App.rhi->BindTextureSampler(nullptr, g_App.linearSampler, s);
		}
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
