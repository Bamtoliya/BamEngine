#include "AsyncResourceLoader.h"
#include "EngineServiceSlot.h"
#include "JobSystem.h"
#include "ResourceManager.h"
#include "PlatformPath.h"
#include "PakArchive.h"
#include "Logger.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace
{
	constexpr Engine::uint64 kTerminalRetentionSteps = 60;
	constexpr size_t kMaxRetainedTerminalRequests = 64;

	void ReleasePreloadedBytes(Engine::AsyncLoadRequest& req)
	{
		std::vector<uint8_t>{}.swap(req.preloadedBytes);
	}
}

namespace { Engine::EngineServiceSlot<AsyncResourceLoader> s_AsyncResourceLoaderSlot; }

AsyncResourceLoader* AsyncResourceLoader::CreateInstance(void* arg)
{
	auto* instance = new AsyncResourceLoader();
	if (IsFailure(instance->Initialize(arg)))
	{
		delete instance;
		return nullptr;
	}
	return instance;
}
void AsyncResourceLoader::BindActiveInstance(AsyncResourceLoader* instance) noexcept { s_AsyncResourceLoaderSlot.Bind(instance); }
void AsyncResourceLoader::UnbindActiveInstance(AsyncResourceLoader* instance) noexcept { s_AsyncResourceLoaderSlot.Unbind(instance); }
AsyncResourceLoader* AsyncResourceLoader::Create(void* arg) { return s_AsyncResourceLoaderSlot.CreateOrGetActive([arg]() { return CreateInstance(arg); }); }
AsyncResourceLoader& AsyncResourceLoader::Get() { return s_AsyncResourceLoaderSlot.GetRequired(); }
int32_t AsyncResourceLoader::Destroy() { return s_AsyncResourceLoaderSlot.DestroyActive(); }
bool AsyncResourceLoader::IsCreated() noexcept { return s_AsyncResourceLoaderSlot.IsBound(); }

AsyncResourceLoader::AsyncResourceLoader() = default;

AsyncResourceLoader::~AsyncResourceLoader()
{
	Shutdown();
}

EResult AsyncResourceLoader::Initialize(void* /*arg*/)
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	m_Stop = false;
	return EResult::Success;
}

void AsyncResourceLoader::Free()
{
	Shutdown();
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		m_Requests.clear();
		m_PendingQueue.clear();
		m_ReadyQueue.clear();
		m_StepCounter = 0;
	}
}

void AsyncResourceLoader::Shutdown()
{
	std::unique_lock<std::mutex> lock(m_Mutex);
	m_Stop = true;
	m_PendingQueue.clear();
	m_Cv.wait(lock, [this]()
	{
		return !m_DispatchScheduled && !m_ReadInProgress;
	});
}

AsyncResourceLoader::RequestId AsyncResourceLoader::RequestLoad(const std::filesystem::path& filePath)
{
	if (std::this_thread::get_id() != m_OwnerThread)
		return 0;

	const RequestId id = ++m_NextRequestId;
	auto req = std::make_shared<AsyncLoadRequest>();
	req->id = id;
	req->filePath = filePath;
	req->state.store(EAsyncLoadState::Pending);

	bool shouldDispatch = false;
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		if (m_Stop)
			return 0;
		m_Requests[id] = req;
		m_PendingQueue.push_back(req);
		if (!m_DispatchScheduled)
		{
			m_DispatchScheduled = true;
			m_ReadInProgress = true;
			shouldDispatch = true;
		}
	}
	if (shouldDispatch)
		JobSystem::Get().DispatchIO([this]() { ProcessOneJob(); });
	return id;
}

