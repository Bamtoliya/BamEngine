#include "SceneManager.h"
#include "JobSystem.h"
#include "Logger.h"
#include "PakArchive.h"
#include "PlatformPath.h"
#include "Unicode.h"
#include <archive/ArchiveInterface.h>
#include <archive/JsonArchive.h>
#include <atomic>
#include <chrono>
#include <future>
#include <system_error>

namespace
{
	// 동기·비동기·추가 씬 모두 요청한 파일을 먼저 찾고, 없을 때만 호환 경로를 확인한다.
	std::filesystem::path ResolveSceneFilePath(const std::wstring& filePath)
	{
		const auto target = Engine::PlatformPath::ResolveUri(filePath);
		auto& mounts = Engine::PakMountManager::Get();
		if (mounts.ExistsOrOnDisk(target) || target.extension() != ".json")
			return target;

		const auto stem = target.stem();
		if (stem.wstring().ends_with(L".bamscene"))
			return target;

		auto candidate = target;
		candidate.replace_extension(".bamscene.json");
		return mounts.ExistsOrOnDisk(candidate) ? candidate : target;
	}
}

#pragma region Save & Load
EResult SceneManager::SaveScene(archive::IArchive& ar, const wstring& filePath)
{
	if (filePath.empty())
		return EResult::InvalidArgument;
	if (!m_CurrentScene)
		return EResult::Fail;
	std::filesystem::path targetPath(filePath);
	if (targetPath.is_relative())
		targetPath = PlatformPath::ResolveProjectRelative(targetPath);
	auto result = m_CurrentScene->WriteArchive(ar);
	if (result)
		result = ar.SaveToFile(targetPath);
	if (!result)
	{
		ENGINE_LOG_ERROR("Scene save failed: code={}, field={}, path={}", static_cast<int32>(result.Code), result.Field, Engine::Unicode::WideToUtf8(filePath));
		return EResult::Fail;
	}
	return EResult::Success;
}

EResult SceneManager::LoadScene(archive::IArchive& ar, const wstring& filePath)
{
	if (filePath.empty())
		return EResult::InvalidArgument;
	const std::filesystem::path targetPath = ResolveSceneFilePath(filePath);
	using Clock = std::chrono::steady_clock;
	const auto elapsedMs = [](Clock::time_point begin, Clock::time_point end) { return std::chrono::duration<double, std::milli>(end - begin).count(); };
	const auto readStart = Clock::now();
	Scene* candidate = nullptr;
	auto result = PakMountManager::Get().LoadArchiveWithFallback(ar, targetPath);
	const auto createStart = Clock::now();
	if (result) result = Scene::CreateFromArchive(ar, candidate);
	const auto openStart = Clock::now();
	if (!result)
	{
		ENGINE_LOG_ERROR("Scene load failed: code={}, field={}, path={}", static_cast<int32>(result.Code), result.Field, Engine::Unicode::WideToUtf8(filePath));
		return EResult::Fail;
	}
	const EResult openResult = OpenScene(candidate);
	Safe_Release(candidate);
	ENGINE_LOG_INFO("Scene load timing: {} | archive {:.0f} ms, resources and entities {:.0f} ms, open {:.0f} ms",
		Engine::Unicode::WideToUtf8(targetPath.filename().wstring()), elapsedMs(readStart, createStart), elapsedMs(createStart, openStart),
		elapsedMs(openStart, Clock::now()));
	return openResult;
}

EResult SceneManager::LoadSceneAdditive(const std::filesystem::path& scenePath, const std::string& subSceneName)
{
	if (subSceneName.empty() || scenePath.empty())
		return EResult::InvalidArgument;

	if (m_AdditiveScenes.find(subSceneName) != m_AdditiveScenes.end())
	{
		ENGINE_LOG_WARN("Additive scene already loaded with name: {}", subSceneName);
		return EResult::Fail;
	}

	const auto targetPath = ResolveSceneFilePath(scenePath.wstring());
	if (!PakMountManager::Get().ExistsOrOnDisk(targetPath))
	{
		ENGINE_LOG_ERROR("Additive scene file not found: {}", targetPath.string());
		return EResult::Fail;
	}

	archive::JsonArchive ar;
	auto result = PakMountManager::Get().LoadArchiveWithFallback(ar, targetPath);
	if (!result)
	{
		ENGINE_LOG_ERROR("Additive scene archive load failed: {}", targetPath.string());
		return EResult::Fail;
	}

	Scene* subScene = nullptr;
	result = Scene::CreateFromArchive(ar, subScene);
	if (!result || !subScene)
	{
		ENGINE_LOG_ERROR("Additive scene create from archive failed: {}", targetPath.string());
		return EResult::Fail;
	}

	subScene->SetName(Engine::Unicode::Utf8ToWide(subSceneName));
	const EResult regRes = RegisterAdditiveScene(subSceneName, subScene);
	Safe_Release(subScene);

	return regRes;
}
#pragma endregion

