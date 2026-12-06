#pragma once

#include "Editor_Includes.h"
#include "ImporterInterface.h"
#include "ExporterInterface.h"
#include "AssetCache.h"
#include "AssetTaskMetrics.h"
#include "AssetReferenceTimings.h"
#include <chrono>

BEGIN(Editor)
class AssetManager : public Base
{
	DECLARE_SINGLETON(AssetManager)

#pragma region Constructor&Destructor
private:
	AssetManager() = default;
	virtual ~AssetManager() = default;
	virtual EResult Initialize(void* arg = nullptr);
public:
	virtual void Free() override;
#pragma endregion

#pragma region Loop
	void Update(f32 dt);
#pragma endregion


#pragma region Codec
public:
	void ExecuteAsync(std::function<EResult()> task, std::function<void(EResult)> finished = {});
	EResult Import(const filesystem::path& sourcePath, const filesystem::path& destDir = {}, void* arg = nullptr);
	void ImportAsync(const filesystem::path& sourcePath, const filesystem::path& destDir = {}, void* arg = nullptr,
		std::function<void(EResult)> finished = {});
	EResult Export(const filesystem::path& sourcePath, const filesystem::path& destDir = {}, void* arg = nullptr);
	void ExportAsync(const filesystem::path& sourcePath, const filesystem::path& destDir = {}, void* arg = nullptr);
public:
	Engine::MulticastDelegate<> GetAsyncDelegate() { return m_OnAsyncDelegate; }
	Engine::MulticastDelegate<>& OnAsyncCompleted() { return m_OnAsyncDelegate; }
#pragma endregion

#pragma region Metrics
	AssetTaskMetrics GetTaskMetrics() const;
	size_t GetActiveTaskCount() const;
	// These timings are recorded and read on the editor thread.
	AssetReferenceTimings GetAssetReferenceTimings() const { return m_AssetReferenceTimings; }
	void RecordAssetReferenceTiming(AssetReferenceTimingKind kind, int frame,
		std::chrono::steady_clock::time_point start, const AssetReferenceScanTiming* scan = nullptr);
	void RecordBackgroundAssetReferenceTiming(AssetReferenceTimingKind kind, double elapsedMs)
	{
		m_AssetReferenceTimings.RecordBackground(kind, elapsedMs);
	}
	void ResetAssetReferenceTimings() { m_AssetReferenceTimings = {}; }
#pragma endregion



#pragma region Member Variables
private:
	// 각 확장자 항목은 임포터 참조 하나를 소유한다.
	unordered_map<string, IImporter*> m_Importers;
	unordered_map<string, ExporterInterface*> m_Exporters;

	struct AsyncTask
	{
		std::future<EResult> Future;
		std::function<std::optional<EResult>(EResult)> Complete;
		std::optional<EResult> PreparedResult;
		std::function<void(EResult)> Finished;
	};

	vector<AsyncTask> m_PendingTasks;
	vector<AsyncTask> m_ActiveTasks;
	Engine::MulticastDelegate<> m_OnAsyncDelegate;
private:
	AssetCache* m_AssetCache = nullptr;
private:
	mutable std::mutex m_PendingMutex;

	AssetReferenceTimings m_AssetReferenceTimings;
	Engine::uint64 m_SucceededTasks = 0;
	Engine::uint64 m_FailedTasks = 0;
#pragma endregion
};
END