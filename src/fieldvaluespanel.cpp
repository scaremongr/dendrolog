#include "fieldvaluespanel.h"

#include "apptheme.h"
#include "cardframe.h"
#include "logmodel.h"
#include "logscan.h"
#include "schemafieldstrip.h"
#include "shortcount.h"
#include "tabletsv.h"

#include <QAbstractTableModel>
#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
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

namespace {

constexpr int kRefreshDebounceMs = 400;
constexpr int kShareRole = Qt::UserRole + 1;
constexpr int kMutedRole = Qt::UserRole + 2;
constexpr int kMenuValueChars = 28;
constexpr int kToolTipValueChars = 2000;
constexpr int kShareColumnWidth = 72;

enum Column { ValueColumn, CountColumn, ShareColumn, ColumnCount };

QString singleLine(QString value)
{
    for (QChar& c : value) {
        if (c == QLatin1Char('\n') || c == QLatin1Char('\r') || c == QLatin1Char('\t'))
            c = QLatin1Char(' ');
    }
    return value;
}

QString shortened(const QString& value, int limit)
{
    const QString one = singleLine(value).trimmed();
    return one.size() > limit ? one.left(limit - 1) + QChar(0x2026) : one;
}

// Отметка поля — тот же цвет, что у строки поля в списке и у блока в
// редакторе схем. Цвет — из палитры при отрисовке.
class FieldSwatch : public QWidget {
public:
    explicit FieldSwatch(QWidget* parent)
        : QWidget(parent)
    {
        setFixedSize(8, 16);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    void setColorIndex(int index)
    {
        m_index = index;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor fill = SchemaFieldStrip::fieldColor(m_index, palette());
        p.setPen(CardFrame::mixedColor(fill, palette().color(QPalette::Text), 0.35));
        p.setBrush(fill);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 1.5, -0.5, -1.5), 2.0, 2.0);
    }

private:
    int m_index = 0;
};

// Доля записей — полоской. Цвета — из палитры при отрисовке.
class ShareDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        opt.text.clear();
        if (const QWidget* w = option.widget)
            w->style()->drawControl(QStyle::CE_ItemViewItem, &opt, painter, w);
        const double share = index.data(kShareRole).toDouble();
        const QRect area = option.rect.adjusted(3, 4, -3, -4);
        if (area.width() < 4 || area.height() < 2)
            return;
        const bool selected = option.state & QStyle::State_Selected;
        const QColor bar = selected ? option.palette.color(QPalette::HighlightedText)
                                    : FieldValuesPanel::shareBarColor(option.palette);
        // Ненулевая доля видна хотя бы пикселем; дорожки нет — длину полоски
        // читают по ней самой, 34 % и 5 % различимы сразу.
        const int width = share > 0 ? qMax(1, int(share * area.width() + 0.5)) : 0;
        painter->save();
        painter->setPen(Qt::NoPen);
        if (width > 0) {
            painter->setBrush(bar);
            painter->drawRect(area.left(), area.top(), qMin(width, area.width()), area.height());
        }
        painter->restore();
    }
};

} // namespace

// ---------------------------------------------------------------------------
// Таблица на готовом итоге
// ---------------------------------------------------------------------------

class FieldValuesTableModel : public QAbstractTableModel {
public:
    struct Row {
        FieldValuesPanel::RowKind kind = FieldValuesPanel::RowKind::Value;
        QString text;
        qint64 count = 0;
    };

    using QAbstractTableModel::QAbstractTableModel;