#pragma region Async Scene Load
struct Engine::AsyncSceneLoadJob
{
	std::filesystem::path Path;
	archive::JsonArchive Archive;
	std::future<void> Future;
	// 메인 스레드에서만 사용한다. 취소 뒤 같은 파일을 다시 열어도 별개의 요청이다.
	bool StartedByTransition = false;
	std::atomic<EAsyncSceneLoadState> State{ EAsyncSceneLoadState::Reading };
	// 읽기 태스크가 State를 Ready·Failed로 바꾸기 전에 기록하고, 메인 스레드는 그 뒤에만 읽는다.
	int32 ErrorCode = 0;
	std::string ErrorField;

	~AsyncSceneLoadJob()
	{
		if (Future.valid())
			Future.wait();
	}
};

EResult SceneManager::BeginAsyncLoadScene(const wstring& filePath)
{
	if (filePath.empty())
		return EResult::InvalidArgument;
	if (m_AsyncLoad)
	{
		ENGINE_LOG_WARN("Async scene load ignored: another load is in progress.");
		return EResult::Fail;
	}

	const std::filesystem::path targetPath = ResolveSceneFilePath(filePath);
	if (!PakMountManager::Get().ExistsOrOnDisk(targetPath))
	{
		ENGINE_LOG_ERROR("Async scene load failed: file not found: {}", targetPath.string());
		return EResult::Fail;
	}

	auto job = std::make_shared<AsyncSceneLoadJob>();
	job->Path = targetPath;
	// I/O 태스크가 접근하는 객체는 Future.wait() 전에 해제되지 않으므로 원시 포인터로 순환 참조 없이 전달한다.
	AsyncSceneLoadJob* raw = job.get();
	try
	{
		job->Future = JobSystem::Get().DispatchIOAsync([raw]()
		{
			const auto result = PakMountManager::Get().LoadArchiveWithFallback(raw->Archive, raw->Path);
			if (!result)
			{
				raw->ErrorCode = static_cast<int32>(result.Code);
				raw->ErrorField = std::string(result.Field);
			}
			raw->State.store(result ? EAsyncSceneLoadState::Ready : EAsyncSceneLoadState::Failed, std::memory_order_release);
		});
	}
	catch (const std::exception& error)
	{
		ENGINE_LOG_ERROR("Async scene load failed: could not dispatch I/O job: {}", error.what());
		return EResult::Fail;
	}

	m_AsyncLoad = std::move(job);
	return EResult::Success;
}

EResult SceneManager::BeginTransitionLoad(const wstring& filePath)
{
	const auto result = BeginAsyncLoadScene(filePath);
	if (result == EResult::Success)
		m_AsyncLoad->StartedByTransition = true;
	return result;
}

bool SceneManager::HasTransitionLoad() const
{
	return m_AsyncLoad && m_AsyncLoad->StartedByTransition;
}

EAsyncSceneLoadState SceneManager::StepAsyncLoadScene()
{
	if (!m_AsyncLoad)
		return EAsyncSceneLoadState::Idle;

	const EAsyncSceneLoadState state = m_AsyncLoad->State.load(std::memory_order_acquire);
	if (state == EAsyncSceneLoadState::Reading || state == EAsyncSceneLoadState::Idle)
		return EAsyncSceneLoadState::Reading;

	// 읽기 태스크는 State를 마지막에 바꾸므로 wait는 곧바로 끝난다.
	if (m_AsyncLoad->Future.valid())
		m_AsyncLoad->Future.wait();
	const auto job = std::move(m_AsyncLoad);
	m_AsyncLoad.reset();

	const std::string pathText = job->Path.string();
	if (state != EAsyncSceneLoadState::Ready)
	{
		ENGINE_LOG_ERROR("Async scene read failed: code={}, field={}, path={}", job->ErrorCode, job->ErrorField, pathText);
		return EAsyncSceneLoadState::Failed;
	}

	Scene* candidate = nullptr;
	const auto created = Scene::CreateFromArchive(job->Archive, candidate);
	if (!created || !candidate)
	{
		ENGINE_LOG_ERROR("Async scene create failed: code={}, field={}, path={}", static_cast<int32>(created.Code), created.Field, pathText);
		return EAsyncSceneLoadState::Failed;
	}

	const EResult openResult = OpenScene(candidate);
	Safe_Release(candidate);
	return openResult == EResult::Success ? EAsyncSceneLoadState::Completed : EAsyncSceneLoadState::Failed;
}

void SceneManager::CancelAsyncLoadScene()
{
	if (!m_AsyncLoad)
		return;
	if (m_AsyncLoad->Future.valid())
		m_AsyncLoad->Future.wait();
	m_AsyncLoad.reset();
}

EAsyncSceneLoadState SceneManager::GetAsyncLoadState() const
{
	return m_AsyncLoad ? m_AsyncLoad->State.load(std::memory_order_acquire) : EAsyncSceneLoadState::Idle;
}

f32 SceneManager::GetAsyncLoadProgress() const
{
	switch (GetAsyncLoadState())
	{
	case EAsyncSceneLoadState::Reading: return 0.25f;
	case EAsyncSceneLoadState::Ready: return 0.5f;
	default: return 0.0f;
	}
}
#pragma endregion
