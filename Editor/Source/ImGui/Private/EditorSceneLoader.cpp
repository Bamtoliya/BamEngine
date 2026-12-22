#include "EditorSceneLoader.h"
#include "Application.h"
#include "EditorUI.h"
#include "Functions.h"
#include "HotReloadManager.h"
#include "ImGuiManager.h"
#include "LandscapeConversion.h"
#include "LocalizationManager.h"
#include "NotificationManager.h"
#include "PIEManager.h"
#include "PlatformPath.h"
#include "ProjectSessionManager.h"
#include "ReflectionRegistry.h"
#include "Renderer.h"
#include "ResourceHandleArchiveAdapter.h"
#include "ResourceManager.h"
#include "ResourcePreloader.h"
#include "RHI.h"
#include "Scene.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "UnknownComponentsComponent.h"
#include "imgui.h"
#include <archive/JsonArchive.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <thread>
#include <unordered_set>
#include <utility>

BEGIN(Editor)
struct SceneLoadState
{
	enum class EStage
	{
		ReadingArchive,
		PreloadingResources,
		FinalizingScene
	};

	std::filesystem::path RequestedPath;
	std::function<void(bool)> OnFinished;
	std::filesystem::path ResolvedPath;
	std::string DisplayName;
	EStage Stage = EStage::ReadingArchive;
	std::chrono::steady_clock::time_point StartTime{};
	bool ModalVisible = false;
	bool FinalizingFrameDrawn = false;
	std::unique_ptr<archive::JsonArchive> Archive;
	archive::ArchiveResult ArchiveReadResult;
	std::vector<Engine::ResourceReference> Resources;
	size_t NextResourceIndex = 0;
	// 메시·텍스처를 작업 스레드에서 먼저 읽는다. 끝나면 나머지 리소스를 순서대로 로드한다.
	std::unique_ptr<Engine::ResourcePreloader> Preloader;
	bool Preloaded = false;

	// 로드 구간 계측. 리소스 시간은 메인 스레드에서 쓴 시간을 종류별로 합친 값이다.
	struct ResourceTiming
	{
		size_t Count = 0;
		double Milliseconds = 0.0;
	};
	double ArchiveMilliseconds = 0.0;
	double ResourceMilliseconds = 0.0;
	std::chrono::steady_clock::time_point PreloadStart{};
	double PreloadWallMilliseconds = 0.0;
	double PreparedWallMilliseconds = 0.0;
	Engine::RHIBufferUploadStats PreparedBufferBaseline;
	Engine::RHIBufferUploadStats PreparedBufferStats;
	std::map<std::string, ResourceTiming> ResourceTimings;
	std::vector<std::pair<double, std::string>> SlowestResources;

	void RecordResource(const Engine::ResourceReference& reference, double milliseconds)
	{
		const std::filesystem::path path(reference.AssetPath.empty() ? reference.AssetKey : reference.AssetPath);
		auto extension = path.extension();
		if (extension == L".json" || extension == L".beve")
		{
			if (const auto embedded = path.stem().extension(); !embedded.empty())
				extension = embedded;
		}
		auto& timing = ResourceTimings[extension.empty() ? std::string("(none)") : Engine::ToLowerStr(Engine::Unicode::WideToUtf8(extension.wstring()))];
		++timing.Count;
		timing.Milliseconds += milliseconds;
		ResourceMilliseconds += milliseconds;

		constexpr size_t SlowestCount = 5;
		SlowestResources.emplace_back(milliseconds, Engine::Unicode::WideToUtf8(path.wstring()));
		std::sort(SlowestResources.begin(), SlowestResources.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
		if (SlowestResources.size() > SlowestCount)
			SlowestResources.resize(SlowestCount);
	}

	std::atomic<float> ArchiveProgress{ 0.0f };
	std::atomic<bool> ArchiveReady = false;
	std::thread ArchiveThread;
	void ReadArchive();

	~SceneLoadState()
	{
		if (ArchiveThread.joinable())
			ArchiveThread.join();
	}
};

struct SceneMissingPluginsState
{
	struct RequiredPluginItem
	{
		std::string PluginId;
		std::vector<std::string> Components;
		std::size_t EntityCount = 0;
		bool HasUnknownPreserved = false;
	};

	struct UnresolvedComponentItem
	{
		std::string TypeName;
		std::size_t EntityCount = 0;
	};

