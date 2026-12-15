#include "TerminalBuffer.h"

extern "C"
{
#include <vterm.h>
}

#include <algorithm>
#include <cstring>

namespace Editor
{
    namespace
    {
        void AppendCodepointUtf8(std::uint32_t cp, std::string& out)
        {
            if (cp == 0 || cp > 0x10FFFFu)
                return;

            if (cp <= 0x7Fu)
            {
                out.push_back(static_cast<char>(cp));
            }
            else if (cp <= 0x7FFu)
            {
                out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            }
            else if (cp <= 0xFFFFu)
            {
                out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            }
            else
            {
                out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            }
        }

        VTermModifier ToVTermModifier(std::uint8_t mod)
        {
            int flags = VTERM_MOD_NONE;
            if (mod & TerminalMod_Shift) flags |= VTERM_MOD_SHIFT;
            if (mod & TerminalMod_Alt)   flags |= VTERM_MOD_ALT;
            if (mod & TerminalMod_Ctrl)  flags |= VTERM_MOD_CTRL;
            return static_cast<VTermModifier>(flags);
        }

        VTermKey ToVTermKey(ETerminalKey key)
        {
            switch (key)
            {
            case ETerminalKey::Enter:     return VTERM_KEY_ENTER;
            case ETerminalKey::Tab:       return VTERM_KEY_TAB;
            case ETerminalKey::Backspace: return VTERM_KEY_BACKSPACE;
            case ETerminalKey::Escape:    return VTERM_KEY_ESCAPE;
            case ETerminalKey::Up:        return VTERM_KEY_UP;
            case ETerminalKey::Down:      return VTERM_KEY_DOWN;
            case ETerminalKey::Left:      return VTERM_KEY_LEFT;
            case ETerminalKey::Right:     return VTERM_KEY_RIGHT;
            case ETerminalKey::Insert:    return VTERM_KEY_INS;
            case ETerminalKey::Delete:    return VTERM_KEY_DEL;
            case ETerminalKey::Home:      return VTERM_KEY_HOME;
            case ETerminalKey::End:       return VTERM_KEY_END;
            case ETerminalKey::PageUp:    return VTERM_KEY_PAGEUP;
            case ETerminalKey::PageDown:  return VTERM_KEY_PAGEDOWN;
            case ETerminalKey::F1:        return static_cast<VTermKey>(VTERM_KEY_FUNCTION(1));
            case ETerminalKey::F2:        return static_cast<VTermKey>(VTERM_KEY_FUNCTION(2));
            case ETerminalKey::F3:        return static_cast<VTermKey>(VTERM_KEY_FUNCTION(3));
            case ETerminalKey::F4:        return static_cast<VTermKey>(VTERM_KEY_FUNCTION(4));
            case ETerminalKey::F5:        return static_cast<VTermKey>(VTERM_KEY_FUNCTION(5));
            case ETerminalKey::F6:        return static_cast<VTermKey>(VTERM_KEY_FUNCTION(6));
            case ETerminalKey::F7:        return static_cast<VTermKey>(VTERM_KEY_FUNCTION(7));
            case ETerminalKey::F8:        return static_cast<VTermKey>(VTERM_KEY_FUNCTION(8));
            case ETerminalKey::F9:        return static_cast<VTermKey>(VTERM_KEY_FUNCTION(9));
            case ETerminalKey::F10:       return static_cast<VTermKey>(VTERM_KEY_FUNCTION(10));
            case ETerminalKey::F11:       return static_cast<VTermKey>(VTERM_KEY_FUNCTION(11));
            case ETerminalKey::F12:       return static_cast<VTermKey>(VTERM_KEY_FUNCTION(12));
            default:                      return VTERM_KEY_NONE;
            }
        }

        // Modern dark terminal 16-color ANSI palette (readable on dark editor background).
        constexpr TerminalColor kAnsiPalette16[16] = {
            { 30,  34,  42,  255 }, // 0  Black
            { 224, 108, 117, 255 }, // 1  Red
            { 152, 195, 121, 255 }, // 2  Green
            { 229, 192, 123, 255 }, // 3  Yellow
            { 97,  175, 239, 255 }, // 4  Blue
            { 198, 120, 221, 255 }, // 5  Magenta
            { 86,  182, 194, 255 }, // 6  Cyan
            { 215, 218, 224, 255 }, // 7  White
            { 92,  99,  112, 255 }, // 8  Bright Black
            { 244, 135, 143, 255 }, // 9  Bright Red
            { 177, 219, 146, 255 }, // 10 Bright Green
            { 242, 211, 152, 255 }, // 11 Bright Yellow
            { 130, 196, 250, 255 }, // 12 Bright Blue
            { 216, 151, 236, 255 }, // 13 Bright Magenta
            { 118, 208, 220, 255 }, // 14 Bright Cyan
            { 248, 250, 252, 255 }, // 15 Bright White
        };
    }

