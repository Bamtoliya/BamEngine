#include "TerminalBuffer.h"

#include <iostream>
#include <string>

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

    void TestColorsAndStyles()
    {
        Editor::TerminalBuffer buf(40, 10, 100);
        // SGR 16-color red + bold, 256-color index 196, 24-bit RGB (12, 34, 56), underline + italic
        buf.Feed("\x1b[1;31mA\x1b[0m"
                 "\x1b[38;5;196mB\x1b[0m"
                 "\x1b[38;2;12;34;56m\x1b[3;4mC\x1b[0m"
                 "\x1b[7mD\x1b[0m");

        const auto cellA = buf.GetCell(0, 0);
        Check(cellA.Utf8 == "A", "Cell A text must match");
        Check((cellA.Style & Editor::TerminalCellStyle_Bold) != 0, "Cell A must have Bold flag");
        Check(cellA.Foreground != buf.GetDefaultForeground(), "Cell A 16-color FG must differ from default");

        const auto cellB = buf.GetCell(0, 1);
        Check(cellB.Utf8 == "B", "Cell B text must match");
        Check(cellB.Foreground.R == 255 && cellB.Foreground.G == 0 && cellB.Foreground.B == 0,
            "Cell B 256-color index 196 must map to RGB(255,0,0)");

        const auto cellC = buf.GetCell(0, 2);
        Check(cellC.Utf8 == "C", "Cell C text must match");
        Check(cellC.Foreground.R == 12 && cellC.Foreground.G == 34 && cellC.Foreground.B == 56,
            "Cell C 24-bit TrueColor FG must match (12,34,56)");
        Check((cellC.Style & Editor::TerminalCellStyle_Italic) != 0, "Cell C must have Italic flag");
        Check((cellC.Style & Editor::TerminalCellStyle_Underline) != 0, "Cell C must have Underline flag");

        const auto cellD = buf.GetCell(0, 3);
        Check(cellD.Utf8 == "D", "Cell D text must match");
        Check(cellD.Foreground == buf.GetDefaultBackground() && cellD.Background == buf.GetDefaultForeground(),
            "Cell D Reverse must swap default FG and BG");
    }

    void TestCursorAndErase()
    {
        Editor::TerminalBuffer buf(20, 5, 50);
        buf.Feed("Hello World");
        buf.Feed("\x1b[1;7H\x1b[K"); // Row 1 Col 7 (1-based) -> erase to end of line
        Check(buf.ExtractText(0, 0, 0, 19) == "Hello", "Erase-to-EOL must leave 'Hello'");
        Check(buf.GetCursorRow() == 0 && buf.GetCursorCol() == 6, "Cursor position must be (0, 6)");

        buf.Feed("\x1b[3;5HX");
        Check(buf.GetCell(2, 4).Utf8 == "X", "Cursor move (3,5) must write 'X' at (2,4)");
    }

    void TestAlternateScreen()
    {
        Editor::TerminalBuffer buf(20, 5, 50);
        buf.Feed("MainScreenLine");
        Check(!buf.IsAltScreen(), "Initial mode must be main screen");

        buf.Feed("\x1b[?1049h\x1b[1;1HTUI_OVERLAY");
        Check(buf.IsAltScreen(), "CSI ?1049h must activate alt screen");
        Check(buf.ExtractText(0, 0, 0, 19) == "TUI_OVERLAY", "Alt screen content must be visible");

        buf.Feed("\x1b[?1049l");
        Check(!buf.IsAltScreen(), "CSI ?1049l must restore main screen");
        Check(buf.ExtractText(0, 0, 0, 19) == "MainScreenLine", "Main screen content must be restored intact");
    }

    void TestKoreanFullwidthAndSelection()
    {
        Editor::TerminalBuffer buf(20, 5, 50);
        // UTF-8 "한글AB" -> '한'(cols 0-1), '글'(cols 2-3), 'A'(col 4), 'B'(col 5)
        buf.Feed("\xED\x95\x9C\xEA\xB8\x80" "AB\r\n" "Line2");

        const auto c0 = buf.GetCell(0, 0);
        const auto c1 = buf.GetCell(0, 1);
        const auto c2 = buf.GetCell(0, 2);
        const auto c3 = buf.GetCell(0, 3);
        const auto c4 = buf.GetCell(0, 4);
        Check(c0.Utf8 == "\xED\x95\x9C" && c0.Width == 2, "Korean char 1 must have width 2");
        Check(c1.Width == 0, "Korean char 1 trailing cell must have width 0");
        Check(c2.Utf8 == "\xEA\xB8\x80" && c2.Width == 2, "Korean char 2 must have width 2");
        Check(c3.Width == 0, "Korean char 2 trailing cell must have width 0");
        Check(c4.Utf8 == "A" && c4.Width == 1, "ASCII char after Korean must align at col 4");

        const std::string forward = buf.ExtractText(0, 0, 1, 10);
        const std::string reverse = buf.ExtractText(1, 10, 0, 0);
        const std::string expected = "\xED\x95\x9C\xEA\xB8\x80" "AB\nLine2";
        Check(forward == expected, "Forward range extraction must preserve Korean UTF-8 and trim trailing spaces");
        Check(reverse == expected, "Reverse range extraction must match forward extraction");
    }

    void TestScrollbackRingBuffer()
    {
        Editor::TerminalBuffer buf(20, 3, 5); // 3 visible rows, max 5 scrollback lines
        for (int i = 0; i < 12; ++i)
        {
            buf.Feed("L" + std::to_string(i) + "\r\n");
        }
        Check(buf.GetScrollbackCount() == 5, "Scrollback count must cap at maxScrollback (5)");
        Check(buf.GetTotalLineCount() == 8, "Total line count must equal scrollback (5) + rows (3)");

        // Oldest lines L0..L4 were evicted; oldest retained scrollback line is L5.
        const std::string oldest = buf.ExtractText(0, 0, 0, 19);
        Check(oldest == "L5", "Scrollback ring buffer must retain the newest 5 scrolled lines");
    }

    void TestOscTitleAndDsrOutput()
    {
        Editor::TerminalBuffer buf(20, 5, 50);
        buf.Feed("\x1b]0;BamEngine Shell\x07");
        Check(buf.GetTitle() == "BamEngine Shell", "OSC 0 must update terminal title");

        buf.Feed("\x1b[2;4H\x1b[6n"); // Device Status Report (cursor position query)
        const std::string reply = buf.ConsumePendingOutput();
        Check(reply == "\x1b[2;4R", "CSI 6n must produce cursor position reply ESC[2;4R");

        buf.SendKey(Editor::ETerminalKey::Up);
        const std::string upSeq = buf.ConsumePendingOutput();
        Check(upSeq == "\x1b[A", "Up arrow key must encode as ESC[A");
    }
}

int main()
{
    TestColorsAndStyles();
    TestCursorAndErase();
    TestAlternateScreen();
    TestKoreanFullwidthAndSelection();
    TestScrollbackRingBuffer();
    TestOscTitleAndDsrOutput();

    if (g_Failures != 0)
    {
        std::cerr << "TerminalBufferCheck FAILED with " << g_Failures << " failure(s).\n";
        return 1;
    }

    std::cout << "TerminalBufferCheck PASSED.\n";
    return 0;
}
