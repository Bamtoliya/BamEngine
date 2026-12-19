#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "Types.h"
#include "RenderSceneSnapshot.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

BEGIN(Engine)

// 전용 Render Thread 관리자.
// DX12/Vulkan/SDLGPU 그래픽스 스레드 친화성(affinity)을 보장하며,
// DoubleBufferedRenderSnapshot과 결합해 Game Thread <-> Render Thread 1프레임 파이프라이닝을 구동한다.
// 비활성(Start 미호출) 상태 또는 Emscripten 환경에서는 호출 스레드에서 동기 폴백으로 실행된다.
class ENGINE_API RenderThread final
{
	NO_COPY(RenderThread)
public:
	using FrameTask = std::function<EResult(const RenderSceneSnapshot&)>;
	using CompletionCallback = std::function<void(const RenderSceneSnapshot*, EResult)>;

	RenderThread() = default;
	~RenderThread();

	// 전용 OS 스레드를 시작한다. 이미 실행 중이면 true를 반환한다.
	// Emscripten 환경에서는 스레드를 생성하지 않고 false를 반환한다(동기 폴백).
	bool Start();

	// 대기 중인 프레임 작업을 모두 드레인한 뒤 안전하게 스레드를 종료한다.
	void Shutdown();

	bool IsRunning() const noexcept;
	bool IsOnRenderThread() const noexcept;

	// 프레임 렌더링 작업을 제출하고 단조 증가 시퀀스 번호를 반환한다.
	// - snapshot이 nullptr이면 빈 RenderSceneSnapshot을 전달하여 안전하게 실행한다.
	// - task가 비어 있으면 EResult::Success로 완료 처리한다.
	// - onComplete는 예외 발생 여부와 무관하게 항상 호출된다(ReleaseFromRender 누락 방지).
	// - 스레드가 실행 중이 아니면 호출 스레드에서 즉시 동기 실행한다.
	uint64 EnqueueFrame(const RenderSceneSnapshot* snapshot, FrameTask task, CompletionCallback onComplete = {});

	// 지정한 시퀀스 번호(0이면 직전 제출된 프레임)의 완료까지 대기하고 결과를 반환한다.
	EResult WaitForFrame(uint64 sequenceId = 0u);

	// 큐에 남아 있거나 실행 중인 모든 프레임 작업이 끝날 때까지 대기한다.
	void Flush();

	EResult GetLastFrameResult() const noexcept;
	uint64 GetSubmittedFrameCount() const noexcept;
	uint64 GetCompletedFrameCount() const noexcept;
	uint64 GetPendingFrameCount() const noexcept;
	uint64 GetCaughtExceptionCount() const noexcept;
	std::thread::id GetThreadId() const noexcept;

private:
	struct QueuedFrame
	{
		uint64 SequenceId = 0u;
		const RenderSceneSnapshot* Snapshot = nullptr;
		FrameTask Task;
		CompletionCallback OnComplete;
	};

	void WorkerMain();
	EResult ExecuteQueuedFrame(QueuedFrame& item) noexcept;

	mutable std::mutex m_Mutex;
	std::condition_variable m_WorkCv;
	std::condition_variable m_DoneCv;
	std::deque<QueuedFrame> m_Queue;
	std::thread m_Thread;
	std::thread::id m_ThreadId{};
	bool m_Running = false;
	bool m_Stopping = false;
	bool m_ExecutingTask = false;
	uint64 m_SubmittedSequence = 0u;
	uint64 m_CompletedSequence = 0u;
	EResult m_LastResult = EResult::Success;
	std::atomic<uint64> m_CaughtExceptionCount{ 0u };
};

END
