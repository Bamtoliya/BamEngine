#pragma once

#include "ITerminalBackend.h"
#include "TerminalBuffer.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Editor
{
    // ITerminalBackend(PTY 프로세스)와 TerminalBuffer(libvterm 셀 모델)를 결합한 단일 탭 세션.
    // 프레임당 드레인 바이트 상한과 VT100 자동 응답(DSR 등) 왕복을 관리한다.
    class TerminalSession final
    {
    public:
        static constexpr std::size_t DefaultMaxBytesPerFrame = 65536;

        explicit TerminalSession(std::uint16_t cols = 120, std::uint16_t rows = 30,
            std::size_t maxScrollback = TerminalBuffer::DefaultMaxScrollback);
        ~TerminalSession();

        TerminalSession(const TerminalSession&) = delete;
        TerminalSession& operator=(const TerminalSession&) = delete;

        TerminalStartResult Start(const TerminalLaunchDesc& desc);
        TerminalStartResult Restart();
        void Terminate();

        // 프레임당 호출: 백엔드 출력 드레인 -> libvterm Feed -> DSR/터미널 응답 자동 회신.
        // 반환값은 이번 프레임에 소비한 바이트 수.
        std::size_t Update(std::size_t maxBytesPerFrame = DefaultMaxBytesPerFrame);

        bool Resize(std::uint16_t cols, std::uint16_t rows);
        bool WriteRawInput(std::string_view utf8);
        bool SendKey(ETerminalKey key, std::uint8_t modifiers = TerminalMod_None);
        bool SendUnichar(std::uint32_t codepoint, std::uint8_t modifiers = TerminalMod_None);
        bool SendPaste(std::string_view utf8Text);

        [[nodiscard]] bool IsAlive() const;
        [[nodiscard]] std::optional<std::int32_t> GetExitCode() const;
        [[nodiscard]] std::uint32_t GetProcessId() const;
        [[nodiscard]] const TerminalLaunchDesc& GetLaunchDesc() const noexcept { return m_LastLaunchDesc; }
        [[nodiscard]] const std::string& GetLastError() const noexcept { return m_LastError; }

        [[nodiscard]] TerminalBuffer& GetBuffer() noexcept { return m_Buffer; }
        [[nodiscard]] const TerminalBuffer& GetBuffer() const noexcept { return m_Buffer; }

    private:
        bool FlushPendingBufferOutput();

        TerminalBuffer m_Buffer;
        std::unique_ptr<ITerminalBackend> m_Backend;
        TerminalLaunchDesc m_LastLaunchDesc;
        std::string m_LastError;
        std::vector<char> m_ScratchBytes;
    };
}
