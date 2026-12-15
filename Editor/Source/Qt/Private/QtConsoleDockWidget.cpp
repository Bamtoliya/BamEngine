#ifdef BAM_ENABLE_QT_EDITOR

#include "QtConsoleDockWidget.h"
#include "QtIconProvider.h"

#include <QApplication>
#include <QBrush>
#include <QClipboard>
#include <QComboBox>
#include <QEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPen>
#include <QPlainTextEdit>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

// Qt6 헤더 파싱 완료 후 엔진/에디터 헤더를 include해 Debug 매크로(#define new DBG_NEW) 충돌을 방지한다.
#include "LocalizationManager.h"
#include "Logger.h"
#include "IconsFontAwesome7.h"
#undef new

#include <algorithm>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace Editor
{
    namespace
    {
        constexpr int kRoleItemIndex   = Qt::UserRole;
        constexpr int kRoleLevel       = Qt::UserRole + 1;
        constexpr int kRoleTimeText    = Qt::UserRole + 2;
        constexpr int kRoleCategory    = Qt::UserRole + 3;
        constexpr int kRoleRepeatCount = Qt::UserRole + 4;
        constexpr int kRoleRepeatCap   = Qt::UserRole + 5;

        std::size_t LevelToIndex(Engine::ELogLevel level) noexcept
        {
            const auto idx = static_cast<std::size_t>(level);
            return idx < 5 ? idx : 1;
        }

        const char* LevelKeySuffix(Engine::ELogLevel level) noexcept
        {
            switch (level)
            {
            case Engine::ELogLevel::Trace: return "Trace";
            case Engine::ELogLevel::Info:  return "Info";
            case Engine::ELogLevel::Warn:  return "Warn";
            case Engine::ELogLevel::Error: return "Error";
            case Engine::ELogLevel::Fatal: return "Fatal";
            default:                       return "Info";
            }
        }

        const char* LevelFaGlyph(Engine::ELogLevel level) noexcept
        {
            switch (level)
            {
            case Engine::ELogLevel::Trace: return ICON_FA_CODE;
            case Engine::ELogLevel::Info:  return ICON_FA_CIRCLE_INFO;
            case Engine::ELogLevel::Warn:  return ICON_FA_TRIANGLE_EXCLAMATION;
            case Engine::ELogLevel::Error: return ICON_FA_CIRCLE_XMARK;
            case Engine::ELogLevel::Fatal: return ICON_FA_SKULL;
            default:                       return ICON_FA_CIRCLE_INFO;
            }
        }

        const char* CategoryFaGlyph(std::string_view cat) noexcept
        {
            if (cat == "Asset") return ICON_FA_FOLDER;
            if (cat == "Render" || cat == "Renderer" || cat == "RHI") return ICON_FA_IMAGE;
            if (cat == "Shader" || cat == "ShaderCompiler") return ICON_FA_FIRE;
            if (cat == "Audio" || cat == "AudioManager" || cat == "AudioSystem" || cat == "AudioClip") return ICON_FA_VOLUME_HIGH;
            if (cat == "Application" || cat == "Window" || cat == "Workspace" || cat == "Document") return ICON_FA_DESKTOP;
            if (cat == "HotReload") return ICON_FA_ARROWS_ROTATE;
            if (cat == "Graph" || cat == "GraphSystem" || cat == "BlueprintLog") return ICON_FA_DIAGRAM_PROJECT;
            if (cat == "Localization") return ICON_FA_LANGUAGE;
            if (cat == "Scene" || cat == "SceneManager") return ICON_FA_CUBES;
            if (cat == "Module" || cat == "ModuleManager") return ICON_FA_PUZZLE_PIECE;
            return ICON_FA_TAG;
        }

        QColor LevelBadgeColor(Engine::ELogLevel level) noexcept
        {
            switch (level)
            {
            case Engine::ELogLevel::Trace: return QColor(140, 140, 148);
            case Engine::ELogLevel::Info:  return QColor(102, 217, 128);
            case Engine::ELogLevel::Warn:  return QColor(255, 204, 64);
            case Engine::ELogLevel::Error: return QColor(255, 102, 102);
            case Engine::ELogLevel::Fatal: return QColor(255, 76, 150);
            default:                       return QColor(102, 217, 128);
            }
        }

        QString LocalizedLevelName(Engine::ELogLevel level)
        {
            const std::string key = std::string("LogLevel.") + LevelKeySuffix(level);
            if (Engine::LocalizationManager::IsCreated())
            {
                const std::string localized = Engine::LocalizationManager::Get().GetText(key);
                if (!localized.empty() && localized != key)
                    return QString::fromUtf8(localized.c_str(), static_cast<qsizetype>(localized.size()));
            }
            return QString::fromLatin1(LevelKeySuffix(level));
        }

        QFont MakeFaSolidFont(int pixelSize)
        {
            QFont f(QtIconProvider::GetSolidFontFamily());
            const QString style = QtIconProvider::GetSolidFontStyle();
            if (!style.isEmpty())
                f.setStyleName(style);
            f.setWeight(QFont::Black);
            f.setPixelSize(std::max(10, pixelSize));
            return f;
        }

        // 기존 ImGui ConsolePanel의 배지 디자인(둥근 레벨 배지 + 회색 시각, 네이비 카테고리 배지,
        // 레벨 색상 메시지 + [xN] 배지, 우측 흐린 소스 경로)을 QPainter로 동일하게 렌더링한다.
        class QtConsoleItemDelegate final : public QStyledItemDelegate
        {
        public:
            explicit QtConsoleItemDelegate(QObject* parent = nullptr)
                : QStyledItemDelegate(parent)
            {
            }

            QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
            {
                QSize s = QStyledItemDelegate::sizeHint(option, index);
                const int minH = std::max(24, option.fontMetrics.height() + 8);
                s.setHeight(std::max(s.height(), minH));
                return s;
            }

            void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
            {
                painter->save();
                painter->setRenderHint(QPainter::Antialiasing, true);
                painter->setRenderHint(QPainter::TextAntialiasing, true);

                // 선택 / 교차 행 배경
                if (option.state & QStyle::State_Selected)
                {
                    painter->fillRect(option.rect, QColor(56, 114, 184, 130));
                }
                else if (index.row() % 2 == 1)
                {
                    painter->fillRect(option.rect, QColor(36, 36, 40));
                }
                else
                {
                    painter->fillRect(option.rect, QColor(28, 28, 32));
                }

                // 하단 미세 구분선
                painter->setPen(QColor(46, 46, 52));
                painter->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());

                const auto level = static_cast<Engine::ELogLevel>(index.data(kRoleLevel).toInt());
                const QColor levelColor = LevelBadgeColor(level);
                const QFont baseFont = option.font;
                const QFontMetrics fm(baseFont);
                const int fontPx = baseFont.pixelSize() > 0 ? baseFont.pixelSize() : std::max(12, fm.height() - 2);
                const bool hasFa = !QtIconProvider::GetSolidFontFamily().isEmpty();
                const QFont faFont = hasFa ? MakeFaSolidFont(std::max(10, fontPx - 1)) : baseFont;
                const QFontMetrics faFm(faFont);

                const QRect cell = option.rect.adjusted(5, 2, -5, -2);
                const int badgeH = std::min(cell.height(), fm.height() + 4);
                const int badgeY = cell.top() + (cell.height() - badgeH) / 2;

                if (index.column() == 0)
                {
                    // ── 컬럼 0: [FA 아이콘 + 레벨명] 둥근 배지 + 회색 시각 ──
                    const QString lvlText = LocalizedLevelName(level);
                    const QString iconStr = hasFa ? QString::fromUtf8(LevelFaGlyph(level)) : QString();
                    const int iconW = hasFa ? faFm.horizontalAdvance(iconStr) : 0;
                    const int textW = fm.horizontalAdvance(lvlText);
                    const int padX = 6;
                    const int gap = hasFa ? 4 : 0;
                    const int badgeW = std::min(cell.width(), padX * 2 + iconW + gap + textW);
                    const QRectF badgeRect(cell.left(), badgeY, badgeW, badgeH);

                    QColor bg = levelColor;
                    bg.setAlpha(42);
                    QColor border = levelColor;
                    border.setAlpha(155);
                    painter->setBrush(bg);
                    painter->setPen(QPen(border, 1.0));
                    painter->drawRoundedRect(badgeRect, 4.0, 4.0);

                    int curX = cell.left() + padX;
                    if (hasFa)
                    {
                        painter->setFont(faFont);
                        painter->setPen(levelColor);
                        painter->drawText(QRect(curX, badgeY, iconW + 2, badgeH), Qt::AlignVCenter | Qt::AlignLeft, iconStr);
                        curX += iconW + gap;
                    }
                    painter->setFont(baseFont);
                    painter->setPen(levelColor);
                    painter->drawText(QRect(curX, badgeY, std::max(0, badgeW - (curX - cell.left()) - padX), badgeH),
                        Qt::AlignVCenter | Qt::AlignLeft, lvlText);

                    // 오른쪽 회색 시각 (07:18:45)
                    const int timeX = cell.left() + badgeW + 6;
                    const int timeW = cell.right() - timeX;
                    if (timeW > 12)
                    {
                        const QString timeStr = fm.elidedText(index.data(kRoleTimeText).toString(), Qt::ElideRight, timeW);
                        painter->setPen(QColor(130, 130, 140));
                        painter->drawText(QRect(timeX, cell.top(), timeW, cell.height()), Qt::AlignVCenter | Qt::AlignLeft, timeStr);
                    }
                }
                else if (index.column() == 1)
                {
                    // ── 컬럼 1: [FA 카테고리 아이콘 + 카테고리명] 네이비 둥근 배지 ──
                    const QString catStr = index.data(kRoleCategory).toString();
                    const std::string catUtf8 = catStr.toStdString();
                    const QString iconStr = hasFa ? QString::fromUtf8(CategoryFaGlyph(catUtf8)) : QString();
                    const int iconW = hasFa ? faFm.horizontalAdvance(iconStr) : 0;
                    const int padX = 6;
                    const int gap = hasFa ? 5 : 0;
                    const int availTextW = std::max(8, cell.width() - padX * 2 - iconW - gap);
                    const QString elidedCat = fm.elidedText(catStr, Qt::ElideRight, availTextW);
                    const int badgeW = std::min(cell.width(), padX * 2 + iconW + gap + fm.horizontalAdvance(elidedCat));
                    const QRectF badgeRect(cell.left(), badgeY, badgeW, badgeH);

                    painter->setBrush(QColor(52, 92, 148, 72));
                    painter->setPen(QPen(QColor(102, 152, 218, 155), 1.0));
                    painter->drawRoundedRect(badgeRect, 4.0, 4.0);

                    int curX = cell.left() + padX;
                    if (hasFa)
                    {
                        painter->setFont(faFont);
                        painter->setPen(QColor(175, 208, 248));
                        painter->drawText(QRect(curX, badgeY, iconW + 2, badgeH), Qt::AlignVCenter | Qt::AlignLeft, iconStr);
                        curX += iconW + gap;
                    }
                    painter->setFont(baseFont);
                    painter->setPen(QColor(220, 226, 238));
                    painter->drawText(QRect(curX, badgeY, std::max(0, cell.left() + badgeW - curX - padX), badgeH),
                        Qt::AlignVCenter | Qt::AlignLeft, elidedCat);
                }
                else if (index.column() == 2)
                {
                    // ── 컬럼 2: [×N] 중복 배지 + 레벨 색상 메시지 ──
                    int curX = cell.left();
                    const std::uint32_t repeatCount = index.data(kRoleRepeatCount).toUInt();
                    const bool capped = index.data(kRoleRepeatCap).toBool();
                    if (repeatCount > 1)
                    {
                        const QString repStr = QStringLiteral("×%1%2").arg(repeatCount).arg(capped ? QStringLiteral("+") : QString());
                        const int repW = fm.horizontalAdvance(repStr) + 10;
                        const QRectF repRect(curX, badgeY, repW, badgeH);
                        painter->setBrush(QColor(82, 86, 98, 140));
                        painter->setPen(QPen(QColor(138, 142, 156, 180), 1.0));
                        painter->drawRoundedRect(repRect, 4.0, 4.0);
                        painter->setFont(baseFont);
                        painter->setPen(QColor(235, 238, 246));
                        painter->drawText(repRect, Qt::AlignCenter, repStr);
                        curX += repW + 6;
                    }

                    const int msgW = std::max(0, cell.right() - curX);
                    const QString msg = fm.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, msgW);
                    painter->setFont(baseFont);
                    painter->setPen(levelColor);
                    painter->drawText(QRect(curX, cell.top(), msgW, cell.height()), Qt::AlignVCenter | Qt::AlignLeft, msg);
                }
                else
                {
                    // ── 컬럼 3: 흐린 회색 소스 파일 경로 ──
                    const QString src = fm.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, cell.width());
                    painter->setFont(baseFont);
                    painter->setPen(QColor(115, 118, 128));
                    painter->drawText(cell, Qt::AlignVCenter | Qt::AlignLeft, src);
                }

                painter->restore();
            }
        };

        QToolButton* MakeConsoleToolButton(QWidget* parent, const char* faGlyph, const QString& fallbackText, bool checkable)
        {
            auto* btn = new QToolButton(parent);
            btn->setAttribute(Qt::WA_AlwaysShowToolTips, true);
            btn->setCheckable(checkable);
            btn->setAutoRaise(true);
            btn->setMinimumSize(26, 24);
            btn->setIconSize(QSize(16, 16));
            btn->setStyleSheet(QStringLiteral(
                "QToolButton { padding: 2px 6px; border-radius: 3px; color: #F0F0F5; }"
                "QToolButton:hover { background-color: rgba(255, 255, 255, 28); }"
                "QToolButton:checked { background-color: rgba(56, 128, 214, 150); }"));

            const QIcon icon = QtIconProvider::MakeFaIcon(faGlyph, 15, QColor(240, 240, 246), QColor(110, 205, 255), QColor(120, 120, 128));
            if (!icon.isNull())
            {
                btn->setIcon(icon);
                btn->setToolButtonStyle(Qt::ToolButtonIconOnly);
            }
            else
            {
                btn->setText(fallbackText);
                btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
            }
            return btn;
        }
    }

    QtConsoleDockWidget::QtConsoleDockWidget(QWidget* parent)
        : QDockWidget(parent)
    {
        setObjectName(QStringLiteral("QtConsoleDock"));
        setAllowedAreas(Qt::AllDockWidgetAreas);
        setAttribute(Qt::WA_AlwaysShowToolTips, true);

        auto* root = new QWidget(this);
        auto* mainLayout = new QVBoxLayout(root);
        mainLayout->setContentsMargins(6, 6, 6, 6);
        mainLayout->setSpacing(4);

        // ── 상단 옵션 + 필터 + 검색 바 ──
        auto* topRow = new QHBoxLayout();
        topRow->setContentsMargins(0, 0, 0, 0);
        topRow->setSpacing(4);

        m_ClearBtn = MakeConsoleToolButton(root, ICON_FA_TRASH, QStringLiteral("Clear"), false);
        QObject::connect(m_ClearBtn, &QToolButton::clicked, this, [this]() { ClearLog(); });
        topRow->addWidget(m_ClearBtn);

        m_AutoScrollBtn = MakeConsoleToolButton(root, ICON_FA_ANGLES_DOWN, QStringLiteral("Auto"), true);
        m_AutoScrollBtn->setChecked(m_AutoScroll);
        QObject::connect(m_AutoScrollBtn, &QToolButton::toggled, this, [this](bool checked) { SetAutoScroll(checked); });
        topRow->addWidget(m_AutoScrollBtn);

        m_CollapseBtn = MakeConsoleToolButton(root, ICON_FA_LAYER_GROUP, QStringLiteral("Collapse"), true);
        m_CollapseBtn->setChecked(m_CollapseDuplicates);
        QObject::connect(m_CollapseBtn, &QToolButton::toggled, this, [this](bool checked) { SetCollapseDuplicates(checked); });
        topRow->addWidget(m_CollapseBtn);

        m_CopyBtn = MakeConsoleToolButton(root, ICON_FA_COPY, QStringLiteral("Copy"), false);
        QObject::connect(m_CopyBtn, &QToolButton::clicked, this, [this]() { CopySelectionOrAllToClipboard(); });
        topRow->addWidget(m_CopyBtn);

        constexpr Engine::ELogLevel kLevels[5] = {
            Engine::ELogLevel::Trace, Engine::ELogLevel::Info, Engine::ELogLevel::Warn,
            Engine::ELogLevel::Error, Engine::ELogLevel::Fatal
        };
        for (std::size_t i = 0; i < 5; ++i)
        {
            auto* lvlBtn = new QToolButton(root);
            lvlBtn->setAttribute(Qt::WA_AlwaysShowToolTips, true);
            lvlBtn->setCheckable(true);
            lvlBtn->setChecked(true);
            lvlBtn->setAutoRaise(true);
            lvlBtn->setText(LevelLabel(kLevels[i]));
            const QColor col = LevelColor(kLevels[i]);
            lvlBtn->setStyleSheet(QStringLiteral(
                "QToolButton { padding: 2px 7px; border-radius: 3px; color: %1; }"
                "QToolButton:hover { background-color: rgba(255, 255, 255, 24); }"
                "QToolButton:checked { background-color: rgba(255, 255, 255, 32); }"
                "QToolButton:!checked { color: #6E6E78; }").arg(col.name()));
            const Engine::ELogLevel level = kLevels[i];
            QObject::connect(lvlBtn, &QToolButton::toggled, this, [this, level](bool checked)
            {
                SetLevelEnabled(level, checked);
            });
            m_LevelButtons[i] = lvlBtn;
            topRow->addWidget(lvlBtn);
        }

        m_SourceCombo = new QComboBox(root);
        m_SourceCombo->setMinimumWidth(110);
        m_SourceCombo->addItem(QStringLiteral("All"), QString());
        QObject::connect(m_SourceCombo, &QComboBox::currentIndexChanged, this, [this](int idx)
        {
            if (idx >= 0 && m_SourceCombo)
                SetSourceFilter(m_SourceCombo->itemData(idx).toString());
        });
        topRow->addWidget(m_SourceCombo);

        m_SearchEdit = new QLineEdit(root);
        m_SearchEdit->setClearButtonEnabled(true);
        m_SearchEdit->installEventFilter(this);
        QObject::connect(m_SearchEdit, &QLineEdit::textChanged, this, [this](const QString& text)
        {
            SetSearchFilter(text);
        });
        topRow->addWidget(m_SearchEdit, 1);

        m_StatusLabel = new QLabel(root);
        m_StatusLabel->setStyleSheet(QStringLiteral("color: #A8A8B2; padding: 0px 4px;"));
        topRow->addWidget(m_StatusLabel);

        mainLayout->addLayout(topRow);

        // ── 중앙 로그 테이블 (시간/레벨 | 카테고리 | 메시지 | 소스) + Empty State + 하단 상세 뷰 ──
        m_Splitter = new QSplitter(Qt::Vertical, root);

        m_ListStack = new QStackedWidget(m_Splitter);

        m_LogTree = new QTreeWidget(m_ListStack);
        m_LogTree->setRootIsDecorated(false);
        m_LogTree->setUniformRowHeights(true);
        m_LogTree->setSelectionMode(QAbstractItemView::SingleSelection);
        m_LogTree->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_LogTree->setColumnCount(4);
        m_LogTree->setItemDelegate(new QtConsoleItemDelegate(m_LogTree));
        m_LogTree->setStyleSheet(QStringLiteral(
            "QTreeWidget { background-color: #1C1C20; border: 1px solid #34343B; outline: 0; }"
            "QHeaderView::section { background-color: #2A2A30; color: #DCDCE4; border: none; "
            "border-right: 1px solid #3C3C44; border-bottom: 1px solid #3C3C44; padding: 4px 8px; }"));
        m_LogTree->header()->setStretchLastSection(false);
        m_LogTree->header()->setSectionResizeMode(0, QHeaderView::Interactive);
        m_LogTree->header()->setSectionResizeMode(1, QHeaderView::Interactive);
        m_LogTree->header()->setSectionResizeMode(2, QHeaderView::Stretch);
        m_LogTree->header()->setSectionResizeMode(3, QHeaderView::Interactive);
        m_LogTree->header()->resizeSection(0, 136);
        m_LogTree->header()->resizeSection(1, 118);
        m_LogTree->header()->resizeSection(3, 170);
        QObject::connect(m_LogTree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem*, QTreeWidgetItem*)
        {
            UpdateDetailForCurrentSelection();
        });
        m_ListStack->addWidget(m_LogTree);

        m_EmptyStateLabel = new QLabel(m_ListStack);
        m_EmptyStateLabel->setAlignment(Qt::AlignCenter);
        m_EmptyStateLabel->setStyleSheet(QStringLiteral("color: #8C8C96;"));
        m_ListStack->addWidget(m_EmptyStateLabel);

        m_DetailEdit = new QPlainTextEdit(m_Splitter);
        m_DetailEdit->setReadOnly(true);
        m_DetailEdit->setMaximumHeight(180);

        m_Splitter->addWidget(m_ListStack);
        m_Splitter->addWidget(m_DetailEdit);
        m_Splitter->setStretchFactor(0, 3);
        m_Splitter->setStretchFactor(1, 1);
        mainLayout->addWidget(m_Splitter, 1);

        setWidget(root);
        RefreshLocalizedTexts();
        RebuildVisibleRows();
    }

    QString QtConsoleDockWidget::ResolveLocalizedText(const char* key, const char* fallback)
    {
        if (key && key[0] != '\0' && Engine::LocalizationManager::IsCreated())
        {
            const std::string text = Engine::LocalizationManager::Get().GetText(key);
            if (!text.empty() && text != key)
                return QString::fromUtf8(text.c_str(), static_cast<qsizetype>(text.size()));
        }
        return QString::fromUtf8(fallback ? fallback : (key ? key : ""));
    }

    QString QtConsoleDockWidget::FormatTimestamp(const std::chrono::system_clock::time_point& tp)
    {
        if (tp.time_since_epoch().count() == 0)
            return QStringLiteral("--:--:--");

        const std::time_t tt = std::chrono::system_clock::to_time_t(tp);
        std::tm localTm{};
#ifdef _WIN32
        localtime_s(&localTm, &tt);
#else
        localtime_r(&tt, &localTm);
#endif
        std::ostringstream oss;
        oss << std::setfill('0')
            << std::setw(2) << localTm.tm_hour << ':'
            << std::setw(2) << localTm.tm_min << ':'
            << std::setw(2) << localTm.tm_sec;
        return QString::fromStdString(oss.str());
    }

    QString QtConsoleDockWidget::LevelLabel(Engine::ELogLevel level)
    {
        return LocalizedLevelName(level);
    }

    QColor QtConsoleDockWidget::LevelColor(Engine::ELogLevel level)
    {
        return LevelBadgeColor(level);
    }

    void QtConsoleDockWidget::DrainLogger()
    {
        const Engine::LogBatch batch = Engine::Logger::DrainPendingEntries();
        if (!batch.Entries.empty() || batch.DroppedCount > 0)
            AppendBatch(batch);
    }

    void QtConsoleDockWidget::AppendBatch(const Engine::LogBatch& batch)
    {
        m_DroppedCount += batch.DroppedCount;
        bool sourceAdded = false;
        for (const Engine::LogEntry& entry : batch.Entries)
        {
            ConsoleItem item;
            item.Entry = entry;
            item.TimeText = FormatTimestamp(entry.Timestamp);

            std::string single = entry.Message;
            for (char& ch : single)
            {
                if (ch == '\n' || ch == '\r' || ch == '\t')
                    ch = ' ';
            }
            item.SingleLineMessage = QString::fromUtf8(single.c_str(), static_cast<qsizetype>(single.size()));

            QString detail = QStringLiteral("[%1][%2][%3/%4]\n%5")
                .arg(item.TimeText)
                .arg(LevelLabel(entry.Level))
                .arg(QString::fromUtf8(entry.Source.c_str(), static_cast<qsizetype>(entry.Source.size())))
                .arg(QString::fromUtf8(entry.Category.c_str(), static_cast<qsizetype>(entry.Category.size())))
                .arg(QString::fromUtf8(entry.Message.c_str(), static_cast<qsizetype>(entry.Message.size())));
            if (!entry.FileName.empty())
            {
                detail += QStringLiteral("\n\n%1:%2")
                    .arg(QString::fromUtf8(entry.FileName.c_str(), static_cast<qsizetype>(entry.FileName.size())))
                    .arg(entry.Line);
            }
            item.FullDetailText = std::move(detail);

            if (!entry.Source.empty() && m_KnownSources.insert(entry.Source).second)
                sourceAdded = true;

            m_Items.push_back(std::move(item));
            if (m_Items.size() > kMaxEntries)
            {
                m_Items.pop_front();
                ++m_EvictedCount;
            }
        }

        if (sourceAdded)
            RebuildSourceCombo();

        RebuildVisibleRows();
    }

    void QtConsoleDockWidget::AppendEntry(const Engine::LogEntry& entry)
    {
        Engine::LogBatch batch;
        batch.Entries.push_back(entry);
        AppendBatch(batch);
    }

    void QtConsoleDockWidget::ClearLog()
    {
        m_Items.clear();
        m_VisibleRows.clear();
        m_DroppedCount = 0;
        m_EvictedCount = 0;
        if (m_DetailEdit)
            m_DetailEdit->clear();
        RebuildVisibleRows();
    }

    void QtConsoleDockWidget::SetSearchFilter(const QString& text)
    {
        if (m_SearchText == text)
            return;
        m_SearchText = text;
        if (m_SearchEdit && m_SearchEdit->text() != text)
        {
            const bool prev = m_SearchEdit->blockSignals(true);
            m_SearchEdit->setText(text);
            m_SearchEdit->blockSignals(prev);
        }
        RebuildVisibleRows();
    }

    void QtConsoleDockWidget::SetLevelEnabled(Engine::ELogLevel level, bool enabled)
    {
        const std::size_t idx = LevelToIndex(level);
        if (m_ShowLevels[idx] == enabled)
            return;
        m_ShowLevels[idx] = enabled;
        if (m_LevelButtons[idx] && m_LevelButtons[idx]->isChecked() != enabled)
        {
            const bool prev = m_LevelButtons[idx]->blockSignals(true);
            m_LevelButtons[idx]->setChecked(enabled);
            m_LevelButtons[idx]->blockSignals(prev);
        }
        RebuildVisibleRows();
    }

    void QtConsoleDockWidget::SetCollapseDuplicates(bool collapse)
    {
        if (m_CollapseDuplicates == collapse)
            return;
        m_CollapseDuplicates = collapse;
        if (m_CollapseBtn && m_CollapseBtn->isChecked() != collapse)
        {
            const bool prev = m_CollapseBtn->blockSignals(true);
            m_CollapseBtn->setChecked(collapse);
            m_CollapseBtn->blockSignals(prev);
        }
        RebuildVisibleRows();
    }

    void QtConsoleDockWidget::SetAutoScroll(bool autoScroll)
    {
        m_AutoScroll = autoScroll;
        if (m_AutoScroll && m_LogTree && m_LogTree->topLevelItemCount() > 0)
            m_LogTree->scrollToBottom();
    }

    void QtConsoleDockWidget::SetSourceFilter(const QString& source)
    {
        if (m_SourceFilter == source)
            return;
        m_SourceFilter = source;
        RebuildVisibleRows();
    }

    void QtConsoleDockWidget::RebuildSourceCombo()
    {
        if (!m_SourceCombo)
            return;

        const QString current = m_SourceFilter;
        const bool prev = m_SourceCombo->blockSignals(true);
        m_SourceCombo->clear();
        m_SourceCombo->addItem(ResolveLocalizedText("Console.AllSources", "All Sources"), QString());

        int restoredIdx = 0;
        for (const std::string& src : m_KnownSources)
        {
            const QString qSrc = QString::fromUtf8(src.c_str(), static_cast<qsizetype>(src.size()));
            m_SourceCombo->addItem(qSrc, qSrc);
            if (qSrc == current)
                restoredIdx = m_SourceCombo->count() - 1;
        }
        m_SourceCombo->setCurrentIndex(restoredIdx);
        m_SourceCombo->blockSignals(prev);
    }

    void QtConsoleDockWidget::RebuildVisibleRows()
    {
        m_VisibleRows.clear();

        for (std::size_t i = 0; i < m_Items.size(); ++i)
        {
            const ConsoleItem& item = m_Items[i];
            if (!m_ShowLevels[LevelToIndex(item.Entry.Level)])
                continue;

            if (!m_SourceFilter.isEmpty())
            {
                const QString qSrc = QString::fromUtf8(item.Entry.Source.c_str(), static_cast<qsizetype>(item.Entry.Source.size()));
                if (qSrc != m_SourceFilter)
                    continue;
            }

            if (!m_SearchText.isEmpty())
            {
                const bool matchMsg = item.SingleLineMessage.contains(m_SearchText, Qt::CaseInsensitive);
                const QString qCat = QString::fromUtf8(item.Entry.Category.c_str(), static_cast<qsizetype>(item.Entry.Category.size()));
                const QString qSrc = QString::fromUtf8(item.Entry.Source.c_str(), static_cast<qsizetype>(item.Entry.Source.size()));
                if (!matchMsg && !qCat.contains(m_SearchText, Qt::CaseInsensitive) && !qSrc.contains(m_SearchText, Qt::CaseInsensitive))
                    continue;
            }

            if (m_CollapseDuplicates && !m_VisibleRows.empty())
            {
                VisibleRow& prevRow = m_VisibleRows.back();
                const ConsoleItem& prevItem = m_Items[prevRow.ItemIndex];
                if (prevItem.Entry.Level == item.Entry.Level &&
                    prevItem.Entry.Source == item.Entry.Source &&
                    prevItem.Entry.Category == item.Entry.Category &&
                    prevItem.Entry.Message == item.Entry.Message)
                {
                    if (prevRow.RepeatCount < kMaxRepeatCount)
                        ++prevRow.RepeatCount;
                    else
                        prevRow.CountCapped = true;
                    prevRow.ItemIndex = i;
                    continue;
                }
            }

            m_VisibleRows.push_back(VisibleRow{ i, 1, false });
        }

        if (m_LogTree)
        {
            m_LogTree->setUpdatesEnabled(false);
            m_LogTree->clear();

            for (std::size_t r = 0; r < m_VisibleRows.size(); ++r)
            {
                const VisibleRow& row = m_VisibleRows[r];
                const ConsoleItem& item = m_Items[row.ItemIndex];

                const QString catStr = item.Entry.Category.empty()
                    ? QStringLiteral("General")
                    : QString::fromUtf8(item.Entry.Category.c_str(), static_cast<qsizetype>(item.Entry.Category.size()));

                QString sourceLoc;
                if (!item.Entry.FileName.empty())
                {
                    sourceLoc = QStringLiteral("%1:%2")
                        .arg(QString::fromUtf8(item.Entry.FileName.c_str(), static_cast<qsizetype>(item.Entry.FileName.size())))
                        .arg(item.Entry.Line);
                }
                else
                {
                    sourceLoc = QString::fromUtf8(item.Entry.Source.c_str(), static_cast<qsizetype>(item.Entry.Source.size()));
                }

                auto* treeItem = new QTreeWidgetItem(m_LogTree, {
                    item.TimeText,
                    catStr,
                    item.SingleLineMessage,
                    sourceLoc
                });

                for (int col = 0; col < 4; ++col)
                {
                    treeItem->setData(col, kRoleItemIndex, static_cast<qulonglong>(row.ItemIndex));
                    treeItem->setData(col, kRoleLevel, static_cast<int>(item.Entry.Level));
                    treeItem->setData(col, kRoleTimeText, item.TimeText);
                    treeItem->setData(col, kRoleCategory, catStr);
                    treeItem->setData(col, kRoleRepeatCount, row.RepeatCount);
                    treeItem->setData(col, kRoleRepeatCap, row.CountCapped);
                }
                treeItem->setToolTip(2, item.FullDetailText);
                treeItem->setToolTip(3, sourceLoc);
            }

            m_LogTree->setUpdatesEnabled(true);
            if (m_AutoScroll && m_LogTree->topLevelItemCount() > 0)
                m_LogTree->scrollToBottom();
        }

        if (m_ListStack)
            m_ListStack->setCurrentIndex(m_VisibleRows.empty() ? 1 : 0);

        if (m_StatusLabel)
        {
            m_StatusLabel->setText(QStringLiteral("%1 / %2")
                .arg(static_cast<qulonglong>(m_VisibleRows.size()))
                .arg(static_cast<qulonglong>(m_Items.size())));
        }
    }

    void QtConsoleDockWidget::UpdateDetailForCurrentSelection()
    {
        if (!m_DetailEdit || !m_LogTree)
            return;

        QTreeWidgetItem* current = m_LogTree->currentItem();
        if (!current)
        {
            m_DetailEdit->clear();
            return;
        }

        const auto idx = static_cast<std::size_t>(current->data(0, kRoleItemIndex).toULongLong());
        if (idx < m_Items.size())
            m_DetailEdit->setPlainText(m_Items[idx].FullDetailText);
        else
            m_DetailEdit->clear();
    }

    void QtConsoleDockWidget::CopySelectionOrAllToClipboard()
    {
        QClipboard* clipboard = QApplication::clipboard();
        if (!clipboard)
            return;

        const QString selected = GetSelectedDetailText();
        if (!selected.isEmpty())
        {
            clipboard->setText(selected);
            return;
        }

        QStringList lines;
        lines.reserve(static_cast<int>(m_VisibleRows.size()));
        for (const VisibleRow& row : m_VisibleRows)
        {
            if (row.ItemIndex < m_Items.size())
                lines.append(m_Items[row.ItemIndex].FullDetailText);
        }
        clipboard->setText(lines.join(QStringLiteral("\n---\n")));
    }

    QString QtConsoleDockWidget::GetSelectedDetailText() const
    {
        return m_DetailEdit ? m_DetailEdit->toPlainText() : QString();
    }

    QString QtConsoleDockWidget::GetSearchFilterText() const
    {
        return m_SearchText;
    }

    void QtConsoleDockWidget::RefreshLocalizedTexts()
    {
        setWindowTitle(ResolveLocalizedText("Console.Title", "Console"));
        if (m_ClearBtn) m_ClearBtn->setToolTip(ResolveLocalizedText("Console.ClearHistory", "Clear Console"));
        if (m_AutoScrollBtn) m_AutoScrollBtn->setToolTip(ResolveLocalizedText("Console.AutoScrollOn", "Auto Scroll"));
        if (m_CollapseBtn) m_CollapseBtn->setToolTip(ResolveLocalizedText("Console.CollapseDuplicates", "Collapse Duplicates"));
        if (m_CopyBtn) m_CopyBtn->setToolTip(ResolveLocalizedText("EditorCommon.Copy", "Copy"));
        if (m_SearchEdit) m_SearchEdit->setPlaceholderText(ResolveLocalizedText("Console.SearchPlaceholder", "Search logs (Korean IME supported)..."));
        if (m_EmptyStateLabel) m_EmptyStateLabel->setText(ResolveLocalizedText("Console.EmptyState", "No log entries match the current filter."));

        constexpr Engine::ELogLevel kLevels[5] = {
            Engine::ELogLevel::Trace, Engine::ELogLevel::Info, Engine::ELogLevel::Warn,
            Engine::ELogLevel::Error, Engine::ELogLevel::Fatal
        };
        for (std::size_t i = 0; i < 5; ++i)
        {
            if (m_LevelButtons[i])
                m_LevelButtons[i]->setText(LocalizedLevelName(kLevels[i]));
        }

        if (m_LogTree)
        {
            m_LogTree->setHeaderLabels({
                ResolveLocalizedText("Console.ColumnTimeLevel", "Time / Level"),
                ResolveLocalizedText("Console.ColumnCategory", "Category"),
                ResolveLocalizedText("Console.ColumnMessage", "Message"),
                ResolveLocalizedText("Console.ColumnSource", "Source")
            });
            m_LogTree->viewport()->update();
        }
        RebuildSourceCombo();
    }

    void QtConsoleDockWidget::ApplyUIScale(const QFont& shellFont, int iconPx)
    {
        setFont(shellFont);
        if (m_SearchEdit) m_SearchEdit->setFont(shellFont);
        if (m_SourceCombo) m_SourceCombo->setFont(shellFont);
        if (m_StatusLabel) m_StatusLabel->setFont(shellFont);
        if (m_LogTree)
        {
            m_LogTree->setFont(shellFont);
            m_LogTree->header()->setFont(shellFont);
            m_LogTree->doItemsLayout();
        }
        if (m_DetailEdit) m_DetailEdit->setFont(shellFont);
        if (m_EmptyStateLabel) m_EmptyStateLabel->setFont(shellFont);

        const QSize iconBox(iconPx, iconPx);
        const QSize btnMin(iconPx + 10, iconPx + 8);
        const auto rescaleBtn = [&](QToolButton* btn, const char* glyph)
        {
            if (!btn) return;
            btn->setFont(shellFont);
            btn->setMinimumSize(btnMin);
            btn->setIconSize(iconBox);
            if (QtIconProvider::IsFontLoaded())
                btn->setIcon(QtIconProvider::MakeFaIcon(glyph, iconPx - 1, QColor(240, 240, 246), QColor(110, 205, 255), QColor(120, 120, 128)));
        };

        rescaleBtn(m_ClearBtn, ICON_FA_TRASH);
        rescaleBtn(m_AutoScrollBtn, ICON_FA_ANGLES_DOWN);
        rescaleBtn(m_CollapseBtn, ICON_FA_LAYER_GROUP);
        rescaleBtn(m_CopyBtn, ICON_FA_COPY);

        for (QToolButton* lvlBtn : m_LevelButtons)
        {
            if (lvlBtn) lvlBtn->setFont(shellFont);
        }
    }

    bool QtConsoleDockWidget::eventFilter(QObject* watched, QEvent* event)
    {
        // AGENTS.md 12절: 검색창에서 Escape 입력 시 검색어 즉시 리셋
        if (watched == m_SearchEdit && event && event->type() == QEvent::KeyPress)
        {
            const auto* keyEvent = static_cast<const QKeyEvent*>(event);
            if (keyEvent->key() == Qt::Key_Escape && !m_SearchEdit->text().isEmpty())
            {
                m_SearchEdit->clear();
                return true;
            }
        }
        return QDockWidget::eventFilter(watched, event);
    }
}

#endif // BAM_ENABLE_QT_EDITOR
