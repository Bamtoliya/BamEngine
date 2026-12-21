#pragma once

#include "AssetManager.h"
#include "AssetIdentityMetadata.h"
#include "AssetIdResolver.h"
#include "AssetReferenceValidator.h"
#include "EditorAssetIdResolver.h"
#include "PlatformPath.h"
#include "Logger.h"
#include "ModelImportTask.h"
#include "ThumbnailRenderer.h"
#include "AssetWorkerHost.h"
#include "AssetCache.h"
#include "HotReloadManager.h"
#include "AssetHotReloadManager.h"

#include <memory>

#pragma region Importer
#include "SpriteImporter.h"
#include "TextureImporter.h"

#include "ModelImporter.h"
#include "AnimationImporter.h"

#include "ShaderImporter.h"
#pragma endregion

#pragma region Exporter
//#include "TextureExporter.h"
//#include "ModelExporter.h"
//#include "AnimationExporter.h"
#pragma endregion

IMPLEMENT_SINGLETON(AssetManager);

#pragma region Constructor&Destructor
AssetManager::AssetManager() = default;

AssetManager::~AssetManager() = default;

EResult AssetManager::Initialize(void* arg)
{
	m_Importers[".png"] = TextureImporter::Create();

	m_Importers[".jpg"] = m_Importers[".png"];
	Safe_AddRef(m_Importers[".jpg"]);

	m_Importers[".jpeg"] = m_Importers[".png"];
	Safe_AddRef(m_Importers[".jpeg"]);

	m_Importers[".tga"] = m_Importers[".png"];
	Safe_AddRef(m_Importers[".tga"]);

	m_Importers[".bmp"] = m_Importers[".png"];
	Safe_AddRef(m_Importers[".bmp"]);

	m_Importers[".bamtex"] = SpriteImporter::Create();

	m_Importers[".fbx"] = ModelImporter::Create();
	ModelImporter::SetOnMeshFilePublished([](const filesystem::path& meshPath)
	{
		if (HotReloadManager::IsCreated())
			HotReloadManager::Get().GetAssetReloader().RecordMeshFileState(meshPath);
	});
	ModelImporter::SetOnEmbeddedTextureWritten([](const filesystem::path& texPath)
	{
		if (AssetCache::IsCreated())
			AssetCache::Get().RequestInvalidate(texPath);
	});

	m_Importers[".obj"] = m_Importers[".fbx"];
	Safe_AddRef(m_Importers[".obj"]);

	m_Importers[".gltf"] = m_Importers[".fbx"];
	Safe_AddRef(m_Importers[".gltf"]);

	m_Importers[".glb"] = m_Importers[".fbx"];
	Safe_AddRef(m_Importers[".glb"]);

	m_Importers[".vrm"] = m_Importers[".fbx"];
	Safe_AddRef(m_Importers[".vrm"]);

	m_Importers[".anim"] = AnimationImporter::Create();
	m_Importers[".spv"] = ShaderImporter::Create();
	m_Importers[".hlsl"] = m_Importers[".spv"];
	Safe_AddRef(m_Importers[".hlsl"]);

	m_AssetCache = AssetCache::Create();
	if (!m_AssetCache)
	{
		RELEASE_MAP(m_Importers);
		return EResult::Fail;
	}

	auto assetRoot = Engine::PlatformPath::GetProjectAssetRoot();
	if (assetRoot.empty())
	{
		auto projectRoot = Engine::PlatformPath::GetProjectRoot();
		if (projectRoot.empty())
			projectRoot = Engine::PlatformPath::GetExecutableDirectory();
		assetRoot = projectRoot / L"Resources";
	}
	m_AssetIdResolver = std::make_unique<EditorAssetIdResolver>(m_AssetIdentityIndex,
		[this](const filesystem::path& root) { return RebuildAssetIdentityIndex(root); });
	m_AssetIdResolver->SetAssetRoot(assetRoot);
	Engine::SetAssetIdResolver(m_AssetIdResolver.get());
	const Editor::AssetIdentityRuntimeHooks identityHooks{
		[](const std::filesystem::path& root)
		{
			if (!Editor::AssetManager::IsCreated())
				return false;
			return Editor::AssetManager::Get().IsAssetIdentityIndexReadyFor(root);
		},
		[](const std::filesystem::path& root)
		{
			return Editor::AssetManager::IsCreated() &&
				Editor::AssetManager::Get().RebuildAssetIdentityIndex(root);
		},
		[](const std::filesystem::path& root)
		{
			return Editor::AssetManager::IsCreated() &&
				Editor::AssetManager::Get().IsIdentityMigrationVerifiedFor(root);
		},
		[](const std::filesystem::path& root, bool verified)
		{
			if (Editor::AssetManager::IsCreated())
				Editor::AssetManager::Get().SetIdentityMigrationVerified(root, verified);
		},
		[](const std::filesystem::path& root, const std::filesystem::path& target, bool& outCreated)
		{
			Engine::AssetId id;
			std::error_code ioError;
			return Editor::EnsureAssetIdentityMetadataFile(root, target, id, outCreated, ioError) ==
				Editor::AssetIdentityMetadataResult::Success;
		}
	};
	Editor::AssetReferenceValidator::SetIdentityRuntimeHooks(&identityHooks);
	if (!assetRoot.empty())
		RebuildAssetIdentityIndex(assetRoot);

	return EResult::Success;
}
void AssetManager::Free()
{
	Editor::AssetReferenceValidator::SetIdentityRuntimeHooks(nullptr);
	if (Engine::GetAssetIdResolver() == m_AssetIdResolver.get())
		Engine::SetAssetIdResolver(nullptr);
	m_AssetIdResolver.reset();

	// Stop worker-backed promises before waiting on the import jobs that use them.
	if (AssetWorkerHost::IsCreated()) AssetWorkerHost::Destroy();

	for (auto& task : m_ActiveTasks)
	{
		if (task.Future.valid())
			task.Future.wait();
	}

	for (auto& task : m_PendingTasks)
	{
		if (task.Future.valid())
			task.Future.wait();
	}
	m_ActiveTasks.clear();
	m_PendingTasks.clear();

	RELEASE_MAP(m_Importers);
	RELEASE_MAP(m_Exporters);
	m_OnAsyncDelegate.Clear();
	ThumbnailRenderer::Destroy();
	AssetCache::Destroy();
	m_AssetCache = nullptr;
}

