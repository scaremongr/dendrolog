#include "patternspanel.h"

#include "apptheme.h"
#include "cardframe.h"
#include "logmodel.h"
#include "logscan.h"
#include "shortcount.h"
#include "tabletsv.h"

#include <QAbstractTableModel>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QToolTip>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QShowEvent>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

namespace {

constexpr int kRefreshDebounceMs = 400;
constexpr int kBinsRole = Qt::UserRole + 1;

enum Column { CountColumn, TimeColumn, PatternColumn, ColumnCount };

QString timeText(qint64 ms)
{
    return hasTimestampMs(ms) ? QDateTime::fromMSecsSinceEpoch(ms).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
                              : QString();
}

// Время расчёта в строке состояния — только когда оно заметно (дольше секунды):
// «0 ms» пользователю ничего не говорит.
QString durationText(qint64 ms)
{
    if (ms < 1000)
        return QString();
    return QCoreApplication::translate("PatternsPanel", " · %1 s").arg(QLocale().toString(double(ms) / 1000.0, 'f', 1));
}

constexpr int kRangeRole = Qt::UserRole + 2;
constexpr int kSparkMargin = 3;   ///< поля столбиков в ячейке (и подписей под заголовком)

// Геометрия столбиков — одна на отрисовку, подсказку и подсветку.
QRect sparkArea(const QRect& cell)
{
    return cell.adjusted(kSparkMargin, kSparkMargin, -kSparkMargin, -kSparkMargin);
}

bool sparkDrawable(const QRect& area, int bins)
{
    return bins > 0 && area.width() >= bins && area.height() >= 3;
}

// Место корзины i (по всей высоте области) — столбик и зазор справа.
QRect barSlot(const QRect& area, int bins, int i)
{
    const double step = double(area.width()) / bins;
    const int x0 = area.left() + int(i * step);
    const int x1 = area.left() + int((i + 1) * step);
    return QRect(x0, area.top(), qMax(1, x1 - x0), area.height());
}

int binAtX(const QRect& area, int bins, int x)
{
    if (!sparkDrawable(area, bins) || x < area.left() || x > area.right())
        return -1;
    for (int i = 0; i < bins; ++i) {
        if (x < barSlot(area, bins, i).right() + 1)
            return i;
    }
    return bins - 1;
}

// Подписи краёв сетки — шрифтом чуть меньше заголовка.
QFont edgeFont(const QFont& base)
{
    QFont f = base;
    if (f.pointSizeF() > 0)
        f.setPointSizeF(f.pointSizeF() * 0.9);
    return f;
}

} // namespace

// «Over time»: записей шаблона по корзинам времени вкладки — столбиками.
// Цвет — из палитры при отрисовке. Столбик под курсором подсвечен (F-19).
class SparklineDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QPair<int, int> hovered() const { return {m_hoverRow, m_hoverBin}; }
    void setHovered(int row, int bin)
    {
        m_hoverRow = row;
        m_hoverBin = bin;
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        opt.text.clear();
        if (const QWidget* w = option.widget)
            w->style()->drawControl(QStyle::CE_ItemViewItem, &opt, painter, w);
        const QVector<quint32> bins = index.data(kBinsRole).value<QVector<quint32>>();
        if (bins.isEmpty())
            return;
        quint32 top = 0;
        for (const quint32 v : bins)
            top = qMax(top, v);
        if (top == 0)
            return;
        const QRect area = sparkArea(option.rect);
        const int n = int(bins.size());
        if (!sparkDrawable(area, n))
            return;
        const bool selected = option.state & QStyle::State_Selected;
        const QColor bar = selected ? option.palette.color(QPalette::HighlightedText)
                                    : CardFrame::mixedColor(option.palette.color(QPalette::Text),
                                                            option.palette.color(QPalette::Base), 0.35);
        const QColor base = CardFrame::mixedColor(bar, selected ? option.palette.color(QPalette::Highlight)
                                                                : option.palette.color(QPalette::Base),
                                                  0.75);
        const int hoverBin = index.row() == m_hoverRow ? m_hoverBin : -1;
        painter->save();
        painter->setPen(Qt::NoPen);
        for (int i = 0; i < n; ++i) {
            const QRect slot = barSlot(area, n, i);
            const int width = qMax(1, slot.width() - 1);
            const bool hover = i == hoverBin;
            if (hover) {
                // Под курсором: место корзины на всю высоту — бледно, столбик — акцентом.
                painter->setBrush(CardFrame::mixedColor(option.palette.color(QPalette::Highlight),
                                                        option.palette.color(QPalette::Base), selected ? 0.4 : 0.8));
                painter->drawRect(slot.left(), area.top(), width, area.height());
            }
            // Пустая корзина — тонкая черта: шкала времени видна целиком.
            const int height = bins[i] == 0 ? 1 : qMax(2, int(double(bins[i]) / top * area.height()));
            const QColor ink = hover && !selected ? option.palette.color(QPalette::Highlight) : bar;
            painter->setBrush(bins[i] == 0 && !hover ? base : ink);
            painter->drawRect(slot.left(), area.bottom() - height + 1, width, height);
        }
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QSize s = QStyledItemDelegate::sizeHint(option, index);
        s.setWidth(MessageTemplates::kBins * 4 + 2 * kSparkMargin + 2);
        return s;
    }

    bool helpEvent(QHelpEvent* event, QAbstractItemView* view, const QStyleOptionViewItem& option,
                   const QModelIndex& index) override;

private:
    int m_hoverRow = -1;
    int m_hoverBin = -1;
};

// Заголовок в две строки (F-19): названия колонок, а под «Over time» —
// начало и конец сетки корзин, по краям столбиков. Высота — всегда две
// строки (подписи нет — место пустое): вид не скачет при пересборе.
class PatternsHeader : public QHeaderView {
public:
    explicit PatternsHeader(QWidget* parent)
        : QHeaderView(Qt::Horizontal, parent)
    {
    }

protected:
    QSize sectionSizeFromContents(int logicalIndex) const override
    {
        QSize s = QHeaderView::sectionSizeFromContents(logicalIndex);
        s.setHeight(s.height() + QFontMetrics(edgeFont(font())).height());
        return s;
    }

    void paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const override;
};

// ---------------------------------------------------------------------------
// Таблица на готовом результате
// ---------------------------------------------------------------------------

class PatternsTableModel : public QAbstractTableModel {
public:
    using QAbstractTableModel::QAbstractTableModel;

    // Шаблоны — своей копией (общие данные с итогом панели, без копирования):
    // view обращается к модели и при разрушении панели, когда её итог уже
    // разрушен, — указатель на него был бы висячим (ASan, theme_mode).
    void setRows(const QVector<MessageTemplates::Pattern>& patterns, const QVector<int>& order,
                 const TimeBins::Grid& grid = TimeBins::Grid(), bool hasGrid = false)
    {
        beginResetModel();
        m_patterns = patterns;
        m_order = order;
        m_grid = grid;
        m_hasGrid = hasGrid;
        m_edges = hasGrid ? QStringList{PatternsPanel::rangeEdgeText(grid.startMs, grid),
                                        PatternsPanel::rangeEdgeText(grid.endMs(), grid)}
                          : QStringList();
        endResetModel();
        emit headerDataChanged(Qt::Horizontal, TimeColumn, TimeColumn);
    }

    const MessageTemplates::Pattern* patternAt(int row) const
    {
        return row >= 0 && row < m_order.size() ? &m_patterns.at(m_order[row]) : nullptr;
    }

    QStringList edges() const { return m_edges; }

