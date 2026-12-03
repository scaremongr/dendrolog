// ============================================================================
// baseline_dump — env-хуки проверки без окна (M-5, src/debughooks.h):
//   • DebugHooks::runBaselineDump на одной фикстуре обоими бэкендами: серия
//     фильтров доходит до конца (все шаги в baseline.json, done — ровно раз),
//     числа шагов осмысленны (фильтр каждого шага что-то оставил и что-то
//     скрыл), baseline.json бэкендов совпадает, кроме backend и midLen
//     (на индексном — оценка), baseline_view.txt — байт в байт;
//   • без DENDRO_BASELINE_DUMP maybeStartBaselineDump ничего не запускает;
//   • DebugHooks::startUiTrace: с DENDRO_UI_TRACE пишет возрастающие метки,
//     без неё файла не создаёт.
// ============================================================================

#include "debughooks.h"
#include "testdocuments.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <cstdio>

static int failures = 0;
#define CHECK(condition, label) do { \
    if (!(condition)) { ++failures; std::fprintf(stderr, "FAIL: %s (line %d)\n", qPrintable(QString(label)), __LINE__); } \
} while (0)

// Формат scripts/generate_test_log.py (по нему серия и писалась): метки
// 2026-07-10 с 09:00 примерно на полчаса, возрастают — одно-файловая
// индексная вкладка (порядок файла) и резидентная (порядок времени)
// показывают строку в строку одно и то же. Есть Error / Fatal внутри и вне
// окна 09:10–09:20, «Checksum», «переполнен», «Timeout», «Ошибка»,
// многострочные записи.
static QByteArray fixture()
{
    static const char* const kLevels[] = { "INFO", "DEBUG", "INFO", "WARN", "ERROR", "INFO", "FATAL" };
    static const char16_t* const kMessages[] = {
        u"Connection from 10.0.0.%1 accepted",
        u"Timeout after %1 ms waiting for db.pool",
        u"Ошибка записи в сегмент %1: диск переполнен",
        u"Checksum mismatch in chunk %1",
        u"Heartbeat OK, lag=%1ms",
        u"Обработан пакет №%1 из очереди",
    };
    const QDateTime base(QDate(2026, 7, 10), QTime(9, 0, 0));
    QByteArray out;
    qint64 ms = 0;
    for (int i = 0; i < 4000; ++i) {
        ms += 300 + (i * 37) % 300;
        out += base.addMSecs(ms).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss,zzz")).toUtf8();
        out += ' ';
        out += kLevels[(i * 5) % 7];
        out += QByteArray(" [core.c") + QByteArray::number(i % 3) + "] ";
        out += QString::fromUtf16(kMessages[(i * 7) % 6]).arg(i).toUtf8();
        out += '\n';
        if (i % 11 == 0) {
            out += "    at com.dendro.core.Engine.process(Engine.java:" + QByteArray::number(i) + ")\n";
            out += "    at com.dendro.db.Pool.acquire(Pool.java:" + QByteArray::number(i) + ")\n";
        }
    }
    return out;
}

static const char* const kSteps[] = {
    "unfiltered", "levelErrorFatal", "levelPlusTime", "levelAfterTimeReset",
    "unfilteredAgain", "textTimeoutOrCyrillic",
};

struct Dump {
    QJsonObject json;
    QByteArray view;
    int doneCalls = 0;
};

static Dump runDump(testdocs::Document& doc, const QString& outDir, const QString& label)
{
    Dump dump;
    if (!doc.errors.isEmpty()) {
        CHECK(false, label + ": " + doc.errors.join(QStringLiteral("; ")));
        return dump;
    }
    DebugHooks::runBaselineDump(doc.model.get(), outDir, [&dump] { ++dump.doneCalls; });
    CHECK(testdocs::waitFor([&] { return dump.doneCalls > 0; }),
          label + ": серия фильтров не дошла до конца");
    testdocs::settle(*doc.model);
    CHECK(dump.doneCalls == 1, label + QStringLiteral(": done вызван %1 раз").arg(dump.doneCalls));

    QFile json(QDir(outDir).filePath(QStringLiteral("baseline.json")));
    CHECK(json.open(QIODevice::ReadOnly), label + ": нет baseline.json");
    dump.json = QJsonDocument::fromJson(json.readAll()).object();
    QFile view(QDir(outDir).filePath(QStringLiteral("baseline_view.txt")));
    CHECK(view.open(QIODevice::ReadOnly), label + ": нет baseline_view.txt");
    dump.view = view.readAll();
    return dump;
}

static QJsonObject comparable(QJsonObject json)
{
    json.remove(QStringLiteral("backend"));
    for (const char* key : kSteps) {
        QJsonObject step = json.value(QLatin1String(key)).toObject();
        step.remove(QStringLiteral("midLen"));
        json[QLatin1String(key)] = step;
    }
    return json;
}

static int rowsOf(const QJsonObject& json, const char* step)
{
    return json.value(QLatin1String(step)).toObject().value(QStringLiteral("rows")).toInt(-1);
}

