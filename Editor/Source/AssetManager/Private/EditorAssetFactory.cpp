#include "Editor_Includes.h"
#include "EditorAssetFactory.h"

#include "ActionTimelineAsset.h"
#include "AnimatorStateMachine.h"
#include "CameraComponent.h"
#include "CompositeEffect.h"
#include "Functions.h"
#include "Graph.h"
#include "GraphRegistry.h"
#include "GraphFile.h"
#include "LightComponent.h"
#include "Material.h"
#include "MaterialInstance.h"
#include "MaterialInterface.h"
#include "Mesh.h"
#include "ParticleEffect.h"
#include "PhysicsMaterial.h"
#include "PlatformPath.h"
#include "PostProcessComponent.h"
#include "PostProcessPipeline.h"
#include "ReflectionRegistry.h"
#include "RenderComponents.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "ShaderGraphCompiler.h"
#include "Sprite.h"
#include "SpriteAnimation.h"
#include "TerrainLayerAsset.h"
#include "Texture.h"
#include "TransformComponent.h"
#include "WorldComponents.h"
#include <archive/JsonArchive.h>
#include <fstream>

namespace Editor::AssetFactory
{
	namespace
	{
		Entity AddBasicEntity(Engine::Scene& scene, const std::wstring& name)
		{
			const Entity entity = scene.CreateEntity();
			scene.AddComponent<HierarchyComponent>(entity);
			scene.AddComponent<NameComponent>(entity, name);
			scene.AddComponent<FlagComponent>(entity, EEntityFlag::Default);
			auto& transform = scene.AddComponent<TransformComponent>(entity);
			transform.position = vec3(0.0f, 0.0f, 0.0f);
			transform.rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
			transform.scale = vec3(1.0f, 1.0f, 1.0f);
			scene.AddComponent<WorldTransformComponent>(entity);
			return entity;
		}

		ResourceHandle<MaterialInterface> ResolveMaterialHandle(const std::wstring& materialKey)
		{
			auto& rm = ResourceManager::Get();
			ResourceHandle<MaterialInterface> handle = rm.GetResourceHandle<MaterialInterface>(materialKey);
			if (!handle && !materialKey.empty())
			{
				const std::wstring virtualUri = PlatformPath::ToVirtualUri(materialKey);
				if (!virtualUri.empty() && virtualUri != materialKey)
					handle = rm.GetResourceHandle<MaterialInterface>(virtualUri);
			}
			if (!handle && !materialKey.empty())
			{
				const auto loaded = rm.LoadFile(materialKey);
				if (rm.IsValid(loaded))
					handle = ResourceHandle<MaterialInterface>(loaded);
			}
			return handle;
		}
	}

	std::filesystem::path GenerateUniquePath(const std::filesystem::path& directory,
		const std::wstring& baseStem, const std::wstring& extension)
	{
		std::filesystem::path candidate = directory / (baseStem + extension);
		int suffix = 1;
		std::error_code ec;
		while (std::filesystem::exists(candidate, ec))
		{
			candidate = directory / (baseStem + L"_" + std::to_wstring(suffix++) + extension);
		}
		return candidate;
	}

	std::wstring StripCompoundExtension(const std::filesystem::path& path)
	{
		std::wstring filename = path.filename().wstring();
		std::wstring lower = filename;
		std::ranges::transform(lower, lower.begin(), ::towlower);

		static constexpr const wchar_t* kCompoundSuffixes[] = {
			L".actiontimeline.json",
			L".bammatinst.json",
			L".bamanimator.json",
			L".bamtimeline.json",
			L".bamphysmat.json",
			L".bamterrainlayer.json",
			L".bamsprite.json",
			L".bamspriteanim.json",
			L".bamshader.json",
			L".bamprefab.json",
			L".bamscene.json",
			L".bamgraph.json",
			L".bameffect.json",
			L".bammodel.json",
			L".bammesh.json",
			L".bamskel.json",
			L".bamanim.json",
			L".bammat.json",
			L".bamtex.json",
			L".bamvfx.json",
			L".bampost.json",
			L".bampostfx.json",
			L".scene.json",
			L".config.json",
			L".cfg.json"
		};

		for (const wchar_t* suffix : kCompoundSuffixes)
		{
			const std::wstring_view suffixView(suffix);
			if (lower.size() > suffixView.size() && lower.ends_with(suffixView))
				return filename.substr(0, filename.size() - suffixView.size());
		}

		return path.stem().wstring();
	}