	std::string SceneName;
	std::filesystem::path ScenePath;
	std::vector<RequiredPluginItem> RequiredPlugins;
	std::vector<UnresolvedComponentItem> UnresolvedComponents;
	bool OpenRequested = false;
	bool IsOpen = false;
	bool NeedsRescan = false;
};
END

void SceneLoadState::ReadArchive()
{
	const auto readStart = std::chrono::steady_clock::now();
	ArchiveProgress.store(0.0f, std::memory_order_release);

	std::ifstream file(ResolvedPath, std::ios::binary);
	if (!file)
	{
		ArchiveReadResult = { archive::ArchiveErrorCode::FileOpenFailed, {} };
	}
	else
	{
		std::error_code ec;
		const auto totalSize = std::filesystem::file_size(ResolvedPath, ec);
		const bool hasKnownSize = !ec && totalSize > 0;
		std::string document;
		if (hasKnownSize)
			document.reserve(static_cast<size_t>(totalSize));

		std::array<char, 256 * 1024> chunk{};
		size_t totalRead = 0;
		while (file.read(chunk.data(), static_cast<std::streamsize>(chunk.size())) || file.gcount() > 0)
		{
			const size_t got = static_cast<size_t>(file.gcount());
			document.append(chunk.data(), got);
			totalRead += got;
			if (hasKnownSize)
			{
				const float ratio = std::clamp(static_cast<float>(totalRead) / static_cast<float>(totalSize), 0.0f, 1.0f);
				ArchiveProgress.store(ratio * 0.70f, std::memory_order_release);
			}
		}

		if (file.bad())
		{
			ArchiveReadResult = { archive::ArchiveErrorCode::FileReadFailed, {} };
		}
		else
		{
			ArchiveProgress.store(0.70f, std::memory_order_release);
			ArchiveReadResult = Archive->Parse(document);
		}
	}

	if (ArchiveReadResult)
	{
		ArchiveProgress.store(0.85f, std::memory_order_release);
		bool unused = false;
		Engine::ResourceReferenceSet refs;
		const auto refResult = Archive->ReadObject("Scene", unused,
			[&refs](archive::IArchive& object, bool&) -> archive::ArchiveResult
			{
				return archive_resource::ReadResourceReferences(object, "ResourceReferences", refs);
			});
		if (refResult)
		{
			Resources.assign(refs.begin(), refs.end());
			// 모델은 참조하는 메시를 한 번에 모두 로드한다. 메시를 먼저 나눠 로드하고 모델을 뒤에 두어 한 프레임에 몰리지 않게 한다.
			const auto isModel = [](const Engine::ResourceReference& reference)
				{
					const auto& path = reference.AssetPath.empty() ? reference.AssetKey : reference.AssetPath;
					return Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path)).find(".bammodel") != std::string::npos;
				};
			std::stable_partition(Resources.begin(), Resources.end(),
				[&isModel](const Engine::ResourceReference& reference) { return !isModel(reference); });
		}
	}
	ArchiveProgress.store(1.0f, std::memory_order_release);
	ArchiveMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - readStart).count();
	ArchiveReady.store(true, std::memory_order_release);
}

EditorSceneLoader::EditorSceneLoader() = default;
EditorSceneLoader::~EditorSceneLoader() = default;

void EditorSceneLoader::Shutdown()
{
	m_Recovery.Clear();
	m_MissingPlugins.reset();
	m_SceneLoadState.reset();
	m_SceneCompletion.Reset();
}

void EditorSceneLoader::Draw()
{
	UpdateSceneLoad();
	DrawSceneLoadingModal();
	if (!IsLoading())
	{
		m_Recovery.Draw();
		DrawMissingPluginsModal();
	}
}