static void testBaselineBothBackends()
{
    QTemporaryDir dir;
    const QString path = testdocs::writeFile(QDir(dir.path()), QStringLiteral("app.log"), fixture());
    CHECK(!path.isEmpty(), "фикстура не записана");
    QDir(dir.path()).mkpath(QStringLiteral("resident"));
    QDir(dir.path()).mkpath(QStringLiteral("indexed"));

    testdocs::Document resident = testdocs::buildResident({path}, QString());
    const Dump r = runDump(resident, dir.filePath(QStringLiteral("resident")), QStringLiteral("резидентный"));
    testdocs::Document indexed = testdocs::buildIndexed({path}, QString());
    const Dump x = runDump(indexed, dir.filePath(QStringLiteral("indexed")), QStringLiteral("индексный"));

    CHECK(r.json.value(QStringLiteral("backend")).toString() == QStringLiteral("resident"), "backend резидентного");
    CHECK(x.json.value(QStringLiteral("backend")).toString() == QStringLiteral("indexed"), "backend индексного");

    for (const Dump* d : {&r, &x}) {
        const QString who = d == &r ? QStringLiteral("резидентный") : QStringLiteral("индексный");
        for (const char* key : kSteps)
            CHECK(d->json.value(QLatin1String(key)).isObject(), who + ": нет шага " + key);
        const int all = rowsOf(d->json, "unfiltered");
        const int errors = rowsOf(d->json, "levelErrorFatal");
        const int window = rowsOf(d->json, "levelPlusTime");
        const int text = rowsOf(d->json, "textTimeoutOrCyrillic");
        CHECK(all > 4000, who + QStringLiteral(": строк %1").arg(all));
        CHECK(errors > 0 && errors < all, who + QStringLiteral(": Error+Fatal %1 из %2").arg(errors).arg(all));
        CHECK(window > 0 && window < errors, who + QStringLiteral(": в окне времени %1 из %2").arg(window).arg(errors));
        CHECK(rowsOf(d->json, "levelAfterTimeReset") == errors, who + ": сброс времени");
        CHECK(rowsOf(d->json, "unfilteredAgain") == all, who + ": сброс уровней");
        CHECK(text > 0 && text < all, who + QStringLiteral(": текст %1 из %2").arg(text).arg(all));
        CHECK(d->json.value(QStringLiteral("findChecksum")).toInt(-1) >= 0, who + ": Checksum не найден");
        CHECK(d->json.value(QStringLiteral("findBackCyrillic")).toInt(-1) >= 0, who + ": «переполнен» не найден");
        CHECK(d->view.count('\n') == text, who + ": строк в baseline_view.txt");
    }

    CHECK(comparable(r.json) == comparable(x.json),
          "baseline.json бэкендов расходится:\n" + QString::fromUtf8(QJsonDocument(r.json).toJson())
              + "\n---\n" + QString::fromUtf8(QJsonDocument(x.json).toJson()));
    CHECK(r.view == x.view, "baseline_view.txt бэкендов расходится");
}

static void testNoEnvNoDump()
{
    QTemporaryDir dir;
    const QString path = testdocs::writeFile(QDir(dir.path()), QStringLiteral("app.log"), fixture());
    qunsetenv("DENDRO_BASELINE_DUMP");
    testdocs::Document doc = testdocs::buildResident({path}, QString());
    int filtered = 0;
    QObject::connect(doc.model.get(), &LogModel::modelFiltered, doc.model.get(), [&](int) { ++filtered; });
    DebugHooks::maybeStartBaselineDump(doc.model.get());
    testdocs::settle(*doc.model);
    CHECK(filtered == 0, "без DENDRO_BASELINE_DUMP серия запустилась");
    CHECK(doc.model->rowCount() > 4000, "без DENDRO_BASELINE_DUMP фильтр изменился");
}

static void testUiTrace()
{
    QTemporaryDir dir;
    const QString none = dir.filePath(QStringLiteral("none.txt"));
    qunsetenv("DENDRO_UI_TRACE");
    {
        QObject owner;
        DebugHooks::startUiTrace(&owner);
        testdocs::pump(250);
    }
    CHECK(!QFile::exists(none) && QDir(dir.path()).isEmpty(), "без DENDRO_UI_TRACE появился файл");

    const QString trace = dir.filePath(QStringLiteral("trace.txt"));
    qputenv("DENDRO_UI_TRACE", trace.toLocal8Bit());
    QStringList marks;
    {
        QObject owner;
        DebugHooks::startUiTrace(&owner);
        CHECK(testdocs::waitFor([&] {
            QFile f(trace);
            if (!f.open(QIODevice::ReadOnly))
                return false;
            marks = QString::fromLatin1(f.readAll()).split('\n', Qt::SkipEmptyParts);
            return marks.size() >= 3;
        }, 10000), "DENDRO_UI_TRACE: меньше трёх меток");
    }
    qunsetenv("DENDRO_UI_TRACE");
    qint64 previous = -1;
    for (const QString& mark : marks) {
        bool ok = false;
        const qint64 value = mark.toLongLong(&ok);
        CHECK(ok && value >= previous, "DENDRO_UI_TRACE: метка «" + mark + "»");
        previous = value;
    }
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    testBaselineBothBackends();
    testNoEnvNoDump();
    testUiTrace();
    if (failures) {
        std::fprintf(stderr, "baseline_dump: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("baseline_dump: OK\n");
    return 0;
}
