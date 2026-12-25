#pragma once

#include "Scene.h"
#include "ScenePersistenceComponent.h"
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

BEGIN(Engine)

enum class EAsyncSceneLoadState : uint8
{
	Idle = 0,   // 진행 중인 비동기 로드가 없다
	Reading,    // 백그라운드 스레드가 파일을 읽고 파싱하는 중이다
	Ready,      // 읽기가 끝나 메인 스레드의 씬 생성을 기다린다
	Completed,  // 씬을 열었다(StepAsyncLoadScene이 한 번만 반환한다)
	Failed      // 읽기·생성·열기 중 하나가 실패했다(StepAsyncLoadScene이 한 번만 반환한다)
};

struct AsyncSceneLoadJob;
struct AdditiveSceneStreamState;

class ENGINE_API SceneManager : public Base
{
#pragma region Constructor&Destructor
	NO_COPY(SceneManager)
private:
	friend class Runtime;
	static SceneManager* CreateInstance(void* arg = nullptr);
	static void BindActiveInstance(SceneManager* instance) noexcept;
	static void UnbindActiveInstance(SceneManager* instance) noexcept;
public:
	static SceneManager* Create(void* arg = nullptr);
	static SceneManager& Get();
	static int32_t Destroy();
	static bool IsCreated() noexcept;
protected:
	SceneManager() {}
	virtual ~SceneManager() {}
	EResult Initialize(void* arg = nullptr);
public:
	virtual void Free() override;
#pragma endregion

#pragma region Scene Management
public:
	[[nodiscard]] Scene* GetCurrentScene() const { return m_CurrentScene; }
	[[nodiscard]] std::vector<Scene*> GetActiveScenes();
	[[nodiscard]] std::vector<Scene*> GetAllScenes() const { return m_Scenes; }
public:
	EResult AddScene(Scene* scene);
	EResult RemoveScene(Scene* scene);
	EResult OpenScene(Scene* newScene);
	EResult ChangeScene(Scene* newScene);
	EResult ChangeScene(archive::IArchive& ar, const wstring& filePath);
	EResult CloseScene();
	EResult NewScene(void* arg = nullptr);

	// 과도기 호환 래퍼: 신규 코드는 PrefabFile::Save / PrefabFile::Instantiate를 직접 사용한다.
	EResult SavePrefab(archive::IArchive& ar, const wstring& filePath, Entity rootEntity);
	EResult InstantiatePrefab(archive::IArchive& ar, const wstring& filePath, Entity& outRootEntity, Entity parent = Entity::Null());

	using ScenePreparedCallback = void (*)(Scene& scene);
	static void RegisterScenePreparedCallback(const void* owner, ScenePreparedCallback callback);
	static void UnregisterScenePreparedCallback(const void* owner);
#pragma endregion

#pragma region Additive SubScene Streaming
public:
	EResult LoadSceneAdditive(const std::filesystem::path& scenePath, const std::string& subSceneName);
	EResult UnloadAdditiveScene(const std::string& subSceneName);
	EResult UnloadAllAdditiveScenes();
	[[nodiscard]] Scene* GetAdditiveScene(const std::string& subSceneName);
	[[nodiscard]] std::vector<std::string> GetAdditiveSceneNames() const;
	EResult RegisterAdditiveScene(const std::string& subSceneName, Scene* scene);

	// Time-sliced async additive subscene streaming (background I/O + BinaryDDC parse, bounded main-thread activation).
	void SetFrameUploadBudgetMs(f32 budgetMs = 4.0f);
	[[nodiscard]] f32 GetFrameUploadBudgetMs() const noexcept { return m_FrameUploadBudgetMs; }
	EResult BeginLoadSceneAdditive(const std::filesystem::path& scenePath, const std::string& subSceneName);
	size_t StepAdditiveSceneStreaming(f32 budgetMsOverride = -1.0f);
	[[nodiscard]] size_t GetPendingAdditiveStreamCount() const noexcept;
	void CancelAllPendingAdditiveStreams();
#pragma endregion

#pragma region Persistent Entities
public:
	EResult MarkDontDestroyOnLoad(Scene& scene, entt::entity entity, std::string_view group = "Global");
	EResult UnmarkDontDestroyOnLoad(Scene& scene, entt::entity entity);
	EResult TransferPersistentEntities(Scene& fromScene, Scene& toScene);
#pragma endregion

#pragma region Save & Load
public:
	EResult SaveScene(archive::IArchive& ar, const wstring& filePath);
	EResult LoadScene(archive::IArchive& ar, const wstring& filePath);
#pragma endregion

#pragma region Async Scene Load
public:
	// 파일 읽기와 파싱만 백그라운드에서 한다. 씬 생성과 열기는 StepAsyncLoadScene이 메인 스레드에서 한 번에 처리하므로
	// 그 프레임에는 LoadScene과 같은 정지가 남는다. 동시에 하나만 시작할 수 있고, 진행 중에는 팩을 마운트·해제하지 않는다.
	EResult BeginAsyncLoadScene(const wstring& filePath);
	// 메인 스레드에서 매 프레임 호출한다. 읽기가 끝났으면 씬을 만들어 연다.
	EAsyncSceneLoadState StepAsyncLoadScene();
	// 진행 중인 로드를 취소한다. 읽기 스레드가 끝날 때까지 기다린다.
	void CancelAsyncLoadScene();
	[[nodiscard]] bool IsAsyncLoadingScene() const { return m_AsyncLoad != nullptr; }
	[[nodiscard]] EAsyncSceneLoadState GetAsyncLoadState() const;
	// 단계 기반 값이다(읽는 중 0.25, 읽기 끝 0.5). 바이트 단위 진행률이 아니다. 진행 중이 아니면 0.
	[[nodiscard]] f32 GetAsyncLoadProgress() const;

private:
	friend class SceneTransitionManager;
	EResult BeginTransitionLoad(const wstring& filePath);
	[[nodiscard]] bool HasTransitionLoad() const;
#pragma endregion

#pragma region Variable
protected:
	Scene* m_CurrentScene = { nullptr };
	std::vector<Scene*> m_Scenes;
	std::vector<Scene*> m_ActiveScenes;
	std::unordered_map<std::string, Scene*> m_AdditiveScenes;
	std::shared_ptr<AsyncSceneLoadJob> m_AsyncLoad;
	std::shared_ptr<AdditiveSceneStreamState> m_AdditiveStreamState;
	f32 m_FrameUploadBudgetMs = 4.0f;
#pragma endregion

};
END
