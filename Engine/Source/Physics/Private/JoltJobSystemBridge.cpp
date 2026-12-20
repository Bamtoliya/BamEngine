#include "JoltJobSystemBridge.h"
#include "JobSystem.h"

#include <algorithm>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace Engine
{
	namespace
	{
#if defined(_WIN32)
		bool IsWindowsProcessShutdownInProgress()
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
	}

	JoltJobSystemBridge::JoltJobSystemBridge(JPH::uint inMaxJobs, JPH::uint inMaxBarriers)
	{
		Init(inMaxJobs, inMaxBarriers);
	}

	JoltJobSystemBridge::~JoltJobSystemBridge()
	{
		m_ShuttingDown.store(true, std::memory_order_release);
#if defined(_WIN32)
		if (IsWindowsProcessShutdownInProgress())
			return;
#endif
		WaitForInFlightJobs();
	}

	void JoltJobSystemBridge::Init(JPH::uint inMaxJobs, JPH::uint inMaxBarriers)
	{
		if (m_Initialized)
			return;

		JobSystemWithBarrier::Init(inMaxBarriers);
		m_Jobs.Init(inMaxJobs, inMaxJobs);
		m_Initialized = true;
	}

	void JoltJobSystemBridge::WaitForInFlightJobs() const
	{
		while (m_InFlightJobs.load(std::memory_order_acquire) > 0u)
		{
			std::this_thread::yield();
		}
	}

	int JoltJobSystemBridge::GetMaxConcurrency() const
	{
		auto& jobSystem = Engine::JobSystem::Get();
		if (!jobSystem.IsInitialized())
			jobSystem.Initialize();

		if (jobSystem.GetNativeTaskScheduler() == nullptr)
			return 1;

		// 메인 스레드(배리어 대기 중 협력 실행) + enkiTS 컴퓨트 워커 수
		return static_cast<int>(jobSystem.GetWorkerCount()) + 1;
	}

	JPH::JobHandle JoltJobSystemBridge::CreateJob(const char* inName, JPH::ColorArg inColor, const JobFunction& inJobFunction, JPH::uint32 inNumDependencies)
	{
		JPH::uint32 index = JPH::FixedSizeFreeList<Job>::cInvalidObjectIndex;
		for (;;)
		{
			index = m_Jobs.ConstructObject(inName, inColor, this, inJobFunction, inNumDependencies);
			if (index != JPH::FixedSizeFreeList<Job>::cInvalidObjectIndex)
				break;
			std::this_thread::yield();
		}

		Job* job = &m_Jobs.Get(index);
		JobHandle handle(job);
		if (inNumDependencies == 0u)
			QueueJob(job);
		return handle;
	}

#if JPH_VERSION_MAJOR > 5 || (JPH_VERSION_MAJOR == 5 && JPH_VERSION_MINOR >= 7)
	void JoltJobSystemBridge::CreateJobs(const char* inName, JPH::ColorArg inColor, const JobFunction& inJobFunction, JobHandle* outJobs, JPH::uint32 inNumJobs, JPH::uint32 inNumDependencies)
	{
		if (!outJobs || inNumJobs == 0u)
			return;

		for (JPH::uint32 i = 0u; i < inNumJobs; ++i)
			outJobs[i] = CreateJob(inName, inColor, inJobFunction, inNumDependencies);
	}
#endif

	void JoltJobSystemBridge::WaitForJobs(Barrier* inBarrier)
	{
		JobSystemWithBarrier::WaitForJobs(inBarrier);
		// Jolt JobSystem.h 계약: Barrier가 Jolt 잡 완료를 대기한 뒤에도
		// 엔진 잡 시스템(enkiTS)에 큐잉된 래퍼 태스크가 inJob->Execute()/Release()를 마칠 때까지 대기해야 한다.
		WaitForInFlightJobs();
	}

	void JoltJobSystemBridge::QueueJob(Job* inJob)
	{
		if (!inJob)
			return;
		ScheduleJobInternal(inJob);
	}

	void JoltJobSystemBridge::QueueJobs(Job** inJobs, JPH::uint inNumJobs)
	{
		if (!inJobs || inNumJobs == 0u)
			return;
		for (JPH::uint i = 0u; i < inNumJobs; ++i)
		{
			if (inJobs[i])
				ScheduleJobInternal(inJobs[i]);
		}
	}

	void JoltJobSystemBridge::FreeJob(Job* inJob)
	{
		m_Jobs.DestructObject(inJob);
	}

	void JoltJobSystemBridge::ScheduleJobInternal(Job* inJob)
	{
		auto& jobSystem = Engine::JobSystem::Get();
		if (m_ShuttingDown.load(std::memory_order_acquire) || !jobSystem.IsInitialized() ||
			jobSystem.GetWorkerCount() == 0u || jobSystem.GetNativeTaskScheduler() == nullptr)
		{
			inJob->AddRef();
			inJob->Execute();
			inJob->Release();
			return;
		}

		inJob->AddRef();
		m_InFlightJobs.fetch_add(1u, std::memory_order_acq_rel);
		jobSystem.Dispatch([this, inJob]()
		{
			inJob->Execute();
			inJob->Release();
			m_InFlightJobs.fetch_sub(1u, std::memory_order_acq_rel);
		});
	}
}