    // «09:08:00 – 09:08:30 · 12 entries» — интервал тем же форматом, что
    // плашка таймлайна (U-52).
    QString binToolTip(int row, int bin) const
    {
        const MessageTemplates::Pattern* p = patternAt(row);
        if (!p || !m_hasGrid || bin < 0 || bin >= p->bins.size())
            return QString();
        const quint32 n = p->bins.at(bin);
        const QString entries = n == 1 ? PatternsPanel::tr("1 entry")
                                       : PatternsPanel::tr("%1 entries").arg(QLocale().toString(qulonglong(n)));
        return TimeBins::intervalText(m_grid, bin, m_grid.startMs, m_grid.endMs()) + QStringLiteral(" · ") + entries;
    }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : int(m_order.size());
    }
    int columnCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : ColumnCount;
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal)
            return QVariant();
        if (role == TableTsv::SkipColumnRole)
            return section == TimeColumn;
        if (role == Qt::DisplayRole) {
            switch (section) {
            case CountColumn: return PatternsPanel::tr("Count");
            case TimeColumn: return PatternsPanel::tr("Over time");
            case PatternColumn: return PatternsPanel::tr("Pattern");
            }
        }
        if (role == kRangeRole && section == TimeColumn)
            return m_edges;
        if (role == Qt::ToolTipRole) {
            switch (section) {
            case CountColumn: return PatternsPanel::tr("Records with this pattern among the shown lines.\n"
                                                       "Click to sort: the most frequent first, click again — the rarest first");
            case TimeColumn: {
                QString tip = PatternsPanel::tr("When the pattern occurs: its records over the time span of the tab");
                if (m_hasGrid)
                    tip += QStringLiteral(": ") + timeText(m_grid.startMs) + QStringLiteral(" – ")
                         + timeText(m_grid.endMs());
                return tip + QLatin1Char('\n') + PatternsPanel::tr("Click to sort by the time a pattern is first seen");
            }
            case PatternColumn: return PatternsPanel::tr("The message with its changing parts — numbers, ids, addresses — "
                                                         "replaced by #.\nClick to sort alphabetically");
            }
        }
        return QVariant();
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        const MessageTemplates::Pattern* p = patternAt(index.row());
        if (!p)
            return QVariant();
        switch (role) {
        case TableTsv::ValueRole:
            if (index.column() == CountColumn)
                return qlonglong(p->count);
            if (index.column() == PatternColumn)
                return p->text.mid(MessageTemplates::displayStart(p->text));
            return QVariant();
        case Qt::DisplayRole:
            if (index.column() == CountColumn)
                return QLocale().toString(qlonglong(p->count));
            if (index.column() == PatternColumn)
                return p->text.mid(MessageTemplates::displayStart(p->text));
            return QVariant();
        case Qt::TextAlignmentRole:
            if (index.column() == CountColumn)
                return int(Qt::AlignRight | Qt::AlignVCenter);
            return QVariant();
        case Qt::ForegroundRole:
            // Ошибки и предупреждения — цветом уровня (тема — при отрисовке).
            if (index.column() == PatternColumn
                && (p->level == LogLevel::Warn || p->level == LogLevel::Error || p->level == LogLevel::Fatal))
                return AppTheme::instance().forLevel(p->level);
            return QVariant();
        case Qt::ToolTipRole: {
            // У Pattern — шаблон целиком: в узком доке он обрезан «…» (U-67).
            QString tip = index.column() == PatternColumn
                              ? p->text.mid(MessageTemplates::displayStart(p->text)) + QLatin1Char('\n')
                              : QString();
            tip += ShortCount::plural(p->count, u"record", u"records", QLocale());
            if (hasTimestampMs(p->firstMs)) {
                tip += p->firstMs == p->lastMs
                           ? PatternsPanel::tr(" · at %1").arg(timeText(p->firstMs))
                           : PatternsPanel::tr(" · first %1 · last %2").arg(timeText(p->firstMs), timeText(p->lastMs));
            }
            tip += QLatin1Char('\n') + p->example.left(MessageTemplates::kExampleCap);
            return tip;
        }
        case kBinsRole:
            return index.column() == TimeColumn ? QVariant::fromValue(p->bins) : QVariant();
        }
        return QVariant();
    }

private:
    QVector<MessageTemplates::Pattern> m_patterns;
    QVector<int> m_order;
    TimeBins::Grid m_grid;
    bool m_hasGrid = false;
    QStringList m_edges;
};

// ---------------------------------------------------------------------------
// Таблица изменений (F-24)
// ---------------------------------------------------------------------------

namespace {
enum CompareColumn { ChangeColumn, BeforeColumn, AfterColumn, ChangePatternColumn, CompareColumnCount };
}

class PatternsCompareModel : public QAbstractTableModel {
public:
    using QAbstractTableModel::QAbstractTableModel;

    // Строки — своей копией (см. PatternsTableModel::setRows).
    void setRows(const QVector<MessageTemplates::ChangeRow>& rows, const QVector<int>& order,
                 const QString& beforeText = QString(), const QString& afterText = QString())
    {
        beginResetModel();
        m_rows = rows;
        m_order = order;
        m_beforeText = beforeText;
        m_afterText = afterText;
        endResetModel();
        emit headerDataChanged(Qt::Horizontal, 0, CompareColumnCount - 1);
    }

    const MessageTemplates::ChangeRow* rowAt(int row) const
    {
        return row >= 0 && row < m_order.size() ? &m_rows.at(m_order[row]) : nullptr;
    }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : int(m_order.size());
    }
    int columnCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : CompareColumnCount;
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal)
            return QVariant();
        if (role == Qt::DisplayRole) {
            switch (section) {
            case ChangeColumn: return PatternsPanel::tr("Change");
            case BeforeColumn: return PatternsPanel::tr("Before");
            case AfterColumn: return PatternsPanel::tr("After");
            case ChangePatternColumn: return PatternsPanel::tr("Pattern");
            }
        }
        if (role == Qt::ToolTipRole) {
            switch (section) {
            case ChangeColumn:
                return PatternsPanel::tr("New — not seen before; Gone — not seen after; Up and Down — at least "
                                         "%1 times and by at least %2 records")
                    .arg(MessageTemplates::kChangeRatio).arg(MessageTemplates::kMinChangeRecords);
            case BeforeColumn: return PatternsPanel::tr("Records in the previous interval %1").arg(m_beforeText);
            case AfterColumn: return PatternsPanel::tr("Records in the interval of the time filter %1").arg(m_afterText);
            case ChangePatternColumn:
                return PatternsPanel::tr("The message with its changing parts — numbers, ids, addresses — replaced by #");
            }
        }
        return QVariant();
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        const MessageTemplates::ChangeRow* r = rowAt(index.row());
        if (!r)
            return QVariant();
        switch (role) {
        case TableTsv::ValueRole:
            switch (index.column()) {
            case ChangeColumn: return PatternsPanel::changeText(*r);
            case BeforeColumn: return qlonglong(r->before);
            case AfterColumn: return qlonglong(r->after);
            case ChangePatternColumn: return r->text.mid(MessageTemplates::displayStart(r->text));
            }
            return QVariant();
        case Qt::DisplayRole:
            switch (index.column()) {
            case ChangeColumn: return PatternsPanel::changeText(*r);
            case BeforeColumn: return QLocale().toString(qlonglong(r->before));
            case AfterColumn: return QLocale().toString(qlonglong(r->after));
            case ChangePatternColumn: return r->text.mid(MessageTemplates::displayStart(r->text));
            }
            return QVariant();
        case Qt::TextAlignmentRole:
            if (index.column() == BeforeColumn || index.column() == AfterColumn)
                return int(Qt::AlignRight | Qt::AlignVCenter);
            return QVariant();
        case Qt::ForegroundRole:
            if (index.column() == ChangePatternColumn
                && (r->level == LogLevel::Warn || r->level == LogLevel::Error || r->level == LogLevel::Fatal))
                return AppTheme::instance().forLevel(r->level);
            return QVariant();
        case Qt::FontRole:
            // New и Gone — то, ради чего сравнивают: полужирным.
            if (index.column() == ChangeColumn
                && (r->change == MessageTemplates::Change::New || r->change == MessageTemplates::Change::Gone)) {
                QFont f;
                f.setBold(true);
                return f;
            }
            return QVariant();
        case Qt::ToolTipRole:
            return (index.column() == ChangePatternColumn
                        ? r->text.mid(MessageTemplates::displayStart(r->text)) + QLatin1Char('\n')
                        : QString())
                   + PatternsPanel::tr("%1 → %2").arg(QLocale().toString(qlonglong(r->before)),
                                                       ShortCount::plural(r->after, u"record", u"records", QLocale()))
                   + QLatin1Char('\n') + r->example.left(MessageTemplates::kExampleCap);
        }
        return QVariant();
    }