bool EditorSceneLoader::Begin(const std::filesystem::path& path, std::function<void(bool)> onFinished)
{
	if (IsLoading())
		return false;

	std::filesystem::path resolvedPath(path);
	if (resolvedPath.is_relative())
		resolvedPath = Engine::PlatformPath::ResolveProjectRelative(resolvedPath);

	std::error_code ec;
	if (!std::filesystem::exists(resolvedPath, ec))
	{
		const std::string ext = resolvedPath.extension().string();
		if (ext == ".json")
		{
			const std::string stem = resolvedPath.stem().string();
			if (!stem.ends_with(".bamscene"))
			{
				const auto candidatePath = resolvedPath.parent_path() / (stem + ".bamscene.json");
				ec.clear();
				if (std::filesystem::exists(candidatePath, ec))
					resolvedPath = candidatePath;
			}
		}
	}

	auto state = std::make_unique<SceneLoadState>();
	state->RequestedPath = path;
	state->OnFinished = std::move(onFinished);
	state->ResolvedPath = std::move(resolvedPath);
	state->DisplayName = Engine::Unicode::WideToUtf8(path.filename().wstring());
	state->StartTime = std::chrono::steady_clock::now();
	state->Archive = std::make_unique<archive::JsonArchive>();

	try
	{
		state->ArchiveThread = std::thread(&SceneLoadState::ReadArchive, state.get());
	}
	catch (const std::exception& exception)
	{
		BAM_LOG(Error, "Editor", "Document", "Failed to start scene load worker: {}", exception.what());
		return false;
	}

	m_SceneLoadState = std::move(state);
	return true;
}

void EditorSceneLoader::FinishSceneLoad(bool opened)
{
	auto onFinished = std::move(m_SceneLoadState->OnFinished);
	m_SceneLoadState.reset();
	m_SceneCompletion.Defer(std::move(onFinished), opened);
}

static void UpdateScenePreload(SceneLoadState& state)
{
	// 로딩 창이 뜬 뒤에는 다른 조작을 할 수 없으므로 화면이 갱신되는 범위에서 예산을 늘린다.
	const auto frameBudget = std::chrono::milliseconds(state.ModalVisible ? 24 : 8);
	const auto batchStart = std::chrono::steady_clock::now();
	if (!state.Preloader)
	{
		state.PreloadStart = batchStart;
		state.PreparedBufferBaseline = Engine::Renderer::Get().GetRHI()->GetBufferUploadStats();
		state.Preloader = std::make_unique<Engine::ResourcePreloader>();
		state.Preloader->Start(state.Resources);
	}
	if (!state.Preloaded)
	{
		state.Preloaded = state.Preloader->Update(batchStart + frameBudget, [&state](const std::wstring& key, double milliseconds)
			{
				state.RecordResource({ key, key }, milliseconds);
			});
		if (!state.Preloaded)
			return;
		state.PreparedBufferStats = Engine::Renderer::Get().GetRHI()->GetBufferUploadStats();
		state.PreparedWallMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state.PreloadStart).count();
	}
	auto& manager = ResourceManager::Get();

	while (state.NextResourceIndex < state.Resources.size())
	{
		const auto& ref = state.Resources[state.NextResourceIndex++];
		if (!ref.AssetKey.empty() || !ref.AssetPath.empty())
		{
			const auto resourceStart = std::chrono::steady_clock::now();
			try
			{
				(void)archive_resource::ResolveResourceReference(manager, ref);
			}
			catch (const std::filesystem::filesystem_error& error)
			{
				BAM_LOG(Warn, "Editor", "Document", "Resource preload path error: {}", error.what());
			}
			state.RecordResource(ref, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - resourceStart).count());
		}

		if (std::chrono::steady_clock::now() - batchStart >= frameBudget)
			break;
	}

	if (state.NextResourceIndex < state.Resources.size())
		return;

	state.PreloadWallMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state.PreloadStart).count();
	state.Stage = SceneLoadState::EStage::FinalizingScene;
}

