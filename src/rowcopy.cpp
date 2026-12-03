#include "rowcopy.h"

#include "fieldsource.h"
#include "logmodel.h"
#include "logscan.h"

#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

bool RowCopy::needsBackground(const LogModel& model)
{
    return model.fieldDisplayFilterEnabled() && model.fieldSource().hasBackgroundSchema();
}

RowCopyJob::RowCopyJob(QObject* parent)
    : QObject(parent)
{
}

RowCopyJob::~RowCopyJob()
{
    cancel();
}

void RowCopyJob::cancel()
{
    if (m_cancel)
        m_cancel->store(true);
    m_cancel.reset();
    ++m_generation;   // недоставленный итог отброшен
}

void RowCopyJob::start(const LogModel& model, int firstRow, int lastRow,
                       const QHash<int, QString>& fixed)
{
    cancel();
    // Снимок на момент копирования: дальше вид может фильтроваться и
    // закрываться, в буфер идёт то, что было выбрано.
    const LogScanSnapshot snapshot = model.scanSnapshot(/*filteredOnly=*/true);
    const bool fieldsShown = model.fieldDisplayFilterEnabled();
    const QVector<int> visibleIndexes = model.visibleFieldIndexes();
    const FileSchemaSet schemas = model.fileSchemas();
    const FieldScanner scanner = model.fieldSource().scanner();
    auto cancelFlag = std::make_shared<std::atomic_bool>(false);
    m_cancel = cancelFlag;
    m_rows = qMax(0, lastRow - firstRow + 1);

    m_future = QtConcurrent::run([=]() {
        QString out;
        if (firstRow < 0 || lastRow < firstRow)
            return out;
        bool firstLine = true;
        snapshot.forEachLine(firstRow, [&](qint64 row, const LogEntryMeta& meta, QStringView text) {
            if (row > lastRow || cancelFlag->load(std::memory_order_relaxed))
                return false;
            if (!firstLine)
                out += QLatin1Char('\n');
            firstLine = false;
            const auto it = fixed.constFind(int(row));
            if (it != fixed.constEnd()) {
                out += it.value();
            } else if (!fieldsShown) {
                out += text;
            } else {
                // Текст строки валиден только внутри колбэка — без копии.
                const QString raw = QString::fromRawData(text.data(), text.size());
                out += LogModel::formatDisplayText(raw, scanner.fields(meta.sourceFile, raw), true,
                                                   visibleIndexes, schemas.forFile(meta.sourceFile));
            }
            return true;
        });
        return out;
    });
    auto* watcher = new QFutureWatcher<QString>(this);
    const int generation = m_generation;
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, generation]() {
        watcher->deleteLater();
        if (generation != m_generation)
            return;
        const bool cancelled = m_cancel && m_cancel->load();
        m_cancel.reset();
        if (!cancelled)
            emit finished(watcher->result(), m_rows);
    });
    watcher->setFuture(m_future);
}
