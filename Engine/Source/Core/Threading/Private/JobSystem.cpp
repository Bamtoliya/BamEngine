#include "JobSystem.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

#if !defined(__EMSCRIPTEN__)
#if __has_include(<enkiTS/TaskScheduler.h>)
#include <enkiTS/TaskScheduler.h>
#elif __has_include(<TaskScheduler.h>)
#include <TaskScheduler.h>
#else
#error "enkiTS TaskScheduler.h not found"
#endif
#endif

BEGIN(Engine)

namespace
{
	std::mutex& GetLifecycleMutex()
	{
		static std::mutex mutex;
		return mutex;
	}

#if defined(_WIN32)
	bool IsWindowsDllProcessShutdown()
	{
		using RtlDllShutdownInProgressFn = unsigned char(__stdcall*)();
		static const auto fn = []() -> RtlDllShutdownInProgressFn
		{
			HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
			return ntdll ? reinterpret_cast<RtlDllShutdownInProgressFn>(::GetProcAddress(ntdll, "RtlDllShutdownInProgress")) : nullptr;
		}();
		return fn != nullptr && fn() != 0;
	}
#endif

#if !defined(__EMSCRIPTEN__)
	struct ScopedExternalEnkiThread
	{
		enki::TaskScheduler* Scheduler = nullptr;
		bool Registered = false;

		explicit ScopedExternalEnkiThread(enki::TaskScheduler* scheduler)
			: Scheduler(scheduler)
		{
			if (!Scheduler)
				return;
			if (Scheduler->GetThreadNum() == enki::NO_THREAD_NUM)
				Registered = Scheduler->RegisterExternalTaskThread();
		}

		~ScopedExternalEnkiThread()
		{
			if (Scheduler && Registered)
				Scheduler->DeRegisterExternalTaskThread();
		}

		bool CanSubmit() const
		{
			return Scheduler && (Scheduler->GetThreadNum() != enki::NO_THREAD_NUM);
		}
	};

	struct AsyncComputeTask final : public enki::ITaskSet
	{
		struct CompletionAction final : public enki::ICompletable
		{
			enki::Dependency Dep;
			std::atomic<bool> SafeToDelete{ false };

			void OnDependenciesComplete(enki::TaskScheduler* pTaskScheduler_, uint32_t threadNum_) override
			{
				enki::ICompletable::OnDependenciesComplete(pTaskScheduler_, threadNum_);
				// enkiTS는 OnDependenciesComplete 호출 이후 이 태스크와 부모 태스크에 더 이상 접근하지 않는다.
				SafeToDelete.store(true, std::memory_order_release);
			}
		};

		std::function<void()> Work;
		CompletionAction Cleanup;

		explicit AsyncComputeTask(std::function<void()> work)
			: enki::ITaskSet(1u), Work(std::move(work))
		{
			Cleanup.SetDependency(Cleanup.Dep, this);
		}

		void ExecuteRange(enki::TaskSetPartition, uint32_t) override
		{
			if (Work)
				Work();
		}

		bool IsSafeToReap() const
		{
			return Cleanup.SafeToDelete.load(std::memory_order_acquire) &&
				Cleanup.GetIsComplete() && GetIsComplete();
		}
	};
#endif
}

struct JobSystem::Impl
{
	bool Initialized = false;
	uint32 ComputeWorkerCount = 0u;
	uint32 IoWorkerCount = 0u;

#if !defined(__EMSCRIPTEN__)
	enki::TaskScheduler Scheduler;
	std::mutex ComputeTasksMutex;
	std::vector<std::shared_ptr<AsyncComputeTask>> ActiveComputeTasks;

	std::mutex IoMutex;
	std::condition_variable IoQueueCv;
	std::condition_variable IoIdleCv;
	std::deque<std::function<void()>> IoQueue;
	std::vector<std::thread> IoWorkers;
	uint32 ActiveIoTasks = 0u;
	bool IoStopping = false;

	void StartIoWorkers(uint32 count)
	{
		IoStopping = false;
		IoWorkers.reserve(count);
		for (uint32 i = 0; i < count; ++i)
		{
			IoWorkers.emplace_back([this]()
			{
				for (;;)
				{
					std::function<void()> job;
					{
						std::unique_lock<std::mutex> lock(IoMutex);
						IoQueueCv.wait(lock, [this]() { return IoStopping || !IoQueue.empty(); });
						if (IoStopping && IoQueue.empty())
							return;
						job = std::move(IoQueue.front());
						IoQueue.pop_front();
						++ActiveIoTasks;
					}

					if (job)
						job();

					{
						std::lock_guard<std::mutex> lock(IoMutex);
						--ActiveIoTasks;
						if (ActiveIoTasks == 0u && IoQueue.empty())
							IoIdleCv.notify_all();
					}
				}
			});
		}
	}

