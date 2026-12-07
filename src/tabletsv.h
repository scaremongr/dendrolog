#ifndef TABLETSV_H
#define TABLETSV_H

#include <QString>
#include <QVector>

#include <functional>

class QAbstractItemModel;
class QAbstractItemView;

namespace TableTsv {

// Роли модели для табличного TSV-экспорта (U-71):
//   • ValueRole — «чистое» значение ячейки (число без разделителей разрядов,
//     полный текст шаблона или вычисляемая доля, если DisplayRole пуст);
//   • SkipColumnRole — горизонтальный заголовок возвращает true для
//     чисто графических столбцов (например, спарклайн Over time в Patterns).
inline constexpr int ValueRole = Qt::UserRole + 90;
inline constexpr int SkipColumnRole = Qt::UserRole + 91;

QString sanitizeCell(QString text);
QVector<int> exportedColumns(const QAbstractItemModel& model);
QString cellText(const QAbstractItemModel& model, int row, int column);
QString headerLine(const QAbstractItemModel& model);
QString rowsToTsv(const QAbstractItemModel& model, const QVector<int>& rows,
                  bool includeHeader = false);
QString tableToTsv(const QAbstractItemModel& model);

QVector<int> selectedRows(const QAbstractItemView& view);
QVector<int> targetRowsForContextRow(const QAbstractItemView& view, int contextRow);

void copyTextToClipboard(const QString& text);
void installCopyShortcut(QAbstractItemView* view, std::function<void()> onCopy = {});

} // namespace TableTsv

#endif // TABLETSV_H
