#ifdef BAM_ENABLE_QT_EDITOR

#include "QtIconProvider.h"

#include <QFont>
#include <QFontDatabase>
#include <QPainter>
#include <QPixmap>

// Qt6 헤더 파싱 완료 후 엔진 헤더를 include해 Debug 매크로(#define new DBG_NEW) 충돌을 방지한다.
#include "PlatformPath.h"
#include "Logger.h"
#undef new

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace Editor
{
    namespace
    {
        bool g_FaLoadAttempted = false;
        QString g_FaSolidFamily;
        QString g_FaSolidStyle;

        QPixmap RenderGlyphPixmap(const QString& family, const QString& style, const QString& glyph, int pixelSize, const QColor& color)
        {
            constexpr qreal kDpr = 2.0;
            // Font Awesome 글리프가 폰트 크기보다 좌우·상하로 살짝 넓으므로 픽스맵에 안전 여백을 두고 내부에 맞춰 그려 잘림을 방지한다.
            const int dim = std::max(16, pixelSize + 4);
            const int glyphFontPx = std::max(10, static_cast<int>(std::lround(pixelSize * 0.82f)));
            QPixmap pixmap(static_cast<int>(dim * kDpr), static_cast<int>(dim * kDpr));
            pixmap.setDevicePixelRatio(kDpr);
            pixmap.fill(Qt::transparent);

            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setRenderHint(QPainter::TextAntialiasing, true);

            QFont font(family);
            if (!style.isEmpty())
                font.setStyleName(style);
            font.setWeight(QFont::Black);
            font.setPixelSize(glyphFontPx);
            painter.setFont(font);
            painter.setPen(color);
            painter.drawText(QRect(0, 0, dim, dim), Qt::AlignCenter, glyph);
            painter.end();
            return pixmap;
        }
    }

    bool QtIconProvider::EnsureFontsLoaded()
    {
        if (g_FaLoadAttempted)
            return !g_FaSolidFamily.isEmpty();

        g_FaLoadAttempted = true;

        // Solid-900과 Regular-400은 같은 패밀리 이름("Font Awesome 7 Free")을 공유하므로
        // Solid-900만 단독 등록해 DirectWrite가 Regular(400)로 폴백해 글리프가 비는 현상을 방지한다.
        const std::filesystem::path candidates[] = {
            Engine::PlatformPath::ResolveUri(L"Engine://Fonts/fontawesome-free-7.1.0-desktop/otfs/Font Awesome 7 Free-Solid-900.otf"),
            Engine::PlatformPath::GetEngineRoot() / L"Engine/Resources/Fonts/fontawesome-free-7.1.0-desktop/otfs/Font Awesome 7 Free-Solid-900.otf",
        };

        for (const auto& candidate : candidates)
        {
            std::error_code ec;
            if (candidate.empty() || !std::filesystem::exists(candidate, ec))
                continue;

            const QString pathStr = QString::fromStdWString(candidate.wstring());
            const int fontId = QFontDatabase::addApplicationFont(pathStr);
            if (fontId >= 0)
            {
                const QStringList families = QFontDatabase::applicationFontFamilies(fontId);
                if (!families.isEmpty())
                {
                    g_FaSolidFamily = families.front();
                    const QStringList styles = QFontDatabase::styles(g_FaSolidFamily);
                    if (styles.contains(QStringLiteral("Solid")))
                        g_FaSolidStyle = QStringLiteral("Solid");
                    else if (!styles.isEmpty())
                        g_FaSolidStyle = styles.front();

                    BAM_LOG(Info, "Editor", "Qt", "Loaded Font Awesome 7 Solid: family='{}', style='{}'",
                        g_FaSolidFamily.toStdString(), g_FaSolidStyle.toStdString());
                    return true;
                }
            }
        }

        BAM_LOG(Warn, "Editor", "Qt", "Font Awesome 7 Solid .otf not found; Qt footer/toolbar will use text fallback.");
        return false;
    }

    bool QtIconProvider::IsFontLoaded() noexcept
    {
        return !g_FaSolidFamily.isEmpty();
    }

    QString QtIconProvider::GetSolidFontFamily()
    {
        EnsureFontsLoaded();
        return g_FaSolidFamily;
    }

    QString QtIconProvider::GetSolidFontStyle()
    {
        EnsureFontsLoaded();
        return g_FaSolidStyle;
    }

    QIcon QtIconProvider::MakeFaIcon(
        const char* iconUtf8,
        int pixelSize,
        const QColor& normalColor,
        const QColor& activeColor,
        const QColor& disabledColor)
    {
        if (!iconUtf8 || iconUtf8[0] == '\0')
            return {};

        if (!EnsureFontsLoaded())
            return {};

        const QString glyph = QString::fromUtf8(iconUtf8);
        QIcon icon;
        icon.addPixmap(RenderGlyphPixmap(g_FaSolidFamily, g_FaSolidStyle, glyph, pixelSize, normalColor), QIcon::Normal, QIcon::Off);
        icon.addPixmap(RenderGlyphPixmap(g_FaSolidFamily, g_FaSolidStyle, glyph, pixelSize, activeColor), QIcon::Normal, QIcon::On);
        icon.addPixmap(RenderGlyphPixmap(g_FaSolidFamily, g_FaSolidStyle, glyph, pixelSize, activeColor), QIcon::Active, QIcon::Off);
        icon.addPixmap(RenderGlyphPixmap(g_FaSolidFamily, g_FaSolidStyle, glyph, pixelSize, activeColor), QIcon::Active, QIcon::On);
        icon.addPixmap(RenderGlyphPixmap(g_FaSolidFamily, g_FaSolidStyle, glyph, pixelSize, disabledColor), QIcon::Disabled, QIcon::Off);
        icon.addPixmap(RenderGlyphPixmap(g_FaSolidFamily, g_FaSolidStyle, glyph, pixelSize, disabledColor), QIcon::Disabled, QIcon::On);
        return icon;
    }
}

#endif // BAM_ENABLE_QT_EDITOR