    TerminalBuffer::TerminalBuffer(std::uint16_t cols, std::uint16_t rows, std::size_t maxScrollback)
        : m_Cols(std::max<std::uint16_t>(cols, 2))
        , m_Rows(std::max<std::uint16_t>(rows, 1))
        , m_MaxScrollback(maxScrollback)
    {
        m_VTerm = vterm_new(static_cast<int>(m_Rows), static_cast<int>(m_Cols));
        vterm_set_utf8(m_VTerm, 1);

        vterm_output_set_callback(
            m_VTerm,
            [](const char* s, std::size_t len, void* user)
            {
                static_cast<TerminalBuffer*>(user)->OnOutput(s, len);
            },
            this
        );

        VTermState* state = vterm_obtain_state(m_VTerm);
        VTermColor fg{};
        VTermColor bg{};
        vterm_color_rgb(&fg, m_DefaultFg.R, m_DefaultFg.G, m_DefaultFg.B);
        vterm_color_rgb(&bg, m_DefaultBg.R, m_DefaultBg.G, m_DefaultBg.B);
        vterm_state_set_default_colors(state, &fg, &bg);
        for (int idx = 0; idx < 16; ++idx)
        {
            VTermColor pal{};
            vterm_color_rgb(&pal, kAnsiPalette16[idx].R, kAnsiPalette16[idx].G, kAnsiPalette16[idx].B);
            vterm_state_set_palette_color(state, idx, &pal);
        }

        m_Screen = vterm_obtain_screen(m_VTerm);
        vterm_screen_enable_altscreen(m_Screen, 1);

        static const VTermScreenCallbacks kCallbacks = {
            /* damage */      [](VTermRect, void* user) { return static_cast<TerminalBuffer*>(user)->OnDamage(); },
            /* moverect */    [](VTermRect, VTermRect, void* user) { return static_cast<TerminalBuffer*>(user)->OnDamage(); },
            /* movecursor */  [](VTermPos pos, VTermPos, int visible, void* user)
                              {
                                  return static_cast<TerminalBuffer*>(user)->OnMoveCursor(pos.row, pos.col, visible);
                              },
            /* settermprop */ [](VTermProp prop, VTermValue* val, void* user)
                              {
                                  return static_cast<TerminalBuffer*>(user)->OnSetTermProp(static_cast<int>(prop), val);
                              },
            /* bell */        [](void*) { return 1; },
            /* resize */      [](int, int, void* user) { return static_cast<TerminalBuffer*>(user)->OnDamage(); },
            /* sb_pushline */ [](int cols, const VTermScreenCell* cells, void* user)
                              {
                                  return static_cast<TerminalBuffer*>(user)->OnPushScrollbackLine(cols, cells);
                              },
            /* sb_popline */  [](int cols, VTermScreenCell* cells, void* user)
                              {
                                  return static_cast<TerminalBuffer*>(user)->OnPopScrollbackLine(cols, cells);
                              },
            /* sb_clear */    [](void* user)
                              {
                                  return static_cast<TerminalBuffer*>(user)->OnClearScrollback();
                              },
        };

        vterm_screen_set_callbacks(m_Screen, &kCallbacks, this);
        vterm_screen_reset(m_Screen, 1);
    }

    TerminalBuffer::~TerminalBuffer()
    {
        if (m_VTerm)
        {
            vterm_free(m_VTerm);
            m_VTerm = nullptr;
            m_Screen = nullptr;
        }
    }

    void TerminalBuffer::SetDefaultColors(TerminalColor fg, TerminalColor bg)
    {
        m_DefaultFg = fg;
        m_DefaultBg = bg;
        if (!m_VTerm)
            return;

        VTermState* state = vterm_obtain_state(m_VTerm);
        VTermColor vfg{};
        VTermColor vbg{};
        vterm_color_rgb(&vfg, fg.R, fg.G, fg.B);
        vterm_color_rgb(&vbg, bg.R, bg.G, bg.B);
        vterm_state_set_default_colors(state, &vfg, &vbg);
        ++m_DamageSerial;
    }

    void TerminalBuffer::Feed(std::string_view bytes)
    {
        if (!m_VTerm || bytes.empty())
            return;

        vterm_input_write(m_VTerm, bytes.data(), bytes.size());
        vterm_screen_flush_damage(m_Screen);
    }