private:
    QVector<MessageTemplates::ChangeRow> m_rows;
    QVector<int> m_order;
    QString m_beforeText;
    QString m_afterText;
};

bool SparklineDelegate::helpEvent(QHelpEvent* event, QAbstractItemView* view, const QStyleOptionViewItem& option,
                                  const QModelIndex& index)
{
    if (event && event->type() == QEvent::ToolTip && index.isValid()) {
        if (const auto* model = dynamic_cast<const PatternsTableModel*>(index.model())) {
            const MessageTemplates::Pattern* p = model->patternAt(index.row());
            const int bin = p ? binAtX(sparkArea(option.rect), int(p->bins.size()), event->pos().x()) : -1;
            const QString text = model->binToolTip(index.row(), bin);
            if (!text.isEmpty()) {
                QToolTip::showText(event->globalPos(), text, view, option.rect);
                return true;
            }
        }
    }
    return QStyledItemDelegate::helpEvent(event, view, option, index);
}

void PatternsHeader::paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const
{
    if (logicalIndex != TimeColumn || !model()) {
        QHeaderView::paintSection(painter, rect, logicalIndex);
        return;
    }
    const QFont small = edgeFont(font());
    const int edgeHeight = QFontMetrics(small).height();
    painter->save();
    QStyleOptionHeader opt;
    initStyleOption(&opt);
    initStyleOptionForIndex(&opt, logicalIndex);
    opt.rect = rect;
    style()->drawControl(QStyle::CE_HeaderSection, &opt, painter, this);
    // Название и индикатор сортировки — в верхней строке.
    QStyleOptionHeader top = opt;
    top.rect = QRect(rect.left(), rect.top(), rect.width(), qMax(1, rect.height() - edgeHeight));
    QStyleOptionHeader label = top;
    label.rect = style()->subElementRect(QStyle::SE_HeaderLabel, &top, this);
    // Колонка бывает в половину ширины (U-67): название — с «…».
    label.text = fontMetrics().elidedText(label.text, Qt::ElideRight, label.rect.width());
    style()->drawControl(QStyle::CE_HeaderLabel, &label, painter, this);
    if (top.sortIndicator != QStyleOptionHeader::None) {
        QStyleOptionHeader arrow = top;
        arrow.rect = style()->subElementRect(QStyle::SE_HeaderArrow, &top, this);
        style()->drawPrimitive(QStyle::PE_IndicatorHeaderArrow, &arrow, painter, this);
    }
    // Начало и конец сетки — по краям столбиков, приглушённо (палитра — при отрисовке).
    const QStringList edges = model()->headerData(TimeColumn, Qt::Horizontal, kRangeRole).toStringList();
    const QRect line(rect.left() + kSparkMargin, rect.bottom() + 1 - edgeHeight - 1, rect.width() - 2 * kSparkMargin,
                     edgeHeight);
    // Подписи не помещаются (колонка в половину ширины, U-67) — не рисуются:
    // диапазон есть в подсказке заголовка.
    const QFontMetrics smallMetrics(small);
    if (edges.size() == 2
        && smallMetrics.horizontalAdvance(edges.at(0)) + smallMetrics.horizontalAdvance(edges.at(1))
                   + smallMetrics.height()
               <= line.width()) {
        painter->setFont(small);
        painter->setPen(CardFrame::mixedColor(palette().color(QPalette::ButtonText),
                                              palette().color(QPalette::Button), 0.35));
        painter->drawText(line, Qt::AlignLeft | Qt::AlignVCenter, edges.at(0));
        painter->drawText(line, Qt::AlignRight | Qt::AlignVCenter, edges.at(1));
    }
    painter->restore();
}

// ---------------------------------------------------------------------------
// PatternsPanel
// ---------------------------------------------------------------------------