#pragma endregion

#pragma region Identity
bool AssetManager::RebuildAssetIdentityIndex(const filesystem::path& root)
{
	const auto normalizedRoot = Engine::PlatformPath::Normalize(root);
	if (m_AssetIdResolver)
		m_AssetIdResolver->SetAssetRoot(normalizedRoot);
	if (!Engine::PlatformPath::IsSamePath(m_AssetIdentityRoot, normalizedRoot))
	{
		m_AssetIdentityRoot.clear();
		m_AssetIdentityIndex.Clear();
	}
	if (!m_IdentityMigrationVerifiedRoot.empty() &&
		!Engine::PlatformPath::IsSamePath(m_IdentityMigrationVerifiedRoot, normalizedRoot))
	{
		m_IdentityMigrationVerified = false;
		m_IdentityMigrationVerifiedRoot.clear();
	}

	std::error_code error;
	if (!Editor::RebuildAssetIdentityIndex(root, m_AssetIdentityIndex, m_AssetIdentityIssues, error))
	{
		BAM_LOG(Warn, "Editor", "Asset", "Asset ID index rebuild failed: root={}, error={}", root.string(), error.message());
		return false;
	}
	m_AssetIdentityRoot = normalizedRoot;
	if (m_AssetIdResolver)
		m_AssetIdResolver->NotifyIndexRebuilt(m_AssetIdentityRoot);
	BAM_LOG(Info, "Editor", "Asset", "Asset ID index rebuilt: ids={}, duplicates={}, issues={}",
		m_AssetIdentityIndex.Size(), m_AssetIdentityIndex.DuplicateCount(), m_AssetIdentityIssues.size());
	return true;
}

