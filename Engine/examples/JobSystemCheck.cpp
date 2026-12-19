#include "JobSystem.h"

#include <atomic>
#include <cstdio>
#include <future>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace Engine;

namespace
{
	int g_Failures = 0;

	void Expect(bool condition, const char* message)
	{
		if (condition)
			return;
		std::fprintf(stderr, "JobSystemCheck failed: %s\n", message);
		++g_Failures;
	}
}

int main()
{
	auto& jobs = JobSystem::Get();

	// 1. 명시적 초기화 및 워커 수 확인
	jobs.Initialize(4u, 2u);
	Expect(jobs.IsInitialized(), "JobSystem should be initialized");
	Expect(jobs.GetWorkerCount() == 4u, "Compute worker count should match requested count (4)");
	Expect(jobs.GetIoWorkerCount() == 2u, "I/O worker count should match requested count (2)");
	Expect(jobs.GetNativeTaskScheduler() != nullptr, "Native enki::TaskScheduler should be available");

	// 2. ParallelFor 대량 범위 처리 정확성 검증 (100,000 요소)
	{
		constexpr uint32 kCount = 100000u;
		std::vector<uint32> values(kCount, 0u);
		jobs.ParallelFor(kCount, 256u, [&values](uint32 begin, uint32 end, uint32)
		{
			for (uint32 i = begin; i < end; ++i)
				values[i] = i + 1u;
		});

		std::uint64_t sum = 0;
		for (uint32 v : values)
			sum += v;
		const std::uint64_t expected = (static_cast<std::uint64_t>(kCount) * (kCount + 1u)) / 2u;
		Expect(sum == expected, "ParallelFor range sum mismatch");
	}

	// 3. 중첩 ParallelFor 데드락 없음 검증
	{
		constexpr uint32 kOuter = 16u;
		constexpr uint32 kInner = 64u;
		std::atomic<uint32> total{ 0u };
		jobs.ParallelFor(kOuter, 1u, [&](uint32 outerBegin, uint32 outerEnd, uint32)
		{
			for (uint32 o = outerBegin; o < outerEnd; ++o)
			{
				jobs.ParallelFor(kInner, 8u, [&](uint32 innerBegin, uint32 innerEnd, uint32)
				{
					total.fetch_add(innerEnd - innerBegin, std::memory_order_relaxed);
				});
			}
		});
		Expect(total.load(std::memory_order_relaxed) == kOuter * kInner, "Nested ParallelFor count mismatch");
	}

	// 4. 비동기 Dispatch + DispatchAsync 반환값 & 예외 전파
	{
		std::atomic<int> counter{ 0 };
		for (int i = 0; i < 64; ++i)
		{
			jobs.Dispatch([&counter]() { counter.fetch_add(1, std::memory_order_relaxed); });
		}
		jobs.WaitAllCompute();
		Expect(counter.load(std::memory_order_relaxed) == 64, "Dispatch fire-and-forget count mismatch");

		auto f1 = jobs.DispatchAsync([]() -> int { return 42; });
		Expect(f1.get() == 42, "DispatchAsync return value mismatch");

		auto fErr = jobs.DispatchAsync([]() -> int { throw std::runtime_error("boom"); });
		bool caught = false;
		try
		{
			(void)fErr.get();
		}
		catch (const std::runtime_error& e)
		{
			caught = (std::string(e.what()) == "boom");
		}
		Expect(caught, "DispatchAsync exception propagation failed");
	}

	// 5. 전용 I/O 레인(DispatchIO / DispatchIOAsync) + 외부 스레드에서 ParallelFor 호출 안전성
	{
		std::atomic<int> ioCount{ 0 };
		for (int i = 0; i < 32; ++i)
		{
			jobs.DispatchIO([&ioCount]() { ioCount.fetch_add(1, std::memory_order_relaxed); });
		}

		// I/O 스레드(비-enkiTS 외부 스레드)에서 ParallelFor를 호출해도 안전하게 동작해야 한다.
		auto ioFuture = jobs.DispatchIOAsync([&jobs]() -> std::uint64_t
		{
			std::atomic<std::uint64_t> acc{ 0 };
			jobs.ParallelFor(1024u, 64u, [&acc](uint32 begin, uint32 end, uint32)
			{
				acc.fetch_add(end - begin, std::memory_order_relaxed);
			});
			return acc.load(std::memory_order_relaxed);
		});

		Expect(ioFuture.get() == 1024u, "ParallelFor from I/O external thread failed");
		jobs.WaitAllIO();
		Expect(ioCount.load(std::memory_order_relaxed) == 32, "DispatchIO count mismatch");
	}

	// 6. Shutdown 후 재초기화(지연 자동 초기화 포함) 안전성 검증
	jobs.Shutdown();
	Expect(!jobs.IsInitialized(), "JobSystem should report uninitialized after Shutdown");

	std::atomic<uint32> lazySum{ 0u };
	jobs.ParallelFor(200u, 16u, [&lazySum](uint32 idx)
	{
		lazySum.fetch_add(idx, std::memory_order_relaxed);
	});
	Expect(jobs.IsInitialized(), "JobSystem should auto-initialize on demand");
	Expect(lazySum.load(std::memory_order_relaxed) == (200u * 199u) / 2u, "Post-shutdown re-init ParallelFor mismatch");

	jobs.Shutdown();

	if (g_Failures > 0)
	{
		std::fprintf(stderr, "JobSystemCheck finished with %d failure(s).\n", g_Failures);
		return 1;
	}

	std::printf("JobSystemCheck passed.\n");
	return 0;
}