PatternsPanel::PatternsPanel(QWidget* parent)
    : QWidget(parent)
    , m_refreshTimer(new QTimer(this))
    , m_table(new PatternsTableModel(this))
{
    auto* root = new QVBoxLayout(this);

    auto* top = new QHBoxLayout();
    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setObjectName(QStringLiteral("patternsSearch"));
    m_searchEdit->setPlaceholderText(tr("Find in the patterns…"));
    m_searchEdit->setClearButtonEnabled(true);
    top->addWidget(m_searchEdit, 1);
    m_sortCombo = new QComboBox(this);
    m_sortCombo->setObjectName(QStringLiteral("patternsSort"));
    m_sortCombo->addItem(tr("Most frequent"));
    m_sortCombo->addItem(tr("Rarest"));
    m_sortCombo->addItem(tr("First seen"));
    m_sortCombo->addItem(tr("Alphabetical"));
    m_sortCombo->setToolTip(tr("Order of the patterns: the most frequent first, the rarest first — what happened "
                               "once is often the event — by the time they first occur or alphabetically. "
                               "A click on a column header sorts too"));
    top->addWidget(m_sortCombo);
    m_refreshButton = new QToolButton(this);
    m_refreshButton->setObjectName(QStringLiteral("patternsRefresh"));
    m_refreshButton->setIcon(CardFrame::themedIcon(QStringLiteral(":/icons/reload.svg")));
    m_refreshButton->setIconSize(QSize(16, 16));
    m_refreshButton->setAutoRaise(true);
    m_refreshButton->setToolTip(tr("Collect the patterns again"));
    top->addWidget(m_refreshButton);
    root->addLayout(top);

    // F-24: сравнение с предыдущим интервалом — кнопка в обычном режиме,
    // строка заголовка в режиме сравнения.
    auto* modeRow = new QHBoxLayout();
    m_compareButton = new QToolButton(this);
    m_compareButton->setObjectName(QStringLiteral("patternsCompare"));
    m_compareButton->setText(tr("Compare with Previous Interval"));
    m_compareButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    modeRow->addWidget(m_compareButton);
    m_compareBar = new QWidget(this);
    m_compareBar->setObjectName(QStringLiteral("patternsCompareBar"));
    auto* bar = new QHBoxLayout(m_compareBar);
    bar->setContentsMargins(0, 0, 0, 0);
    m_compareTitle = new QLabel(m_compareBar);
    m_compareTitle->setObjectName(QStringLiteral("patternsCompareTitle"));
    QFont titleFont = m_compareTitle->font();
    titleFont.setBold(true);
    m_compareTitle->setFont(titleFont);
    m_compareTitle->setToolTip(tr("The interval of the time filter against the interval of the same length "
                                  "right before it"));
    bar->addWidget(m_compareTitle);
    bar->addStretch(1);
    m_unchangedCheck = new QCheckBox(tr("Show unchanged"), m_compareBar);
    m_unchangedCheck->setObjectName(QStringLiteral("patternsShowUnchanged"));
    m_unchangedCheck->setToolTip(tr("Also list the patterns that changed less than %1 times or by fewer than "
                                    "%2 records")
                                     .arg(MessageTemplates::kChangeRatio).arg(MessageTemplates::kMinChangeRecords));
    bar->addWidget(m_unchangedCheck);
    m_backButton = new QToolButton(m_compareBar);
    m_backButton->setObjectName(QStringLiteral("patternsBack"));
    m_backButton->setText(tr("Back to Patterns"));
    m_backButton->setToolTip(tr("Leave the comparison: the patterns of the shown lines"));
    bar->addWidget(m_backButton);
    modeRow->addWidget(m_compareBar, 1);
    modeRow->addStretch(0);
    root->addLayout(modeRow);

    m_status = new MutedLabel(QString(), this);
    m_status->setObjectName(QStringLiteral("patternsStatus"));
    m_status->setWordWrap(true);
    root->addWidget(m_status);

    m_placeholder = new MutedLabel(QString(), this);
    m_placeholder->setObjectName(QStringLiteral("patternsPlaceholder"));
    m_placeholder->setWordWrap(true);
    m_placeholder->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    root->addWidget(m_placeholder, 1);

    m_view = new QTreeView(this);
    m_view->setObjectName(QStringLiteral("patternsView"));
    m_header = new PatternsHeader(m_view);
    m_header->setObjectName(QStringLiteral("patternsHeader"));
    m_view->setHeader(m_header);
    m_view->setModel(m_table);
    m_view->setRootIsDecorated(false);
    m_view->setUniformRowHeights(true);
    m_view->setItemsExpandable(false);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    TableTsv::installCopyShortcut(m_view, [this]() {
        if (!m_view->model())
            return;
        const QVector<int> rows = TableTsv::selectedRows(*m_view);
        if (rows.isEmpty())
            return;
        TableTsv::copyTextToClipboard(TableTsv::rowsToTsv(*m_view->model(), rows, false));
        emit statusMessage(rows.size() == 1
            ? tr("Row copied to clipboard")
            : tr("%1 rows copied to clipboard").arg(rows.size()));
    });
    m_view->setTextElideMode(Qt::ElideRight);
    m_sparkline = new SparklineDelegate(m_view);
    m_view->setItemDelegateForColumn(TimeColumn, m_sparkline);
    m_view->viewport()->setMouseTracking(true);
    m_view->viewport()->installEventFilter(this);
    m_header->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_header->setStretchLastSection(true);
    m_header->setSectionsClickable(true);
    m_header->setSortIndicatorShown(true);
    m_header->setSectionResizeMode(CountColumn, QHeaderView::ResizeToContents);
    m_header->setSectionResizeMode(TimeColumn, QHeaderView::Fixed);
    // U-67: шаблон — всё оставшееся место с «…», прокрутки вбок нет никогда.
    m_view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_header->setMinimumSectionSize(1);
    updateColumnWidths();
    updateSortIndicator();
    m_view->setToolTip(tr("Double-click a pattern to go to its next line in the log; right-click for more"));
    root->addWidget(m_view, 1);

    m_changes = new PatternsCompareModel(this);
    m_compareView = new QTreeView(this);
    m_compareView->setObjectName(QStringLiteral("patternsCompareView"));
    m_compareView->setModel(m_changes);
    m_compareView->setRootIsDecorated(false);
    m_compareView->setUniformRowHeights(true);
    m_compareView->setItemsExpandable(false);
    m_compareView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_compareView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_compareView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_compareView->setContextMenuPolicy(Qt::CustomContextMenu);
    TableTsv::installCopyShortcut(m_compareView, [this]() {
        if (!m_compareView->model())
            return;
        const QVector<int> rows = TableTsv::selectedRows(*m_compareView);
        if (rows.isEmpty())
            return;
        TableTsv::copyTextToClipboard(TableTsv::rowsToTsv(*m_compareView->model(), rows, false));
        emit statusMessage(rows.size() == 1
            ? tr("Row copied to clipboard")
            : tr("%1 rows copied to clipboard").arg(rows.size()));
    });
    m_compareView->setTextElideMode(Qt::ElideRight);
    m_compareView->header()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_compareView->header()->setStretchLastSection(true);
    m_compareView->header()->setSectionsClickable(false);
    m_compareView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_compareView->header()->setMinimumSectionSize(1);
    for (int c = ChangeColumn; c < ChangePatternColumn; ++c)
        m_compareView->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    m_compareView->setToolTip(tr("Double-click a pattern to go to its next line in the log; right-click for more"));
    m_compareView->hide();
    root->addWidget(m_compareView, 1);

    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(kRefreshDebounceMs);
    connect(m_refreshTimer, &QTimer::timeout, this, [this]() { startCollection(); });
    connect(&m_watcher, &QFutureWatcherBase::finished, this, &PatternsPanel::onFinished);
    connect(m_refreshButton, &QToolButton::clicked, this, [this]() { startCollection(/*manual=*/true); });
    connect(m_searchEdit, &QLineEdit::textChanged, this, &PatternsPanel::setSearchText);
    connect(m_sortCombo, &QComboBox::currentIndexChanged, this, [this](int index) { setSort(Sort(index)); });
    connect(m_header, &QHeaderView::sectionClicked, this, &PatternsPanel::onHeaderClicked);
    // Ширина Count — по содержимому: изменилась — «Over time» по новой ширине.
    connect(m_header, &QHeaderView::sectionResized, this, [this](int section) {
        if (section == CountColumn)
            updateColumnWidths();
    });
    connect(m_view, &QTreeView::activated, this, [this](const QModelIndex& index) {
        requestAction(index.row(), Action::GoToNext);
    });
    connect(m_view, &QTreeView::customContextMenuRequested, this,
            [this](const QPoint& pos) { showContextMenu(m_view, pos); });
    connect(m_compareView, &QTreeView::activated, this, [this](const QModelIndex& index) {
        requestAction(index.row(), Action::GoToNext);
    });
    connect(m_compareView, &QTreeView::customContextMenuRequested, this,
            [this](const QPoint& pos) { showContextMenu(m_compareView, pos); });
    connect(m_compareButton, &QToolButton::clicked, this, [this]() { setCompareMode(true); });
    connect(m_backButton, &QToolButton::clicked, this, [this]() { setCompareMode(false); });
    connect(m_unchangedCheck, &QCheckBox::toggled, this, &PatternsPanel::setShowUnchanged);
    updateCompareControls();

    showPlaceholder(tr("Open a log file to see the patterns of its messages."));
}

PatternsPanel::~PatternsPanel()
{
    cancelCollection();
    m_watcher.waitForFinished();
    // Вьюпорт и заголовок — дети, живут дольше членов панели.
    m_view->viewport()->removeEventFilter(this);
    disconnect(m_header, nullptr, this, nullptr);
    disconnect(m_unchangedCheck, nullptr, this, nullptr);
    // View разрушается позже членов панели и по пути спрашивает модель.
    m_table->setRows({}, {});
    m_changes->setRows({}, {});
}

QMenu* PatternsPanel::createMenu(int row)
{
    return createMenuForView(m_compareMode ? m_compareView : m_view, row);
}

