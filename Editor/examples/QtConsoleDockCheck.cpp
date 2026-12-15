#ifdef BAM_ENABLE_QT_EDITOR

#include "QtConsoleDockWidget.h"

#include <QApplication>
#include <QString>

#include <iostream>

namespace
{
    bool Check(bool condition, const char* message)
    {
        if (!condition)
            std::cerr << "[QtConsoleDockCheck] FAILED: " << message << '\n';
        return condition;
    }

    Engine::LogEntry MakeEntry(Engine::ELogLevel level, const char* source, const char* category, const char* message)
    {
        Engine::LogEntry entry;
        entry.Level = level;
        entry.Source = source;
        entry.Category = category;
        entry.Message = message;
        entry.FileName = "Test.cpp";
        entry.Line = 42;
        return entry;
    }
}

int main(int argc, char* argv[])
{
    using Editor::QtConsoleDockWidget;
    using Engine::ELogLevel;

    QApplication app(argc, argv);
    QtConsoleDockWidget console;

    // 1. 연속 중복 로그 접기 및 해제 검증
    console.AppendEntry(MakeEntry(ELogLevel::Info, "Engine", "Render", "렌더러 초기화 완료"));
    console.AppendEntry(MakeEntry(ELogLevel::Info, "Engine", "Render", "렌더러 초기화 완료"));
    console.AppendEntry(MakeEntry(ELogLevel::Warn, "Editor", "Asset", "누락된 텍스처 경고"));

    if (!Check(console.GetTotalEntryCount() == 3 && console.GetVisibleRowCount() == 2,
               "Consecutive duplicate entries must collapse when CollapseDuplicates is enabled."))
        return 1;

    console.SetCollapseDuplicates(false);
    if (!Check(console.GetVisibleRowCount() == 3,
               "Disabling CollapseDuplicates must expand all matching rows."))
        return 2;
    console.SetCollapseDuplicates(true);

    // 2. 레벨 필터 검증
    console.SetLevelEnabled(ELogLevel::Warn, false);
    if (!Check(console.GetVisibleRowCount() == 1,
               "Disabling Warn level must hide warning entries."))
        return 3;
    console.SetLevelEnabled(ELogLevel::Warn, true);

    // 3. 한글 UTF-8 검색 필터 검증
    console.SetSearchFilter(QStringLiteral("렌더러"));
    if (!Check(console.GetVisibleRowCount() == 1,
               "Korean search filter must match UTF-8 log messages."))
        return 4;
    console.SetSearchFilter(QString());

    // 4. Source 필터 검증
    console.SetSourceFilter(QStringLiteral("Editor"));
    if (!Check(console.GetVisibleRowCount() == 1,
               "Source filter must show only entries from selected source."))
        return 5;
    console.SetSourceFilter(QString());

    // 5. ClearLog 검증
    console.ClearLog();
    if (!Check(console.GetTotalEntryCount() == 0 && console.GetVisibleRowCount() == 0,
               "ClearLog must empty both stored items and visible rows."))
        return 6;

    // 6. 링 버퍼 최대 보관 개수(kMaxEntries = 1000) 유지 검증
    Engine::LogBatch bulk;
    for (int i = 0; i < 1050; ++i)
        bulk.Entries.push_back(MakeEntry(ELogLevel::Info, "Engine", "Bulk", "msg"));
    console.AppendBatch(bulk);
    if (!Check(console.GetTotalEntryCount() == QtConsoleDockWidget::kMaxEntries,
               "Console ring buffer must cap stored entries at kMaxEntries (1000)."))
        return 7;

    std::cout << "[QtConsoleDockCheck] All 7 checks passed.\n";
    return 0;
}

#endif // BAM_ENABLE_QT_EDITOR