    // Строки — своей копией: view обращается к модели и при разрушении
    // панели, когда её члены уже разрушены.
    void setRows(QVector<Row> rows, qint64 records)
    {
        beginResetModel();
        m_rows = std::move(rows);
        m_records = records;
        endResetModel();
    }
    const Row* rowAt(int row) const { return row >= 0 && row < m_rows.size() ? &m_rows.at(row) : nullptr; }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : int(m_rows.size());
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
            case ValueColumn: return FieldValuesPanel::tr("Value");
            case CountColumn: return FieldValuesPanel::tr("Count");
            case ShareColumn: return FieldValuesPanel::tr("Share");
            }
        }
        if (role == Qt::ToolTipRole) {
            switch (section) {
            case ValueColumn: return FieldValuesPanel::tr("The value of the field");
            case CountColumn: return FieldValuesPanel::tr("Records with this value among the shown lines");
            case ShareColumn: return FieldValuesPanel::tr("Share of the shown records");
            }
        }
        return QVariant();
    }

    static QString label(const Row& r)
    {
        switch (r.kind) {
        case FieldValuesPanel::RowKind::Value: return singleLine(r.text);
        case FieldValuesPanel::RowKind::Empty: return FieldValuesPanel::tr("(empty)");
        case FieldValuesPanel::RowKind::NoValue: return FieldValuesPanel::tr("(no value)");
        case FieldValuesPanel::RowKind::Other: return FieldValuesPanel::tr("(other values)");
        }
        return QString();
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        const Row* r = rowAt(index.row());
        if (!r)
            return QVariant();
        const double share = m_records > 0 ? double(r->count) / double(m_records) : 0.0;
        switch (role) {
        case TableTsv::ValueRole:
            if (index.column() == ValueColumn)
                return label(*r);
            if (index.column() == CountColumn)
                return qlonglong(r->count);
            if (index.column() == ShareColumn)
                return QStringLiteral("%1%").arg(share * 100.0, 0, 'f', 1);
            return QVariant();
        case Qt::DisplayRole:
            if (index.column() == ValueColumn)
                return label(*r);
            if (index.column() == CountColumn)
                return QLocale().toString(qlonglong(r->count));
            return QVariant();
        case Qt::TextAlignmentRole:
            if (index.column() == CountColumn)
                return int(Qt::AlignRight | Qt::AlignVCenter);
            return QVariant();
        case Qt::ForegroundRole:
            // Служебные строки — приглушённо (палитра — при отрисовке: роль
            // спрашивается на каждую отрисовку).
            if (r->kind != FieldValuesPanel::RowKind::Value && index.column() == ValueColumn) {
                if (const auto* view = qobject_cast<const QWidget*>(QObject::parent()))
                    return CardFrame::mutedTextColor(view->palette());
            }
            return QVariant();
        case Qt::ToolTipRole: {
            QString tip;
            switch (r->kind) {
            case FieldValuesPanel::RowKind::Value: tip = r->text.left(kToolTipValueChars); break;
            case FieldValuesPanel::RowKind::Empty: tip = FieldValuesPanel::tr("The field is there, its value is empty"); break;
            case FieldValuesPanel::RowKind::NoValue:
                tip = FieldValuesPanel::tr("The schema does not read this field in these records");
                break;
            case FieldValuesPanel::RowKind::Other:
                tip = FieldValuesPanel::tr("Values beyond the first %1 distinct ones")
                          .arg(QLocale().toString(FieldValues::kMaxValues));
                break;
            }
            return tip + QLatin1Char('\n')
                   + FieldValuesPanel::tr("%1 · %2%")
                         .arg(ShortCount::plural(r->count, u"record", u"records", QLocale()),
                              QLocale().toString(share * 100.0, 'f', 1));
        }
        case kShareRole:
            return share;
        case kMutedRole:
            return r->kind != FieldValuesPanel::RowKind::Value;
        }
        return QVariant();
    }

private:
    QVector<Row> m_rows;
    qint64 m_records = 0;
};

// ---------------------------------------------------------------------------
// FieldValuesPanel
// ---------------------------------------------------------------------------

QColor FieldValuesPanel::shareBarColor(const QPalette& palette)
{
    // Цвет выделения палитры, а где он к фону слаб (< 3:1) — ближе к тексту.
    const QColor base = palette.color(QPalette::Base);
    const QColor text = palette.color(QPalette::Text);
    QColor bar = palette.color(QPalette::Highlight);
    for (int step = 1; step <= 10 && AppTheme::contrastRatio(bar, base) < kShareContrast; ++step)
        bar = CardFrame::mixedColor(text, palette.color(QPalette::Highlight), step / 10.0);
    return bar;
}