static void LogSceneLoadTiming(const SceneLoadState& state, std::chrono::steady_clock::time_point createStart,
	std::chrono::steady_clock::time_point openStart)
{
	const auto openEnd = std::chrono::steady_clock::now();
	const auto elapsedMs = [](auto begin, auto end) { return std::chrono::duration<double, std::milli>(end - begin).count(); };
	BAM_LOG(Info, "Editor", "Document", "Scene load timing: {} | total {:.0f} ms (archive {:.0f}, resource work {:.0f} over {} item(s) / wall {:.0f}, entities {:.0f}, open {:.0f})",
		state.DisplayName, elapsedMs(state.StartTime, openEnd), state.ArchiveMilliseconds, state.ResourceMilliseconds,
		state.Resources.size(), state.PreloadWallMilliseconds, elapsedMs(createStart, openStart), elapsedMs(openStart, openEnd));
	if (state.Preloader)
	{
		const auto stats = state.Preloader->GetStats();
		BAM_LOG(Info, "Editor", "Document", "Scene load workers: {} thread(s), {} mesh(es), {} texture(s), {} deferred ({} cached), {:.0f} MB | worker {:.0f} ms (slowest {:.0f}), main {:.0f} ms (mesh {:.0f}, texture {:.0f}), wall {:.0f} ms",
			stats.WorkerCount, stats.MeshCount, stats.TextureCount, stats.PlaceholderCount, stats.CachedPlaceholderCount, static_cast<double>(stats.UploadBytes) / (1024.0 * 1024.0),
			stats.WorkerMilliseconds, stats.SlowestWorkerMilliseconds, stats.MainMilliseconds,
			stats.MeshMainMilliseconds, stats.TextureMainMilliseconds, state.PreparedWallMilliseconds);
	}
	{
		const auto& before = state.PreparedBufferBaseline;
		const auto& after = state.PreparedBufferStats;
		BAM_LOG(Info, "Editor", "Document", "Scene load GPU buffers: {} created in {:.0f} ms, {} upload(s) in {:.0f} ms, {} upload heap(s), {} geometry heap(s)",
			after.CreateCount - before.CreateCount, after.CreateMilliseconds - before.CreateMilliseconds,
			after.UploadCount - before.UploadCount, after.UploadMilliseconds - before.UploadMilliseconds,
			after.UploadHeapCount - before.UploadHeapCount, after.GeometryHeapCount - before.GeometryHeapCount);
	}
	for (const auto& [extension, timing] : state.ResourceTimings)
		BAM_LOG(Info, "Editor", "Document", "Scene load resources: {} x{} = {:.0f} ms", extension, timing.Count, timing.Milliseconds);
	for (const auto& [milliseconds, resourcePath] : state.SlowestResources)
		BAM_LOG(Info, "Editor", "Document", "Scene load slowest: {:.0f} ms {}", milliseconds, resourcePath);
}

void EditorSceneLoader::FailSceneLoad()
{
	if (!m_SceneLoadState->OnFinished)
		NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
			LOCAL("EditorDocument.OperationFailed"), ELogLevel::Error);
	FinishSceneLoad(false);
}

void EditorSceneLoader::UpdateSceneLoad()
{
	if (!m_SceneLoadState)
		return;

	if (!PIEManager::Get().IsEditing())
	{
		FinishSceneLoad(false);
		return;
	}

	auto& state = *m_SceneLoadState;

	if (state.Stage == SceneLoadState::EStage::ReadingArchive)
	{
		if (!state.ArchiveReady.load(std::memory_order_acquire))
			return;

		if (state.ArchiveThread.joinable())
			state.ArchiveThread.join();

		if (!state.ArchiveReadResult)
		{
			BAM_LOG(Error, "Editor", "Document", "Scene load failed (ReadArchive): code={}, field={}",
				static_cast<int32>(state.ArchiveReadResult.Code), state.ArchiveReadResult.Field);
			FailSceneLoad();
			return;
		}

		state.Stage = state.Resources.empty()
			? SceneLoadState::EStage::FinalizingScene
			: SceneLoadState::EStage::PreloadingResources;
	}

	if (state.Stage == SceneLoadState::EStage::PreloadingResources)
	{
		if (ResourceManager::IsCreated())
			UpdateScenePreload(state);
		else
			state.Stage = SceneLoadState::EStage::FinalizingScene;
	}

	if (state.Stage != SceneLoadState::EStage::FinalizingScene)
		return;
	if (state.ModalVisible && !state.FinalizingFrameDrawn)
		return;

	FinalizeScene(state);
}