QMenu* PatternsPanel::createMenuForView(QTreeView* view, int row)
{
    auto* menu = new QMenu(this);
    menu->setToolTipsVisible(true);
    const auto add = [&](const QString& text, const QString& name, Action action) {
        QAction* a = menu->addAction(text);
        a->setObjectName(name);
        connect(a, &QAction::triggered, this, [this, row, action]() { requestAction(row, action); });
        return a;
    };
    QAction* next = add(tr("Go to the Next Line of This Pattern"), QStringLiteral("patternGoToNext"), Action::GoToNext);
    QString why;
    if (!canGoToNext(row, &why)) {
        next->setEnabled(false);
        next->setToolTip(why);
    }
    menu->addSeparator();
    add(tr("Show Only This Pattern"), QStringLiteral("patternShowOnly"), Action::ShowOnly);
    add(tr("Hide This Pattern"), QStringLiteral("patternHide"), Action::Hide);
    add(tr("Highlight This Pattern"), QStringLiteral("patternHighlight"), Action::Highlight);
    menu->addSeparator();
    add(tr("Copy the Pattern"), QStringLiteral("patternCopy"), Action::CopyPattern);
    add(tr("Copy an Example Line"), QStringLiteral("patternCopyExample"), Action::CopyExample);
    const QVector<int> targetRows = view ? TableTsv::targetRowsForContextRow(*view, row)
                                         : QVector<int>{ row };
    QAction* copyRow = menu->addAction(
        targetRows.size() > 1 ? tr("Copy Selected Rows") : tr("Copy Row"));
    copyRow->setObjectName(QStringLiteral("patternCopyRow"));
    copyRow->setEnabled(view && view->model() && !targetRows.isEmpty());
    connect(copyRow, &QAction::triggered, this, [this, view, targetRows]() {
        if (!view || !view->model() || targetRows.isEmpty())
            return;
        TableTsv::copyTextToClipboard(TableTsv::rowsToTsv(*view->model(), targetRows, false));
        emit statusMessage(targetRows.size() == 1
            ? tr("Row copied to clipboard")
            : tr("%1 rows copied to clipboard").arg(targetRows.size()));
    });

    QAction* copyTable = menu->addAction(tr("Copy Table"));
    copyTable->setObjectName(QStringLiteral("patternCopyTable"));
    copyTable->setEnabled(view && view->model() && view->model()->rowCount() > 0);
    connect(copyTable, &QAction::triggered, this, [this, view]() {
        if (!view || !view->model())
            return;
        TableTsv::copyTextToClipboard(TableTsv::tableToTsv(*view->model()));
        emit statusMessage(tr("Table copied to clipboard"));
    });
    return menu;
}

void PatternsPanel::showContextMenu(QTreeView* view, const QPoint& pos)
{
    const QModelIndex index = view->indexAt(pos);
    if (!index.isValid())
        return;
    QMenu* menu = createMenuForView(view, index.row());
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->popup(view->viewport()->mapToGlobal(pos));
}

void PatternsPanel::showPlaceholder(const QString& text)
{
    m_placeholder->setText(text);
    m_placeholder->setVisible(!text.isEmpty());
    m_view->setVisible(text.isEmpty() && !m_compareMode);
    m_compareView->setVisible(text.isEmpty() && m_compareMode);
}

void PatternsPanel::setModel(LogModel* model)
{
    if (m_model == model)
        return;
    if (m_model)
        disconnect(m_model, nullptr, this, nullptr);
    m_model = model;
    cancelCollection();
    ++m_generation;
    m_hasResult = false;
    m_table->setRows({}, {});
    m_result = MessageTemplates::Result();
    m_status->setText(QString());
    // Сравнение — интервалов той вкладки: другая вкладка начинает с шаблонов.
    const bool wasComparing = m_compareMode;
    m_compareMode = false;
    m_hasComparison = false;
    m_comparison = MessageTemplates::Comparison();
    m_changes->setRows({}, {});
    updateCompareControls();
    if (wasComparing)
        emit compareModeChanged(false);
    if (m_model) {
        // F-24: кнопка сравнения — по фильтру времени; снятая граница
        // заканчивает сравнение.
        connect(m_model, &LogModel::filterSettingsChanged, this, [this]() {
            if (m_compareMode && !canCompare())
                setCompareMode(false);
            else
                updateCompareControls();
        });
        connect(m_model, &QAbstractItemModel::rowsInserted, this, [this]() { scheduleRefresh(); });
        connect(m_model, &QAbstractItemModel::rowsRemoved, this, [this]() { scheduleRefresh(); });
        connect(m_model, &QAbstractItemModel::modelReset, this, [this]() { scheduleRefresh(); });
        // Шаблоны — показанных строк: фильтр меняет их всегда.
        connect(m_model, &LogModel::modelFiltered, this, [this]() { scheduleRefresh(); });
        connect(m_model, &QObject::destroyed, this, [this]() {
            m_model = nullptr;
            cancelCollection();
            ++m_generation;
            m_refreshTimer->stop();
            m_hasResult = false;
            m_table->setRows({}, {});
            const bool wasComparing = m_compareMode;
            m_compareMode = false;
            m_hasComparison = false;
            m_changes->setRows({}, {});
            updateCompareControls();
            if (wasComparing)
                emit compareModeChanged(false);
            m_result = MessageTemplates::Result();
            m_status->setText(QString());
            showPlaceholder(tr("Open a log file to see the patterns of its messages."));
        });
        showPlaceholder(tr("Collecting the patterns…"));
    } else {
        showPlaceholder(tr("Open a log file to see the patterns of its messages."));
    }
    m_refreshTimer->stop();
    if (isVisible())
        startCollection();
    else
        m_dirty = true;
}

void PatternsPanel::scheduleRefresh()
{
    if (!m_model)
        return;
    if (m_loading || !isVisible()) {
        m_dirty = true;
        return;
    }
    // Идущий сбор не перезапускаем (на растущем логе он не закончился бы
    // никогда): следующий — по его концу.
    if (m_inFlight) {
        m_pendingRefresh = true;
        return;
    }
    if (!m_refreshTimer->isActive())
        m_refreshTimer->start();
}

void PatternsPanel::setLoading(bool loading)
{
    if (m_loading == loading)
        return;
    m_loading = loading;
    if (!loading)
        scheduleRefresh();
}

void PatternsPanel::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (m_dirty)
        startCollection();
}

void PatternsPanel::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange)
        updateColumnWidths();
}

bool PatternsPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (m_view && watched == m_view->viewport()) {
        if (event->type() == QEvent::Resize) {
            updateColumnWidths();
        } else if (event->type() == QEvent::MouseMove) {
            const QPoint pos = static_cast<QMouseEvent*>(event)->position().toPoint();
            const QModelIndex index = m_view->indexAt(pos);
            int row = -1, bin = -1;
            if (index.isValid() && index.column() == TimeColumn) {
                const MessageTemplates::Pattern* p = m_table->patternAt(index.row());
                bin = p ? binAtX(sparkArea(m_view->visualRect(index)), int(p->bins.size()), pos.x()) : -1;
                row = bin >= 0 ? index.row() : -1;
            }
            setHoveredBar(row, bin);
        } else if (event->type() == QEvent::Leave) {
            setHoveredBar(-1, -1);
        }
    }
    return QWidget::eventFilter(watched, event);
}

void PatternsPanel::setHoveredBar(int row, int bin)
{
    const QPair<int, int> old = m_sparkline->hovered();
    if (old == qMakePair(row, bin))
        return;
    m_sparkline->setHovered(row, bin);
    if (old.first >= 0)
        m_view->viewport()->update(m_view->visualRect(m_table->index(old.first, TimeColumn)));
    if (row >= 0)
        m_view->viewport()->update(m_view->visualRect(m_table->index(row, TimeColumn)));
}

QPair<int, int> PatternsPanel::hoveredBar() const
{
    return m_sparkline->hovered();
}

QRect PatternsPanel::binRect(int row, int bin) const
{
    const MessageTemplates::Pattern* p = m_table->patternAt(row);
    if (!p || bin < 0 || bin >= p->bins.size())
        return QRect();
    const QRect area = sparkArea(m_view->visualRect(m_table->index(row, TimeColumn)));
    if (!sparkDrawable(area, int(p->bins.size())))
        return QRect();
    return barSlot(area, int(p->bins.size()), bin);
}