int FieldValuesPanel::preferredHeight() const
{
    // Заголовок, подпись, поиск и строки таблицы — сколько есть, плюс одна
    // строка запаса; без строк — заглушка.
    const QMargins m = contentsMargins();
    int h = m.top() + m.bottom();
    const int spacing = layout() ? qMax(0, layout()->spacing()) : 0;
    h += qMax(m_title->sizeHint().height(), m_closeButton->sizeHint().height()) + spacing;
    if (!m_status->text().isEmpty())
        h += m_status->heightForWidth(qMax(80, width())) + spacing;
    h += m_searchEdit->sizeHint().height() + spacing;
    if (m_view->isVisibleTo(this)) {
        const int rows = m_table->rowCount();
        // Настоящая высота строки таблицы; без строк — по шрифту.
        const int hinted = rows > 0 ? m_view->sizeHintForRow(0) : 0;
        const int rowHeight = hinted > 0 ? hinted : m_view->fontMetrics().height() + 4;
        h += m_view->header()->sizeHint().height() + (rows + 1) * rowHeight + 2 * m_view->frameWidth();
    } else {
        h += m_placeholder->heightForWidth(qMax(80, width()));
    }
    return h;
}

FieldValuesPanel::FieldValuesPanel(QWidget* parent)
    : QWidget(parent)
    , m_refreshTimer(new QTimer(this))
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(2);

    auto* head = new QHBoxLayout();
    head->setContentsMargins(0, 0, 0, 0);
    head->setSpacing(4);
    auto* swatch = new FieldSwatch(this);
    m_swatch = swatch;
    head->addWidget(m_swatch);
    m_title = new QLabel(this);
    m_title->setObjectName(QStringLiteral("fieldValuesTitle"));
    head->addWidget(m_title, 1);
    m_closeButton = new QToolButton(this);
    m_closeButton->setObjectName(QStringLiteral("fieldValuesClose"));
    m_closeButton->setText(QString(QChar(0x00D7)));   // ×
    m_closeButton->setAutoRaise(true);
    m_closeButton->setToolTip(tr("Hide the values"));
    head->addWidget(m_closeButton);
    root->addLayout(head);

    m_status = new MutedLabel(QString(), this);
    m_status->setObjectName(QStringLiteral("fieldValuesStatus"));
    m_status->setWordWrap(true);
    root->addWidget(m_status);

    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setObjectName(QStringLiteral("fieldValuesSearch"));
    m_searchEdit->setPlaceholderText(tr("Find a value…"));
    m_searchEdit->setClearButtonEnabled(true);
    root->addWidget(m_searchEdit);

    m_placeholder = new MutedLabel(QString(), this);
    m_placeholder->setObjectName(QStringLiteral("fieldValuesPlaceholder"));
    m_placeholder->setWordWrap(true);
    m_placeholder->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    root->addWidget(m_placeholder, 1);

    m_view = new QTreeView(this);
    m_view->setObjectName(QStringLiteral("fieldValuesView"));
    m_table = new FieldValuesTableModel(m_view);
    m_view->setModel(m_table);
    m_view->setRootIsDecorated(false);
    m_view->setUniformRowHeights(true);
    m_view->setItemsExpandable(false);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    TableTsv::installCopyShortcut(m_view, [this]() {
        if (!m_table)
            return;
        const QVector<int> rows = TableTsv::selectedRows(*m_view);
        if (rows.isEmpty())
            return;
        TableTsv::copyTextToClipboard(TableTsv::rowsToTsv(*m_table, rows, false));
        emit statusMessage(rows.size() == 1
            ? tr("Row copied to clipboard")
            : tr("%1 rows copied to clipboard").arg(rows.size()));
    });
    m_view->setTextElideMode(Qt::ElideRight);
    m_view->setItemDelegateForColumn(ShareColumn, new ShareDelegate(m_view));
    m_view->header()->setStretchLastSection(false);
    m_view->header()->setSectionResizeMode(ValueColumn, QHeaderView::Stretch);
    m_view->header()->setSectionResizeMode(CountColumn, QHeaderView::ResizeToContents);
    m_view->header()->setSectionResizeMode(ShareColumn, QHeaderView::Fixed);
    m_view->header()->resizeSection(ShareColumn, kShareColumnWidth);
    m_view->setToolTip(tr("Double-click a value to show only its records; right-click for more"));
    root->addWidget(m_view, 1);

    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(kRefreshDebounceMs);
    connect(m_refreshTimer, &QTimer::timeout, this, [this]() { startCollection(); });
    connect(&m_watcher, &QFutureWatcherBase::finished, this, &FieldValuesPanel::onFinished);
    connect(m_closeButton, &QToolButton::clicked, this, &FieldValuesPanel::closeRequested);
    connect(m_searchEdit, &QLineEdit::textChanged, this, &FieldValuesPanel::setSearchText);
    connect(m_view, &QTreeView::activated, this,
            [this](const QModelIndex& index) { requestAction(index.row(), Action::ShowOnly); });
    connect(m_view, &QTreeView::customContextMenuRequested, this, [this](const QPoint& pos) {
        const QModelIndex index = m_view->indexAt(pos);
        if (!index.isValid())
            return;
        QMenu* menu = createMenu(index.row());
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(m_view->viewport()->mapToGlobal(pos));
    });

    setField(0, QString());
}

