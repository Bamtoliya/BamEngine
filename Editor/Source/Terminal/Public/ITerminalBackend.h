#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Editor
{
    struct TerminalLaunchDesc
    {
        // 비어 있으면 플랫폼 기본 셸(Windows: pwsh -> powershell -> cmd)을 자동 선택한다.
        std::string CommandLine;
        std::filesystem::path WorkingDirectory;
        std::uint16_t Cols = 120;
        std::uint16_t Rows = 30;
    };

    struct TerminalStartResult
    {
        bool Succeeded = false;
        bool Unsupported = false;
        std::string Error;
    };

    // OS 가상 터미널(ConPTY / PTY) 세션 추상 인터페이스. ImGui 비의존.
    class ITerminalBackend
    {
    public:
        virtual ~ITerminalBackend() = default;

        virtual TerminalStartResult Start(const TerminalLaunchDesc& desc) = 0;
        virtual bool WriteInput(std::string_view utf8) = 0;
        virtual bool Resize(std::uint16_t cols, std::uint16_t rows) = 0;

        // 백그라운드 리더 스레드가 수집한 출력을 비블로킹으로 최대 maxBytes만큼 꺼낸다.
        virtual std::size_t PollOutput(std::vector<char>& outBytes, std::size_t maxBytes = 65536) = 0;

        [[nodiscard]] virtual bool IsAlive() const = 0;
        [[nodiscard]] virtual std::optional<std::int32_t> GetExitCode() const = 0;
        [[nodiscard]] virtual std::uint32_t GetProcessId() const = 0;
        virtual void Terminate() = 0;
    };

    // 현재 플랫폼에 맞는 터미널 백엔드를 생성한다(비-Windows는 Unsupported 스텁 반환).
    [[nodiscard]] std::unique_ptr<ITerminalBackend> CreatePlatformTerminalBackend();

    // 기본 셸 실행 명령줄을 탐지한다(Windows: pwsh.exe -> powershell.exe -> cmd.exe).
    [[nodiscard]] std::string DetectDefaultShellCommand();
}