bool AssetManager::IsAssetIdentityIndexReadyFor(const filesystem::path& root) const
{
	return !m_AssetIdentityRoot.empty() && Engine::PlatformPath::IsSamePath(m_AssetIdentityRoot, root) &&
		m_AssetIdResolver && m_AssetIdResolver->IsIndexReady();
}

void AssetManager::SetIdentityMigrationVerified(const filesystem::path& root, bool verified)
{
	if (!verified || root.empty())
	{
		m_IdentityMigrationVerified = false;
		m_IdentityMigrationVerifiedRoot.clear();
		return;
	}
	m_IdentityMigrationVerifiedRoot = Engine::PlatformPath::Normalize(root);
	m_IdentityMigrationVerified = true;
}

bool AssetManager::IsIdentityMigrationVerifiedFor(const filesystem::path& root) const
{
	return m_IdentityMigrationVerified && !m_IdentityMigrationVerifiedRoot.empty() &&
		Engine::PlatformPath::IsSamePath(m_IdentityMigrationVerifiedRoot, root);
}

void AssetManager::RemapAssetIdentityPaths(const std::vector<Engine::FilePathChange>& changes)
{
	if (changes.empty())
		return;
	m_AssetIdentityIndex.RemapPaths(changes);
	if (m_AssetIdResolver)
		m_AssetIdResolver->RemapPaths(changes);
}
#pragma endregion

