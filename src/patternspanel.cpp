#include "patternspanel.h"

#include "apptheme.h"
#include "cardframe.h"
#include "logmodel.h"
#include "logscan.h"

#include <QAbstractTableModel>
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
            QString tip = PatternsPanel::tr("%1 record(s)").arg(QLocale().toString(qlonglong(p->count)));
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
    style()->drawControl(QStyle::CE_HeaderLabel, &label, painter, this);
    if (top.sortIndicator != QStyleOptionHeader::None) {
        QStyleOptionHeader arrow = top;
        arrow.rect = style()->subElementRect(QStyle::SE_HeaderArrow, &top, this);
        style()->drawPrimitive(QStyle::PE_IndicatorHeaderArrow, &arrow, painter, this);
    }
    // Начало и конец сетки — по краям столбиков, приглушённо (палитра — при отрисовке).
    const QStringList edges = model()->headerData(TimeColumn, Qt::Horizontal, kRangeRole).toStringList();
    if (edges.size() == 2) {
        const QRect line(rect.left() + kSparkMargin, rect.bottom() + 1 - edgeHeight - 1,
                         rect.width() - 2 * kSparkMargin, edgeHeight);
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
    m_refreshButton->setText(QString(QChar(0x27F3)));   // ⟳
    m_refreshButton->setAutoRaise(true);
    m_refreshButton->setToolTip(tr("Collect the patterns again"));
    top->addWidget(m_refreshButton);
    root->addLayout(top);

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
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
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
    updateTimeColumnWidth();
    updateSortIndicator();
    m_view->setToolTip(tr("Double-click a pattern to go to its next line in the log; right-click for more"));
    root->addWidget(m_view, 1);

    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(kRefreshDebounceMs);
    connect(m_refreshTimer, &QTimer::timeout, this, [this]() { startCollection(); });
    connect(&m_watcher, &QFutureWatcherBase::finished, this, &PatternsPanel::onFinished);
    connect(m_refreshButton, &QToolButton::clicked, this, [this]() { startCollection(/*manual=*/true); });
    connect(m_searchEdit, &QLineEdit::textChanged, this, &PatternsPanel::setSearchText);
    connect(m_sortCombo, &QComboBox::currentIndexChanged, this, [this](int index) { setSort(Sort(index)); });
    connect(m_header, &QHeaderView::sectionClicked, this, &PatternsPanel::onHeaderClicked);
    connect(m_view, &QTreeView::activated, this, [this](const QModelIndex& index) {
        requestAction(index.row(), Action::GoToNext);
    });
    connect(m_view, &QTreeView::customContextMenuRequested, this, [this](const QPoint& pos) {
        const QModelIndex index = m_view->indexAt(pos);
        if (!index.isValid())
            return;
        const int row = index.row();
        auto* menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        const auto add = [&](const QString& text, const QString& name, Action action) {
            QAction* a = menu->addAction(text);
            a->setObjectName(name);
            connect(a, &QAction::triggered, this, [this, row, action]() { requestAction(row, action); });
        };
        add(tr("Go to the Next Line of This Pattern"), QStringLiteral("patternGoToNext"), Action::GoToNext);
        menu->addSeparator();
        add(tr("Show Only This Pattern"), QStringLiteral("patternShowOnly"), Action::ShowOnly);
        add(tr("Hide This Pattern"), QStringLiteral("patternHide"), Action::Hide);
        add(tr("Highlight This Pattern"), QStringLiteral("patternHighlight"), Action::Highlight);
        menu->addSeparator();
        add(tr("Copy the Pattern"), QStringLiteral("patternCopy"), Action::CopyPattern);
        add(tr("Copy an Example Line"), QStringLiteral("patternCopyExample"), Action::CopyExample);
        menu->popup(m_view->viewport()->mapToGlobal(pos));
    });

    showPlaceholder(tr("Open a log file to see the patterns of its messages."));
}

PatternsPanel::~PatternsPanel()
{
    cancelCollection();
    m_watcher.waitForFinished();
    // Вьюпорт и заголовок — дети, живут дольше членов панели.
    m_view->viewport()->removeEventFilter(this);
    disconnect(m_header, nullptr, this, nullptr);
    // View разрушается позже членов панели и по пути спрашивает модель.
    m_table->setRows({}, {});
}

void PatternsPanel::showPlaceholder(const QString& text)
{
    m_placeholder->setText(text);
    m_placeholder->setVisible(!text.isEmpty());
    m_view->setVisible(text.isEmpty());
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
    if (m_model) {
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
        updateTimeColumnWidth();
}

bool PatternsPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (m_view && watched == m_view->viewport()) {
        if (event->type() == QEvent::MouseMove) {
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

void PatternsPanel::updateTimeColumnWidth()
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
    const int width = std::max({MessageTemplates::kBins * 4 + 2 * kSparkMargin + 2,
                            2 * widest + edge.height() + 2 * kSparkMargin, titleWidth});
    m_header->resizeSection(TimeColumn, width);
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
        if (out.generation == m_generation && !out.result.cancelled) {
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
    if (!m_hasResult) {
        m_status->setText(QString());
        return;
    }
    const QLocale locale;
    const int total = int(m_result.patterns.size());
    const int shown = m_table->rowCount();
    QString text = shown == total ? tr("%1 pattern(s) in %2 record(s)").arg(locale.toString(total),
                                                                            locale.toString(qlonglong(m_result.records)))
                                  : tr("%1 of %2 pattern(s) in %3 record(s)")
                                        .arg(locale.toString(shown), locale.toString(total),
                                             locale.toString(qlonglong(m_result.records)));
    text += tr(" · of the shown lines · %1 ms").arg(m_collectMs);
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
    const MessageTemplates::Pattern* p = patternAt(row);
    if (!p)
        return;
    const QString regex = MessageTemplates::regexFor(p->example);
    switch (action) {
    case Action::GoToNext:
        emit goToNextRequested(regex);
        break;
    case Action::ShowOnly:
        emit filterRequested(regex, false);
        break;
    case Action::Hide:
        emit filterRequested(regex, true);
        break;
    case Action::Highlight:
        emit highlightRequested(regex);
        break;
    case Action::CopyPattern:
        QGuiApplication::clipboard()->setText(p->text);
        emit statusMessage(tr("The pattern is copied"));
        break;
    case Action::CopyExample:
        QGuiApplication::clipboard()->setText(p->example);
        emit statusMessage(tr("An example line is copied"));
        break;
    }
}
