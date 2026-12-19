#include "RenderThread.h"
#include "Logger.h"

#if defined(_WIN32) && !defined(__EMSCRIPTEN__)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

BEGIN(Engine)

namespace
{
#if defined(_WIN32) && !defined(__EMSCRIPTEN__)
	bool IsRenderThreadWindowsDllShutdown()
	{
		using RtlDllShutdownInProgressFn = unsigned char(__stdcall*)();
		static const auto fn = []() -> RtlDllShutdownInProgressFn
		{
			HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
			return ntdll
				? reinterpret_cast<RtlDllShutdownInProgressFn>(::GetProcAddress(ntdll, "RtlDllShutdownInProgress"))
				: nullptr;
		}();
		return fn != nullptr && fn() != 0;
	}

	void SetCurrentRenderThreadName(const wchar_t* name)
	{
		using SetThreadDescriptionFn = HRESULT(WINAPI*)(HANDLE, PCWSTR);
		static const auto fn = []() -> SetThreadDescriptionFn
		{
			HMODULE kernel32 = ::GetModuleHandleW(L"kernel32.dll");
			return kernel32
				? reinterpret_cast<SetThreadDescriptionFn>(::GetProcAddress(kernel32, "SetThreadDescription"))
				: nullptr;
		}();
		if (fn && name)
			(void)fn(::GetCurrentThread(), name);
	}
#endif
}

RenderThread::~RenderThread()
{
#if defined(_WIN32) && !defined(__EMSCRIPTEN__)
	// Windows DLL_PROCESS_DETACH(Loader Lock 보유) 중 std::thread::join()은 데드락을 유발한다.
	// 정상 종료는 Renderer::Free() / Runtime::Free()의 명시적 Shutdown()이 수행한다.
	if (IsRenderThreadWindowsDllShutdown())
	{
		if (m_Thread.joinable())
			m_Thread.detach();
		return;
	}
#endif
	Shutdown();
}

bool RenderThread::Start()
{
#if defined(__EMSCRIPTEN__)
	return false;
#else
	std::unique_lock<std::mutex> lock(m_Mutex);
	if (m_Running)
		return true;

	// 이전 스레드 객체가 남아 있으면 정리한다.
	if (m_Thread.joinable())
	{
		lock.unlock();
		m_Thread.join();
		lock.lock();
	}

	m_Stopping = false;
	m_ExecutingTask = false;
	m_Running = true;
	m_ThreadId = {};
	m_Thread = std::thread([this]() { WorkerMain(); });
	m_ThreadId = m_Thread.get_id();
	return true;
#endif
}

void RenderThread::Shutdown()
{
	if (IsOnRenderThread())
		return;

	std::thread threadToJoin;
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		if (!m_Running && !m_Thread.joinable())
			return;

		m_Stopping = true;
		threadToJoin = std::move(m_Thread);
	}
	m_WorkCv.notify_all();

	if (threadToJoin.joinable())
		threadToJoin.join();

	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		m_Running = false;
		m_Stopping = false;
		m_ExecutingTask = false;
		m_ThreadId = {};
	}
	m_DoneCv.notify_all();
}

bool RenderThread::IsRunning() const noexcept
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	return m_Running;
}

bool RenderThread::IsOnRenderThread() const noexcept
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	return m_Running && (std::this_thread::get_id() == m_ThreadId);
}

uint64 RenderThread::EnqueueFrame(const RenderSceneSnapshot* snapshot, FrameTask task, CompletionCallback onComplete)
{
	QueuedFrame item{};
	uint64 seq = 0u;
	bool runInline = false;

	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		seq = ++m_SubmittedSequence;
		item.SequenceId = seq;
		item.Snapshot = snapshot;
		item.Task = std::move(task);
		item.OnComplete = std::move(onComplete);

		if (m_Running && !m_Stopping)
		{
			m_Queue.push_back(std::move(item));
		}
		else
		{
			runInline = true;
			m_ExecutingTask = true;
		}
	}

	if (!runInline)
	{
		m_WorkCv.notify_one();
		return seq;
	}

	const EResult result = ExecuteQueuedFrame(item);
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		m_LastResult = result;
		if (seq > m_CompletedSequence)
			m_CompletedSequence = seq;
		m_ExecutingTask = false;
	}
	m_DoneCv.notify_all();
	return seq;
}