FieldValuesPanel::~FieldValuesPanel()
{
    cancelCollection();
    m_watcher.waitForFinished();
    // View разрушается позже членов панели и по пути спрашивает модель.
    disconnect(m_searchEdit, nullptr, this, nullptr);
    m_table->setRows({}, 0);
}

void FieldValuesPanel::showPlaceholder(const QString& text)
{
    m_placeholder->setText(text);
    m_placeholder->setVisible(!text.isEmpty());
    m_view->setVisible(text.isEmpty());
    emit contentHeightChanged();
}

void FieldValuesPanel::resetResult()
{
    cancelCollection();
    ++m_generation;
    m_hasResult = false;
    m_result = FieldValues::Result();
    m_table->setRows({}, 0);
    m_status->setText(QString());
}

void FieldValuesPanel::setModel(LogModel* model)
{
    if (m_model == model)
        return;
    if (m_model) {
        disconnect(m_model, nullptr, this, nullptr);
        disconnect(&m_model->fieldSource(), nullptr, this, nullptr);
    }
    m_model = model;
    resetResult();
    if (m_model) {
        connect(m_model, &QAbstractItemModel::rowsInserted, this, [this]() { scheduleRefresh(); });
        connect(m_model, &QAbstractItemModel::rowsRemoved, this, [this]() { scheduleRefresh(); });
        connect(m_model, &QAbstractItemModel::modelReset, this, [this]() { scheduleRefresh(); });
        // Значения — показанных строк: фильтр меняет их всегда.
        connect(m_model, &LogModel::modelFiltered, this, [this]() { scheduleRefresh(); });
        // Схема сменилась: поля — другие.
        connect(&m_model->fieldSource(), &FieldSource::schemasChanged, this, [this]() { scheduleRefresh(); });
        connect(m_model, &QObject::destroyed, this, [this]() {
            m_model = nullptr;
            m_refreshTimer->stop();
            resetResult();
            showPlaceholder(tr("Open a log file to see the values of its fields."));
        });
    }
    m_refreshTimer->stop();
    if (!m_model)
        showPlaceholder(tr("Open a log file to see the values of its fields."));
    else if (m_field.isEmpty())
        showPlaceholder(tr("Choose Values… in the menu of a field."));
    else
        showPlaceholder(tr("Counting the values…"));
    if (isVisible())
        startCollection();
    else
        m_dirty = true;
}

void FieldValuesPanel::setField(int colorIndex, const QString& name)
{
    m_colorIndex = colorIndex;
    static_cast<FieldSwatch*>(m_swatch)->setColorIndex(colorIndex);
    m_swatch->setVisible(!name.isEmpty());
    m_title->setText(name.isEmpty() ? tr("Values") : tr("Values of %1").arg(name));
    if (m_field == name && m_hasResult)
        return;
    m_field = name;
    resetResult();
    m_refreshTimer->stop();
    if (!m_model) {
        showPlaceholder(tr("Open a log file to see the values of its fields."));
        return;
    }
    if (m_field.isEmpty()) {
        showPlaceholder(tr("Choose Values… in the menu of a field."));
        return;
    }
    showPlaceholder(tr("Counting the values…"));
    if (isVisible())
        startCollection();
    else
        m_dirty = true;
}