void AsyncResourceLoader::ProcessOneJob()
{
	std::shared_ptr<AsyncLoadRequest> req;
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		while (!m_Stop && !m_PendingQueue.empty())
		{
			auto candidate = std::move(m_PendingQueue.front());
			m_PendingQueue.pop_front();
			if (candidate && candidate->state.load() != EAsyncLoadState::Cancelled)
			{
				req = std::move(candidate);
				req->state.store(EAsyncLoadState::ReadingDisk);
				m_ReadInProgress = true;
				break;
			}
		}

		if (!req)
		{
			m_ReadInProgress = false;
			m_DispatchScheduled = false;
			m_Cv.notify_all();
			return;
		}
	}

	bool succeeded = false;

	try
	{
		auto resolvedPath = req->filePath;

		if (!PlatformPath::IsVirtualUri(resolvedPath.wstring()) &&
			resolvedPath.is_relative())
		{
			resolvedPath = PlatformPath::ResolveProjectRelative(resolvedPath);
		}

		if (!PakMountManager::Get().ExistsOrOnDisk(resolvedPath))
		{
			req->errorMessage = "File not found or is directory";
		}
		else
		{
			succeeded = true;
		}
	}
	catch (const std::exception& error)
	{
		req->errorMessage = error.what();
	}

	bool dispatchNext = false;
	{
		std::lock_guard<std::mutex> lock(m_Mutex);

		if (req->state.load() != EAsyncLoadState::Cancelled)
		{
			if (succeeded)
			{
				m_ReadyQueue.push_back(req);
				req->state.store(EAsyncLoadState::ReadyToFinalize);
			}
			else
			{
				req->state.store(EAsyncLoadState::Failed);
			}
		}

		if (!m_Stop && !m_PendingQueue.empty())
		{
			dispatchNext = true;
		}
		else
		{
			m_ReadInProgress = false;
			m_DispatchScheduled = false;
		}
	}

	if (dispatchNext)
		JobSystem::Get().DispatchIO([this]() { ProcessOneJob(); });
	else
		m_Cv.notify_all();
}

void AsyncResourceLoader::StepMainThread(f64 budgetMs)
{
	if (std::this_thread::get_id() != m_OwnerThread)
		return;

	using Clock = std::chrono::steady_clock;
	const auto startTime = Clock::now();

	uint64 currentStep = 0;
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		currentStep = ++m_StepCounter;
	}

	while (true)
	{
		std::shared_ptr<AsyncLoadRequest> req;

		{
			std::lock_guard<std::mutex> lock(m_Mutex);

			if (m_ReadyQueue.empty())
				break;

			req = m_ReadyQueue.front();
			m_ReadyQueue.pop_front();
		}

		if (!req)
			continue;

		if (req->state.load() == EAsyncLoadState::Cancelled)
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			ReleasePreloadedBytes(*req);
			if (req->terminalStep == 0)
				req->terminalStep = currentStep;
			continue;
		}

		Handle resultHandle;

		if (ResourceManager::IsCreated())
		{
			auto& manager = ResourceManager::Get();

			if (manager.IsOwnerThread())
			{
				const Handle loaded = manager.LoadFile(req->filePath.wstring());

				if (manager.IsValid(loaded))
					resultHandle = loaded;
			}
		}

		{
			std::lock_guard<std::mutex> lock(m_Mutex);

			ReleasePreloadedBytes(*req);

			if (req->state.load() != EAsyncLoadState::Cancelled)
			{
				req->resultHandle = resultHandle;

				req->state.store(resultHandle.IsValid()
					? EAsyncLoadState::Completed
					: EAsyncLoadState::Failed);
			}

			if (req->terminalStep == 0)
				req->terminalStep = currentStep;
		}

		const auto elapsed = std::chrono::duration<f64, std::milli>(
			Clock::now() - startTime).count();

		if (elapsed >= budgetMs)
			break;
	}

	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		PruneCompletedRequestsLocked();
	}
}