#pragma region Loop
void AssetManager::Update(f32 dt)
{
	if (m_AssetCache) m_AssetCache->Update();

	// 1단계: 백그라운드에서 예약된 작업들을 메인 큐로 이동 (가장 짧은 락 시간)
	{
		std::lock_guard lock(m_PendingMutex);
		if (!m_PendingTasks.empty())
		{
			m_ActiveTasks.insert(
				m_ActiveTasks.end(),
				std::make_move_iterator(m_PendingTasks.begin()),
				std::make_move_iterator(m_PendingTasks.end())
			);
			m_PendingTasks.clear();
		}
	}

	Engine::uint64 succeededThisUpdate = 0;

	using Clock = std::chrono::steady_clock;
	const auto completionStart = Clock::now();
	const auto finalizeDeadline = completionStart + std::chrono::milliseconds(2);
	bool ranFinalizer = false;

	for (auto it = m_ActiveTasks.begin(); it != m_ActiveTasks.end(); )
	{
		std::optional<EResult> completedResult;

		try
		{
			if (!it->PreparedResult)
			{
				if (it->Future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
				{
					++it;
					continue;
				}

				it->PreparedResult = it->Future.get();
			}

			if (it->Complete)
			{
				if (ranFinalizer && Clock::now() >= finalizeDeadline)
				{
					++it;
					continue;
				}

				ranFinalizer = true;
				completedResult = it->Complete(*it->PreparedResult);
			}
			else
			{
				completedResult = *it->PreparedResult;
			}
		}
		catch (const std::exception& exception)
		{
			completedResult = EResult::Fail;
			BAM_LOG(Error, "Editor", "Asset", "Async task threw an exception: {}", exception.what());
		}
		catch (...)
		{
			completedResult = EResult::Fail;
			BAM_LOG(Error, "Editor", "Asset", "Async task threw an unknown exception.");
		}

		if (!completedResult)
		{
			++it;
			continue;
		}

		if (*completedResult == EResult::Success)
		{
			++m_SucceededTasks;
			++succeededThisUpdate;
			BAM_LOG(Info, "Editor", "Asset", "Async task succeeded.");
		}
		else
		{
			++m_FailedTasks;
			BAM_LOG(Error, "Editor", "Asset", "Async task failed: {}", ResultToString(*completedResult));
		}

		auto finished = std::move(it->Finished);
		it = m_ActiveTasks.erase(it);
		if (finished)
		{
			try
			{
				finished(*completedResult);
			}
			catch (const std::exception& exception)
			{
				BAM_LOG(Error, "Editor", "Asset", "Async completion callback failed: {}", exception.what());
			}
			catch (...)
			{
				BAM_LOG(Error, "Editor", "Asset", "Async completion callback failed with an unknown exception.");
			}
		}
	}

	// 작업 목록을 순회한 뒤 알립니다.
	// 성공한 작업마다 한 번 알리는 기존 동작은 유지합니다.
	for (Engine::uint64 i = 0; i < succeededThisUpdate; ++i)
	{
		m_OnAsyncDelegate.Broadcast();
	}
	if (ranFinalizer)
	{
		const double completionMs =
			std::chrono::duration<double, std::milli>(Clock::now() - completionStart).count();

		if (completionMs >= 8.0)
		{
			BAM_LOG(Warn, "Editor", "Asset",
				"Async completion frame timing: completion_ms={:.3f}, remaining_tasks={}",
				completionMs, m_ActiveTasks.size());
		}
	}
}
#pragma endregion

#pragma region Codec
void AssetManager::ExecuteAsync(std::function<EResult()> task, std::function<void(EResult)> finished)
{
	auto futureTask = std::async(std::launch::async, task);
	AsyncTask pending;
	pending.Future = std::move(futureTask);
	pending.Finished = std::move(finished);
	std::lock_guard lock(m_PendingMutex);
	m_PendingTasks.push_back(std::move(pending));
}
namespace
{
	// 임포트 결과물에 ID를 발급한다. 대상이 프로젝트 에셋 루트 밖이면 건너뛴다.
	void IssueImportedAssetIdentities(const filesystem::path& destDir, EResult result)
	{
		if (result != EResult::Success || destDir.empty())
			return;
		const auto root = Engine::PlatformPath::GetProjectAssetRoot();
		if (root.empty())
			return;
		if (Editor::IssueAssetIdentities(root, destDir).Failed != 0)
			BAM_LOG(Warn, "Editor", "Asset", "Imported asset ID issue failed: destination={}", destDir.string());
	}
}

EResult AssetManager::Import(const filesystem::path& sourcePath, const filesystem::path& destDir, void* arg)
{
	string extension = sourcePath.extension().string();
	for (char& c : extension) c = tolower(c);
	if (m_Importers.find(extension) != m_Importers.end())
	{
		const EResult result = m_Importers[extension]->Import(sourcePath, destDir, arg);
		IssueImportedAssetIdentities(destDir, result);
		return result;
	}
	return EResult::Fail;
}

void AssetManager::ImportAsync(const filesystem::path& sourcePath, const filesystem::path& destDir, void* arg,
	std::function<void(EResult)> finished)
{
	finished = [destDir, finished = std::move(finished)](EResult result)
		{
			IssueImportedAssetIdentities(destDir, result);
			if (finished)
				finished(result);
		};
	std::string extension = sourcePath.extension().string();
	for (char& character : extension)
		character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));

	const auto readyFuture = [](EResult result)
		{
			std::promise<EResult> promise;
			auto future = promise.get_future();
			promise.set_value(result);
			return future;
		};

	AsyncTask pending;
	pending.Finished = std::move(finished);

	try
	{
		const bool isModel = extension == ".fbx" || extension == ".obj" || extension == ".gltf" || extension == ".glb" || extension == ".vrm";
		const bool isTexture = extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
			extension == ".tga" || extension == ".bmp";
		if (isModel)
		{
			const auto found = m_Importers.find(extension);
			auto* importer = found != m_Importers.end() ?
				dynamic_cast<ModelImporter*>(found->second) : nullptr;

			std::unique_ptr<ImportJob> job;
			EResult result = importer ?
				importer->CreateJob(sourcePath, destDir, arg, job) : EResult::NotImplemented;

			std::shared_ptr<ModelImportTask> task;
			if (result == EResult::Success)
			{
				task = std::dynamic_pointer_cast<ModelImportTask>(
					std::shared_ptr<ImportJob>(std::move(job)));

				if (!task)
					result = EResult::InvalidArgument;
			}

			if (result != EResult::Success)
			{
				BAM_LOG(Error, "Editor", "Asset", "Model import request failed: source={}, result={}",
					Engine::Unicode::WideToUtf8(sourcePath.wstring()), ResultToString(result));
				pending.Future = readyFuture(result);
			}
			else
			{
				pending.Complete = [task, importer](EResult prepareResult) -> std::optional<EResult>
					{
						if (prepareResult != EResult::Success)
						{
							BAM_LOG(Error, "Editor", "Asset", "Model preparation failed: source={}, code={}, error={}",
								Engine::Unicode::WideToUtf8(task->GetRequest().SourcePath.wstring()),
								static_cast<int>(task->GetErrorCode()), task->GetErrorMessage());
							return prepareResult;
						}

						return importer->FinalizeStep(*task);
					};

				const auto& request = task->GetRequest();
				auto promise = std::make_shared<std::promise<EResult>>();
				const bool expectsTextureBake = request.Settings.SaveToFile && request.Settings.BakeTexturesToDDS &&
					HasFlag(request.Settings.ImportOptions, EModelImportOption::Materials);
				AssetWorkerHost::ImportProgressScope progressScope;
				progressScope.BaseProgress = 0.0f;
				progressScope.ProgressSpan = expectsTextureBake ? 0.35f : 1.0f;
				const bool queued = AssetWorkerHost::IsCreated() && AssetWorkerHost::Get().EnqueueImportModel(
					request.SourcePath, ModelImporter::MakeConversionOptions(request.Settings),
					[task, promise](AssetWorkerHost::ModelImportResult result, const filesystem::path& snapshot)
					{
						using Result = AssetWorkerHost::ModelImportResult;
						try
						{
							EResult prepared = EResult::Fail;
							if (result == Result::SnapshotReady)
								prepared = task->PrepareFromSnapshot(snapshot);
							else if (result == Result::Unavailable)
								prepared = task->Prepare();
							else if (result == Result::Cancelled)
								BAM_LOG(Info, "Editor", "Asset", "Model worker import cancelled.");
							promise->set_value(prepared);
						}
						catch (...)
						{
							promise->set_exception(std::current_exception());
						}
					},
					std::move(progressScope));

				pending.Future = queued ? promise->get_future() : std::async(std::launch::async, [task]()
					{
						return task->Prepare();
					});
			}
		}
		else if (isTexture)
		{
			const auto found = m_Importers.find(extension);
			auto* importer = found != m_Importers.end() ?
				dynamic_cast<TextureImporter*>(found->second) : nullptr;
			if (!importer)
			{
				pending.Future = readyFuture(EResult::NotImplemented);
			}
			else
			{
				const tagTextureImportDesc options = arg
					? *static_cast<tagTextureImportDesc*>(arg)
					: TextureImporter::GetDefaultImportDesc(sourcePath);
				filesystem::path outputPath = TextureImporter::ResolveOutputPath(sourcePath, destDir);
				if (outputPath.empty())
				{
					pending.Future = readyFuture(EResult::Fail);
					std::lock_guard lock(m_PendingMutex);
					m_PendingTasks.push_back(std::move(pending));
					return;
				}
				// 읽기 전용 원본에서 재지정된 출력 폴더는 아직 없을 수 있다. 실패하면 이후 쓰기 단계가 실패를 보고한다.
				std::error_code directoryError;
				filesystem::create_directories(outputPath.parent_path(), directoryError);
				filesystem::path finalBamtexPath = outputPath;
				finalBamtexPath.replace_extension(".bamtex");
				filesystem::path finalDdsPath = outputPath;
				finalDdsPath.replace_extension(".dds");

				auto promise = std::make_shared<std::promise<EResult>>();
				auto future = promise->get_future();
				const bool queued = AssetWorkerHost::IsCreated() && AssetWorkerHost::Get().EnqueueImportTexture(
					sourcePath, finalBamtexPath, finalDdsPath, options.TargetFormat, options.CompressFlags,
					[importer, promise, sourcePath, destDir, options](AssetWorkerHost::TextureImportResult result)
					{
						try
						{
							EResult importResult = EResult::Fail;
							if (result == AssetWorkerHost::TextureImportResult::OutputReady)
								importResult = EResult::Success;
							else if (result == AssetWorkerHost::TextureImportResult::Unavailable)
							{
								auto fallbackOptions = options;
								importResult = importer->Import(sourcePath, destDir, &fallbackOptions);
							}
							else if (result == AssetWorkerHost::TextureImportResult::Cancelled)
								BAM_LOG(Info, "Editor", "Asset", "Texture worker import cancelled.");
							promise->set_value(importResult);
						}
						catch (...)
						{
							promise->set_exception(std::current_exception());
						}
					});

				pending.Future = queued ? std::move(future) : std::async(std::launch::async,
					[importer, sourcePath, destDir, options]()
					{
						auto fallbackOptions = options;
						return importer->Import(sourcePath, destDir, &fallbackOptions);
					});
			}
		}
		else
		{
			pending.Future = std::async(std::launch::async,
				[this, sourcePath, destDir, arg]() -> EResult
				{
					return Import(sourcePath, destDir, arg);
				});
		}
	}
	catch (...)
	{
		pending.Complete = {};

		std::promise<EResult> failure;
		pending.Future = failure.get_future();
		failure.set_exception(std::current_exception());
	}

	std::lock_guard lock(m_PendingMutex);
	m_PendingTasks.push_back(std::move(pending));
}