	std::filesystem::path ResolveWritableDirectory(const std::filesystem::path& sourcePath,
		const std::wstring& fallbackProjectSubdir)
	{
		const std::filesystem::path sourceDir = std::filesystem::is_directory(sourcePath)
			? sourcePath : sourcePath.parent_path();

		if (!PlatformPath::IsReadOnlyTarget(sourcePath) ||
			PlatformPath::GetEngineResourceRoot() == PlatformPath::GetProjectAssetRoot())
			return sourceDir;

		std::filesystem::path targetDir = PlatformPath::GetProjectAssetRoot();
		if (!fallbackProjectSubdir.empty())
			targetDir /= fallbackProjectSubdir;
		std::error_code ec;
		std::filesystem::create_directories(targetDir, ec);
		return targetDir;
	}

	void AssignAssetIdentity(Engine::Resource& resource, const std::filesystem::path& outputPath)
	{
		const std::wstring relativePath = Engine::NormalizePath(PlatformPath::ToProjectRelative(outputPath).wstring());
		resource.SetKey(relativePath);
		resource.SetPath(relativePath);
	}

	void PopulateBasicScene(Engine::Scene& scene)
	{
		// 1. Main Camera
		const Entity camEntity = AddBasicEntity(scene, L"Main Camera");
		auto& cam = scene.AddComponent<CameraComponent>(camEntity);
		cam.CameraType = ECameraType::Perspective;
		cam.FOV = 60.0f;
		cam.NearPlane = 0.1f;
		cam.FarPlane = 1000.0f;
		cam.IsMainCamera = true;
		auto& camTrans = scene.GetComponent<TransformComponent>(camEntity);
		camTrans.position = vec3(0.0f, 1.3f, -4.5f);
		camTrans.eulerRotation = vec3(0.0f, 0.0f, 0.0f);
		camTrans.rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);

		// 2. Directional Light
		const Entity lightEntity = AddBasicEntity(scene, L"Directional Light");
		auto& light = scene.AddComponent<LightComponent>(lightEntity);
		light.LightType = ELightType::Directional;
		light.Color = vec3(1.0f, 0.95f, 0.85f);
		light.Intensity = 1.2f;
		light.Flags = ELightFlags::UseInDeferredRendering | ELightFlags::AffectDiffuse | ELightFlags::AffectSpecular | ELightFlags::CastShadows;
		light.ShadowRange = 50.0f;
		light.ShadowBias = 0.002f;
		auto& lightTrans = scene.GetComponent<TransformComponent>(lightEntity);
		lightTrans.position = vec3(0.0f, 5.0f, -5.0f);
		lightTrans.eulerRotation = vec3(45.0f, -30.0f, 0.0f);
		lightTrans.rotation = glm::quat(glm::radians(lightTrans.eulerRotation));

		// 3. PostProcessVolume (Bloom & ToneMapping)
		const Entity ppEntity = AddBasicEntity(scene, L"PostProcessVolume");
		auto& ppComp = scene.AddComponent<PostProcessComponent>(ppEntity);
		ppComp.IsEnabled = true;
		ppComp.IsUnbound = true;
		ppComp.PresetName = "DefaultPreset";
		ppComp.PipelineSettings =
			"{\n    \"Effects\": [\n        {\n            \"Enabled\": true,\n            \"Name\": \"Bloom\",\n"
			"            \"Parameters\": {\n                \"Intensity\": 1,\n                \"Scatter\": 0.699999988079071,\n"
			"                \"SoftKnee\": 0.5,\n                \"Threshold\": 0.800000011920929\n            }\n        },\n"
			"        {\n            \"Enabled\": true,\n            \"Name\": \"Tone Mapping (ACES)\",\n"
			"            \"Parameters\": {\n                \"Exposure\": 1,\n                \"Gamma\": 2.200000047683716\n"
			"            }\n        }\n    ]\n}";

		// 4. Ground Plane
		const Entity planeEntity = AddBasicEntity(scene, L"Ground Plane");
		auto& planeTrans = scene.GetComponent<TransformComponent>(planeEntity);
		planeTrans.position = vec3(0.0f, 0.0f, 0.0f);
		planeTrans.scale = vec3(10.0f, 1.0f, 10.0f);

