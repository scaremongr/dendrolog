#include "tabletsv.h"

#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QClipboard>
#include <QEvent>
#include <QGuiApplication>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QKeySequence>

#include <algorithm>
#include <numeric>

namespace TableTsv {

namespace {

class CopyFilter final : public QObject {
public:
    CopyFilter(QAbstractItemView* view, std::function<void()> onCopy)
        : QObject(view)
        , m_view(view)
        , m_onCopy(std::move(onCopy))
    {}

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched != m_view || !event)
            return false;
        if (event->type() == QEvent::ShortcutOverride) {
            auto* ke = static_cast<QKeyEvent*>(event);
            if (ke->matches(QKeySequence::Copy)) {
                event->accept();
                return true;
            }
        } else if (event->type() == QEvent::KeyPress) {
            auto* ke = static_cast<QKeyEvent*>(event);
            if (ke->matches(QKeySequence::Copy)) {
                if (m_onCopy) {
                    m_onCopy();
                } else if (m_view && m_view->model()) {
                    copyTextToClipboard(rowsToTsv(*m_view->model(), selectedRows(*m_view), false));
                }
                event->accept();
                return true;
            }
        }
        return false;
    }

private:
    QAbstractItemView* m_view = nullptr;
    std::function<void()> m_onCopy;
};

} // namespace

QString sanitizeCell(QString text)
{
    text.replace(QStringLiteral("\r\n"), QStringLiteral(" "));
    text.replace(QLatin1Char('\r'), QLatin1Char(' '));
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    text.replace(QLatin1Char('\t'), QLatin1Char(' '));
    return text;
}

QVector<int> exportedColumns(const QAbstractItemModel& model)
{
    QVector<int> cols;
    const int count = model.columnCount();
    cols.reserve(count);
    for (int c = 0; c < count; ++c) {
        if (!model.headerData(c, Qt::Horizontal, SkipColumnRole).toBool())
            cols.append(c);
    }
    return cols;
}

QString cellText(const QAbstractItemModel& model, int row, int column)
{
    const QModelIndex idx = model.index(row, column);
    if (!idx.isValid())
        return QString();
    const QVariant raw = model.data(idx, ValueRole);
    if (raw.isValid() && !raw.isNull())
        return sanitizeCell(raw.toString());
    return sanitizeCell(model.data(idx, Qt::DisplayRole).toString());
}

QString headerLine(const QAbstractItemModel& model)
{
    const QVector<int> cols = exportedColumns(model);
    if (cols.isEmpty())
        return QString();
    QStringList cells;
    cells.reserve(cols.size());
    for (const int col : cols)
        cells.append(sanitizeCell(model.headerData(col, Qt::Horizontal, Qt::DisplayRole).toString()));
    return cells.join(QLatin1Char('\t'));
}

QString rowsToTsv(const QAbstractItemModel& model, const QVector<int>& rows, bool includeHeader)
{
    const QVector<int> cols = exportedColumns(model);
    if (cols.isEmpty())
        return QString();
    const int totalRows = model.rowCount();
    QVector<int> validRows;
    validRows.reserve(rows.size());
    for (const int row : rows) {
        if (row >= 0 && row < totalRows)
            validRows.append(row);
    }
    if (validRows.isEmpty())
        return QString();

    QStringList lines;
    lines.reserve(validRows.size() + (includeHeader ? 1 : 0));
    if (includeHeader)
        lines.append(headerLine(model));
    for (const int row : validRows) {
        QStringList cells;
        cells.reserve(cols.size());
        for (const int col : cols)
            cells.append(cellText(model, row, col));
        lines.append(cells.join(QLatin1Char('\t')));
    }
    return lines.join(QLatin1Char('\n'));
}

QString tableToTsv(const QAbstractItemModel& model)
{
    const int n = model.rowCount();
    if (n <= 0)
        return QString();
    QVector<int> rows(n);
    std::iota(rows.begin(), rows.end(), 0);
    return rowsToTsv(model, rows, /*includeHeader=*/true);
}

QVector<int> selectedRows(const QAbstractItemView& view)
{
    const QItemSelectionModel* selection = view.selectionModel();
    if (!selection)
        return {};
    QVector<int> rows;
    const QModelIndexList rowIndexes = selection->selectedRows();
    if (!rowIndexes.isEmpty()) {
        rows.reserve(rowIndexes.size());
        for (const QModelIndex& idx : rowIndexes) {
            if (idx.isValid())
                rows.append(idx.row());
        }
    } else {
        const QModelIndexList all = selection->selectedIndexes();
        rows.reserve(all.size());
        for (const QModelIndex& idx : all) {
            if (idx.isValid())
                rows.append(idx.row());
        }
    }
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    return rows;
}

QVector<int> targetRowsForContextRow(const QAbstractItemView& view, int contextRow)
{
    const QVector<int> sel = selectedRows(view);
    if (contextRow >= 0 && sel.contains(contextRow))
        return sel;
    if (contextRow >= 0)
        return { contextRow };
    return sel;
}

void copyTextToClipboard(const QString& text)
{
    if (text.isEmpty())
        return;
    if (QClipboard* clipboard = QGuiApplication::clipboard())
        clipboard->setText(text);
}

void installCopyShortcut(QAbstractItemView* view, std::function<void()> onCopy)
{
    if (!view)
        return;
    view->installEventFilter(new CopyFilter(view, std::move(onCopy)));
}

} // namespace TableTsv