EResult AssetManager::Export(const filesystem::path& sourcePath, const filesystem::path& destDir, void* arg)
{
	string extension = sourcePath.extension().string();
	for (char& c : extension) c = tolower(c);
	if(m_Exporters.find(extension) != m_Exporters.end())
	{
		return m_Exporters[extension]->Export(sourcePath, destDir);
	}
	return EResult::Fail;
}
void AssetManager::ExportAsync(const filesystem::path& sourcePath, const filesystem::path& destDir, void* arg)
{
	auto futureTask = std::async(std::launch::async, [this, sourcePath, destDir, arg]() -> EResult
		{
			// 이 안은 백그라운드 스레드이므로 여기서 무거운 Export를 호출해도 UI가 멈추지 않습니다!
			return this->Export(sourcePath, destDir, arg);
		});

	std::lock_guard lock(m_PendingMutex);
	m_PendingTasks.push_back({ std::move(futureTask), {} });
}
#pragma endregion

#pragma region Metrics
AssetTaskMetrics AssetManager::GetTaskMetrics() const
{
	// PendingTasks는 백그라운드에서도 추가하므로 잠금이 필요합니다.
	std::lock_guard lock(m_PendingMutex);

	AssetTaskMetrics metrics;
	metrics.Outstanding =
		static_cast<Engine::uint64>(m_ActiveTasks.size()) +
		static_cast<Engine::uint64>(m_PendingTasks.size());

	metrics.Succeeded = m_SucceededTasks;
	metrics.Failed = m_FailedTasks;

	return metrics;
}

void AssetManager::RecordAssetReferenceTiming(AssetReferenceTimingKind kind, int frame,
	std::chrono::steady_clock::time_point start, const AssetReferenceScanTiming* scan)
{
	const auto elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	m_AssetReferenceTimings.Record(kind, frame, elapsedMs, scan);
}

size_t AssetManager::GetActiveTaskCount() const
{
	return static_cast<size_t>(GetTaskMetrics().Outstanding);
}
#pragma endregion
