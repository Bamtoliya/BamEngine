#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

struct VTerm;
struct VTermScreen;

namespace Editor
{
    struct TerminalColor
    {
        std::uint8_t R = 255;
        std::uint8_t G = 255;
        std::uint8_t B = 255;
        std::uint8_t A = 255;

        bool operator==(const TerminalColor&) const noexcept = default;
    };

    enum ETerminalCellStyle : std::uint8_t
    {
        TerminalCellStyle_None      = 0,
        TerminalCellStyle_Bold      = 1u << 0,
        TerminalCellStyle_Italic    = 1u << 1,
        TerminalCellStyle_Underline = 1u << 2,
        TerminalCellStyle_Reverse   = 1u << 3,
        TerminalCellStyle_Strike    = 1u << 4,
    };

    enum class ETerminalCursorShape : std::uint8_t
    {
        Block = 0,
        Underline,
        BarLeft,
    };

    enum class ETerminalKey : std::uint8_t
    {
        None = 0,
        Enter,
        Tab,
        Backspace,
        Escape,
        Up,
        Down,
        Left,
        Right,
        Insert,
        Delete,
        Home,
        End,
        PageUp,
        PageDown,
        F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    };

    enum ETerminalModifier : std::uint8_t
    {
        TerminalMod_None  = 0,
        TerminalMod_Shift = 1u << 0,
        TerminalMod_Alt   = 1u << 1,
        TerminalMod_Ctrl  = 1u << 2,
    };

    struct TerminalCell
    {
        std::string Utf8;
        std::uint8_t Width = 1; // 0 = 전각 후속 셀, 1 = 반각, 2 = 전각(한글/CJK)
        std::uint8_t Style = TerminalCellStyle_None;
        TerminalColor Foreground{ 229, 233, 240, 255 };
        TerminalColor Background{ 24, 26, 31, 255 };
    };

    // ImGui 및 OS(Win32) 비의존 VT100/ANSI 가상 터미널 셀 버퍼 모델.
    // libvterm(MIT)을 감싸 셀 그리드, 스크롤백 링 버퍼, Alternate Screen, 범위 선택을 제공한다.
    class TerminalBuffer final
    {
    public:
        static constexpr std::size_t DefaultMaxScrollback = 5000;

        TerminalBuffer(std::uint16_t cols = 120, std::uint16_t rows = 30,
            std::size_t maxScrollback = DefaultMaxScrollback);
        ~TerminalBuffer();

        TerminalBuffer(const TerminalBuffer&) = delete;
        TerminalBuffer& operator=(const TerminalBuffer&) = delete;

        // PTY 출력 바이트 스트림(UTF-8 + ANSI/VT100)을 파서에 투입한다.
        void Feed(std::string_view bytes);

        // 터미널 논리 크기를 변경한다(최소 2x1).
        void Resize(std::uint16_t cols, std::uint16_t rows);

        // 화면과 스크롤백을 초기화한다.
        void Clear();
        void ClearScrollback();

        // 키/유니코드/붙여넣기 입력을 VT100 시퀀스로 인코딩해 내부 출력 큐에 적재한다.
        void SendKey(ETerminalKey key, std::uint8_t modifiers = TerminalMod_None);
        void SendUnichar(std::uint32_t codepoint, std::uint8_t modifiers = TerminalMod_None);
        void SendPaste(std::string_view utf8Text);

        // libvterm이 생성한 출력(DSR 응답, 인코딩된 키 입력 등)을 비우고 반환한다.
        [[nodiscard]] std::string ConsumePendingOutput();

        // 셀 조회:
        // - 일반 화면: virtualRow 0 .. ScrollbackCount-1 은 스크롤백, 그 이후는 라이브 화면(0 .. Rows-1).
        // - Alternate Screen: virtualRow 0 .. Rows-1 이 라이브 화면(스크롤백 미포함).
        [[nodiscard]] std::size_t GetScrollbackCount() const noexcept;
        [[nodiscard]] std::size_t GetTotalLineCount() const noexcept;
        [[nodiscard]] TerminalCell GetCell(std::size_t virtualRow, std::uint16_t col) const;

        // 선택 범위(포함 끝점)에서 UTF-8 텍스트를 추출한다(역방향 선택 자동 정규화, 줄 끝 공백 트리밍).
        [[nodiscard]] std::string ExtractText(std::size_t startRow, std::uint16_t startCol,
            std::size_t endRow, std::uint16_t endCol) const;

        [[nodiscard]] std::uint16_t GetCols() const noexcept { return m_Cols; }
        [[nodiscard]] std::uint16_t GetRows() const noexcept { return m_Rows; }
        [[nodiscard]] std::uint16_t GetCursorRow() const noexcept { return m_CursorRow; }
        [[nodiscard]] std::uint16_t GetCursorCol() const noexcept { return m_CursorCol; }
        [[nodiscard]] bool IsCursorVisible() const noexcept { return m_CursorVisible; }
        [[nodiscard]] ETerminalCursorShape GetCursorShape() const noexcept { return m_CursorShape; }
        [[nodiscard]] bool IsAltScreen() const noexcept { return m_AltScreen; }
        [[nodiscard]] const std::string& GetTitle() const noexcept { return m_Title; }
        [[nodiscard]] std::uint64_t GetDamageSerial() const noexcept { return m_DamageSerial; }

        [[nodiscard]] TerminalColor GetDefaultForeground() const noexcept { return m_DefaultFg; }
        [[nodiscard]] TerminalColor GetDefaultBackground() const noexcept { return m_DefaultBg; }
        void SetDefaultColors(TerminalColor fg, TerminalColor bg);

    private:
        struct ScrollbackLine
        {
            std::vector<TerminalCell> Cells;
        };

        TerminalCell ConvertVTermCell(const void* vtermCellPtr) const;
        void OnOutput(const char* bytes, std::size_t len);
        int OnDamage();
        int OnMoveCursor(int row, int col, int visible);
        int OnSetTermProp(int prop, const void* valPtr);
        int OnPushScrollbackLine(int cols, const void* cellsPtr);
        int OnPopScrollbackLine(int cols, void* cellsPtr);
        int OnClearScrollback();

        VTerm* m_VTerm = nullptr;
        VTermScreen* m_Screen = nullptr;

        std::uint16_t m_Cols = 120;
        std::uint16_t m_Rows = 30;
        std::size_t m_MaxScrollback = DefaultMaxScrollback;

        std::uint16_t m_CursorRow = 0;
        std::uint16_t m_CursorCol = 0;
        bool m_CursorVisible = true;
        ETerminalCursorShape m_CursorShape = ETerminalCursorShape::Block;
        bool m_AltScreen = false;
        std::string m_Title;
        std::uint64_t m_DamageSerial = 0;

        TerminalColor m_DefaultFg{ 229, 233, 240, 255 };
        TerminalColor m_DefaultBg{ 24, 26, 31, 255 };

        std::deque<ScrollbackLine> m_Scrollback;
        std::string m_PendingOutput;
    };
}
