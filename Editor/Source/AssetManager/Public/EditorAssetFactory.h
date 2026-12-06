#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace Engine
{
	class Resource;
	class MaterialInstance;
	class Scene;
	class PostProcessPipeline;
	class AnimatorStateMachine;
}

namespace Editor
{
	enum class ESceneTemplate
	{
		Basic, // 기본 (카메라, 방향광, 후처리 볼륨, 바닥 평면)
		Empty  // 빈 씬
	};

	namespace AssetFactory
	{
		// 엔진 기본 머티리얼 가상 URI 단일 원천(SSOT)
		inline constexpr const wchar_t* DefaultMaterialUri = L"Engine://Material/DefaultMaterial.bammat.json";
		inline constexpr const wchar_t* SkinningMaterialUri = L"Engine://Material/SkinningMaterial.bammat.json";

		// 대상 디렉터리에서 충돌하지 않는 파일 경로(<stem><ext>, <stem>_1<ext>, ...)를 UTF-16 안전하게 생성한다.
		std::filesystem::path GenerateUniquePath(const std::filesystem::path& directory,
			const std::wstring& baseStem, const std::wstring& extension);

		// 복합 확장자(.bammat.json, .bammatinst.json 등)를 제거한 순수 stem을 반환한다.
		std::wstring StripCompoundExtension(const std::filesystem::path& path);

		// 읽기 전용(Engine:// 등) 원본 경로에서 파생 에셋을 만들 때 쓰기 가능한 프로젝트 디렉터리를 결정한다.
		std::filesystem::path ResolveWritableDirectory(const std::filesystem::path& sourcePath,
			const std::wstring& fallbackProjectSubdir);

		// 새 리소스의 Key/Path를 정규화된 프로젝트 상대 경로로 통일한다.
		void AssignAssetIdentity(Engine::Resource& resource, const std::filesystem::path& outputPath);

		// 기본 씬 템플릿 엔티티(Main Camera, Directional Light, PostProcessVolume, Ground Plane)를 씬에 채운다.
		void PopulateBasicScene(Engine::Scene& scene);

		// 실제 Scene/Prefab/Graph 객체를 엔진 아카이브로 직렬화하여 새 에셋 파일을 생성한다.
		std::optional<std::filesystem::path> CreateSceneFile(const std::filesystem::path& directory,
			ESceneTemplate templateType = ESceneTemplate::Basic, const std::wstring& baseStem = L"NewScene");
		std::optional<std::filesystem::path> CreatePrefabFile(const std::filesystem::path& directory,
			const std::wstring& baseStem = L"NewPrefab");
		std::optional<std::filesystem::path> CreateLogicGraphFile(const std::filesystem::path& directory,
			const std::wstring& baseStem = L"NewGraph");
		bool SaveDefaultShaderGraph(const std::filesystem::path& path, bool terrain = false);
		std::optional<std::filesystem::path> CreateShaderGraphFile(const std::filesystem::path& directory);
		Engine::AnimatorStateMachine MakeDefaultAnimatorController();
		std::optional<std::filesystem::path> CreateAnimatorControllerFile(const std::filesystem::path& directory);

		// Material / MaterialInstance / Sprite / Particle / Timeline / TerrainLayer / PhysicsMaterial / DataTable 생성
		std::optional<std::filesystem::path> CreateMaterialFile(const std::filesystem::path& directory,
			const std::wstring& baseStem = L"NewMaterial");
		std::optional<std::filesystem::path> CreateMaterialInstanceFile(const std::filesystem::path& directory,
			const std::wstring& baseMaterialKeyOrPath = DefaultMaterialUri,
			const std::wstring& baseStem = L"NewMaterialInstance",
			const std::function<void(Engine::MaterialInstance&)>& configure = {}); // 저장 직전에 바인딩 등을 채운다
		std::optional<std::filesystem::path> CreateSpriteFile(const std::filesystem::path& directory,
			const std::filesystem::path& texturePath, const std::wstring& baseStem = L"");
		std::optional<std::filesystem::path> CreateSpriteAnimationFile(const std::filesystem::path& directory,
			const std::filesystem::path& spritePath);
		std::optional<std::filesystem::path> CreateTimelineFile(const std::filesystem::path& directory,
			const std::wstring& baseStem = L"NewTimeline");
		std::optional<std::filesystem::path> CreateTerrainLayerFile(const std::filesystem::path& directory,
			const std::wstring& baseStem = L"NewTerrainLayer");
		std::optional<std::filesystem::path> CreatePhysicsMaterialFile(const std::filesystem::path& directory,
			const std::wstring& baseStem = L"NewPhysicsMaterial");
		std::optional<std::filesystem::path> CreateDataTableFile(const std::filesystem::path& directory,
			const std::wstring& baseStem = L"NewDataTable");
		std::optional<std::filesystem::path> CreateParticleEffectFile(const std::filesystem::path& directory,
			const std::wstring& baseStem = L"NewParticleEffect");
		std::optional<std::filesystem::path> CreateCompositeEffectFile(const std::filesystem::path& directory);
		std::optional<std::filesystem::path> CreatePostProcessPresetFile(const std::filesystem::path& directory,
			const Engine::PostProcessPipeline& pipeline);
		std::optional<std::filesystem::path> CreateTextDataFile(const std::filesystem::path& directory,
			const std::wstring& extension, std::string_view content, const std::wstring& baseStem = L"NewData");
	}
}
