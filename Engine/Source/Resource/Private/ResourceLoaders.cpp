#include "ResourceManager.h"
#include "Functions.h"
#include "Resources.h"
#include "FoliageTypeAsset.h"
#include "PhysicsMaterial.h"
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <initializer_list>

void Engine::ResourceManager::RegisterExplicitLoader()
{
	const auto registerSimpleLoader = [this]<typename ResourceType, typename Desc>(
		std::initializer_list<const wchar_t*> extensions)
	{
		const auto loader = [this](wstring key, wstring path) -> Handle
			{
				Desc desc;
				desc.Key = key;
				desc.Path = path.empty() ? key : path;
				return this->LoadResource<ResourceType>(&desc).GetRawHandle();
			};

		for (const wchar_t* extension : extensions)
			m_LoaderRegistry[extension] = loader;
	};

	registerSimpleLoader.operator()<Texture, TextureCreateDesc>({
		L".png", L".jpg", L".bmp", L".tga", L".jpeg", L".bamtex", L".dds", L".hdr" });
	registerSimpleLoader.operator()<Sprite, SpriteCreateDesc>({ L".bamsprite" });
	registerSimpleLoader.operator()<Material, MaterialDesc>({ L".bammat" });
	registerSimpleLoader.operator()<MaterialInstance, MaterialInstanceDesc>({ L".bammatinst" });
	registerSimpleLoader.operator()<Mesh, MeshCreateDesc>({ L".bammesh" });
	registerSimpleLoader.operator()<Skeleton, SkeletonCreateDesc>({ L".bamskel", L".bamskeleton" });
	registerSimpleLoader.operator()<Animation, AnimationCreateDesc>({ L".bamanim" });
	registerSimpleLoader.operator()<Model, ModelCreateDesc>({ L".bammodel" });
	registerSimpleLoader.operator()<AudioClip, AudioClipCreateDesc>({ L".wav", L".mp3", L".ogg" });
	registerSimpleLoader.operator()<ParticleEffect, ParticleEffectCreateDesc>({ L".bameffect", L".effect" });
	registerSimpleLoader.operator()<SpriteAnimation, SpriteAnimationCreateDesc>({ L".spriteanim", L".bamspriteanim" });
	registerSimpleLoader.operator()<ActionTimelineAsset, ActionTimelineCreateDesc>({ L".bamtimeline", L".actiontimeline" });
	registerSimpleLoader.operator()<CompositeEffect, CompositeEffectCreateDesc>({ L".bamvfx", L".vfx" });
	registerSimpleLoader.operator()<TerrainLayerAsset, TerrainLayerCreateDesc>({ L".bamterrainlayer" });
	registerSimpleLoader.operator()<FoliageTypeAsset, FoliageTypeCreateDesc>({ L".bamfoliage" });
	m_LoaderRegistry[L".bamphysmat"] = [this](wstring key, wstring path) -> Handle
		{
			PhysicsMaterialCreateDesc desc;
			desc.Key = key;
			desc.Path = path.empty() ? key : path;
			if (auto* mat = PhysicsMaterial::Create(&desc))
				return this->AddResource<PhysicsMaterial>(key, mat).GetRawHandle();
			return Handle{};
		};

	const auto shaderLoader = [this](wstring key, wstring path) -> Handle
		{
			const std::wstring effectivePath = path.empty() ? key : path;
			const std::filesystem::path filePath(effectivePath);
			const auto ext = ToLowerWStr(filePath.extension().wstring());

			ShaderDesc desc;
			desc.Key = key;
			desc.Path = effectivePath;

			if (ext == L".cso" || ext == L".dxil" || ext == L".spv" || ext == L".wgsl")
			{
				wstring stem = filePath.stem().wstring();
				std::transform(stem.begin(), stem.end(), stem.begin(), ::towupper);
				if (stem.ends_with(L"VS")) desc.shaderType = EShaderType::Vertex;
				else if (stem.ends_with(L"PS")) desc.shaderType = EShaderType::Fragment;
				else if (stem.ends_with(L"CS")) desc.shaderType = EShaderType::Compute;

				if (ext == L".spv") desc.spirvPath = effectivePath;
				else if (ext == L".wgsl") desc.wgslPath = effectivePath;
				else desc.dxilPath = effectivePath;
			}

			return this->LoadResource<Shader>(&desc).GetRawHandle();
		};

	for (const wchar_t* extension : { L".bamshader", L".cso", L".dxil", L".spv", L".wgsl" })
		m_LoaderRegistry[extension] = shaderLoader;
}
