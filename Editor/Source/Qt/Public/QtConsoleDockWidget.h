#pragma once

#ifdef BAM_ENABLE_QT_EDITOR

#include <QDockWidget>
#include <QFont>
#include <QString>

#include "LogEntry.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <set>
#include <string>
#include <vector>

class QComboBox;
class QEvent;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QSplitter;
class QStackedWidget;
class QToolButton;
class QTreeWidget;

namespace Editor
{
    // Q4-1 첫 이관 패널: 기존 ImGui ConsolePanel의 기능을 Qt QDockWidget으로 완전 대체한다.
    // - 한글 IME 검색창(플레이스홀더·X 클리어·Escape 리셋), 레벨/소스 필터, 연속 중복 접기,
    //   자동 스크롤, 상세 뷰(QSplitter), 빈 상태 안내(Empty State), 복사, UIScale·언어 즉시 반영.
    // - AUTOMOC OFF / Q_OBJECT 미사용 정책을 따른다.
    class QtConsoleDockWidget final : public QDockWidget
    {
    public:
        static constexpr std::size_t kMaxEntries = 1000;
        static constexpr std::uint32_t kMaxRepeatCount = 999;

        explicit QtConsoleDockWidget(QWidget* parent = nullptr);
        ~QtConsoleDockWidget() override = default;

        void DrainLogger();
        void AppendBatch(const Engine::LogBatch& batch);
        void AppendEntry(const Engine::LogEntry& entry);
        void ClearLog();

        void SetSearchFilter(const QString& text);
        void SetLevelEnabled(Engine::ELogLevel level, bool enabled);
        void SetCollapseDuplicates(bool collapse);
        void SetAutoScroll(bool autoScroll);
        void SetSourceFilter(const QString& source);

        void RefreshLocalizedTexts();
        void ApplyUIScale(const QFont& shellFont, int iconPx);

        [[nodiscard]] std::size_t GetTotalEntryCount() const noexcept { return m_Items.size(); }
        [[nodiscard]] std::size_t GetVisibleRowCount() const noexcept { return m_VisibleRows.size(); }
        [[nodiscard]] QString GetSelectedDetailText() const;
        [[nodiscard]] QString GetSearchFilterText() const;

    protected:
        bool eventFilter(QObject* watched, QEvent* event) override;

    private:
        struct ConsoleItem
        {
            Engine::LogEntry Entry;
            QString TimeText;
            QString SingleLineMessage;
            QString FullDetailText;
        };

        struct VisibleRow
        {
            std::size_t ItemIndex = 0;
            std::uint32_t RepeatCount = 1;
            bool CountCapped = false;
        };

        static QString ResolveLocalizedText(const char* key, const char* fallback);
        static QString FormatTimestamp(const std::chrono::system_clock::time_point& tp);
        static QString LevelLabel(Engine::ELogLevel level);
        static QColor LevelColor(Engine::ELogLevel level);

        void RebuildSourceCombo();
        void RebuildVisibleRows();
        void UpdateDetailForCurrentSelection();
        void CopySelectionOrAllToClipboard();

    private:
        std::deque<ConsoleItem> m_Items;
        std::vector<VisibleRow> m_VisibleRows;
        std::set<std::string> m_KnownSources;

        std::array<bool, 5> m_ShowLevels{ true, true, true, true, true };
        bool m_CollapseDuplicates = true;
        bool m_AutoScroll = true;
        QString m_SearchText;
        QString m_SourceFilter;

        std::uint64_t m_DroppedCount = 0;
        std::uint64_t m_EvictedCount = 0;

        QToolButton* m_ClearBtn = nullptr;
        QToolButton* m_AutoScrollBtn = nullptr;
        QToolButton* m_CollapseBtn = nullptr;
        QToolButton* m_CopyBtn = nullptr;
        std::array<QToolButton*, 5> m_LevelButtons{};
        QComboBox* m_SourceCombo = nullptr;
        QLineEdit* m_SearchEdit = nullptr;
        QLabel* m_StatusLabel = nullptr;

        QSplitter* m_Splitter = nullptr;
        QStackedWidget* m_ListStack = nullptr;
        QTreeWidget* m_LogTree = nullptr;
        QLabel* m_EmptyStateLabel = nullptr;
        QPlainTextEdit* m_DetailEdit = nullptr;
    };
}

#endif // BAM_ENABLE_QT_EDITOR