	void ReapCompletedComputeTasksLocked()
	{
		ActiveComputeTasks.erase(
			std::remove_if(ActiveComputeTasks.begin(), ActiveComputeTasks.end(),
				[](const std::shared_ptr<AsyncComputeTask>& task)
				{
					return !task || task->IsSafeToReap();
				}),
			ActiveComputeTasks.end());
	}
#endif
};

JobSystem& JobSystem::Get()
{
	static JobSystem instance;
	return instance;
}

JobSystem::~JobSystem()
{
#if defined(_WIN32)
	// Windows DLL_PROCESS_DETACH(Loader Lock 보유) 중 워커 스레드 join/WaitforAllAndShutdown 호출은
	// OS 로더 락 데드락을 유발한다. 정상 종료는 Runtime::Shutdown() 또는 명시적 JobSystem::Shutdown()이 수행한다.
	if (IsWindowsDllProcessShutdown())
		return;
#endif
	Shutdown();
}

void JobSystem::Initialize(uint32 computeWorkerCount, uint32 ioWorkerCount)
{
	std::lock_guard<std::mutex> lock(GetLifecycleMutex());
	if (m_Impl && m_Impl->Initialized)
		return;

	if (!m_Impl)
		m_Impl = new Impl();

#if defined(__EMSCRIPTEN__)
	(void)computeWorkerCount;
	(void)ioWorkerCount;
	m_Impl->ComputeWorkerCount = 0u;
	m_Impl->IoWorkerCount = 0u;
	m_Impl->Initialized = true;
#else
	const uint32 hwThreads = (std::max)(1u, static_cast<uint32>(std::thread::hardware_concurrency()));
	const uint32 resolvedCompute = (computeWorkerCount > 0u)
		? computeWorkerCount
		: (std::max)(1u, hwThreads > 1u ? (hwThreads - 1u) : 1u);
	const uint32 resolvedIo = (ioWorkerCount > 0u)
		? (std::min)(ioWorkerCount, 8u)
		: std::clamp(hwThreads / 2u, 2u, 4u);

	enki::TaskSchedulerConfig config{};
	// enkiTS numTaskThreadsToCreate는 메인 스레드를 제외한 생성 워커 수다.
	config.numTaskThreadsToCreate = resolvedCompute;
	config.numExternalTaskThreads = 16u;
	m_Impl->Scheduler.Initialize(config);

	m_Impl->ComputeWorkerCount = resolvedCompute;
	m_Impl->IoWorkerCount = resolvedIo;
	m_Impl->StartIoWorkers(resolvedIo);
	m_Impl->Initialized = true;
#endif
}

void JobSystem::Shutdown()
{
	Impl* implToDelete = nullptr;
	{
		std::lock_guard<std::mutex> lock(GetLifecycleMutex());
		if (!m_Impl)
			return;
		implToDelete = m_Impl;
		m_Impl = nullptr;
	}

#if !defined(__EMSCRIPTEN__)
	if (implToDelete->Initialized)
	{
		// 1. I/O 레인 드레인 및 워커 종료
		{
			std::lock_guard<std::mutex> ioLock(implToDelete->IoMutex);
			implToDelete->IoStopping = true;
		}
		implToDelete->IoQueueCv.notify_all();
		for (auto& worker : implToDelete->IoWorkers)
		{
			if (worker.joinable())
				worker.join();
		}
		implToDelete->IoWorkers.clear();

		// 2. enkiTS Compute 태스크 완료 대기 및 스케줄러 종료
		{
			std::vector<std::shared_ptr<AsyncComputeTask>> pendingTasks;
			{
				std::lock_guard<std::mutex> taskLock(implToDelete->ComputeTasksMutex);
				pendingTasks.swap(implToDelete->ActiveComputeTasks);
			}
			{
				ScopedExternalEnkiThread guard(&implToDelete->Scheduler);
				for (auto& task : pendingTasks)
				{
					if (task && !task->IsSafeToReap() && guard.CanSubmit())
						implToDelete->Scheduler.WaitforTask(&task->Cleanup);
				}
			}
			implToDelete->Scheduler.WaitforAllAndShutdown();
			pendingTasks.clear();
		}
	}
#endif
	delete implToDelete;
}

void JobSystem::EnsureInitialized()
{
	if (m_Impl && m_Impl->Initialized)
		return;
	Initialize(0u, 0u);
}

bool JobSystem::IsInitialized() const
{
	std::lock_guard<std::mutex> lock(GetLifecycleMutex());
	return m_Impl != nullptr && m_Impl->Initialized;
}

uint32 JobSystem::GetWorkerCount() const
{
	std::lock_guard<std::mutex> lock(GetLifecycleMutex());
	return (m_Impl && m_Impl->Initialized) ? m_Impl->ComputeWorkerCount : 0u;
}

uint32 JobSystem::GetIoWorkerCount() const
{
	std::lock_guard<std::mutex> lock(GetLifecycleMutex());
	return (m_Impl && m_Impl->Initialized) ? m_Impl->IoWorkerCount : 0u;
}

