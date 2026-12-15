#include "ITerminalBackend.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace Editor
{
    namespace
    {
        constexpr std::size_t kMaxQueuedOutputBytes = 8 * 1024 * 1024; // 8 MiB 상한

        std::wstring Utf8ToWide(std::string_view utf8)
        {
            if (utf8.empty())
                return {};
            const int needed = ::MultiByteToWideChar(
                CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
            if (needed <= 0)
                return {};
            std::wstring wide(static_cast<std::size_t>(needed), L'\0');
            ::MultiByteToWideChar(
                CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), needed);
            return wide;
        }

        std::string FormatWin32Error(const char* stage, DWORD errorCode)
        {
            return std::string(stage) + " failed (Win32 error " + std::to_string(errorCode) + ")";
        }

        bool ExecutableExistsInPath(const wchar_t* exeName)
        {
            wchar_t buffer[MAX_PATH];
            const DWORD found = ::SearchPathW(nullptr, exeName, nullptr, MAX_PATH, buffer, nullptr);
            return found > 0 && found < MAX_PATH;
        }

        class ConPtyBackend final : public ITerminalBackend
        {
        public:
            ConPtyBackend() = default;
            ~ConPtyBackend() override
            {
                Terminate();
            }

            TerminalStartResult Start(const TerminalLaunchDesc& desc) override
            {
                Terminate();

                const std::uint16_t cols = std::max<std::uint16_t>(desc.Cols, 2);
                const std::uint16_t rows = std::max<std::uint16_t>(desc.Rows, 1);

                HANDLE hPipeInRead = INVALID_HANDLE_VALUE;
                HANDLE hPipeInWrite = INVALID_HANDLE_VALUE;
                HANDLE hPipeOutRead = INVALID_HANDLE_VALUE;
                HANDLE hPipeOutWrite = INVALID_HANDLE_VALUE;

                if (!::CreatePipe(&hPipeInRead, &hPipeInWrite, nullptr, 0))
                {
                    return { false, false, FormatWin32Error("CreatePipe(in)", ::GetLastError()) };
                }
                if (!::CreatePipe(&hPipeOutRead, &hPipeOutWrite, nullptr, 0))
                {
                    const DWORD err = ::GetLastError();
                    ::CloseHandle(hPipeInRead);
                    ::CloseHandle(hPipeInWrite);
                    return { false, false, FormatWin32Error("CreatePipe(out)", err) };
                }

                // 부모가 사용하는 핸들은 자식 프로세스에 상속되지 않도록 차단.
                ::SetHandleInformation(hPipeInWrite, HANDLE_FLAG_INHERIT, 0);
                ::SetHandleInformation(hPipeOutRead, HANDLE_FLAG_INHERIT, 0);

                HPCON hPC = nullptr;
                COORD size{};
                size.X = static_cast<SHORT>(cols);
                size.Y = static_cast<SHORT>(rows);

                const HRESULT hr = ::CreatePseudoConsole(size, hPipeInRead, hPipeOutWrite, 0, &hPC);
                // ConPTY가 내부적으로 복사본을 보유하므로 부모 측의 상대 파이프 끝은 즉시 닫아야 EOF 데드락이 없다.
                ::CloseHandle(hPipeInRead);
                ::CloseHandle(hPipeOutWrite);

                if (FAILED(hr) || hPC == nullptr)
                {
                    ::CloseHandle(hPipeInWrite);
                    ::CloseHandle(hPipeOutRead);
                    return { false, false, "CreatePseudoConsole failed (HRESULT " + std::to_string(static_cast<long>(hr)) + ")" };
                }

                HANDLE hJob = ::CreateJobObjectW(nullptr, nullptr);
                if (!hJob)
                {
                    const DWORD err = ::GetLastError();
                    ::ClosePseudoConsole(hPC);
                    ::CloseHandle(hPipeInWrite);
                    ::CloseHandle(hPipeOutRead);
                    return { false, false, FormatWin32Error("CreateJobObjectW", err) };
                }

                JOBOBJECT_EXTENDED_LIMIT_INFORMATION jobInfo{};
                jobInfo.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                if (!::SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &jobInfo, sizeof(jobInfo)))
                {
                    const DWORD err = ::GetLastError();
                    ::CloseHandle(hJob);
                    ::ClosePseudoConsole(hPC);
                    ::CloseHandle(hPipeInWrite);
                    ::CloseHandle(hPipeOutRead);
                    return { false, false, FormatWin32Error("SetInformationJobObject", err) };
                }

                SIZE_T attrSize = 0;
                ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
                std::vector<std::byte> attrStorage(attrSize);
                auto* attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrStorage.data());

                if (!::InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize))
                {
                    const DWORD err = ::GetLastError();
                    ::CloseHandle(hJob);
                    ::ClosePseudoConsole(hPC);
                    ::CloseHandle(hPipeInWrite);
                    ::CloseHandle(hPipeOutRead);
                    return { false, false, FormatWin32Error("InitializeProcThreadAttributeList", err) };
                }

                if (!::UpdateProcThreadAttribute(
                        attrList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, hPC, sizeof(hPC), nullptr, nullptr))
                {
                    const DWORD err = ::GetLastError();
                    ::DeleteProcThreadAttributeList(attrList);
                    ::CloseHandle(hJob);
                    ::ClosePseudoConsole(hPC);
                    ::CloseHandle(hPipeInWrite);
                    ::CloseHandle(hPipeOutRead);
                    return { false, false, FormatWin32Error("UpdateProcThreadAttribute", err) };
                }

                STARTUPINFOEXW si{};
                si.StartupInfo.cb = sizeof(STARTUPINFOEXW);
                // 부모(CTest/VS 디버거 등)의 리다이렉트된 표준 파이프가 자식 PEB로 복사되어
                // ConPTY를 우회하는 Windows 동작을 차단하고 강제로 ConPTY에 연결한다.
                si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
                si.StartupInfo.hStdInput = nullptr;
                si.StartupInfo.hStdOutput = nullptr;
                si.StartupInfo.hStdError = nullptr;
                si.lpAttributeList = attrList;

                const std::string cmdUtf8 = desc.CommandLine.empty() ? DetectDefaultShellCommand() : desc.CommandLine;
                std::wstring cmdWide = Utf8ToWide(cmdUtf8);
                std::vector<wchar_t> cmdMutable(cmdWide.begin(), cmdWide.end());
                cmdMutable.push_back(L'\0');

                std::wstring cwdWide;
                const wchar_t* cwdPtr = nullptr;
                if (!desc.WorkingDirectory.empty())
                {
                    std::error_code ec;
                    if (std::filesystem::exists(desc.WorkingDirectory, ec) && !ec)
                    {
                        cwdWide = desc.WorkingDirectory.wstring();
                        cwdPtr = cwdWide.c_str();
                    }
                }

                PROCESS_INFORMATION pi{};
                const BOOL created = ::CreateProcessW(
                    nullptr,
                    cmdMutable.data(),
                    nullptr,
                    nullptr,
                    FALSE,
                    EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED,
                    nullptr,
                    cwdPtr,
                    &si.StartupInfo,
                    &pi
                );

                ::DeleteProcThreadAttributeList(attrList);

                if (!created)
                {
                    const DWORD err = ::GetLastError();
                    ::CloseHandle(hJob);
                    ::ClosePseudoConsole(hPC);
                    ::CloseHandle(hPipeInWrite);
                    ::CloseHandle(hPipeOutRead);
                    return { false, false, FormatWin32Error("CreateProcessW", err) };
                }

                // 자식 프로세스가 재개되기 전에 Job Object에 바인딩해 손자 프로세스 누수를 원천 차단.
                if (!::AssignProcessToJobObject(hJob, pi.hProcess))
                {
                    const DWORD err = ::GetLastError();
                    ::TerminateProcess(pi.hProcess, 1);
                    ::CloseHandle(pi.hThread);
                    ::CloseHandle(pi.hProcess);
                    ::CloseHandle(hJob);
                    ::ClosePseudoConsole(hPC);
                    ::CloseHandle(hPipeInWrite);
                    ::CloseHandle(hPipeOutRead);
                    return { false, false, FormatWin32Error("AssignProcessToJobObject", err) };
                }

                ::ResumeThread(pi.hThread);
                ::CloseHandle(pi.hThread);

                {
                    std::lock_guard lock(m_ControlMutex);
                    m_PC = hPC;
                    m_PipeInWrite = hPipeInWrite;
                    m_PipeOutRead = hPipeOutRead;
                    m_Process = pi.hProcess;
                    m_Job = hJob;
                    m_ProcessId.store(pi.dwProcessId, std::memory_order_release);
                    m_HasExitCode.store(false, std::memory_order_release);
                    m_ExitCode.store(0, std::memory_order_release);
                    m_Started.store(true, std::memory_order_release);
                }

                {
                    std::lock_guard outLock(m_OutputMutex);
                    m_OutputQueue.clear();
                }

                m_ReaderThread = std::thread([this, hPipeOutRead]()
                {
                    ReaderLoop(hPipeOutRead);
                });

                return { true, false, {} };
            }

            bool WriteInput(std::string_view utf8) override
            {
                if (utf8.empty())
                    return true;

                std::lock_guard lock(m_ControlMutex);
                if (m_PipeInWrite == INVALID_HANDLE_VALUE)
                    return false;

                std::size_t totalWritten = 0;
                while (totalWritten < utf8.size())
                {
                    DWORD written = 0;
                    const DWORD chunk = static_cast<DWORD>(
                        std::min<std::size_t>(utf8.size() - totalWritten, 65536));
                    if (!::WriteFile(m_PipeInWrite, utf8.data() + totalWritten, chunk, &written, nullptr) || written == 0)
                    {
                        return false;
                    }
                    totalWritten += static_cast<std::size_t>(written);
                }
                return true;
            }

            bool Resize(std::uint16_t cols, std::uint16_t rows) override
            {
                std::lock_guard lock(m_ControlMutex);
                if (m_PC == nullptr)
                    return false;

                COORD size{};
                size.X = static_cast<SHORT>(std::max<std::uint16_t>(cols, 2));
                size.Y = static_cast<SHORT>(std::max<std::uint16_t>(rows, 1));
                return SUCCEEDED(::ResizePseudoConsole(m_PC, size));
            }

            std::size_t PollOutput(std::vector<char>& outBytes, std::size_t maxBytes) override
            {
                outBytes.clear();
                if (maxBytes == 0)
                    return 0;

                std::lock_guard lock(m_OutputMutex);
                const std::size_t count = std::min(maxBytes, m_OutputQueue.size());
                if (count == 0)
                    return 0;

                outBytes.resize(count);
                for (std::size_t i = 0; i < count; ++i)
                {
                    outBytes[i] = m_OutputQueue.front();
                    m_OutputQueue.pop_front();
                }
                return count;
            }

            bool IsAlive() const override
            {
                std::lock_guard lock(m_ControlMutex);
                if (m_Process == nullptr)
                    return false;
                const DWORD wait = ::WaitForSingleObject(m_Process, 0);
                if (wait == WAIT_TIMEOUT)
                    return true;

                DWORD code = 0;
                if (::GetExitCodeProcess(m_Process, &code) && code != STILL_ACTIVE)
                {
                    m_ExitCode.store(static_cast<std::int32_t>(code), std::memory_order_release);
                    m_HasExitCode.store(true, std::memory_order_release);
                }
                return false;
            }

            std::optional<std::int32_t> GetExitCode() const override
            {
                if (m_HasExitCode.load(std::memory_order_acquire))
                    return m_ExitCode.load(std::memory_order_acquire);

                (void)IsAlive();
                if (m_HasExitCode.load(std::memory_order_acquire))
                    return m_ExitCode.load(std::memory_order_acquire);
                return std::nullopt;
            }

            std::uint32_t GetProcessId() const override
            {
                return m_ProcessId.load(std::memory_order_acquire);
            }

            void Terminate() override
            {
                HPCON hPC = nullptr;
                HANDLE hPipeInWrite = INVALID_HANDLE_VALUE;
                HANDLE hPipeOutRead = INVALID_HANDLE_VALUE;
                HANDLE hProcess = nullptr;
                HANDLE hJob = nullptr;

                {
                    std::lock_guard lock(m_ControlMutex);
                    if (!m_Started.exchange(false, std::memory_order_acq_rel))
                    {
                        return;
                    }
                    hPC = m_PC;
                    m_PC = nullptr;
                    hPipeInWrite = m_PipeInWrite;
                    m_PipeInWrite = INVALID_HANDLE_VALUE;
                    hPipeOutRead = m_PipeOutRead;
                    m_PipeOutRead = INVALID_HANDLE_VALUE;
                    hProcess = m_Process;
                    m_Process = nullptr;
                    hJob = m_Job;
                    m_Job = nullptr;
                }

                // 종료 순서 불변식:
                // 1) 자식·손자 프로세스 종료 (Job Object) -> 2) 입력 파이프 닫기 -> 3) ClosePseudoConsole (출력 파이프 EOF 유도)
                // -> 4) 리더 스레드 join -> 5) 남은 핸들 정리
                if (hJob != nullptr)
                {
                    ::TerminateJobObject(hJob, 1);
                }
                if (hProcess != nullptr)
                {
                    if (::WaitForSingleObject(hProcess, 1500) == WAIT_TIMEOUT)
                    {
                        ::TerminateProcess(hProcess, 1);
                        ::WaitForSingleObject(hProcess, 1000);
                    }
                    DWORD code = 0;
                    if (::GetExitCodeProcess(hProcess, &code) && code != STILL_ACTIVE)
                    {
                        m_ExitCode.store(static_cast<std::int32_t>(code), std::memory_order_release);
                        m_HasExitCode.store(true, std::memory_order_release);
                    }
                }

                if (hPipeInWrite != INVALID_HANDLE_VALUE)
                {
                    ::CloseHandle(hPipeInWrite);
                }
                if (hPC != nullptr)
                {
                    ::ClosePseudoConsole(hPC);
                }

                if (m_ReaderThread.joinable())
                {
                    m_ReaderThread.join();
                }

                if (hPipeOutRead != INVALID_HANDLE_VALUE)
                {
                    ::CloseHandle(hPipeOutRead);
                }
                if (hProcess != nullptr)
                {
                    ::CloseHandle(hProcess);
                }
                if (hJob != nullptr)
                {
                    ::CloseHandle(hJob);
                }
                m_ProcessId.store(0, std::memory_order_release);
            }

        private:
            void ReaderLoop(HANDLE hPipeOutRead)
            {
                char chunk[8192];
                for (;;)
                {
                    DWORD bytesRead = 0;
                    const BOOL ok = ::ReadFile(hPipeOutRead, chunk, sizeof(chunk), &bytesRead, nullptr);
                    if (!ok || bytesRead == 0)
                        break;

                    std::lock_guard lock(m_OutputMutex);
                    const std::size_t incoming = static_cast<std::size_t>(bytesRead);
                    if (m_OutputQueue.size() + incoming > kMaxQueuedOutputBytes)
                    {
                        const std::size_t overflow = (m_OutputQueue.size() + incoming) - kMaxQueuedOutputBytes;
                        const std::size_t toDrop = std::min(overflow, m_OutputQueue.size());
                        m_OutputQueue.erase(m_OutputQueue.begin(), m_OutputQueue.begin() + static_cast<std::ptrdiff_t>(toDrop));
                    }
                    m_OutputQueue.insert(m_OutputQueue.end(), chunk, chunk + incoming);
                }

                // 리더 종료 시점에 종료 코드 갱신 시도
                std::lock_guard lock(m_ControlMutex);
                if (m_Process != nullptr)
                {
                    DWORD code = 0;
                    if (::GetExitCodeProcess(m_Process, &code) && code != STILL_ACTIVE)
                    {
                        m_ExitCode.store(static_cast<std::int32_t>(code), std::memory_order_release);
                        m_HasExitCode.store(true, std::memory_order_release);
                    }
                }
            }

            mutable std::mutex m_ControlMutex;
            HPCON m_PC = nullptr;
            HANDLE m_PipeInWrite = INVALID_HANDLE_VALUE;
            HANDLE m_PipeOutRead = INVALID_HANDLE_VALUE;
            HANDLE m_Process = nullptr;
            HANDLE m_Job = nullptr;

            std::atomic<bool> m_Started{ false };
            std::atomic<std::uint32_t> m_ProcessId{ 0 };
            mutable std::atomic<bool> m_HasExitCode{ false };
            mutable std::atomic<std::int32_t> m_ExitCode{ 0 };

            std::thread m_ReaderThread;
            std::mutex m_OutputMutex;
            std::deque<char> m_OutputQueue;
        };
    }

    std::unique_ptr<ITerminalBackend> CreatePlatformTerminalBackend()
    {
        return std::make_unique<ConPtyBackend>();
    }

    std::string DetectDefaultShellCommand()
    {
        if (ExecutableExistsInPath(L"pwsh.exe"))
            return "pwsh.exe -NoLogo";
        if (ExecutableExistsInPath(L"powershell.exe"))
            return "powershell.exe -NoLogo";
        return "cmd.exe";
    }
}

#else

namespace Editor
{
    namespace
    {
        class UnsupportedTerminalBackend final : public ITerminalBackend
        {
        public:
            TerminalStartResult Start(const TerminalLaunchDesc&) override
            {
                return { false, true, "Embedded terminal backend is not supported on this platform yet." };
            }
            bool WriteInput(std::string_view) override { return false; }
            bool Resize(std::uint16_t, std::uint16_t) override { return false; }
            std::size_t PollOutput(std::vector<char>& outBytes, std::size_t) override
            {
                outBytes.clear();
                return 0;
            }
            bool IsAlive() const override { return false; }
            std::optional<std::int32_t> GetExitCode() const override { return std::nullopt; }
            std::uint32_t GetProcessId() const override { return 0; }
            void Terminate() override {}
        };
    }

    std::unique_ptr<ITerminalBackend> CreatePlatformTerminalBackend()
    {
        return std::make_unique<UnsupportedTerminalBackend>();
    }

    std::string DetectDefaultShellCommand()
    {
        return "/bin/sh";
    }
}
#endif