QString PatternsPanel::toolTipAt(const QPoint& viewportPos) const
{
    const QModelIndex index = m_view->indexAt(viewportPos);
    if (!index.isValid())
        return QString();
    if (index.column() == TimeColumn) {
        const MessageTemplates::Pattern* p = m_table->patternAt(index.row());
        const int bin = p ? binAtX(sparkArea(m_view->visualRect(index)), int(p->bins.size()), viewportPos.x()) : -1;
        const QString text = m_table->binToolTip(index.row(), bin);
        if (!text.isEmpty())
            return text;
    }
    return index.data(Qt::ToolTipRole).toString();
}

QStringList PatternsPanel::rangeLabels() const
{
    return m_table->edges();
}

QString PatternsPanel::rangeEdgeText(qint64 ms, const TimeBins::Grid& grid)
{
    constexpr qint64 kDay = 86400000LL;
    const QDateTime t = QDateTime::fromMSecsSinceEpoch(ms);
    if (grid.stepMs >= kDay)
        return t.toString(QStringLiteral("dd.MM.yyyy"));
    if (grid.endMs() - grid.startMs > kDay)
        return t.toString(QStringLiteral("dd.MM HH:mm"));
    if (grid.stepMs < 1000)
        return t.toString(QStringLiteral("mm:ss.zzz"));
    return t.toString(grid.stepMs < 60000 ? QStringLiteral("HH:mm:ss") : QStringLiteral("HH:mm"));
}

int PatternsPanel::charsWidth(int n) const
{
    return QFontMetrics(m_view->font()).horizontalAdvance(QString(n, QLatin1Char('0')));
}

int PatternsPanel::fullTimeColumnWidth() const
{
    // Под самую широкую подпись любого вида — от шрифта, а не от данных:
    // ширина колонки не меняется от пересбора и смены вкладки.
    const QFontMetrics edge(edgeFont(m_header->font()));
    int widest = 0;
    for (const QString& sample : {QStringLiteral("88.88 88:88"), QStringLiteral("88.88.8888"),
                                  QStringLiteral("88:88:88"), QStringLiteral("88:88.888")})
        widest = qMax(widest, edge.horizontalAdvance(sample));
    const QFontMetrics title(m_header->font());
    const int titleWidth = title.horizontalAdvance(tr("Over time")) + title.height() * 2;
    return std::max({MessageTemplates::kBins * 4 + 2 * kSparkMargin + 2, 2 * widest + edge.height() + 2 * kSparkMargin,
                     titleWidth});
}

void PatternsPanel::updateColumnWidths()
{
    // Функция нынешней ширины вьюпорта, не истории (U-67): полная «Over
    // time», пока шаблону остаётся kPatternFullChars знаков; иначе половина;
    // и так меньше kPatternMinChars — колонки нет (подписи диапазона — в ней).
    const int full = fullTimeColumnWidth();
    const int half = qMax(full / 2, MessageTemplates::kBins * 2 + 2 * kSparkMargin + 2);
    const int rest = m_view->viewport()->width() - m_header->sectionSize(CountColumn);
    TimeWidth mode = TimeWidth::Hidden;
    if (rest - full >= charsWidth(kPatternFullChars))
        mode = TimeWidth::Full;
    else if (rest - half >= charsWidth(kPatternMinChars))
        mode = TimeWidth::Half;
    m_timeWidth = mode;
    if (mode != TimeWidth::Hidden)
        m_header->resizeSection(TimeColumn, mode == TimeWidth::Full ? full : half);
    if (m_header->isSectionHidden(TimeColumn) != (mode == TimeWidth::Hidden))
        m_header->setSectionHidden(TimeColumn, mode == TimeWidth::Hidden);
}

void PatternsPanel::updateSortIndicator()
{
    switch (m_sort) {
    case Sort::MostFrequent: m_header->setSortIndicator(CountColumn, Qt::DescendingOrder); break;
    case Sort::Rarest: m_header->setSortIndicator(CountColumn, Qt::AscendingOrder); break;
    case Sort::FirstSeen: m_header->setSortIndicator(TimeColumn, Qt::AscendingOrder); break;
    case Sort::Alphabetical: m_header->setSortIndicator(PatternColumn, Qt::AscendingOrder); break;
    }
}

void PatternsPanel::onHeaderClicked(int section)
{
    switch (section) {
    case CountColumn:
        setSort(m_sort == Sort::MostFrequent ? Sort::Rarest : Sort::MostFrequent);
        break;
    case TimeColumn: setSort(Sort::FirstSeen); break;
    case PatternColumn: setSort(Sort::Alphabetical); break;
    }
    // Заголовок сам переворачивает индикатор при щелчке — ставим по состоянию.
    updateSortIndicator();
}

void PatternsPanel::cancelCollection()
{
    if (m_cancel)
        m_cancel->store(true, std::memory_order_relaxed);
}

bool PatternsPanel::isComputing() const
{
    return m_inFlight || m_refreshTimer->isActive();
}

void PatternsPanel::startCollection(bool manual)
{
    if (!m_model)
        return;
    if (m_loading && !manual) {
        m_dirty = true;
        return;
    }
    m_dirty = false;
    m_pendingRefresh = false;
    m_refreshTimer->stop();
    cancelCollection();
    const int generation = ++m_generation;
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_cancel = cancel;
    if (m_compareMode && !canCompare()) {
        setCompareMode(false);
        return;
    }
    if (m_compareMode) {
        // Сравнение (F-24): ВСЕ строки вкладки — фильтр времени скрыл бы
        // «было»; прочие фильтры — копией, решаются в воркере по первой
        // строке записи.
        const LogScanSnapshot all = m_model->scanSnapshot(/*filteredOnly=*/false);
        MessageTemplates::RecordFilter filter;
        filter.levels = m_model->logLevelFilter();
        filter.hiddenFiles = m_model->hiddenFiles();
        filter.rules = m_model->filterRules();
        filter.scanner = m_model->fieldSource().scanner();
        const MessageTemplates::Interval after = filterInterval();
        const MessageTemplates::Interval before = MessageTemplates::previousInterval(after);
        m_inFlight = true;
        if (!m_hasComparison)
            showPlaceholder(tr("Comparing the intervals…"));
        m_watcher.setFuture(QtConcurrent::run([all, filter, before, after, cancel, generation]() {
            Outcome out;
            out.generation = generation;
            out.compare = true;
            QElapsedTimer timer;
            timer.start();
            out.comparison = MessageTemplates::compare(all, before, after, &filter, cancel.get());
            out.ms = timer.elapsed();
            return out;
        }));
        return;
    }
    // Шаблоны ПОКАЗАННЫХ строк: то, что на экране, и сворачивается.
    const LogScanSnapshot snapshot = m_model->scanSnapshot(/*filteredOnly=*/true);
    m_inFlight = true;
    if (!m_hasResult)
        showPlaceholder(tr("Collecting the patterns…"));
    m_watcher.setFuture(QtConcurrent::run([snapshot, cancel, generation]() {
        Outcome out;
        out.generation = generation;
        QElapsedTimer timer;
        timer.start();
        out.result = MessageTemplates::collect(snapshot, cancel.get());
        out.ms = timer.elapsed();
        return out;
    }));
}