uint32 JobSystem::GetCurrentThreadIndex() const
{
#if defined(__EMSCRIPTEN__)
	return 0u;
#else
	if (!m_Impl || !m_Impl->Initialized)
		return 0u;
	const uint32_t threadNum = m_Impl->Scheduler.GetThreadNum();
	return (threadNum == enki::NO_THREAD_NUM) ? 0u : static_cast<uint32>(threadNum);
#endif
}

void JobSystem::ParallelForRange(uint32 count, uint32 minRange, RangeCallback callback, void* userData)
{
	if (count == 0u || !callback)
		return;

	const uint32 clampedMinRange = (std::max)(1u, minRange);
	if (count <= clampedMinRange)
	{
		callback(0u, count, GetCurrentThreadIndex(), userData);
		return;
	}

	EnsureInitialized();

#if defined(__EMSCRIPTEN__)
	callback(0u, count, 0u, userData);
#else
	Impl* impl = m_Impl;
	if (!impl || !impl->Initialized || impl->ComputeWorkerCount == 0u)
	{
		callback(0u, count, 0u, userData);
		return;
	}

	ScopedExternalEnkiThread guard(&impl->Scheduler);
	if (!guard.CanSubmit())
	{
		callback(0u, count, 0u, userData);
		return;
	}

	enki::TaskSet task(count,
		[callback, userData](enki::TaskSetPartition range, uint32_t threadNum)
		{
			callback(static_cast<uint32>(range.start), static_cast<uint32>(range.end),
				static_cast<uint32>(threadNum), userData);
		});
	task.m_MinRange = clampedMinRange;

	impl->Scheduler.AddTaskSetToPipe(&task);
	impl->Scheduler.WaitforTask(&task);
#endif
}

void JobSystem::Dispatch(std::function<void()> task)
{
	if (!task)
		return;

	EnsureInitialized();

#if defined(__EMSCRIPTEN__)
	task();
#else
	Impl* impl = m_Impl;
	if (!impl || !impl->Initialized)
	{
		task();
		return;
	}

	ScopedExternalEnkiThread guard(&impl->Scheduler);
	if (!guard.CanSubmit())
	{
		task();
		return;
	}

	auto computeTask = std::make_shared<AsyncComputeTask>(std::move(task));
	AsyncComputeTask* rawPtr = computeTask.get();
	{
		std::lock_guard<std::mutex> lock(impl->ComputeTasksMutex);
		impl->ReapCompletedComputeTasksLocked();
		impl->ActiveComputeTasks.push_back(std::move(computeTask));
		impl->Scheduler.AddTaskSetToPipe(rawPtr);
	}
#endif
}

void JobSystem::DispatchIO(std::function<void()> task)
{
	if (!task)
		return;

	EnsureInitialized();

#if defined(__EMSCRIPTEN__)
	task();
#else
	Impl* impl = m_Impl;
	if (!impl || !impl->Initialized || impl->IoWorkers.empty())
	{
		task();
		return;
	}

	{
		std::unique_lock<std::mutex> lock(impl->IoMutex);
		if (impl->IoStopping)
		{
			lock.unlock();
			task();
			return;
		}
		impl->IoQueue.push_back(std::move(task));
	}
	impl->IoQueueCv.notify_one();
#endif
}

void JobSystem::WaitAllCompute()
{
#if !defined(__EMSCRIPTEN__)
	Impl* impl = m_Impl;
	if (!impl || !impl->Initialized)
		return;

	ScopedExternalEnkiThread guard(&impl->Scheduler);
	for (;;)
	{
		std::shared_ptr<AsyncComputeTask> pending;
		{
			std::lock_guard<std::mutex> lock(impl->ComputeTasksMutex);
			impl->ReapCompletedComputeTasksLocked();
			for (auto& task : impl->ActiveComputeTasks)
			{
				if (task && !task->IsSafeToReap())
				{
					pending = task;
					break;
				}
			}
			if (!pending)
				return;
		}

		if (guard.CanSubmit())
			impl->Scheduler.WaitforTask(&pending->Cleanup);
		else
			std::this_thread::yield();
	}
#endif
}

void JobSystem::WaitAllIO()
{
#if !defined(__EMSCRIPTEN__)
	Impl* impl = m_Impl;
	if (!impl || !impl->Initialized)
		return;

	std::unique_lock<std::mutex> lock(impl->IoMutex);
	impl->IoIdleCv.wait(lock, [impl]()
	{
		return impl->IoQueue.empty() && impl->ActiveIoTasks == 0u;
	});
#endif
}

void JobSystem::WaitAll()
{
	WaitAllCompute();
	WaitAllIO();
}

void* JobSystem::GetNativeTaskScheduler() const
{
#if defined(__EMSCRIPTEN__)
	return nullptr;
#else
	return (m_Impl && m_Impl->Initialized) ? static_cast<void*>(&m_Impl->Scheduler) : nullptr;
#endif
}

END
