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

// «Over time»: записей шаблона по корзинам времени вкладки — столбиками.
// Цвет — из палитры при отрисовке.
class SparklineDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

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
        const QRect area = option.rect.adjusted(3, 3, -3, -3);
        if (area.width() < bins.size() || area.height() < 3)
            return;
        const bool selected = option.state & QStyle::State_Selected;
        const QColor bar = selected ? option.palette.color(QPalette::HighlightedText)
                                    : CardFrame::mixedColor(option.palette.color(QPalette::Text),
                                                            option.palette.color(QPalette::Base), 0.35);
        const QColor base = CardFrame::mixedColor(bar, selected ? option.palette.color(QPalette::Highlight)
                                                                : option.palette.color(QPalette::Base),
                                                  0.75);
        const double step = double(area.width()) / bins.size();
        painter->save();
        painter->setPen(Qt::NoPen);
        for (int i = 0; i < bins.size(); ++i) {
            const int x0 = area.left() + int(i * step);
            const int x1 = area.left() + int((i + 1) * step);
            const int width = qMax(1, x1 - x0 - 1);
            // Пустая корзина — тонкая черта: шкала времени видна целиком.
            const int height = bins[i] == 0 ? 1 : qMax(2, int(double(bins[i]) / top * area.height()));
            painter->setBrush(bins[i] == 0 ? base : bar);
            painter->drawRect(x0, area.bottom() - height + 1, width, height);
        }
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QSize s = QStyledItemDelegate::sizeHint(option, index);
        s.setWidth(MessageTemplates::kBins * 4 + 8);
        return s;
    }
};

} // namespace

// ---------------------------------------------------------------------------
// Таблица на готовом результате
// ---------------------------------------------------------------------------

class PatternsTableModel : public QAbstractTableModel {
public:
    using QAbstractTableModel::QAbstractTableModel;

    // Шаблоны — своей копией (общие данные с итогом панели, без копирования):
    // view обращается к модели и при разрушении панели, когда её итог уже
    // разрушен, — указатель на него был бы висячим (ASan, theme_mode).
    void setRows(const QVector<MessageTemplates::Pattern>& patterns, const QVector<int>& order)
    {
        beginResetModel();
        m_patterns = patterns;
        m_order = order;
        endResetModel();
    }

    const MessageTemplates::Pattern* patternAt(int row) const
    {
        return row >= 0 && row < m_order.size() ? &m_patterns.at(m_order[row]) : nullptr;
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
        if (role == Qt::ToolTipRole) {
            switch (section) {
            case CountColumn: return PatternsPanel::tr("Records with this pattern among the shown lines");
            case TimeColumn: return PatternsPanel::tr("When the pattern occurs: its records over the time span of the tab");
            case PatternColumn: return PatternsPanel::tr("The message with its changing parts — numbers, ids, addresses — "
                                                         "replaced by #");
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
};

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
    m_sortCombo->setToolTip(tr("Order of the patterns: the most frequent first, the rarest first — what happened "
                               "once is often the event — or by the time they first occur"));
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
    m_view->setModel(m_table);
    m_view->setRootIsDecorated(false);
    m_view->setUniformRowHeights(true);
    m_view->setItemsExpandable(false);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->setTextElideMode(Qt::ElideRight);
    m_view->setItemDelegateForColumn(TimeColumn, new SparklineDelegate(m_view));
    m_view->header()->setStretchLastSection(true);
    m_view->header()->setSectionResizeMode(CountColumn, QHeaderView::ResizeToContents);
    m_view->header()->setSectionResizeMode(TimeColumn, QHeaderView::Fixed);
    m_view->header()->resizeSection(TimeColumn, MessageTemplates::kBins * 4 + 8);
    m_view->setToolTip(tr("Double-click a pattern to go to its next line in the log; right-click for more"));
    root->addWidget(m_view, 1);

    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(kRefreshDebounceMs);
    connect(m_refreshTimer, &QTimer::timeout, this, [this]() { startCollection(); });
    connect(&m_watcher, &QFutureWatcherBase::finished, this, &PatternsPanel::onFinished);
    connect(m_refreshButton, &QToolButton::clicked, this, [this]() { startCollection(/*manual=*/true); });
    connect(m_searchEdit, &QLineEdit::textChanged, this, &PatternsPanel::setSearchText);
    connect(m_sortCombo, &QComboBox::currentIndexChanged, this, [this](int index) { setSort(Sort(index)); });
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
    }
    m_table->setRows(m_result.patterns, order);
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
