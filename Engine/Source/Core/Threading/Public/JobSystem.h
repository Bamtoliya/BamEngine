#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "Types.h"

#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <type_traits>
#include <utility>

BEGIN(Engine)

// 엔진 공용 Work-Stealing Job System (enkiTS 기반 compute 워커 풀 + 블로킹 파일 I/O 전용 레인 분리).
// Core 모듈 소속으로 외부 엔진 모듈 의존성(Fan-Out)을 갖지 않는다.
class ENGINE_API JobSystem final
{
public:
	using RangeCallback = void(*)(uint32 begin, uint32 end, uint32 threadIndex, void* userData);

	static JobSystem& Get();

	// computeWorkerCount == 0 이면 max(1, hardware_concurrency - 1), ioWorkerCount == 0 이면 2를 사용한다.
	void Initialize(uint32 computeWorkerCount = 0u, uint32 ioWorkerCount = 0u);
	void Shutdown();

	bool IsInitialized() const;
	uint32 GetWorkerCount() const;
	uint32 GetIoWorkerCount() const;
	uint32 GetCurrentThreadIndex() const;

	// Zero-allocation 병렬 범위 실행(메인 스레드 + 워커 스레드 협력).
	void ParallelForRange(uint32 count, uint32 minRange, RangeCallback callback, void* userData);

	template<typename Fn>
	void ParallelFor(uint32 count, uint32 minRange, Fn&& fn)
	{
		if (count == 0u)
			return;
		using FuncT = std::remove_reference_t<Fn>;
		struct Context { FuncT* Func; };
		Context ctx{ &fn };
		ParallelForRange(count, minRange,
			[](uint32 begin, uint32 end, uint32 threadIndex, void* raw)
			{
				auto* c = static_cast<Context*>(raw);
				if constexpr (std::is_invocable_v<FuncT&, uint32, uint32, uint32>)
					(*c->Func)(begin, end, threadIndex);
				else if constexpr (std::is_invocable_v<FuncT&, uint32, uint32>)
					(*c->Func)(begin, end);
				else
				{
					for (uint32 i = begin; i < end; ++i)
						(*c->Func)(i);
				}
			}, &ctx);
	}

	// 비동기 Compute 태스크 제출 (enkiTS 워커 풀)
	void Dispatch(std::function<void()> task);

	template<typename Fn>
	auto DispatchAsync(Fn&& fn) -> std::future<std::invoke_result_t<std::decay_t<Fn>>>
	{
		using ResultT = std::invoke_result_t<std::decay_t<Fn>>;
		auto pkg = std::make_shared<std::packaged_task<ResultT()>>(std::forward<Fn>(fn));
		std::future<ResultT> future = pkg->get_future();
		Dispatch([task = std::move(pkg)]() mutable { (*task)(); });
		return future;
	}

	// 비동기 블로킹 I/O 태스크 제출 (전용 저우선순위 I/O 레인 — compute 워커 점유 방지)
	void DispatchIO(std::function<void()> task);

	template<typename Fn>
	auto DispatchIOAsync(Fn&& fn) -> std::future<std::invoke_result_t<std::decay_t<Fn>>>
	{
		using ResultT = std::invoke_result_t<std::decay_t<Fn>>;
		auto pkg = std::make_shared<std::packaged_task<ResultT()>>(std::forward<Fn>(fn));
		std::future<ResultT> future = pkg->get_future();
		DispatchIO([task = std::move(pkg)]() mutable { (*task)(); });
		return future;
	}

	void WaitAllCompute();
	void WaitAllIO();
	void WaitAll();

	// 내부 통합(예: Jolt Physics JobSystem 브릿지) 전용 enki::TaskScheduler* 접근자
	void* GetNativeTaskScheduler() const;

private:
	JobSystem() = default;
	~JobSystem();
	JobSystem(const JobSystem&) = delete;
	JobSystem& operator=(const JobSystem&) = delete;

	void EnsureInitialized();

	struct Impl;
	Impl* m_Impl = nullptr;
};

END
