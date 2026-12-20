#pragma once

#include <Jolt/Jolt.h>
#include <Jolt/Core/FixedSizeFreeList.h>
#include <Jolt/Core/JobSystemWithBarrier.h>

#include <atomic>
#include <cstdint>

namespace Engine
{
	// Jolt Physics JobSystemWithBarrier 브릿지.
	// Engine::JobSystem (enkiTS 워크 스틸링 워커 풀)에 Jolt 물리 작업을 위임한다.
	class JoltJobSystemBridge final : public JPH::JobSystemWithBarrier
	{
	public:
		explicit JoltJobSystemBridge(JPH::uint inMaxJobs = 2048u, JPH::uint inMaxBarriers = 8u);
		~JoltJobSystemBridge() override;

		void Init(JPH::uint inMaxJobs, JPH::uint inMaxBarriers);
		void WaitForInFlightJobs() const;

		// JPH::JobSystem 인터페이스
		int GetMaxConcurrency() const override;
		JobHandle CreateJob(const char* inName, JPH::ColorArg inColor, const JobFunction& inJobFunction, JPH::uint32 inNumDependencies = 0u) override;
#if JPH_VERSION_MAJOR > 5 || (JPH_VERSION_MAJOR == 5 && JPH_VERSION_MINOR >= 7)
		void CreateJobs(const char* inName, JPH::ColorArg inColor, const JobFunction& inJobFunction, JobHandle* outJobs, JPH::uint32 inNumJobs, JPH::uint32 inNumDependencies = 0u) override;
#endif
		void WaitForJobs(Barrier* inBarrier) override;

	protected:
		void QueueJob(Job* inJob) override;
		void QueueJobs(Job** inJobs, JPH::uint inNumJobs) override;
		void FreeJob(Job* inJob) override;

	private:
		void ScheduleJobInternal(Job* inJob);

		JPH::FixedSizeFreeList<Job> m_Jobs;
		std::atomic<uint32_t> m_InFlightJobs{ 0u };
		std::atomic<bool> m_ShuttingDown{ false };
		bool m_Initialized = false;
	};
}
