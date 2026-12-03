#include "debughooks.h"

#include "filterruleset.h"
#include "logentry.h"
#include "logmodel.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>
#include <QTime>
#include <QTimer>

#include <memory>

namespace DebugHooks {

void startUiTrace(QObject* owner)
{
    const QString tracePath = qEnvironmentVariable("DENDRO_UI_TRACE");
    if (tracePath.isEmpty())
        return;
    auto* traceFile = new QFile(tracePath, owner);
    if (!traceFile->open(QIODevice::WriteOnly | QIODevice::Truncate))
        return;
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();
    auto* hb = new QTimer(owner);
    QObject::connect(hb, &QTimer::timeout, owner, [traceFile, clock]() {
        traceFile->write(QByteArray::number(qlonglong(clock->elapsed())) + '\n');
        traceFile->flush();
    });
    hb->start(100);
}

void runBaselineDump(LogModel* model, const QString& outDir, std::function<void()> done)
{
    auto json = std::make_shared<QJsonObject>();

    auto record = [model, json](const QString& key) {
        QJsonObject step;
        const int rows = model->rowCount();
        step["rows"] = rows;
        if (rows > 0) {
            step["first"] = model->data(model->index(0, 0), Qt::DisplayRole).toString();
            step["mid"] = model->data(model->index(rows / 2, 0), Qt::DisplayRole).toString();
            step["last"] = model->data(model->index(rows - 1, 0), Qt::DisplayRole).toString();
            step["midLen"] = model->displayTextLength(rows / 2);
        }
        (*json)[key] = step;
    };

    (*json)["backend"] = model->isIndexedBackend() ? QStringLiteral("indexed")
                                                   : QStringLiteral("resident");
    record(QStringLiteral("unfiltered"));
    const QModelIndex hit =
        model->findNextOccurrence(QStringLiteral("Checksum"), 0, Qt::CaseInsensitive);
    (*json)["findChecksum"] = hit.isValid() ? hit.row() : -1;
    const QModelIndex hitBack =
        model->findPreviousOccurrence(QStringLiteral("переполнен"), 5, Qt::CaseSensitive);
    (*json)["findBackCyrillic"] = hitBack.isValid() ? hitBack.row() : -1;

    auto finish = [model, json, outDir, done = std::move(done)]() {
        QFile view(QDir(outDir).filePath(QStringLiteral("baseline_view.txt")));
        if (view.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
            QTextStream stream(&view);
            stream.setEncoding(QStringConverter::Utf8);
            const int rows = model->rowCount();
            for (int r = 0; r < rows; ++r)
                stream << model->data(model->index(r, 0), Qt::DisplayRole).toString() << '\n';
        }
        QFile out(QDir(outDir).filePath(QStringLiteral("baseline.json")));
        if (out.open(QIODevice::WriteOnly | QIODevice::Truncate))
            out.write(QJsonDocument(*json).toJson(QJsonDocument::Indented));
        if (done)
            done();
    };

    // Каждый сеттер фильтра завершается ровно одним modelFiltered (синхронно
    // или из фонового джоба), поэтому шаги строго чередуются «мутация→сигнал».
    auto step = std::make_shared<int>(0);
    QObject::connect(model, &LogModel::modelFiltered, model,
                     [model, record, finish, step](int) {
        switch (++(*step)) {
        case 1:
            record(QStringLiteral("levelErrorFatal"));
            model->setTimeRangeFilter(
                QDateTime(QDate(2026, 7, 10), QTime(9, 10, 0)),
                QDateTime(QDate(2026, 7, 10), QTime(9, 20, 0)));
            break;
        case 2:
            record(QStringLiteral("levelPlusTime"));
            model->setTimeRangeFilter(QDateTime(), QDateTime());
            break;
        case 3:
            record(QStringLiteral("levelAfterTimeReset"));
            model->setLogLevelFilter({});
            break;
        case 4: {
            record(QStringLiteral("unfilteredAgain"));
            FilterRuleSet rules;
            FilterRule inc1;
            inc1.text = QStringLiteral("Timeout");
            FilterRule inc2;
            inc2.text = QStringLiteral("Ошибка");
            inc2.connector = FilterRule::Connector::Or;
            rules.rules = {inc1, inc2};
            rules.bindFields({});
            model->setFilterRules(rules);
            break;
        }
        case 5:
            record(QStringLiteral("textTimeoutOrCyrillic"));
            finish();
            break;
        default:
            break;
        }
    });

    model->setLogLevelFilter({LogLevel::Error, LogLevel::Fatal});
}

void maybeStartBaselineDump(LogModel* model)
{
    static bool started = false;
    const QString outDir = qEnvironmentVariable("DENDRO_BASELINE_DUMP");
    if (outDir.isEmpty() || started || !model)
        return;
    started = true;
    runBaselineDump(model, outDir, [] {
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
    });
}

} // namespace DebugHooks