    void TerminalBuffer::Resize(std::uint16_t cols, std::uint16_t rows)
    {
        const std::uint16_t clampedCols = std::max<std::uint16_t>(cols, 2);
        const std::uint16_t clampedRows = std::max<std::uint16_t>(rows, 1);
        if (!m_VTerm || (clampedCols == m_Cols && clampedRows == m_Rows))
            return;

        m_Cols = clampedCols;
        m_Rows = clampedRows;
        vterm_set_size(m_VTerm, static_cast<int>(m_Rows), static_cast<int>(m_Cols));
        vterm_screen_flush_damage(m_Screen);

        VTermPos pos{};
        vterm_state_get_cursorpos(vterm_obtain_state(m_VTerm), &pos);
        m_CursorRow = static_cast<std::uint16_t>(std::clamp(pos.row, 0, static_cast<int>(m_Rows) - 1));
        m_CursorCol = static_cast<std::uint16_t>(std::clamp(pos.col, 0, static_cast<int>(m_Cols) - 1));
        ++m_DamageSerial;
    }

    void TerminalBuffer::Clear()
    {
        m_Scrollback.clear();
        if (m_Screen)
        {
            vterm_screen_reset(m_Screen, 1);
        }
        m_CursorRow = 0;
        m_CursorCol = 0;
        m_AltScreen = false;
        ++m_DamageSerial;
    }

    void TerminalBuffer::ClearScrollback()
    {
        m_Scrollback.clear();
        ++m_DamageSerial;
    }

    void TerminalBuffer::SendKey(ETerminalKey key, std::uint8_t modifiers)
    {
        if (!m_VTerm || key == ETerminalKey::None)
            return;
        vterm_keyboard_key(m_VTerm, ToVTermKey(key), ToVTermModifier(modifiers));
    }

    void TerminalBuffer::SendUnichar(std::uint32_t codepoint, std::uint8_t modifiers)
    {
        if (!m_VTerm || codepoint == 0)
            return;
        vterm_keyboard_unichar(m_VTerm, codepoint, ToVTermModifier(modifiers));
    }

    void TerminalBuffer::SendPaste(std::string_view utf8Text)
    {
        if (!m_VTerm || utf8Text.empty())
            return;
        vterm_keyboard_start_paste(m_VTerm);
        m_PendingOutput.append(utf8Text.data(), utf8Text.size());
        vterm_keyboard_end_paste(m_VTerm);
    }

    std::string TerminalBuffer::ConsumePendingOutput()
    {
        std::string out;
        out.swap(m_PendingOutput);
        return out;
    }

    std::size_t TerminalBuffer::GetScrollbackCount() const noexcept
    {
        return m_AltScreen ? 0 : m_Scrollback.size();
    }

    std::size_t TerminalBuffer::GetTotalLineCount() const noexcept
    {
        return GetScrollbackCount() + static_cast<std::size_t>(m_Rows);
    }

    TerminalCell TerminalBuffer::ConvertVTermCell(const void* vtermCellPtr) const
    {
        const auto& src = *static_cast<const VTermScreenCell*>(vtermCellPtr);
        TerminalCell dst;
        dst.Width = static_cast<std::uint8_t>(std::max(0, static_cast<int>(src.width)));

        if (src.chars[0] != 0 && src.chars[0] != static_cast<std::uint32_t>(-1))
        {
            for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && src.chars[i] != 0; ++i)
            {
                AppendCodepointUtf8(src.chars[i], dst.Utf8);
            }
        }

        std::uint8_t style = TerminalCellStyle_None;
        if (src.attrs.bold)      style |= TerminalCellStyle_Bold;
        if (src.attrs.italic)    style |= TerminalCellStyle_Italic;
        if (src.attrs.underline) style |= TerminalCellStyle_Underline;
        if (src.attrs.reverse)   style |= TerminalCellStyle_Reverse;
        if (src.attrs.strike)    style |= TerminalCellStyle_Strike;
        dst.Style = style;

        VTermColor fg = src.fg;
        VTermColor bg = src.bg;

        if (VTERM_COLOR_IS_DEFAULT_FG(&fg))
        {
            dst.Foreground = m_DefaultFg;
        }
        else
        {
            vterm_screen_convert_color_to_rgb(m_Screen, &fg);
            dst.Foreground = { fg.rgb.red, fg.rgb.green, fg.rgb.blue, 255 };
        }

        if (VTERM_COLOR_IS_DEFAULT_BG(&bg))
        {
            dst.Background = m_DefaultBg;
        }
        else
        {
            vterm_screen_convert_color_to_rgb(m_Screen, &bg);
            dst.Background = { bg.rgb.red, bg.rgb.green, bg.rgb.blue, 255 };
        }

