#include "TerminalSession.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <chrono>
#include <iostream>
#include <string>
#include <thread>

namespace
{
    int g_Failures = 0;

    void Check(bool condition, const char* message)
    {
        if (!condition)
        {
            std::cerr << "[FAIL] " << message << "\n";
            ++g_Failures;
        }
    }

    std::string DumpBufferText(const Editor::TerminalBuffer& buf)
    {
        const std::size_t lines = buf.GetTotalLineCount();
        if (lines == 0 || buf.GetCols() == 0)
            return {};
        return buf.ExtractText(0, 0, lines - 1, static_cast<std::uint16_t>(buf.GetCols() - 1));
    }

    bool WaitForText(Editor::TerminalSession& session, std::string_view needle, int timeoutMs)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline)
        {
            session.Update();
            const std::string text = DumpBufferText(session.GetBuffer());
            if (text.find(needle) != std::string::npos)
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return false;
    }

    void TestEchoKoreanAndResize()
    {
        Editor::TerminalSession session(100, 25, 500);
        Editor::TerminalLaunchDesc desc;
        desc.CommandLine = "cmd.exe /Q";
        desc.Cols = 100;
        desc.Rows = 25;

        const auto started = session.Start(desc);
        Check(started.Succeeded, "ConPTY cmd.exe session must start");
        Check(session.IsAlive(), "Started session must report IsAlive()");
        Check(session.GetProcessId() != 0, "Started session must have non-zero PID");

        // Switch codepage to UTF-8 (65001) and run ASCII + Korean echo via env expansion
        // so the expected marker only appears when cmd.exe actually evaluates and outputs it.
        Check(session.WriteRawInput("chcp 65001 > nul\r"), "WriteInput(chcp) must succeed");
        Check(session.WriteRawInput("set M=BAM_CONPTY\r"), "WriteInput(set ASCII) must succeed");
        Check(session.WriteRawInput("echo %M%_OK\r"), "WriteInput(echo ASCII) must succeed");
        const bool sawAscii = WaitForText(session, "BAM_CONPTY_OK", 6000);
        Check(sawAscii, "TerminalBuffer must receive evaluated ASCII marker 'BAM_CONPTY_OK'");

        // "한글" + "터미널" -> "한글터미널" in UTF-8
        const std::string koA = "\xED\x95\x9C\xEA\xB8\x80";
        const std::string koB = "\xED\x84\xB0\xEB\xAF\xB8\xEB\x84\x90";
        Check(session.WriteRawInput("set K=" + koA + "\r"), "WriteInput(set Korean) must succeed");
        Check(session.WriteRawInput("echo %K%" + koB + "\r"), "WriteInput(echo Korean) must succeed");
        const bool sawKorean = WaitForText(session, koA + koB, 6000);
        Check(sawKorean, "TerminalBuffer must receive evaluated UTF-8 Korean marker");

        // Rapid consecutive resizes
        Check(session.Resize(80, 24), "Resize(80, 24) must succeed");
        Check(session.Resize(132, 40), "Resize(132, 40) must succeed");
        Check(session.Resize(100, 30), "Resize(100, 30) must succeed");
        Check(session.GetBuffer().GetCols() == 100 && session.GetBuffer().GetRows() == 30,
            "Buffer dimensions must reflect final resize");

        // Clean exit via shell command
        session.WriteRawInput("exit 0\r");
        const auto exitDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        while (session.IsAlive() && std::chrono::steady_clock::now() < exitDeadline)
        {
            session.Update();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        Check(!session.IsAlive(), "Session must exit after 'exit 0'");
        const auto code = session.GetExitCode();
        Check(code.has_value() && *code == 0, "Clean exit must report exit code 0");
        session.Terminate();
    }

    void TestForceTerminateAndZeroZombies()
    {
        Editor::TerminalSession session(80, 24, 100);
        Editor::TerminalLaunchDesc desc;
        desc.CommandLine = "cmd.exe /C ping -n 30 127.0.0.1 > nul";
        desc.Cols = 80;
        desc.Rows = 24;

        const auto started = session.Start(desc);
        Check(started.Succeeded, "Long-running ConPTY session must start");

        const std::uint32_t pid = session.GetProcessId();
        Check(pid != 0, "Long-running session must report valid PID");

#if defined(_WIN32)
        HANDLE hProbe = ::OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        Check(hProbe != nullptr, "Probe handle to child process must open");
#endif

        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        session.Update();

        const auto t0 = std::chrono::steady_clock::now();
        session.Terminate();
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();

        Check(elapsedMs < 3000, "Terminate() must return promptly without reader-thread deadlock");
        Check(!session.IsAlive(), "Session must report not alive after Terminate()");

#if defined(_WIN32)
        if (hProbe != nullptr)
        {
            const DWORD waitRes = ::WaitForSingleObject(hProbe, 2000);
            Check(waitRes == WAIT_OBJECT_0, "Child process must be terminated (0 zombie processes)");
            ::CloseHandle(hProbe);
        }
#endif
    }
}

int main()
{
    TestEchoKoreanAndResize();
    TestForceTerminateAndZeroZombies();

    if (g_Failures != 0)
    {
        std::cerr << "ConPtySessionCheck FAILED with " << g_Failures << " failure(s).\n";
        return 1;
    }

    std::cout << "ConPtySessionCheck PASSED.\n";
    return 0;
}
