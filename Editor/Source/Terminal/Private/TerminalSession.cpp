#include "TerminalSession.h"

namespace Editor
{
    TerminalSession::TerminalSession(std::uint16_t cols, std::uint16_t rows, std::size_t maxScrollback)
        : m_Buffer(cols, rows, maxScrollback)
        , m_Backend(CreatePlatformTerminalBackend())
    {
    }

    TerminalSession::~TerminalSession()
    {
        Terminate();
    }

    TerminalStartResult TerminalSession::Start(const TerminalLaunchDesc& desc)
    {
        m_LastLaunchDesc = desc;
        m_LastLaunchDesc.Cols = m_Buffer.GetCols();
        m_LastLaunchDesc.Rows = m_Buffer.GetRows();
        if (m_LastLaunchDesc.CommandLine.empty())
            m_LastLaunchDesc.CommandLine = DetectDefaultShellCommand();

        m_Buffer.Clear();
        m_LastError.clear();

        if (!m_Backend)
            m_Backend = CreatePlatformTerminalBackend();

        const TerminalStartResult result = m_Backend->Start(m_LastLaunchDesc);
        if (!result.Succeeded)
        {
            m_LastError = result.Error;
        }
        return result;
    }

    TerminalStartResult TerminalSession::Restart()
    {
        return Start(m_LastLaunchDesc);
    }

    void TerminalSession::Terminate()
    {
        if (m_Backend)
            m_Backend->Terminate();
    }

    std::size_t TerminalSession::Update(std::size_t maxBytesPerFrame)
    {
        if (!m_Backend)
            return 0;

        const std::size_t count = m_Backend->PollOutput(m_ScratchBytes, maxBytesPerFrame);
        if (count > 0)
        {
            m_Buffer.Feed(std::string_view(m_ScratchBytes.data(), count));
            FlushPendingBufferOutput();
        }
        return count;
    }

    bool TerminalSession::Resize(std::uint16_t cols, std::uint16_t rows)
    {
        m_Buffer.Resize(cols, rows);
        m_LastLaunchDesc.Cols = m_Buffer.GetCols();
        m_LastLaunchDesc.Rows = m_Buffer.GetRows();
        if (m_Backend && m_Backend->IsAlive())
            return m_Backend->Resize(m_Buffer.GetCols(), m_Buffer.GetRows());
        return true;
    }

    bool TerminalSession::WriteRawInput(std::string_view utf8)
    {
        if (!m_Backend || !m_Backend->IsAlive())
            return false;
        return m_Backend->WriteInput(utf8);
    }

    bool TerminalSession::SendKey(ETerminalKey key, std::uint8_t modifiers)
    {
        if (!m_Backend || !m_Backend->IsAlive())
            return false;
        m_Buffer.SendKey(key, modifiers);
        return FlushPendingBufferOutput();
    }

    bool TerminalSession::SendUnichar(std::uint32_t codepoint, std::uint8_t modifiers)
    {
        if (!m_Backend || !m_Backend->IsAlive())
            return false;
        m_Buffer.SendUnichar(codepoint, modifiers);
        return FlushPendingBufferOutput();
    }

    bool TerminalSession::SendPaste(std::string_view utf8Text)
    {
        if (!m_Backend || !m_Backend->IsAlive())
            return false;
        m_Buffer.SendPaste(utf8Text);
        return FlushPendingBufferOutput();
    }

    bool TerminalSession::IsAlive() const
    {
        return m_Backend && m_Backend->IsAlive();
    }

    std::optional<std::int32_t> TerminalSession::GetExitCode() const
    {
        if (!m_Backend)
            return std::nullopt;
        return m_Backend->GetExitCode();
    }

    std::uint32_t TerminalSession::GetProcessId() const
    {
        return m_Backend ? m_Backend->GetProcessId() : 0;
    }

    bool TerminalSession::FlushPendingBufferOutput()
    {
        const std::string pending = m_Buffer.ConsumePendingOutput();
        if (pending.empty())
            return true;
        if (!m_Backend || !m_Backend->IsAlive())
            return false;
        return m_Backend->WriteInput(pending);
    }
}