void FieldValuesPanel::scheduleRefresh()
{
    if (!m_model || m_field.isEmpty())
        return;
    if (m_loading || !isVisible()) {
        m_dirty = true;
        return;
    }
    // Идущий расчёт не перезапускаем (на растущем логе он не закончился бы
    // никогда): следующий — по его концу.
    if (m_inFlight) {
        m_pendingRefresh = true;
        return;
    }
    if (!m_refreshTimer->isActive())
        m_refreshTimer->start();
}

void FieldValuesPanel::setLoading(bool loading)
{
    if (m_loading == loading)
        return;
    m_loading = loading;
    if (!loading)
        scheduleRefresh();
}

void FieldValuesPanel::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (m_dirty)
        startCollection();
}

void FieldValuesPanel::cancelCollection()
{
    if (m_cancel)
        m_cancel->store(true, std::memory_order_relaxed);
}

bool FieldValuesPanel::isComputing() const
{
    return m_inFlight || m_refreshTimer->isActive();
}

void FieldValuesPanel::startCollection()
{
    if (!m_model || m_field.isEmpty())
        return;
    if (m_loading) {
        m_dirty = true;
        return;
    }
    m_dirty = false;
    m_pendingRefresh = false;
    m_refreshTimer->stop();
    const int column = int(m_model->availableFields().indexOf(m_field));
    if (column < 0) {
        resetResult();
        showPlaceholder(tr("This tab has no field %1.").arg(m_field));
        return;
    }
    cancelCollection();
    const int generation = ++m_generation;
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_cancel = cancel;
    const LogScanSnapshot snapshot = m_model->scanSnapshot(/*filteredOnly=*/true);
    const FieldScanner scanner = m_model->fieldSource().scanner();
    m_inFlight = true;
    if (!m_hasResult)
        showPlaceholder(tr("Counting the values…"));
    m_watcher.setFuture(QtConcurrent::run([snapshot, scanner, column, cancel, generation]() {
        Outcome out;
        out.generation = generation;
        out.result = FieldValues::collect(snapshot, scanner, column, cancel.get());
        return out;
    }));
}