void EditorSceneLoader::FinalizeScene(SceneLoadState& state)
{
	const auto createStart = std::chrono::steady_clock::now();
	Scene* candidate = nullptr;
	Engine::MissingResourceRecoveryContext recoveryContext;
	archive::ArchiveResult result;
	{
		Engine::MissingResourceRecoveryScope recoveryScope(&recoveryContext);
		result = Engine::Scene::CreateFromArchive(*state.Archive, candidate);
	}
	const auto openStart = std::chrono::steady_clock::now();
	if (!result || !candidate)
	{
		Safe_Release(candidate);
		BAM_LOG(Error, "Editor", "Document", "Scene load failed (CreateFromArchive): code={}, field={}",
			static_cast<int32>(result.Code), result.Field);
		FailSceneLoad();
		return;
	}

	// 기존 씬의 독립 지형을 메모리에서만 랜드스케이프로 묶는다. 파일은 사용자가 저장할 때 새 형식으로 쓴다(R1-3).
	// shortcut: 에디터 씬 열기 경로에서만 변환한다. Client가 변환 전 씬을 직접 읽으면 기존처럼 독립 지형으로 동작한다. 필요해지면 SceneManager 로드 경로에도 호출한다.
	const auto landscapeConversion = Engine::ConvertLegacyTerrainsToLandscapes(*candidate);
	const EResult openResult = SceneManager::Get().OpenScene(candidate);
	Safe_Release(candidate);
	if (openResult != EResult::Success)
	{
		BAM_LOG(Error, "Editor", "Document", "Scene open failed: result={}", ResultToString(openResult));
		FailSceneLoad();
		return;
	}

	LogSceneLoadTiming(state, createStart, openStart);

	SelectionManager::Get().ClearSelection(true);
	m_Recovery.Clear();
	m_MissingPlugins.reset();
	Application::Get().AdoptSceneDocument(state.RequestedPath);
	if (const auto* currentScene = SceneManager::Get().GetCurrentScene())
		InspectSceneMissingPlugins(*currentScene, state.DisplayName, state.RequestedPath);
	if (landscapeConversion.LandscapeCount > 0)
	{
		Application::Get().GetEditHistory().NotifyUntrackedChange();
		auto message = LOCAL_FMT("EditorDocument.LandscapeConverted", landscapeConversion.TerrainCount, landscapeConversion.LandscapeCount);
		if (landscapeConversion.UsedRepresentativeSettings) message += "\n" + LOCAL("EditorDocument.LandscapeConvertedMixedSettings");
		NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"), message,
			landscapeConversion.UsedRepresentativeSettings ? ELogLevel::Warn : ELogLevel::Info);
	}
	if (!recoveryContext.Entries.empty())
	{
		Application::Get().GetEditHistory().NotifyUntrackedChange();
		m_Recovery.Show(state.DisplayName, std::move(recoveryContext.Entries));
	}
	else
	{
		NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
			LOCAL_FMT("EditorDocument.SceneOpened", Engine::Unicode::WideToUtf8(state.RequestedPath.wstring())), ELogLevel::Info);
	}
	FinishSceneLoad(true);
}

void EditorSceneLoader::DrawSceneLoadingModal()
{
	const std::string modalTitle = LOCAL("EditorDocument.LoadingSceneTitle") + "###SceneLoadingModal";
	if (m_SceneLoadState)
	{
		constexpr auto kModalDelay = std::chrono::milliseconds(150);
		if (!m_SceneLoadState->ModalVisible &&
			std::chrono::steady_clock::now() - m_SceneLoadState->StartTime >= kModalDelay)
		{
			m_SceneLoadState->ModalVisible = true;
		}

		if (m_SceneLoadState->ModalVisible && !ImGui::IsPopupOpen(modalTitle.c_str()))
			ImGui::OpenPopup(modalTitle.c_str());
	}

	if (!ImGui::IsPopupOpen(modalTitle.c_str()))
		return;

	const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
	ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_Always);

	constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize |
		ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
	if (!ImGui::BeginPopupModal(modalTitle.c_str(), nullptr, flags))
		return;

	if (!m_SceneLoadState)
	{
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		return;
	}

	auto& state = *m_SceneLoadState;
	ImGui::TextUnformatted(state.DisplayName.c_str());
	ImGui::Spacing();

	float progress = 0.0f;
	std::string stageText;
	switch (state.Stage)
	{
	case SceneLoadState::EStage::ReadingArchive:
		stageText = LOCAL("EditorDocument.LoadingSceneReading");
		progress = std::clamp(state.ArchiveProgress.load(std::memory_order_acquire), 0.0f, 1.0f) * 0.20f;
		break;
	case SceneLoadState::EStage::PreloadingResources:
	{
		// 작업 스레드 단계(70%)와 남은 리소스 단계(20%)를 이어서 표시한다.
		const bool preparing = state.Preloader && !state.Preloaded;
		const auto stats = state.Preloader ? state.Preloader->GetStats() : Engine::ResourcePreloader::Stats{};
		const size_t finished = preparing ? stats.FinishedCount : state.NextResourceIndex;
		const size_t total = preparing ? stats.ScheduledCount : state.Resources.size();
		const float fraction = static_cast<float>(finished) / static_cast<float>((std::max)(size_t{ 1 }, total));
		stageText = LOCAL_FMT("EditorDocument.LoadingSceneResources", finished, total);
		progress = preparing ? 0.20f + 0.50f * fraction : 0.70f + 0.20f * fraction;
		break;
	}
	case SceneLoadState::EStage::FinalizingScene:
		stageText = LOCAL("EditorDocument.LoadingSceneFinalizing");
		progress = 0.95f;
		state.FinalizingFrameDrawn = true;
		break;
	}

	const float spinnerRadius = std::max(6.0f, ImGui::GetFontSize() * 0.45f);
	const float lineHeight = std::max(spinnerRadius * 2.0f, ImGui::GetTextLineHeight());
	const ImVec2 rowStart = ImGui::GetCursorPos();
	ImGui::SetCursorPos(ImVec2(rowStart.x, rowStart.y + (lineHeight - spinnerRadius * 2.0f) * 0.5f));
	EditorUI::LoadingSpinner("##SceneLoadingSpinner", spinnerRadius);
	ImGui::SetCursorPos(ImVec2(rowStart.x + spinnerRadius * 2.0f + ImGui::GetStyle().ItemSpacing.x,
		rowStart.y + (lineHeight - ImGui::GetTextLineHeight()) * 0.5f));
	ImGui::TextDisabled("%s", stageText.c_str());
	ImGui::SetCursorPosY(rowStart.y + lineHeight + ImGui::GetStyle().ItemSpacing.y);
	ImGui::ProgressBar(std::clamp(progress, 0.0f, 1.0f), ImVec2(-1.0f, 0.0f));
	ImGui::EndPopup();
}

