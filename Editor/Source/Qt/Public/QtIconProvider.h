#pragma once

#ifdef BAM_ENABLE_QT_EDITOR

#include <QColor>
#include <QIcon>
#include <QString>

namespace Editor
{
    // 프로젝트 내장 Font Awesome 7(.otf)을 Qt QFontDatabase에 1회 등록하고
    // QAction/QToolButton/QTreeWidgetItem 등에 바로 쓸 수 있는 HiDPI QIcon을 생성한다.
    class QtIconProvider final
    {
    public:
        static bool EnsureFontsLoaded();
        [[nodiscard]] static bool IsFontLoaded() noexcept;
        [[nodiscard]] static QString GetSolidFontFamily();
        [[nodiscard]] static QString GetSolidFontStyle();

        [[nodiscard]] static QIcon MakeFaIcon(
            const char* iconUtf8,
            int pixelSize = 14,
            const QColor& normalColor = QColor(224, 224, 228),
            const QColor& activeColor = QColor(78, 168, 255),
            const QColor& disabledColor = QColor(112, 112, 118));
    };
}

#endif // BAM_ENABLE_QT_EDITOR