        if (src.attrs.reverse)
        {
            std::swap(dst.Foreground, dst.Background);
        }

        return dst;
    }

    TerminalCell TerminalBuffer::GetCell(std::size_t virtualRow, std::uint16_t col) const
    {
        TerminalCell empty;
        empty.Foreground = m_DefaultFg;
        empty.Background = m_DefaultBg;

        const std::size_t sbCount = GetScrollbackCount();
        if (virtualRow < sbCount)
        {
            const auto& line = m_Scrollback[virtualRow];
            if (col < line.Cells.size())
                return line.Cells[col];
            return empty;
        }

        const std::size_t screenRow = virtualRow - sbCount;
        if (!m_Screen || screenRow >= m_Rows || col >= m_Cols)
            return empty;

        VTermPos pos{};
        pos.row = static_cast<int>(screenRow);
        pos.col = static_cast<int>(col);

        VTermScreenCell cell{};
        if (vterm_screen_get_cell(m_Screen, pos, &cell) == 0)
            return empty;

        // Check if this cell is the trailing half of a wide (width==2) character in col-1.
        if (col > 0 && cell.chars[0] == static_cast<std::uint32_t>(-1))
        {
            empty.Width = 0;
            return empty;
        }

        return ConvertVTermCell(&cell);
    }

    std::string TerminalBuffer::ExtractText(std::size_t startRow, std::uint16_t startCol,
        std::size_t endRow, std::uint16_t endCol) const
    {
        const std::size_t totalLines = GetTotalLineCount();
        if (totalLines == 0 || m_Cols == 0)
            return {};

        startRow = std::min(startRow, totalLines - 1);
        endRow = std::min(endRow, totalLines - 1);
        startCol = std::min<std::uint16_t>(startCol, m_Cols - 1);
        endCol = std::min<std::uint16_t>(endCol, m_Cols - 1);

        if (startRow > endRow || (startRow == endRow && startCol > endCol))
        {
            std::swap(startRow, endRow);
            std::swap(startCol, endCol);
        }

        std::string result;
        for (std::size_t row = startRow; row <= endRow; ++row)
        {
            const std::uint16_t colBegin = (row == startRow) ? startCol : 0;
            const std::uint16_t colEnd = (row == endRow) ? endCol : static_cast<std::uint16_t>(m_Cols - 1);

            std::string lineText;
            for (std::uint16_t col = colBegin; col <= colEnd; ++col)
            {
                const TerminalCell cell = GetCell(row, col);
                if (cell.Width == 0)
                    continue; // 전각 문자 두 번째 셀 건너뜀
                if (cell.Utf8.empty())
                    lineText.push_back(' ');
                else
                    lineText.append(cell.Utf8);
            }

            while (!lineText.empty() && lineText.back() == ' ')
                lineText.pop_back();

            result.append(lineText);
            if (row < endRow)
                result.push_back('\n');
        }
        return result;
    }

    void TerminalBuffer::OnOutput(const char* bytes, std::size_t len)
    {
        if (bytes && len > 0)
            m_PendingOutput.append(bytes, len);
    }

    int TerminalBuffer::OnDamage()
    {
        ++m_DamageSerial;
        return 1;
    }

    int TerminalBuffer::OnMoveCursor(int row, int col, int visible)
    {
        m_CursorRow = static_cast<std::uint16_t>(std::clamp(row, 0, static_cast<int>(m_Rows) - 1));
        m_CursorCol = static_cast<std::uint16_t>(std::clamp(col, 0, static_cast<int>(m_Cols) - 1));
        m_CursorVisible = (visible != 0);
        ++m_DamageSerial;
        return 1;
    }

    int TerminalBuffer::OnSetTermProp(int prop, const void* valPtr)
    {
        const auto* val = static_cast<const VTermValue*>(valPtr);
        if (!val) return 0;

        switch (static_cast<VTermProp>(prop))
        {
        case VTERM_PROP_CURSORVISIBLE:
            m_CursorVisible = (val->boolean != 0);
            break;
        case VTERM_PROP_ALTSCREEN:
            m_AltScreen = (val->boolean != 0);
            break;
        case VTERM_PROP_TITLE:
            if (val->string.initial)
                m_Title.clear();
            if (val->string.str && val->string.len > 0)
                m_Title.append(val->string.str, val->string.len);
            break;
        case VTERM_PROP_CURSORSHAPE:
            switch (val->number)
            {
            case VTERM_PROP_CURSORSHAPE_UNDERLINE: m_CursorShape = ETerminalCursorShape::Underline; break;
            case VTERM_PROP_CURSORSHAPE_BAR_LEFT:  m_CursorShape = ETerminalCursorShape::BarLeft; break;
            default:                               m_CursorShape = ETerminalCursorShape::Block; break;
            }
            break;
        default:
            break;
        }
        ++m_DamageSerial;
        return 1;
    }

    int TerminalBuffer::OnPushScrollbackLine(int cols, const void* cellsPtr)
    {
        if (m_MaxScrollback == 0 || cols <= 0 || !cellsPtr)
            return 1;

        const auto* cells = static_cast<const VTermScreenCell*>(cellsPtr);
        ScrollbackLine line;
        line.Cells.reserve(static_cast<std::size_t>(cols));
        for (int c = 0; c < cols; ++c)
        {
            if (cells[c].chars[0] == static_cast<std::uint32_t>(-1))
            {
                TerminalCell cont;
                cont.Width = 0;
                cont.Foreground = m_DefaultFg;
                cont.Background = m_DefaultBg;
                line.Cells.push_back(std::move(cont));
            }
            else
            {
                line.Cells.push_back(ConvertVTermCell(&cells[c]));
            }
        }

        m_Scrollback.push_back(std::move(line));
        while (m_Scrollback.size() > m_MaxScrollback)
            m_Scrollback.pop_front();

        ++m_DamageSerial;
        return 1;
    }

    int TerminalBuffer::OnPopScrollbackLine(int cols, void* cellsPtr)
    {
        if (m_Scrollback.empty() || cols <= 0 || !cellsPtr)
            return 0;

        ScrollbackLine line = std::move(m_Scrollback.back());
        m_Scrollback.pop_back();

        auto* outCells = static_cast<VTermScreenCell*>(cellsPtr);
        for (int c = 0; c < cols; ++c)
        {
            std::memset(&outCells[c], 0, sizeof(VTermScreenCell));
            outCells[c].width = 1;
            vterm_color_rgb(&outCells[c].fg, m_DefaultFg.R, m_DefaultFg.G, m_DefaultFg.B);
            vterm_color_rgb(&outCells[c].bg, m_DefaultBg.R, m_DefaultBg.G, m_DefaultBg.B);
            outCells[c].fg.type = VTERM_COLOR_DEFAULT_FG;
            outCells[c].bg.type = VTERM_COLOR_DEFAULT_BG;

            if (static_cast<std::size_t>(c) < line.Cells.size())
            {
                const auto& src = line.Cells[static_cast<std::size_t>(c)];
                outCells[c].width = static_cast<char>(src.Width);
                if (src.Width == 0)
                {
                    outCells[c].chars[0] = static_cast<std::uint32_t>(-1);
                }
                else if (!src.Utf8.empty())
                {
                    // Decode first UTF-8 codepoint back into cell.
                    const auto* p = reinterpret_cast<const unsigned char*>(src.Utf8.data());
                    const std::size_t n = src.Utf8.size();
                    std::uint32_t cp = 0;
                    if ((p[0] & 0x80u) == 0)
                        cp = p[0];
                    else if ((p[0] & 0xE0u) == 0xC0u && n >= 2)
                        cp = ((p[0] & 0x1Fu) << 6) | (p[1] & 0x3Fu);
                    else if ((p[0] & 0xF0u) == 0xE0u && n >= 3)
                        cp = ((p[0] & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu);
                    else if ((p[0] & 0xF8u) == 0xF0u && n >= 4)
                        cp = ((p[0] & 0x07u) << 18) | ((p[1] & 0x3Fu) << 12) | ((p[2] & 0x3Fu) << 6) | (p[3] & 0x3Fu);
                    outCells[c].chars[0] = cp;
                }
                vterm_color_rgb(&outCells[c].fg, src.Foreground.R, src.Foreground.G, src.Foreground.B);
                vterm_color_rgb(&outCells[c].bg, src.Background.R, src.Background.G, src.Background.B);
                outCells[c].attrs.bold = (src.Style & TerminalCellStyle_Bold) ? 1u : 0u;
                outCells[c].attrs.italic = (src.Style & TerminalCellStyle_Italic) ? 1u : 0u;
                outCells[c].attrs.underline = (src.Style & TerminalCellStyle_Underline) ? 1u : 0u;
                outCells[c].attrs.reverse = (src.Style & TerminalCellStyle_Reverse) ? 1u : 0u;
                outCells[c].attrs.strike = (src.Style & TerminalCellStyle_Strike) ? 1u : 0u;
            }
        }
        ++m_DamageSerial;
        return 1;
    }

    int TerminalBuffer::OnClearScrollback()
    {
        m_Scrollback.clear();
        ++m_DamageSerial;
        return 1;
    }
}