namespace
{
	std::string StripTypeNameQualifiers(std::string_view raw)
	{
		if (raw.starts_with("struct "))
			raw.remove_prefix(7);
		else if (raw.starts_with("class "))
			raw.remove_prefix(6);
		if (const auto pos = raw.rfind("::"); pos != std::string_view::npos)
			raw.remove_prefix(pos + 2);
		return std::string(raw);
	}
}

void EditorSceneLoader::InspectSceneMissingPlugins(
	const Engine::Scene& scene, const std::string& displayName, const std::filesystem::path& scenePath)
{
	m_MissingPlugins.reset();
	const auto& world = scene.GetRegistry();

	std::map<std::string, std::unordered_set<entt::entity>> pluginEntities;
	std::map<std::string, std::set<std::string>> pluginComponents;
	std::unordered_set<std::string> pluginsWithUnknown;
	std::map<std::string, std::unordered_set<entt::entity>> unresolvedEntities;

	// 1) 엔진에 컴파일되어 있으나 현재 프로젝트(.bamproject)에서 비활성화된 플러그인·모듈의 컴포넌트 검사
	if (ProjectSessionManager::IsCreated() && Engine::ReflectionRegistry::IsCreated())
	{
		const auto& session = ProjectSessionManager::Get();
		for (const auto& entry : Engine::ReflectionRegistry::Get().GetComponentEntries())
		{
			if (session.IsComponentEnabledByProject(entry.StorageTypeName, entry.Name))
				continue;
			const std::string_view ownerId = ProjectSessionManager::FindOwningPluginIdForComponent(
				entry.StorageTypeName, entry.Name);
			if (ownerId.empty())
				continue;
			const auto* storage = world.storage(entry.StorageId);
			if (!storage || storage->empty())
				continue;

			std::string ownerStr(ownerId);
			pluginComponents[ownerStr].insert(StripTypeNameQualifiers(entry.StorageTypeName));
			auto& entitySet = pluginEntities[ownerStr];
			for (const entt::entity e : *storage)
				entitySet.insert(e);
		}
	}

	// 2) 미등록 상태로 UnknownComponentsComponent에 무손실 보존된 컴포넌트 검사
	const auto unknownView = world.view<Engine::UnknownComponentsComponent>();
	for (const entt::entity e : unknownView)
	{
		const auto& unknown = unknownView.get<Engine::UnknownComponentsComponent>(e);
		for (const auto& rec : unknown.Components)
		{
			if (rec.Type.empty())
				continue;
			const std::string_view ownerId = ProjectSessionManager::FindOwningPluginIdForComponent(rec.Type);
			if (!ownerId.empty())
			{
				std::string ownerStr(ownerId);
				pluginComponents[ownerStr].insert(rec.Type);
				pluginEntities[ownerStr].insert(e);
				pluginsWithUnknown.insert(ownerStr);
			}
			else
			{
				unresolvedEntities[rec.Type].insert(e);
			}
		}
	}

	if (pluginEntities.empty() && unresolvedEntities.empty())
		return;

	auto state = std::make_unique<SceneMissingPluginsState>();
	state->SceneName = displayName;
	state->ScenePath = scenePath;
	state->OpenRequested = true;
	state->IsOpen = true;

	for (const auto& [pluginId, entities] : pluginEntities)
	{
		SceneMissingPluginsState::RequiredPluginItem item;
		item.PluginId = pluginId;
		item.EntityCount = entities.size();
		item.HasUnknownPreserved = pluginsWithUnknown.contains(pluginId);
		if (const auto compIt = pluginComponents.find(pluginId); compIt != pluginComponents.end())
			item.Components.assign(compIt->second.begin(), compIt->second.end());
		state->RequiredPlugins.push_back(std::move(item));
	}

	for (const auto& [typeName, entities] : unresolvedEntities)
	{
		state->UnresolvedComponents.push_back({ typeName, entities.size() });
	}

	BAM_LOG(Warn, "Editor", "Document", "Scene '{}' references {} disabled plugin(s) and {} unresolved component type(s).",
		displayName, state->RequiredPlugins.size(), state->UnresolvedComponents.size());
	m_MissingPlugins = std::move(state);
}