void AsyncResourceLoader::PruneCompletedRequestsLocked()
{
	std::vector<std::pair<uint64, RequestId>> retainedTerminal;
	retainedTerminal.reserve(m_Requests.size());

	for (auto it = m_Requests.begin(); it != m_Requests.end(); )
	{
		auto& req = it->second;
		if (!req)
		{
			it = m_Requests.erase(it);
			continue;
		}

		const auto state = req->state.load();
		const bool isTerminal =
			state == EAsyncLoadState::Completed ||
			state == EAsyncLoadState::Failed ||
			state == EAsyncLoadState::Cancelled;

		if (!isTerminal)
		{
			++it;
			continue;
		}

		ReleasePreloadedBytes(*req);

		if (req->terminalStep == 0)
			req->terminalStep = m_StepCounter;

		if (m_StepCounter > req->terminalStep &&
			(m_StepCounter - req->terminalStep) >= kTerminalRetentionSteps)
		{
			it = m_Requests.erase(it);
			continue;
		}

		if (req->terminalStep < m_StepCounter)
			retainedTerminal.emplace_back(req->terminalStep, it->first);

		++it;
	}

	if (retainedTerminal.size() > kMaxRetainedTerminalRequests)
	{
		const size_t excessCount = retainedTerminal.size() - kMaxRetainedTerminalRequests;
		std::partial_sort(
			retainedTerminal.begin(),
			retainedTerminal.begin() + static_cast<std::ptrdiff_t>(excessCount),
			retainedTerminal.end(),
			[](const auto& lhs, const auto& rhs)
			{
				if (lhs.first != rhs.first)
					return lhs.first < rhs.first;
				return lhs.second < rhs.second;
			});

		for (size_t i = 0; i < excessCount; ++i)
			m_Requests.erase(retainedTerminal[i].second);
	}
}

EAsyncLoadState AsyncResourceLoader::GetState(RequestId id) const
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	auto it = m_Requests.find(id);
	if (it != m_Requests.end())
		return it->second->state.load();

	return EAsyncLoadState::Failed;
}

Handle AsyncResourceLoader::GetHandle(RequestId id) const
{
	std::lock_guard<std::mutex> lock(m_Mutex);

	const auto it = m_Requests.find(id);

	if (it == m_Requests.end())
		return {};

	if (it->second->state.load() != EAsyncLoadState::Completed)
		return {};

	return it->second->resultHandle;
}

bool AsyncResourceLoader::Cancel(RequestId id)
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	auto it = m_Requests.find(id);
	if (it == m_Requests.end())
		return false;

	auto& req = it->second;
	const auto current = req->state.load();
	if (current == EAsyncLoadState::Completed || current == EAsyncLoadState::Failed || current == EAsyncLoadState::Cancelled)
		return false;

	req->state.store(EAsyncLoadState::Cancelled);
	ReleasePreloadedBytes(*req);
	return true;
}

size_t AsyncResourceLoader::GetPendingCount() const
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	size_t count = 0;
	for (const auto& [id, req] : m_Requests)
	{
		const auto s = req->state.load();
		if (s == EAsyncLoadState::Pending || s == EAsyncLoadState::ReadingDisk || s == EAsyncLoadState::ReadyToFinalize)
			++count;
	}
	return count;
}

bool AsyncResourceLoader::CancelAllAndWaitIdle(std::chrono::milliseconds timeout)
{
	if (std::this_thread::get_id() != m_OwnerThread)
		return false;

	std::unique_lock<std::mutex> lock(m_Mutex);

	for (auto& [id, req] : m_Requests)
	{
		const auto state = req->state.load();

		if (state == EAsyncLoadState::Pending ||
			state == EAsyncLoadState::ReadingDisk ||
			state == EAsyncLoadState::ReadyToFinalize)
		{
			req->state.store(EAsyncLoadState::Cancelled);
		}
	}

	m_PendingQueue.clear();
	m_ReadyQueue.clear();

	return m_Cv.wait_for(lock, timeout, [this]()
		{
			return !m_ReadInProgress;
		});
}