void PatternsPanel::onFinished()
{
    m_inFlight = false;
    const QFuture<Outcome> future = m_watcher.future();
    if (future.resultCount() > 0) {
        Outcome out = future.result();
        if (out.compare) {
            if (out.generation == m_generation && m_compareMode && !out.comparison.cancelled) {
                m_comparison = std::move(out.comparison);
                m_collectMs = out.ms;
                m_hasComparison = true;
                rebuildChangeRows();
                emit collected();
            }
        } else if (out.generation == m_generation && !m_compareMode && !out.result.cancelled) {
            m_result = std::move(out.result);
            m_collectMs = out.ms;
            m_hasResult = true;
            rebuildRows();
            emit collected();
        }
    }
    if (m_pendingRefresh || m_dirty) {
        m_pendingRefresh = false;
        if (isVisible() && !m_loading)
            m_refreshTimer->start();
        else
            m_dirty = true;
    }
}

void PatternsPanel::rebuildRows()
{
    if (!m_hasResult) {
        m_table->setRows({}, {});
        return;
    }
    const auto& patterns = m_result.patterns;
    QVector<int> order;
    order.reserve(patterns.size());
    for (int i = 0; i < patterns.size(); ++i) {
        if (m_search.isEmpty() || patterns[i].text.contains(m_search, Qt::CaseInsensitive))
            order.append(i);
    }
    const auto earlier = [&patterns](int a, int b) {
        const bool ta = hasTimestampMs(patterns[a].firstMs);
        const bool tb = hasTimestampMs(patterns[b].firstMs);
        if (ta != tb)
            return ta;
        if (ta && patterns[a].firstMs != patterns[b].firstMs)
            return patterns[a].firstMs < patterns[b].firstMs;
        return patterns[a].firstRow < patterns[b].firstRow;
    };
    // Итог уже по убыванию числа; остальные порядки — устойчиво от него.
    if (m_sort == Sort::Rarest) {
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            if (patterns[a].count != patterns[b].count)
                return patterns[a].count < patterns[b].count;
            return earlier(a, b);
        });
    } else if (m_sort == Sort::FirstSeen) {
        std::stable_sort(order.begin(), order.end(), earlier);
    } else if (m_sort == Sort::Alphabetical) {
        // По тексту на виду (без отрезанной метки), без регистра.
        QVector<QString> shown(patterns.size());
        for (const int i : std::as_const(order))
            shown[i] = patterns[i].text.mid(MessageTemplates::displayStart(patterns[i].text));
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            const int c = shown[a].compare(shown[b], Qt::CaseInsensitive);
            if (c != 0)
                return c < 0;
            return earlier(a, b);
        });
    }
    setHoveredBar(-1, -1);
    m_table->setRows(m_result.patterns, order, m_result.grid, m_result.hasGrid);
    if (patterns.isEmpty())
        showPlaceholder(m_model && m_model->rowCount() == 0 ? tr("No lines are shown — there is nothing to collect.")
                                                            : tr("No patterns."));
    else
        showPlaceholder(QString());
    updateStatus();
}

void PatternsPanel::updateStatus()
{
    if (m_compareMode) {
        if (!m_hasComparison) {
            m_status->setText(QString());
            return;
        }
        const QLocale locale;
        const auto& c = m_comparison;
        QString text = tr("%1 new · %2 gone · %3 up · %4 down · %5 unchanged")
                           .arg(c.count(MessageTemplates::Change::New))
                           .arg(c.count(MessageTemplates::Change::Gone))
                           .arg(c.count(MessageTemplates::Change::Up))
                           .arg(c.count(MessageTemplates::Change::Down))
                           .arg(c.count(MessageTemplates::Change::Same));
        text += tr(" · %1 → %2")
                    .arg(locale.toString(qlonglong(c.beforeRecords)),
                         ShortCount::plural(c.afterRecords, u"record", u"records", locale));
        text += durationText(m_collectMs);
        text += QLatin1Char('\n') + tr("All the lines of the tab with its level, text and file filters");
        if (c.capped)
            text += QLatin1Char('\n') + tr("Too many distinct messages — the counts are approximate.");
        m_status->setText(text);
        return;
    }
    if (!m_hasResult) {
        m_status->setText(QString());
        return;
    }
    const QLocale locale;
    const int total = int(m_result.patterns.size());
    const int shown = m_table->rowCount();
    const QString patternsText = shown == total
        ? ShortCount::plural(total, u"pattern", u"patterns", locale)
        : tr("%1 of %2").arg(locale.toString(shown),
                             ShortCount::plural(total, u"pattern", u"patterns", locale));
    QString text = tr("%1 in %2")
                       .arg(patternsText, ShortCount::plural(m_result.records, u"record", u"records", locale));
    text += tr(" · of the shown lines") + durationText(m_collectMs);
    if (m_result.capped)
        text += QLatin1Char('\n') + tr("Too many distinct messages — the counts are approximate.");
    m_status->setText(text);
}

int PatternsPanel::rowCount() const
{
    return m_table->rowCount();
}

const MessageTemplates::Pattern* PatternsPanel::patternAt(int row) const
{
    return m_table->patternAt(row);
}

void PatternsPanel::setSort(Sort sort)
{
    if (m_sort == sort)
        return;
    m_sort = sort;
    if (m_sortCombo->currentIndex() != int(sort)) {
        const QSignalBlocker block(m_sortCombo);
        m_sortCombo->setCurrentIndex(int(sort));
    }
    updateSortIndicator();
    rebuildRows();
}

void PatternsPanel::setSearchText(const QString& text)
{
    if (m_search == text)
        return;
    m_search = text;
    if (m_searchEdit->text() != text) {
        const QSignalBlocker block(m_searchEdit);
        m_searchEdit->setText(text);
    }
    rebuildRows();
}

void PatternsPanel::requestAction(int row, Action action)
{
    QString text, example;
    if (m_compareMode) {
        const MessageTemplates::ChangeRow* c = changeAt(row);
        if (!c)
            return;
        text = c->text;
        example = c->example;
    } else {
        const MessageTemplates::Pattern* p = patternAt(row);
        if (!p)
            return;
        text = p->text;
        example = p->example;
    }
    const QString regex = MessageTemplates::regexFor(example);
    switch (action) {
    case Action::GoToNext: {
        QString why;
        if (!canGoToNext(row, &why)) {
            emit statusMessage(why);
            break;
        }
        emit goToNextRequested(regex);
        break;
    }
    case Action::ShowOnly:
        emit filterRequested(regex, false, MessageTemplates::ruleLabel(text));
        break;
    case Action::Hide:
        emit filterRequested(regex, true, MessageTemplates::ruleLabel(text));
        break;
    case Action::Highlight:
        emit highlightRequested(regex);
        break;
    case Action::CopyPattern:
        QGuiApplication::clipboard()->setText(text);
        emit statusMessage(tr("The pattern is copied"));
        break;
    case Action::CopyExample:
        QGuiApplication::clipboard()->setText(example);
        emit statusMessage(tr("An example line is copied"));
        break;
    }
}

// ---------------------------------------------------------------------------
// Сравнение интервалов (F-24)
// ---------------------------------------------------------------------------

bool PatternsPanel::canCompare() const
{
    return m_model && m_model->startTimeFilter().isValid() && m_model->endTimeFilter().isValid()
           && m_model->startTimeFilter() <= m_model->endTimeFilter();
}

MessageTemplates::Interval PatternsPanel::filterInterval() const
{
    // Фильтр времени включает обе границы — правило в MessageTemplates::intervalOfTimeFilter.
    if (!canCompare())
        return {};
    return MessageTemplates::intervalOfTimeFilter(m_model->startTimeFilter().toMSecsSinceEpoch(),
                                                  m_model->endTimeFilter().toMSecsSinceEpoch());
}