EResult RenderThread::WaitForFrame(uint64 sequenceId)
{
	if (IsOnRenderThread())
		return GetLastFrameResult();

	std::unique_lock<std::mutex> lock(m_Mutex);
	const uint64 target = (sequenceId == 0u) ? m_SubmittedSequence : sequenceId;
	if (target == 0u)
		return m_LastResult;

	m_DoneCv.wait(lock, [this, target]()
	{
		return m_CompletedSequence >= target || (!m_Running && !m_ExecutingTask && m_Queue.empty());
	});
	return m_LastResult;
}

void RenderThread::Flush()
{
	if (IsOnRenderThread())
		return;

	std::unique_lock<std::mutex> lock(m_Mutex);
	m_DoneCv.wait(lock, [this]()
	{
		return m_Queue.empty() && !m_ExecutingTask;
	});
}

EResult RenderThread::GetLastFrameResult() const noexcept
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	return m_LastResult;
}

uint64 RenderThread::GetSubmittedFrameCount() const noexcept
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	return m_SubmittedSequence;
}

uint64 RenderThread::GetCompletedFrameCount() const noexcept
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	return m_CompletedSequence;
}

uint64 RenderThread::GetPendingFrameCount() const noexcept
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	return static_cast<uint64>(m_Queue.size()) + (m_ExecutingTask ? 1u : 0u);
}

uint64 RenderThread::GetCaughtExceptionCount() const noexcept
{
	return m_CaughtExceptionCount.load(std::memory_order_acquire);
}

std::thread::id RenderThread::GetThreadId() const noexcept
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	return m_ThreadId;
}

void RenderThread::WorkerMain()
{
#if defined(_WIN32) && !defined(__EMSCRIPTEN__)
	SetCurrentRenderThreadName(L"BamEngine RenderThread");
#endif

	for (;;)
	{
		QueuedFrame item{};
		{
			std::unique_lock<std::mutex> lock(m_Mutex);
			m_WorkCv.wait(lock, [this]() { return m_Stopping || !m_Queue.empty(); });
			if (m_Stopping && m_Queue.empty())
				return;

			item = std::move(m_Queue.front());
			m_Queue.pop_front();
			m_ExecutingTask = true;
		}

		const EResult result = ExecuteQueuedFrame(item);

		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_LastResult = result;
			if (item.SequenceId > m_CompletedSequence)
				m_CompletedSequence = item.SequenceId;
			m_ExecutingTask = false;
		}
		m_DoneCv.notify_all();
	}
}

EResult RenderThread::ExecuteQueuedFrame(QueuedFrame& item) noexcept
{
	EResult result = EResult::Success;
	if (item.Task)
	{
		try
		{
			if (item.Snapshot)
			{
				result = item.Task(*item.Snapshot);
			}
			else
			{
				static const RenderSceneSnapshot kEmptySnapshot{};
				result = item.Task(kEmptySnapshot);
			}
		}
		catch (const std::exception& e)
		{
			m_CaughtExceptionCount.fetch_add(1u, std::memory_order_release);
			BAM_LOG(Error, "Engine", "RenderThread", "Unhandled exception in render frame {}: {}",
				item.SequenceId, e.what());
			result = EResult::Fail;
		}
		catch (...)
		{
			m_CaughtExceptionCount.fetch_add(1u, std::memory_order_release);
			BAM_LOG(Error, "Engine", "RenderThread", "Unknown exception in render frame {}", item.SequenceId);
			result = EResult::Fail;
		}
	}

	if (item.OnComplete)
	{
		try
		{
			item.OnComplete(item.Snapshot, result);
		}
		catch (...)
		{
			m_CaughtExceptionCount.fetch_add(1u, std::memory_order_release);
		}
	}

	return result;
}

END