		auto& rm = ResourceManager::Get();
		const auto meshHandle = rm.GetResourceHandle<Mesh>(L"PlaneMesh");
		const auto materialHandle = ResolveMaterialHandle(DefaultMaterialUri);
		if (meshHandle && materialHandle)
		{
			scene.AddComponent<StaticMeshRendererComponent>(planeEntity, meshHandle, materialHandle);
		}
	}

	std::optional<std::filesystem::path> CreateSceneFile(const std::filesystem::path& directory,
		ESceneTemplate templateType, const std::wstring& baseStem)
	{
		const std::filesystem::path outputPath = GenerateUniquePath(directory, baseStem, L".bamscene.json");
		Engine::Scene* tempScene = Engine::Scene::Create();
		if (!tempScene)
		{
			EDITOR_LOG_WARN("Scene creation failed: could not allocate temporary scene");
			return std::nullopt;
		}

		tempScene->SetName(StripCompoundExtension(outputPath));
		if (templateType == ESceneTemplate::Basic)
			PopulateBasicScene(*tempScene);

		archive::JsonArchive ar;
		auto result = tempScene->WriteArchive(ar);
		if (result)
			result = ar.SaveToFile(outputPath);

		Safe_Release(tempScene);

		if (!result)
		{
			EDITOR_LOG_WARN("Scene creation failed: code={}, path={}",
				static_cast<int32>(result.Code), Engine::Unicode::WideToUtf8(outputPath.wstring()));
			return std::nullopt;
		}
		return outputPath;
	}

	std::optional<std::filesystem::path> CreatePrefabFile(const std::filesystem::path& directory,
		const std::wstring& baseStem)
	{
		const std::filesystem::path outputPath = GenerateUniquePath(directory, baseStem, L".bamprefab.json");
		Engine::Scene* tempScene = Engine::Scene::Create();
		if (!tempScene)
		{
			EDITOR_LOG_WARN("Prefab creation failed: could not allocate temporary scene");
			return std::nullopt;
		}

		const Entity root = AddBasicEntity(*tempScene, StripCompoundExtension(outputPath));
		archive::JsonArchive ar;
		auto result = tempScene->WritePrefabArchive(ar, root);
		if (result)
			result = ar.SaveToFile(outputPath);

		Safe_Release(tempScene);

		if (!result)
		{
			EDITOR_LOG_WARN("Prefab creation failed: code={}, path={}",
				static_cast<int32>(result.Code), Engine::Unicode::WideToUtf8(outputPath.wstring()));
			return std::nullopt;
		}
		return outputPath;
	}

	std::optional<std::filesystem::path> CreateLogicGraphFile(const std::filesystem::path& directory,
		const std::wstring& baseStem)
	{
		if (!ReflectionRegistry::IsCreated())
		{
			EDITOR_LOG_WARN("Graph creation failed: ReflectionRegistry is not initialized");
			return std::nullopt;
		}

		const std::filesystem::path outputPath = GenerateUniquePath(directory, baseStem, L".bamgraph.json");
		Engine::Graph graph(Engine::EGraphDomain::Logic);
		Engine::GraphRegistry registry;
		(void)registry.RegisterBuiltins();
		(void)graph.AddNode(registry, "Event.Update");

		const auto& reflection = ReflectionRegistry::Get();
		const auto result = Engine::SaveGraphJson(outputPath, graph, registry,
			reflection.GetRegistry(), reflection.GetPropertyCodecs());
		if (!result.Succeeded())
		{
			EDITOR_LOG_WARN("Graph creation failed: path={}", Engine::Unicode::WideToUtf8(outputPath.wstring()));
			return std::nullopt;
		}
		return outputPath;
	}

	bool SaveDefaultShaderGraph(const std::filesystem::path& path, bool terrain)
	{
		if (!ReflectionRegistry::IsCreated()) return false;

		Engine::Graph graph(Engine::EGraphDomain::Shader);
		Engine::GraphRegistry registry;
		if (!registry.RegisterBuiltins().Succeeded()) return false;
		if (!terrain || !Engine::ShaderGraphCompiler::BuildDefaultTerrainGraph(registry, graph).Succeeded())
		{
			graph = Engine::Graph(Engine::EGraphDomain::Shader);
			const auto node = graph.AddNode(registry, "Shader.MaterialOutput");
			if (!node.Succeeded() || !graph.SetNodePosition(node.Node, 400.0f, 250.0f).Succeeded()) return false;
		}

		const auto& reflection = ReflectionRegistry::Get();
		return Engine::SaveGraphJson(path, graph, registry, reflection.GetRegistry(), reflection.GetPropertyCodecs()).Succeeded();
	}

	std::optional<std::filesystem::path> CreateShaderGraphFile(const std::filesystem::path& directory)
	{
		const auto path = GenerateUniquePath(directory, L"NewShaderGraph", L".bamgraph.json");
		if (!SaveDefaultShaderGraph(path)) return std::nullopt;
		return path;
	}

	Engine::AnimatorStateMachine MakeDefaultAnimatorController()
	{
		Engine::AnimatorStateMachine controller;
		controller.defaultState = "Idle";
		controller.states.push_back(Engine::AnimState{ "Idle" });
		return controller;
	}

	std::optional<std::filesystem::path> CreateAnimatorControllerFile(const std::filesystem::path& directory)
	{
		if (!ReflectionRegistry::IsCreated()) return std::nullopt;
		const auto path = GenerateUniquePath(directory, L"NewController", L".bamanimator.json");
		if (!MakeDefaultAnimatorController().SaveToFile(Engine::Unicode::WideToUtf8(path.wstring()))) return std::nullopt;
		return path;
	}

	std::optional<std::filesystem::path> CreateMaterialFile(const std::filesystem::path& directory,
		const std::wstring& baseStem)
	{
		const std::filesystem::path outputPath = GenerateUniquePath(directory, baseStem, L".bammat.json");
		Engine::Material* material = Engine::Material::CreateEmpty();
		if (!material)
			return std::nullopt;

		auto& rm = ResourceManager::Get();
		AssignAssetIdentity(*material, outputPath);
		const EResult result = rm.SaveToJsonFile(material, outputPath.wstring());
		ResourceManager::DestroyUnregisteredResource(material); // 등록하지 않은 임시 객체: DestroyResource는 찾지 못해 지우지 않는다
		if (result != EResult::Success)
		{
			EDITOR_LOG_WARN("Material creation failed: {}, path={}", ResultToString(result),
				Engine::Unicode::WideToUtf8(outputPath.wstring()));
			return std::nullopt;
		}
		return outputPath;
	}

	std::optional<std::filesystem::path> CreateMaterialInstanceFile(const std::filesystem::path& directory,
		const std::wstring& baseMaterialKeyOrPath, const std::wstring& baseStem,
		const std::function<void(Engine::MaterialInstance&)>& configure)
	{
		const std::filesystem::path outputPath = GenerateUniquePath(directory, baseStem, L".bammatinst.json");
		auto& rm = ResourceManager::Get();

		const std::wstring baseKey = baseMaterialKeyOrPath.empty()
			? std::wstring(DefaultMaterialUri)
			: baseMaterialKeyOrPath;
		auto baseHandle = rm.GetResourceHandle<Engine::Material>(baseKey);
		if (!baseHandle.IsValid())
		{
			const std::wstring relKey = PlatformPath::ToProjectRelative(baseKey).wstring();
			if (!relKey.empty())
				baseHandle = rm.GetResourceHandle<Engine::Material>(relKey);
			if (!baseHandle.IsValid())
				baseHandle = ResourceHandle<Engine::Material>(rm.LoadFile(relKey.empty() ? baseKey : relKey));
		}
		if (!baseHandle.IsValid())
		{
			EDITOR_LOG_WARN("MaterialInstance creation failed: base material not found ({})",
				Engine::Unicode::WideToUtf8(baseKey));
			return std::nullopt;
		}

		MaterialInstanceDesc desc{};
		desc.BaseMaterialHandle = baseHandle;
		Engine::MaterialInstance* instance = Engine::MaterialInstance::Create(&desc);
		if (!instance)
			return std::nullopt;

		AssignAssetIdentity(*instance, outputPath);
		if (configure)
			configure(*instance);
		const EResult result = rm.SaveToJsonFile(instance, outputPath.wstring());
		ResourceManager::DestroyUnregisteredResource(instance);
		if (result != EResult::Success)
		{
			EDITOR_LOG_WARN("MaterialInstance creation failed: {}, path={}", ResultToString(result),
				Engine::Unicode::WideToUtf8(outputPath.wstring()));
			return std::nullopt;
		}
		return outputPath;
	}

	std::optional<std::filesystem::path> CreateSpriteFile(const std::filesystem::path& directory,
		const std::filesystem::path& texturePath, const std::wstring& baseStem)
	{
		const std::wstring stem = baseStem.empty() ? StripCompoundExtension(texturePath) : baseStem;
		const std::filesystem::path outputPath = GenerateUniquePath(directory, stem, L".bamsprite.json");

		auto& rm = ResourceManager::Get();
		const std::wstring relTexPath = PlatformPath::ToProjectRelative(texturePath).wstring();
		auto texHandle = rm.LoadFile(relTexPath.empty() ? texturePath.wstring() : relTexPath);
		if (!texHandle.IsValid() || !dynamic_cast<Engine::Texture*>(rm.GetResource(texHandle)))
		{
			EDITOR_LOG_WARN("Sprite creation failed: texture load failed ({})",
				Engine::Unicode::WideToUtf8(texturePath.wstring()));
			return std::nullopt;
		}

		SpriteCreateDesc desc{};
		desc.texture = ResourceHandle<Engine::Texture>(texHandle);
		desc.pivot = vec2(0.5f, 0.5f);
		desc.region = Rect(0.f, 0.f, 0.f, 0.f);
		Engine::Sprite* sprite = Engine::Sprite::Create(&desc);
		if (!sprite)
			return std::nullopt;

		AssignAssetIdentity(*sprite, outputPath);
		const EResult result = rm.SaveToJsonFile(sprite, outputPath.wstring());
		ResourceManager::DestroyUnregisteredResource(sprite);
		if (result != EResult::Success)
		{
			EDITOR_LOG_WARN("Sprite creation failed: {}, path={}", ResultToString(result),
				Engine::Unicode::WideToUtf8(outputPath.wstring()));
			return std::nullopt;
		}
		return outputPath;
	}

	std::optional<std::filesystem::path> CreateSpriteAnimationFile(const std::filesystem::path& directory,
		const std::filesystem::path& spritePath)
	{
		auto& rm = ResourceManager::Get();
		const auto handle = rm.LoadFile(spritePath.wstring());
		if (!handle.IsValid() || !dynamic_cast<Engine::Sprite*>(rm.GetResource(handle))) return std::nullopt;
		const ResourceHandle<Engine::Sprite> sprite(handle);

		const auto path = GenerateUniquePath(directory, StripCompoundExtension(spritePath), L".bamspriteanim.json");
		auto* clip = Engine::SpriteAnimation::Create();
		if (!clip) return std::nullopt;
		AssignAssetIdentity(*clip, path);
		clip->AddFrame(sprite, 1.0f);
		const bool saved = clip->SaveToFile(path.wstring());
		ResourceManager::DestroyUnregisteredResource(clip);
		if (!saved) return std::nullopt;
		return path;
	}

	std::optional<std::filesystem::path> CreateTimelineFile(const std::filesystem::path& directory,
		const std::wstring& baseStem)
	{
		const std::filesystem::path outputPath = GenerateUniquePath(directory, baseStem, L".bamtimeline.json");
		auto* asset = Engine::ActionTimelineAsset::CreateEmpty();
		if (!asset)
			return std::nullopt;
		asset->SetDuration(3.0f);
		asset->SetEndPolicy(Engine::ETimelineEndPolicy::LastTrackEnd);
		AssignAssetIdentity(*asset, outputPath);
		const bool saved = asset->SaveToFile(Engine::Unicode::WideToUtf8(outputPath.wstring()));
		Engine::ResourceManager::DestroyUnregisteredResource(asset);
		if (!saved)
		{
			EDITOR_LOG_WARN("Timeline creation failed: could not write file {}",
				Engine::Unicode::WideToUtf8(outputPath.wstring()));
			return std::nullopt;
		}
		return outputPath;
	}

	std::optional<std::filesystem::path> CreateTerrainLayerFile(const std::filesystem::path& directory,
		const std::wstring& baseStem)
	{
		const std::filesystem::path outputPath = GenerateUniquePath(directory, baseStem, Engine::TerrainLayerAsset::FileSuffix);
		auto* asset = Engine::TerrainLayerAsset::CreateEmpty();
		if (!asset)
			return std::nullopt;
		AssignAssetIdentity(*asset, outputPath);
		const bool saved = asset->SaveToFile(outputPath);
		Engine::ResourceManager::DestroyUnregisteredResource(asset);
		if (!saved)
		{
			EDITOR_LOG_WARN("Terrain layer creation failed: could not write file {}",
				Engine::Unicode::WideToUtf8(outputPath.wstring()));
			return std::nullopt;
		}
		return outputPath;
	}

	std::optional<std::filesystem::path> CreatePhysicsMaterialFile(const std::filesystem::path& directory,
		const std::wstring& baseStem)
	{
		const std::filesystem::path outputPath = GenerateUniquePath(directory, baseStem, Engine::PhysicsMaterial::FileSuffix);
		auto* asset = Engine::PhysicsMaterial::CreateEmpty();
		if (!asset)
			return std::nullopt;
		AssignAssetIdentity(*asset, outputPath);
		const bool saved = asset->SaveToFile(outputPath);
		Engine::ResourceManager::DestroyUnregisteredResource(asset);
		if (!saved)
		{
			EDITOR_LOG_WARN("Physics material creation failed: could not write file {}",
				Engine::Unicode::WideToUtf8(outputPath.wstring()));
			return std::nullopt;
		}
		return outputPath;
	}

	std::optional<std::filesystem::path> CreateDataTableFile(const std::filesystem::path& directory,
		const std::wstring& baseStem)
	{
		return CreateTextDataFile(directory, L".csv", "Id,Name,Value\r\n", baseStem);
	}

	std::optional<std::filesystem::path> CreateTextDataFile(const std::filesystem::path& directory,
		const std::wstring& extension, std::string_view content, const std::wstring& baseStem)
	{
		const std::filesystem::path outputPath = GenerateUniquePath(directory, baseStem, extension);
		std::ofstream file(outputPath, std::ios::out | std::ios::binary | std::ios::trunc);
		if (!file.is_open())
		{
			EDITOR_LOG_WARN("Data file creation failed: could not open file {}",
				Engine::Unicode::WideToUtf8(outputPath.wstring()));
			return std::nullopt;
		}
		file << content;
		file.close();
		if (!file)
		{
			EDITOR_LOG_WARN("Data file creation failed: could not write file {}",
				Engine::Unicode::WideToUtf8(outputPath.wstring()));
			return std::nullopt;
		}
		return outputPath;
	}

	std::optional<std::filesystem::path> CreateParticleEffectFile(const std::filesystem::path& directory,
		const std::wstring& baseStem)
	{
		const std::filesystem::path outputPath = GenerateUniquePath(directory, baseStem, L".bameffect.json");
		auto* effect = Engine::ParticleEffect::Create();
		if (!effect)
			return std::nullopt;
		Engine::ParticleEmitterData emitter;
		emitter.name = "Emitter_0";
		effect->AddEmitter(emitter);
		AssignAssetIdentity(*effect, outputPath);
		const bool saved = effect->SaveToFile(PlatformPath::ResolveProjectRelative(outputPath).wstring());
		Engine::ResourceManager::DestroyUnregisteredResource(effect);
		if (!saved)
		{
			EDITOR_LOG_WARN("ParticleEffect creation failed: could not write file {}",
				Engine::Unicode::WideToUtf8(outputPath.wstring()));
			return std::nullopt;
		}
		return outputPath;
	}

	std::optional<std::filesystem::path> CreateCompositeEffectFile(const std::filesystem::path& directory)
	{
		const auto path = GenerateUniquePath(directory, L"NewVFX", L".bamvfx.json");
		auto* effect = Engine::CompositeEffect::Create();
		if (!effect) return std::nullopt;
		AssignAssetIdentity(*effect, path);
		const bool saved = effect->SaveToFile(path.wstring());
		ResourceManager::DestroyUnregisteredResource(effect);
		if (!saved) return std::nullopt;
		return path;
	}

	std::optional<std::filesystem::path> CreatePostProcessPresetFile(const std::filesystem::path& directory,
		const Engine::PostProcessPipeline& pipeline)
	{
		const auto path = GenerateUniquePath(directory, L"NewPostProcessPreset", L".bampostfx.json");
		if (!pipeline.SaveToFile(path.wstring())) return std::nullopt;
		return path;
	}
}