void EditorSceneLoader::DrawMissingPluginsModal()
{
	if (!m_MissingPlugins || !m_MissingPlugins->IsOpen)
		return;

	if (m_MissingPlugins->RequiredPlugins.empty() && m_MissingPlugins->UnresolvedComponents.empty())
	{
		m_MissingPlugins.reset();
		return;
	}

	const std::string modalTitle = LOCAL("EditorDocument.MissingPluginsTitle") + "###SceneMissingPluginsModal";
	if (m_MissingPlugins->OpenRequested)
	{
		// 프로젝트 C++ 모듈 미빌드 모달이 대기 중이면 먼저 컴파일·로드를 마친 뒤 재검사한다.
		if (HotReloadManager::IsCreated() && HotReloadManager::Get().HasPendingUnbuiltProjectModule())
		{
			m_MissingPlugins->NeedsRescan = true;
			return;
		}
		if (m_MissingPlugins->NeedsRescan)
		{
			const std::string sceneName = m_MissingPlugins->SceneName;
			const std::filesystem::path scenePath = m_MissingPlugins->ScenePath;
			if (const auto* currentScene = SceneManager::Get().GetCurrentScene())
				InspectSceneMissingPlugins(*currentScene, sceneName, scenePath);
			else
				m_MissingPlugins.reset();
			if (!m_MissingPlugins)
				return;
		}
		// 다른 모달(예: 누락된 리소스 복구)이 열려 있으면 닫힌 뒤 순차 표시한다.
		if (!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
		{
			ImGui::OpenPopup(modalTitle.c_str());
			m_MissingPlugins->OpenRequested = false;
		}
		else
		{
			return;
		}
	}

	const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
	ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(560.0f, 0.0f), ImGuiCond_Appearing);
	ImGui::SetNextWindowSizeConstraints(ImVec2(480.0f, 180.0f), ImVec2(820.0f, 640.0f));

	constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
	if (!ImGui::BeginPopupModal(modalTitle.c_str(), nullptr, flags))
		return;

	auto& state = *m_MissingPlugins;
	ImGui::TextWrapped("%s", LOCAL_FMT("EditorDocument.MissingPluginsSummary", state.SceneName).c_str());
	ImGui::Spacing();

	bool shouldReloadScene = false;
	std::filesystem::path reloadPath = state.ScenePath;
	bool closeModal = false;

	if (!state.RequiredPlugins.empty())
	{
		ImGui::Separator();
		ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.28f, 1.0f), "%s", LOCAL_CSTR("EditorDocument.MissingPluginsRequiredHeader"));
		ImGui::Spacing();

		std::string enabledPluginId;
		for (const auto& item : state.RequiredPlugins)
		{
			ImGui::PushID(item.PluginId.c_str());
			const std::string entityLabel = LOCAL_FMT("EditorDocument.MissingPluginsEntityCount", item.EntityCount);
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(item.PluginId.c_str());
			ImGui::SameLine();
			ImGui::TextDisabled("(%s)", entityLabel.c_str());

			const float buttonWidth = ImGui::CalcTextSize(LOCAL_CSTR("EditorDocument.MissingPluginsEnableAction")).x +
				ImGui::GetStyle().FramePadding.x * 2.0f;
			const float rightX = ImGui::GetWindowContentRegionMax().x - buttonWidth;
			if (rightX > ImGui::GetCursorPosX())
				ImGui::SameLine(rightX);
			else
				ImGui::SameLine();

			if (ImGui::Button(LOCAL_CSTR("EditorDocument.MissingPluginsEnableAction")) && ProjectSessionManager::IsCreated())
			{
				std::string err;
				if (ProjectSessionManager::Get().SetPluginEnabled(item.PluginId, true, &err))
				{
					enabledPluginId = item.PluginId;
					if (item.HasUnknownPreserved && !reloadPath.empty())
						shouldReloadScene = true;
					NotificationManager::Get().AddNotification(
						LOCAL("EditorDocument.MissingPluginsTitle"),
						LOCAL_FMT("EditorDocument.MissingPluginsEnabledToast", 1),
						ELogLevel::Info);
				}
			}

			if (!item.Components.empty())
			{
				std::string compJoined;
				for (std::size_t i = 0; i < item.Components.size(); ++i)
				{
					if (i > 0) compJoined += ", ";
					compJoined += item.Components[i];
				}
				ImGui::Indent(12.0f);
				ImGui::TextDisabled("%s", compJoined.c_str());
				ImGui::Unindent(12.0f);
			}
			ImGui::PopID();
		}

		if (!enabledPluginId.empty())
		{
			std::erase_if(state.RequiredPlugins,
				[&](const auto& item) { return item.PluginId == enabledPluginId; });
			if (state.RequiredPlugins.empty() && state.UnresolvedComponents.empty())
				closeModal = true;
		}
	}

	if (!state.UnresolvedComponents.empty())
	{
		ImGui::Spacing();
		ImGui::Separator();
		ImGui::TextColored(ImVec4(0.95f, 0.55f, 0.35f, 1.0f), "%s", LOCAL_CSTR("EditorDocument.MissingPluginsUnresolvedHeader"));
		ImGui::Spacing();
		for (const auto& item : state.UnresolvedComponents)
		{
			const std::string entityLabel = LOCAL_FMT("EditorDocument.MissingPluginsEntityCount", item.EntityCount);
			ImGui::Bullet();
			ImGui::SameLine();
			ImGui::TextUnformatted(item.TypeName.c_str());
			ImGui::SameLine();
			ImGui::TextDisabled("(%s)", entityLabel.c_str());
		}
	}

	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();

	if (!state.RequiredPlugins.empty() && ProjectSessionManager::IsCreated())
	{
		if (ImGui::Button(LOCAL_CSTR("EditorDocument.MissingPluginsEnableAll")))
		{
			std::size_t enabledCount = 0;
			for (const auto& item : state.RequiredPlugins)
			{
				std::string err;
				if (ProjectSessionManager::Get().SetPluginEnabled(item.PluginId, true, &err))
				{
					++enabledCount;
					if (item.HasUnknownPreserved && !reloadPath.empty())
						shouldReloadScene = true;
				}
			}
			if (enabledCount > 0)
			{
				NotificationManager::Get().AddNotification(
					LOCAL("EditorDocument.MissingPluginsTitle"),
					LOCAL_FMT("EditorDocument.MissingPluginsEnabledToast", enabledCount),
					ELogLevel::Info);
			}
			closeModal = true;
		}
		ImGui::SameLine();
	}

	if (ImGui::Button(LOCAL_CSTR("EditorDocument.MissingPluginsOpenManager")))
	{
		if (ImGuiManager::IsCreated())
		{
			if (auto* panel = ImGuiManager::Get().FindRegisteredPanel(L"PluginManager"))
				panel->SetOpen(true);
		}
		closeModal = true;
	}
	ImGui::SameLine();
	if (ImGui::Button(LOCAL_CSTR("EditorDocument.MissingPluginsContinue")))
	{
		closeModal = true;
	}

	if (closeModal || shouldReloadScene)
	{
		ImGui::CloseCurrentPopup();
		m_MissingPlugins.reset();
	}
	ImGui::EndPopup();

	if (shouldReloadScene && ImGuiManager::IsCreated() && !reloadPath.empty())
		ImGuiManager::Get().RequestOpenScene(reloadPath);
}