void FieldValuesPanel::onFinished()
{
    m_inFlight = false;
    const QFuture<Outcome> future = m_watcher.future();
    if (future.resultCount() > 0) {
        Outcome out = future.result();
        if (out.generation == m_generation && !out.result.cancelled) {
            m_result = std::move(out.result);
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

void FieldValuesPanel::rebuildRows()
{
    if (!m_hasResult) {
        m_table->setRows({}, 0);
        return;
    }
    QVector<FieldValuesTableModel::Row> rows;
    rows.reserve(m_result.values.size() + 3);
    for (const FieldValues::Value& v : std::as_const(m_result.values)) {
        if (m_search.isEmpty() || v.text.contains(m_search, Qt::CaseInsensitive))
            rows.append({RowKind::Value, v.text, v.count});
    }
    if (m_search.isEmpty()) {
        if (m_result.empty > 0)
            rows.append({RowKind::Empty, QString(), m_result.empty});
        if (m_result.noValue > 0)
            rows.append({RowKind::NoValue, QString(), m_result.noValue});
        if (m_result.other > 0)
            rows.append({RowKind::Other, QString(), m_result.other});
    }
    m_table->setRows(std::move(rows), m_result.records);
    if (m_result.records == 0)
        showPlaceholder(tr("No lines are shown — there is nothing to count."));
    else if (m_table->rowCount() == 0)
        showPlaceholder(tr("No value contains “%1”.").arg(m_search));
    else
        showPlaceholder(QString());
    updateStatus();
    emit contentHeightChanged();
}

QString FieldValuesPanel::statusText() const
{
    return m_status->text();
}

void FieldValuesPanel::updateStatus()
{
    if (!m_hasResult) {
        m_status->setText(QString());
        return;
    }
    const QLocale locale;
    const qint64 distinct = m_result.values.size() + (m_result.empty > 0 ? 1 : 0);
    QString text = QStringLiteral("%1 · %2")
                       .arg(ShortCount::plural(distinct, u"value", u"values", locale),
                            ShortCount::plural(m_result.records, u"entry", u"entries", locale));
    if (m_result.capped)
        text += QLatin1Char('\n')
                + tr("More than %1 distinct values — the rest are counted together.")
                      .arg(locale.toString(FieldValues::kMaxValues));
    m_status->setText(text);
}

int FieldValuesPanel::rowCount() const
{
    return m_table->rowCount();
}

FieldValuesPanel::RowKind FieldValuesPanel::rowKind(int row) const
{
    const auto* r = m_table->rowAt(row);
    return r ? r->kind : RowKind::NoValue;
}

QString FieldValuesPanel::valueAt(int row) const
{
    const auto* r = m_table->rowAt(row);
    return r ? r->text : QString();
}

qint64 FieldValuesPanel::countAt(int row) const
{
    const auto* r = m_table->rowAt(row);
    return r ? r->count : 0;
}

void FieldValuesPanel::setSearchText(const QString& text)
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

QMenu* FieldValuesPanel::createMenu(int row)
{
    auto* menu = new QMenu(this);
    const auto* r = m_table->rowAt(row);
    if (!r)
        return menu;
    const bool value = r->kind == RowKind::Value;
    // Правило фильтра не ищет в пустом поле (FilterRuleSet::textContains),
    // поэтому у «(empty)» действий нет, как у прочих служебных строк.
    const bool filterable = value;
    const QString shown = value ? shortened(r->text, kMenuValueChars) : FieldValuesTableModel::label(*r);
    const auto add = [&](const QString& text, const QString& objectName, Action action, bool enabled) {
        QAction* a = menu->addAction(text);
        a->setObjectName(objectName);
        a->setEnabled(enabled);
        connect(a, &QAction::triggered, this, [this, row, action]() { requestAction(row, action); });
    };
    add(tr("Show Only Lines with %1 “%2”").arg(m_field, shown), QStringLiteral("fieldValueShowOnly"),
        Action::ShowOnly, filterable);
    add(tr("Hide Lines with %1 “%2”").arg(m_field, shown), QStringLiteral("fieldValueHide"), Action::Hide,
        filterable);
    add(tr("Highlight Lines with “%1”").arg(shown), QStringLiteral("fieldValueHighlight"), Action::Highlight, value);
    menu->addSeparator();
    add(tr("Copy Value"), QStringLiteral("fieldValueCopy"), Action::Copy, value);
    const QVector<int> targetRows = m_view ? TableTsv::targetRowsForContextRow(*m_view, row)
                                           : QVector<int>{ row };
    QAction* copyRow = menu->addAction(
        targetRows.size() > 1 ? tr("Copy Selected Rows") : tr("Copy Row"));
    copyRow->setObjectName(QStringLiteral("fieldValueCopyRow"));
    copyRow->setEnabled(m_table && !targetRows.isEmpty());
    connect(copyRow, &QAction::triggered, this, [this, targetRows]() {
        if (!m_table || targetRows.isEmpty())
            return;
        TableTsv::copyTextToClipboard(TableTsv::rowsToTsv(*m_table, targetRows, false));
        emit statusMessage(targetRows.size() == 1
            ? tr("Row copied to clipboard")
            : tr("%1 rows copied to clipboard").arg(targetRows.size()));
    });

    QAction* copyTable = menu->addAction(tr("Copy Table"));
    copyTable->setObjectName(QStringLiteral("fieldValueCopyTable"));
    copyTable->setEnabled(m_table && m_table->rowCount() > 0);
    connect(copyTable, &QAction::triggered, this, [this]() {
        if (!m_table)
            return;
        TableTsv::copyTextToClipboard(TableTsv::tableToTsv(*m_table));
        emit statusMessage(tr("Table copied to clipboard"));
    });
    return menu;
}

void FieldValuesPanel::requestAction(int row, Action action)
{
    const auto* r = m_table->rowAt(row);
    if (!r || m_field.isEmpty())
        return;
    const bool value = r->kind == RowKind::Value;
    switch (action) {
    case Action::ShowOnly:
    case Action::Hide:
        if (value)
            emit filterRequested(m_field, FieldValues::exactRegex(r->text), action == Action::Hide);
        break;
    case Action::Highlight:
        if (value)
            emit highlightRequested(r->text);
        break;
    case Action::Copy:
        if (value) {
            QGuiApplication::clipboard()->setText(r->text);
            emit statusMessage(tr("%1 copied").arg(m_field));
        }
        break;
    }
}