void PatternsPanel::setCompareMode(bool on)
{
    if (on && !canCompare())
        on = false;
    if (on == m_compareMode) {
        if (on && isVisible())
            startCollection(/*manual=*/true);   // интервал мог смениться — сравнить заново
        return;
    }
    m_compareMode = on;
    cancelCollection();
    ++m_generation;
    m_refreshTimer->stop();
    m_pendingRefresh = false;
    m_hasComparison = false;
    m_comparison = MessageTemplates::Comparison();
    m_changes->setRows({}, {});
    updateCompareControls();
    if (on) {
        if (isVisible())
            startCollection(/*manual=*/true);
        else
            m_dirty = true;
    } else {
        // Шаблоны показанных строк — заново: фильтр за время сравнения мог смениться.
        if (m_hasResult)
            rebuildRows();
        else
            showPlaceholder(m_model ? tr("Collecting the patterns…")
                                    : tr("Open a log file to see the patterns of its messages."));
        if (m_model) {
            if (isVisible() && !m_loading)
                startCollection();
            else
                m_dirty = true;
        }
    }
    emit compareModeChanged(on);
}

void PatternsPanel::updateCompareControls()
{
    const bool can = canCompare();
    m_compareButton->setVisible(!m_compareMode);
    m_compareButton->setEnabled(can);
    m_compareButton->setToolTip(
        can ? tr("Compare the patterns of the time filter interval with the interval of the same length right "
                 "before it: what is new, what is gone, what grew or dropped")
            : tr("Set a time filter with both bounds — drag over the timeline, double-click its bar or use the "
                 "Time Filter panel — to compare it with the interval right before it"));
    m_compareBar->setVisible(m_compareMode);
    m_sortCombo->setVisible(!m_compareMode);
    m_compareTitle->setText(compareTitle());
    if (m_compareMode && !m_hasComparison)
        showPlaceholder(tr("Comparing the intervals…"));
}

QString PatternsPanel::compareTitle() const
{
    if (!m_compareMode || !canCompare())
        return QString();
    const MessageTemplates::Interval after = filterInterval();
    return intervalsTitle(after, MessageTemplates::previousInterval(after));
}

QString PatternsPanel::intervalText(const MessageTemplates::Interval& interval, bool dated, bool minutes, bool seconds)
{
    QString format = minutes ? QStringLiteral("HH:mm") : seconds ? QStringLiteral("HH:mm:ss") : QStringLiteral("HH:mm:ss.zzz");
    if (dated)
        format.prepend(QStringLiteral("dd.MM "));
    const auto edge = [&format](qint64 ms) { return QDateTime::fromMSecsSinceEpoch(ms).toString(format); };
    return edge(interval.fromMs) + QChar(0x2013) + edge(interval.shownEndMs());
}

QString PatternsPanel::intervalsTitle(const MessageTemplates::Interval& after, const MessageTemplates::Interval& before)
{
    // Точность — по самой «мелкой» границе: минуты, секунды или миллисекунды.
    // Границы — как их видит пользователь (shownEndMs: без технического «+1 мс»).
    bool minutes = true, seconds = true;
    for (const qint64 ms : {before.fromMs, before.shownEndMs(), after.fromMs, after.shownEndMs()}) {
        const QTime t = QDateTime::fromMSecsSinceEpoch(ms).time();
        minutes = minutes && t.second() == 0 && t.msec() == 0;
        seconds = seconds && t.msec() == 0;
    }
    // Интервалы в разных сутках — с датой.
    // Конец ровно в полночь — ещё те же сутки.
    const bool dated = QDateTime::fromMSecsSinceEpoch(before.fromMs).date()
                       != QDateTime::fromMSecsSinceEpoch(qMax(after.fromMs, after.shownEndMs() - 1)).date();
    return tr("%1 vs %2").arg(intervalText(after, dated, minutes, seconds),
                              intervalText(before, dated, minutes, seconds));
}

QString PatternsPanel::placeholderText() const
{
    if (!m_compareMode)
        return m_placeholder->isVisible() ? m_placeholder->text() : QString();
    if (!m_hasComparison)
        return QString();
    const auto& c = m_comparison;
    if (!c.hasTimestamps)
        return tr("No record has a timestamp — the intervals cannot be compared.");
    if (c.beforeRecords == 0) {
        const QString title = intervalsTitle(c.after, c.before);
        return tr("Nothing was logged in the previous interval (%1): it is before the log starts, or the filters "
                  "hide it. There is nothing to compare with.")
            .arg(title.mid(title.indexOf(QStringLiteral(" vs ")) + 4));
    }
    if (m_changes->rowCount() == 0)
        return m_search.isEmpty() ? tr("Nothing changed: the same patterns at about the same rate. "
                                       "Turn on \"Show unchanged\" to list them.")
                                  : tr("No patterns match the search.");
    return QString();
}

void PatternsPanel::rebuildChangeRows()
{
    if (!m_hasComparison) {
        m_changes->setRows({}, {});
        return;
    }
    const auto& rows = m_comparison.rows;
    QVector<int> order;
    order.reserve(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        if (!m_showUnchanged && rows[i].change == MessageTemplates::Change::Same)
            continue;
        if (!m_search.isEmpty() && !rows[i].text.contains(m_search, Qt::CaseInsensitive))
            continue;
        order.append(i);
    }
    const QString title = intervalsTitle(m_comparison.after, m_comparison.before);
    const int vs = title.indexOf(QStringLiteral(" vs "));
    m_changes->setRows(rows, order, title.mid(vs + 4), title.left(vs));
    m_compareTitle->setText(title);
    showPlaceholder(placeholderText());
    updateStatus();
}

void PatternsPanel::setShowUnchanged(bool show)
{
    if (m_showUnchanged == show)
        return;
    m_showUnchanged = show;
    if (m_unchangedCheck->isChecked() != show) {
        const QSignalBlocker block(m_unchangedCheck);
        m_unchangedCheck->setChecked(show);
    }
    rebuildChangeRows();
}

int PatternsPanel::changeRowCount() const
{
    return m_changes->rowCount();
}

const MessageTemplates::ChangeRow* PatternsPanel::changeAt(int row) const
{
    return m_changes->rowAt(row);
}

bool PatternsPanel::canGoToNext(int row, QString* why) const
{
    if (!m_compareMode)
        return patternAt(row) != nullptr;
    const MessageTemplates::ChangeRow* c = changeAt(row);
    if (!c)
        return false;
    if (c->change == MessageTemplates::Change::Gone) {
        if (why) {
            *why = tr("The pattern occurs only in the previous interval, which the time filter hides — reset "
                      "the time filter to go to its lines");
            if (hasTimestampMs(c->lastBeforeMs))
                *why += tr(" (the last one is at %1)").arg(timeText(c->lastBeforeMs));
        }
        return false;
    }
    return true;
}

QString PatternsPanel::changeText(const MessageTemplates::ChangeRow& row)
{
    // «×2.3», «×5», «×12» — во сколько раз.
    const auto times = [](qint64 a, qint64 b) {
        const double ratio = double(a) / double(qMax<qint64>(1, b));
        const QLocale locale;
        if (ratio >= 10)
            return QStringLiteral("×") + locale.toString(qRound64(ratio));
        const int tenths = qRound(ratio * 10);
        return QStringLiteral("×") + locale.toString(tenths / 10.0, 'f', tenths % 10 ? 1 : 0);
    };
    switch (row.change) {
    case MessageTemplates::Change::New: return tr("+ New");
    case MessageTemplates::Change::Gone: return tr("− Gone");
    case MessageTemplates::Change::Up: return tr("▲ Up %1").arg(times(row.after, row.before));
    case MessageTemplates::Change::Down: return tr("▼ Down %1").arg(times(row.before, row.after));
    case MessageTemplates::Change::Same: return tr("= Same");
    }
    return QString();
}
