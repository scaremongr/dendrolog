// ============================================================================
// tests/field_source — ленивые поля (F-17, шаг 3; docs/design/F-17.md,
// раздел 3 и таблица PR, строка 3).
//
// Поля строки — функция (текст, схема): в записях их нет, оба бэкенда
// получают их одним путём (FieldSource / FieldScanner). Проверяется:
//   • поля равны на обоих бэкендах и равны прямому FileSchema::extract;
//   • смена схемы — ни reset, ни прохода (счётчики);
//   • фильтр по полю — число вызовов extract (предфильтр, один разбор на
//     запись), на обоих бэкендах;
//   • правило по полю на многострочных записях: Include оставляет
//     стек-трейс своей записи, Exclude убирает его вместе с записью;
//     дозапись посреди записи; оба бэкенда;
//   • правило «по всей строке» на запись целиком (F-25): решается по
//     тексту первой строки записи тем же курсором — Include оставляет
//     запись со стек-трейсом, Exclude убирает её целиком, регекс, AND / OR
//     с построчным правилом и с правилом по полю, свободный текст — сам себе
//     запись, продолжения дозаписью; extract не зовётся ни разу, в том числе
//     у Background-схемы (ни на GUI-потоке, ни в воркере);
//   • предфильтр не теряет совпадение в значении с экранированием (JSON
//     \uXXXX, quoted шаблона);
//   • колонки нет в схеме вкладки — правило нейтрально; есть — ищет в поле
//     при любом показе;
//   • кэш fieldsFor переживает вставки и фильтр, сбрасывается сменой схемы и
//     сбросом файла; повторная отрисовка — ни одного extract.
//   • схема-шаблон (версия 4) — FieldLayout строит её извлекатель.
//
// Фоновые поля (F-17, шаг 6) — подставной блокирующий извлекатель
// (tests/common/blockingextractor.h, Cost::Background):
//   • 0 вызовов extract на GUI-потоке — показ, Entry Details, фильтр;
//   • строки показаны сырыми и обновляются после разблокировки (view,
//     Entry Details — «Computing fields…», затем поля);
//   • прокрутка отсеивает очередь (запрошенные давно не считаются);
//   • смена схемы, сброс строк файла и полный сброс посреди расчёта
//     отбрасывают его итог;
//   • фильтр по полю с таким извлекателем — всегда фоновый, итог равен
//     синхронному (Inline-шаблон), в том числе с дозаписью;
//   • самое долгое событие GUI-потока ≤ 50 мс процессорного времени потока
//     при прокрутке, фильтре и выборе строки, пока извлекатель заблокирован
//     (замер событий, как scrollbar_marks --bench, а не таймер ожидания;
//     настенное время зависит от нагрузки машины — S-31, threadCpuNs).
// ============================================================================

#include "blockingextractor.h"
#include "entrydetailspanel.h"
#include "fieldlayout.h"
#include "fieldsource.h"
#include "LogListView.h"
#include "filterruleset.h"
#include "indexedlogstore.h"
#include "linetemplate.h"
#include "logmodel.h"
#include "testdocuments.h"
#include "v3schema.h"
#include "viewidle.h"

#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>
#include <QScrollBar>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTemporaryDir>

#include <cstdio>
#include <functional>

// После всех заголовков: тянет <windows.h> с его макросами.
#include "../common/threadcputime.h"

using namespace testdocs;

namespace {

int g_failures = 0;
int g_checks = 0;

// Процессорное время ЭТОГО потока, нс (S-31). Настенное время события
// растёт с нагрузкой машины и без нашей работы: растровый движок Qt
// заливку высотой больше ~96 строк пикселей (жёлоб скроллбара) раздаёт
// своему пулу потоков и ждёт их семафором, а под нагрузкой раннера потоки
// пула ждут процессор. Процессорное время потока — работа GUI-потока сама
// по себе: от нагрузки почти не зависит, а лишний проход или вызов
// медленного кода на отрисовке видно в нём так же. Мера — общая,
// tests/common/threadcputime.h.
using testtime::threadCpuNs;

// Самое долгое событие GUI-потока (как в scrollbar_marks): по процессорному
// времени потока — предел; настенное — для печати.
class TimingApplication : public QApplication {
public:
    using QApplication::QApplication;
    bool notify(QObject* receiver, QEvent* event) override
    {
        if (!timing)
            return QApplication::notify(receiver, event);
        QElapsedTimer t;
        t.start();
        const qint64 cpu0 = threadCpuNs();
        const bool result = QApplication::notify(receiver, event);
        const qint64 cpuMs = (threadCpuNs() - cpu0) / 1000000;
        const qint64 ms = t.elapsed();
        const auto what = [&] {
            return QString::fromLatin1(receiver->metaObject()->className())
                + QLatin1Char('/') + QString::number(int(event->type()));
        };
        if (cpuMs > maxCpuMs) {
            maxCpuMs = cpuMs;
            maxCpuWhat = what();
        }
        if (ms > maxWallMs) {
            maxWallMs = ms;
            maxWallWhat = what();
        }
        return result;
    }
    void reset()
    {
        maxCpuMs = maxWallMs = 0;
        maxCpuWhat.clear();
        maxWallWhat.clear();
    }
    bool timing = false;
    qint64 maxCpuMs = 0;
    QString maxCpuWhat;
    qint64 maxWallMs = 0;
    QString maxWallWhat;
};

#if !defined(NDEBUG)
constexpr bool kSanitized = true;   // отладочная сборка: время не меряем строго
#elif defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr bool kSanitized = true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif
#else
constexpr bool kSanitized = false;
#endif

void check(bool ok, const QString& what)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", qPrintable(what));
    }
}

#define CHECK(cond, what) check((cond), (what))

enum class Backend { Resident, Indexed };

QString name(Backend b) { return b == Backend::Resident ? QStringLiteral("resident") : QStringLiteral("indexed"); }

Document build(Backend b, const QStringList& paths, const QString& schema)
{
    return b == Backend::Resident ? buildResident(paths, schema) : buildIndexed(paths, schema);
}

bool appendTail(Backend b, Document& doc, const QByteArray& bytes, const QString& schema)
{
    const bool ok = b == Backend::Resident ? appendResidentTail(doc, 0, bytes, schema)
                                           : appendIndexedTail(doc, 0, bytes, schema);
    return ok && settle(*doc.model, 0);
}

QString describeFields(const LogEntryFields& f)
{
    QStringList parts;
    for (const FieldSpan& s : f.spans)
        parts << QStringLiteral("%1+%2%3").arg(s.start).arg(s.size()).arg(s.isEscaped() ? "e" : "");
    return parts.join(u',');
}

bool sameFields(const LogEntryFields& a, const LogEntryFields& b)
{
    if (a.isEmpty() && b.isEmpty())
        return true;
    const int n = int(qMax(a.spans.size(), b.spans.size()));
    for (int i = 0; i < n; ++i) {
        const FieldSpan x = i < a.spans.size() ? a.spans[i] : FieldSpan();
        const FieldSpan y = i < b.spans.size() ? b.spans[i] : FieldSpan();
        if (x.isValid() != y.isValid())
            return false;
        if (x.isValid() && (x.start != y.start || x.length != y.length))
            return false;
    }
    return true;
}

FilterRuleSet fieldRule(const QString& field, const QString& text,
                        FilterRule::Action action = FilterRule::Action::Include,
                        bool regex = false)
{
    FilterRuleSet set;
    FilterRule r;
    r.fieldName = field;
    r.text = text;
    r.action = action;
    r.isRegex = regex;
    set.rules = { r };
    return set;
}

// Строки модели: ключ «файл:строка» → текст.
QMap<QString, QString> rowsOf(const LogModel& m, bool byName = false)
{
    QMap<QString, QString> out;
    for (int r = 0; r < m.rowCount(); ++r) {
        const auto e = m.entryAt(r);
        if (e)
            out.insert(QStringLiteral("%1:%2").arg(byName ? QString() : e->sourceFile()->filePath)
                           .arg(e->originalLineNumber(), 6, 10, QLatin1Char('0')),
                       e->message());
    }
    return out;
}

// ---------------------------------------------------------------------------
// Многострочный лог с заданным ответом: у каждой записи поток; стек-трейс —
// без метки (продолжения), иногда с текстом, похожим на поле другого потока.
// ---------------------------------------------------------------------------
struct RecordLog {
    QByteArray bytes;
    // номер строки (с 1) → поток её записи
    QVector<QString> threadOfLine;
    // номер строки (с 1) → текст первой строки её записи и самой строки
    QVector<QString> headOfLine;
    QVector<QString> textOfLine;
};

RecordLog recordLog(int records, quint32 seed)
{
    QRandomGenerator rng(seed);
    RecordLog log;
    log.threadOfLine.append(QString()); // строки с 1
    log.headOfLine.append(QString());
    log.textOfLine.append(QString());
    const char* threads[] = { "main", "worker-1", "io-pool" };
    QDateTime ts = fixtureBaseTime();
    for (int i = 0; i < records; ++i) {
        ts = ts.addMSecs(500 + rng.bounded(500));
        const QString thread = QString::fromLatin1(threads[rng.bounded(3)]);
        const QString line = QStringLiteral("%1 [%2] %3 - request %4\n")
                                 .arg(ts.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")), thread,
                                      i % 5 == 0 ? QStringLiteral("ERROR") : QStringLiteral("INFO"))
                                 .arg(i);
        log.bytes += line.toUtf8();
        log.threadOfLine.append(thread);
        const QString head = line.chopped(1);
        log.headOfLine.append(head);
        log.textOfLine.append(head);
        const int frames = int(rng.bounded(4));
        for (int f = 0; f < frames; ++f) {
            // Строка трейса упоминает чужой поток: правило «по всей строке»
            // её бы нашло, правило по полю — нет.
            const QString frame = QStringLiteral("    at Module%1.call [main] line %2").arg(f).arg(i);
            log.bytes += (frame + QLatin1Char('\n')).toUtf8();
            log.threadOfLine.append(thread);
            log.headOfLine.append(head);
            log.textOfLine.append(frame);
        }
    }
    return log;
}

// ---------------------------------------------------------------------------

void testFieldsEqualDirectExtract(const QDir& dir)
{
    const QString path = writeFile(dir, QStringLiteral("equal.log"),
                                   makeLogBytes(600, 17, "\n", fixtureBaseTime(), true, true, true));
    const QString schema = buildSchema();
    Document resident = build(Backend::Resident, {path}, schema);
    Document indexed = build(Backend::Indexed, {path}, schema);
    CHECK(resident.errors.isEmpty() && indexed.errors.isEmpty(), "fixtures load");
    QMap<QString, LogEntryFields> byKey[2];
    for (int k = 0; k < 2; ++k) {
        Document& doc = k == 0 ? resident : indexed;
        const FileSchemaPtr fileSchema = doc.model->fileSchemaFor(path);
        CHECK(fileSchema && fileSchema->isValid(), "schema of the file");
        int mismatches = 0, withFields = 0;
        for (int r = 0; r < doc.model->rowCount(); ++r) {
            const auto e = doc.model->entryAt(r);
            const LogEntryFields got = doc.model->fieldsOf(*e);
            const LogEntryFields direct = fileSchema->extractFields(e->message());
            if (!sameFields(got, direct) && ++mismatches <= 3)
                std::fprintf(stderr, "  %s line %d: %s vs direct %s\n", k ? "indexed" : "resident",
                             e->originalLineNumber(), qPrintable(describeFields(got)),
                             qPrintable(describeFields(direct)));
            withFields += got.isEmpty() ? 0 : 1;
            byKey[k].insert(QString::number(e->originalLineNumber()), got);
        }
        CHECK(mismatches == 0, QStringLiteral("%1: fields = direct extract").arg(k ? "indexed" : "resident"));
        CHECK(withFields >= 600, QStringLiteral("%1: record lines have fields (%2)")
                                     .arg(k ? "indexed" : "resident").arg(withFields));
    }
    CHECK(byKey[0].size() == byKey[1].size(), "both backends have the same lines");
    int diff = 0;
    for (auto it = byKey[0].cbegin(); it != byKey[0].cend(); ++it)
        diff += sameFields(it.value(), byKey[1].value(it.key())) ? 0 : 1;
    CHECK(diff == 0, QStringLiteral("fields equal on both backends (%1 differ)").arg(diff));

    // Колонки показа — те же на обоих бэкендах.
    for (Document* doc : { &resident, &indexed })
        doc->model->setFieldDisplaySelection(true, {2, 3});
    const QMap<QString, QString> shown[2] = {
        [&] { QMap<QString, QString> m; for (int r = 0; r < resident.model->rowCount(); ++r)
                  m.insert(QString::number(resident.model->entryAt(r)->originalLineNumber()),
                           resident.model->data(resident.model->index(r), Qt::DisplayRole).toString());
              return m; }(),
        [&] { QMap<QString, QString> m; for (int r = 0; r < indexed.model->rowCount(); ++r)
                  m.insert(QString::number(indexed.model->entryAt(r)->originalLineNumber()),
                           indexed.model->data(indexed.model->index(r), Qt::DisplayRole).toString());
              return m; }(),
    };
    CHECK(shown[0] == shown[1], "display text with selected fields equal on both backends");
}

// Смена схемы — O(1): ни reset, ни прохода; кэш сбрасывается; повторная
// отрисовка — из кэша.
void testSchemaSwitchAndCache(Backend b, const QDir& dir)
{
    const QString label = name(b);
    const QString path = writeFile(dir, QStringLiteral("switch-%1.log").arg(label),
                                   makeLogBytes(3000, 5, "\n", fixtureBaseTime(), false, true, true));
    Document doc = build(b, {path}, QString());
    CHECK(doc.errors.isEmpty(), label + ": loads");
    LogModel& m = *doc.model;
    FieldSource& source = m.fieldSource();
    int resets = 0, removed = 0, inserted = 0, changed = 0;
    QObject::connect(&m, &QAbstractItemModel::modelReset, [&] { ++resets; });
    QObject::connect(&m, &QAbstractItemModel::rowsRemoved, [&] { ++removed; });
    QObject::connect(&m, &QAbstractItemModel::rowsInserted, [&] { ++inserted; });
    QObject::connect(&m, &QAbstractItemModel::dataChanged, [&] { ++changed; });
    m.setFieldDisplaySelection(true, {2});
    changed = 0;
    source.resetStats();
    const quint64 gen = source.generation();

    // Схема на модели — как LogViewWidget::applySchemaToModel.
    FieldLayout layout;
    FileSchemaSet set;
    set.fallback = layout.schemaFor(buildSchema());
    m.setAvailableFields(layout.columns);
    changed = 0;
    m.setFileSchemas(set);
    CHECK(resets == 0 && removed == 0 && inserted == 0,
          QStringLiteral("%1: schema switch — no reset/remove/insert (%2/%3/%4)")
              .arg(label).arg(resets).arg(removed).arg(inserted));
    CHECK(source.stats().guiExtracts == 0 && source.stats().scanExtracts == 0,
          label + ": schema switch — no pass over the lines");
    CHECK(source.generation() == gen + 1, label + ": generation grows");
    CHECK(changed == 1, QStringLiteral("%1: one repaint of the visible rows (%2)").arg(label).arg(changed));
    CHECK(!m.isFiltering(), label + ": no filter without field rules");

    // Отрисовка «экрана» (60 строк) — не больше extract, чем строк; повтор — 0.
    const int screen = 60;
    for (int r = 0; r < screen; ++r)
        m.data(m.index(r), Qt::DisplayRole);
    const qint64 first = source.stats().guiExtracts;
    CHECK(first > 0 && first <= screen, QStringLiteral("%1: screen paint — %2 extract calls for %3 rows")
                                            .arg(label).arg(first).arg(screen));
    for (int r = 0; r < screen; ++r)
        m.data(m.index(r), Qt::DisplayRole);
    CHECK(source.stats().guiExtracts == first, label + ": repaint — no extract calls");
    QString levelOfRow10 = m.data(m.index(10), Qt::DisplayRole).toString();

    // Кэш переживает фильтр (строки другие, ключ — файл и номер строки)…
    m.setLogLevelFilter({LogLevel::Error, LogLevel::Fatal, LogLevel::Warn, LogLevel::Info});
    CHECK(settle(m, 0), label + ": level filter settles");
    const qint64 hitsBefore = source.stats().cacheHits;
    for (int r = 0; r < m.rowCount() && r < screen; ++r)
        m.data(m.index(r), Qt::DisplayRole);
    CHECK(source.stats().cacheHits > hitsBefore, label + ": cache hits after a filter");
    m.setLogLevelFilter({});
    CHECK(settle(m, 0), label + ": filter off");
    // …и дозапись.
    const qint64 extractsBefore = source.stats().guiExtracts;
    // Схема дозаписи пустая: схемы модели здесь ставит тест (fallback), а
    // testdocs::fileSchema на непустую поставил бы файлу свою — смена схемы.
    CHECK(appendTail(b, doc, makeLogBytes(20, 99, "\n", fixtureBaseTime().addDays(1), false, true, true),
                     QString()),
          label + ": append");
    for (int r = 0; r < screen; ++r)
        m.data(m.index(r), Qt::DisplayRole);
    CHECK(source.stats().guiExtracts == extractsBefore, label + ": cache survives an append");
    CHECK(m.data(m.index(10), Qt::DisplayRole).toString() == levelOfRow10, label + ": same field shown");

    // Сброс строк файла — кэш пуст.
    m.invalidateFileRows(path);
    CHECK(source.cachedLines() == 0, label + ": file reset clears the cache");
    // Смена схемы — кэш пуст, поля новой схемы.
    for (int r = 0; r < screen; ++r)
        m.data(m.index(r), Qt::DisplayRole);
    CHECK(source.cachedLines() > 0, label + ": cache filled again");
    FileSchemaSet other;
    other.fallback = layout.schemaFor(LineTemplateSchema::definition(QStringLiteral("{Timestamp:time} {Rest}")));
    m.setAvailableFields(layout.columns);
    m.setFileSchemas(other);
    CHECK(source.cachedLines() == 0, label + ": schema switch clears the cache");
    const int restColumn = int(layout.columns.indexOf(QStringLiteral("Rest")));
    m.setFieldDisplaySelection(true, {restColumn});
    const auto e10 = m.entryAt(10);
    const QString shown = m.data(m.index(10), Qt::DisplayRole).toString();
    CHECK(e10 && shown == e10->message().mid(24),
          QStringLiteral("%1: fields of the new schema shown ('%2')").arg(label, shown));
}

// Правило по полю: решение по первой строке записи действует на всю запись;
// вызовов extract — не больше строк, где есть образец; дозапись посреди записи.
void testRecordRule(Backend b, const QDir& dir)
{
    const QString label = name(b);
    const RecordLog log = recordLog(400, 7);
    // Последняя запись дописывается частями: первая строка в файле,
    // продолжения — дозаписью (запись посреди файла уже не первая в проходе).
    const QString path = writeFile(dir, QStringLiteral("records-%1.log").arg(label), log.bytes);
    const QString schema = buildSchema();
    Document doc = build(b, {path}, schema);
    CHECK(doc.errors.isEmpty(), label + ": loads");
    LogModel& m = *doc.model;
    const int threadColumn = int(doc.layout.columns.indexOf(QStringLiteral("Thread")));
    CHECK(threadColumn == 1, label + ": Thread column");

    const auto expectRows = [&](const QVector<QString>& threadOfLine, bool include,
                                const QString& what) {
        QSet<int> want, got;
        for (int line = 1; line < threadOfLine.size(); ++line)
            if ((threadOfLine[line] == QLatin1String("main")) == include)
                want.insert(line);
        for (int r = 0; r < m.rowCount(); ++r)
            got.insert(m.entryAt(r)->originalLineNumber());
        CHECK(got == want, QStringLiteral("%1: %2 — %3 rows, expected %4")
                               .arg(label, what).arg(got.size()).arg(want.size()));
    };

    int mainLines = 0;
    for (int line = 1; line < log.threadOfLine.size(); ++line)
        mainLines += log.threadOfLine[line] == QLatin1String("main");

    FilterRuleSet include = fieldRule(QStringLiteral("Thread"), QStringLiteral("main"));
    include.bindFields(doc.layout.columns);
    m.fieldSource().resetStats();
    m.setFilterRules(include);
    CHECK(settle(m, 0), label + ": include settles");
    expectRows(log.threadOfLine, true, QStringLiteral("Include keeps the stack trace of its record"));
    // Один разбор на запись и только у записей, чья первая строка содержит
    // образец (строки трейса с «[main]» — продолжения, их не разбирают).
    int headsWithText = 0;
    {
        const QStringList lines = QString::fromUtf8(log.bytes).split(u'\n');
        for (int line = 1; line < log.threadOfLine.size(); ++line) {
            const QString& t = lines[line - 1];
            if (!t.startsWith(u' ') && t.contains(QLatin1String("main")))
                ++headsWithText;
        }
    }
    const qint64 extracts = m.fieldSource().stats().scanExtracts;
    CHECK(extracts <= headsWithText,
          QStringLiteral("%1: extract calls %2 <= record heads containing the text %3")
              .arg(label).arg(extracts).arg(headsWithText));
    CHECK(extracts > 0, label + ": the field is parsed");

    FilterRuleSet exclude = fieldRule(QStringLiteral("Thread"), QStringLiteral("main"),
                                      FilterRule::Action::Exclude);
    exclude.bindFields(doc.layout.columns);
    m.setFilterRules(exclude);
    CHECK(settle(m, 0), label + ": exclude settles");
    expectRows(log.threadOfLine, false, QStringLiteral("Exclude removes the stack trace with its record"));

    // Регекс по полю — тот же ответ.
    FilterRuleSet regex = fieldRule(QStringLiteral("Thread"), QStringLiteral("^ma.n$"),
                                    FilterRule::Action::Include, true);
    regex.bindFields(doc.layout.columns);
    m.setFilterRules(regex);
    CHECK(settle(m, 0), label + ": regex settles");
    expectRows(log.threadOfLine, true, QStringLiteral("regex rule on a field, by record"));

    // Правило по всей строке остаётся построчным: «[main]» в трейсе чужих
    // записей находится.
    FilterRuleSet line = fieldRule(QString(), QStringLiteral("[main]"));
    line.bindFields(doc.layout.columns);
    m.setFilterRules(line);
    CHECK(settle(m, 0), label + ": line rule settles");
    int traceRows = 0;
    for (int r = 0; r < m.rowCount(); ++r)
        traceRows += m.entryAt(r)->message().startsWith(u' ') ? 1 : 0;
    CHECK(traceRows > 0 && m.rowCount() > traceRows, label + ": whole-line rule stays per line");

    // AND: поле записи и текст строки — «трейсы записей main».
    FilterRuleSet both = fieldRule(QStringLiteral("Thread"), QStringLiteral("main"));
    FilterRule tail;
    tail.text = QStringLiteral("    at ");
    both.rules << tail;
    both.bindFields(doc.layout.columns);
    m.setFilterRules(both);
    CHECK(settle(m, 0), label + ": AND settles");
    bool allTrace = true;
    for (int r = 0; r < m.rowCount(); ++r) {
        const auto e = m.entryAt(r);
        allTrace = allTrace && e->message().startsWith(u' ')
                   && log.threadOfLine.value(e->originalLineNumber()) == QLatin1String("main");
    }
    CHECK(allTrace && m.rowCount() > 0, label + ": field rule AND line rule");

    // Дозапись посреди записи: первая строка записи — в файле, продолжения
    // приходят дозаписью (её первая строка в проход не попадает).
    m.setFilterRules(include);
    CHECK(settle(m, 0), label + ": include again");
    QVector<QString> threads = log.threadOfLine;
    QDateTime ts = fixtureBaseTime().addDays(1);
    for (const QString& thread : { QStringLiteral("main"), QStringLiteral("io-pool") }) {
        const QByteArray head = QStringLiteral("%1 [%2] INFO - tail record\n")
                                    .arg(ts.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")), thread)
                                    .toUtf8();
        ts = ts.addSecs(1);
        CHECK(appendTail(b, doc, head, schema), label + ": append a record head");
        threads.append(thread);
        // Продолжения — отдельной порцией.
        QByteArray trace;
        for (int f = 0; f < 3; ++f) {
            trace += QStringLiteral("    at Tail%1.call [main]\n").arg(f).toUtf8();
            threads.append(thread);
        }
        CHECK(appendTail(b, doc, trace, schema), label + ": append continuation lines");
    }
    expectRows(threads, true, QStringLiteral("continuation appended mid-record follows its record (Include)"));
    m.setFilterRules(exclude);
    CHECK(settle(m, 0), label + ": exclude again");
    expectRows(threads, false, QStringLiteral("continuation appended mid-record follows its record (Exclude)"));
    // Ещё одна порция продолжений к последней записи (io-pool) при Exclude.
    QByteArray more;
    for (int f = 0; f < 2; ++f) {
        more += QStringLiteral("    at More%1.call [main]\n").arg(f).toUtf8();
        threads.append(QStringLiteral("io-pool"));
    }
    CHECK(appendTail(b, doc, more, schema), label + ": append more continuation lines");
    expectRows(threads, false, QStringLiteral("second appended portion under Exclude"));
    Q_UNUSED(mainLines);
}

FilterRule entryRuleOf(const QString& text,
                       FilterRule::Action action = FilterRule::Action::Include,
                       bool regex = false)
{
    FilterRule r;
    r.text = text;
    r.action = action;
    r.isRegex = regex;
    r.wholeEntry = true;
    return r;
}

// Правило на запись целиком (F-25): решение по тексту первой строки записи
// действует на все её строки; поля не разбираются.
void testEntryRule(Backend b, const QDir& dir)
{
    const QString label = name(b) + QStringLiteral(" / whole-entry rule");
    const RecordLog log = recordLog(400, 11);
    const QString path = writeFile(dir, QStringLiteral("entry-rule-%1.log").arg(name(b)), log.bytes);
    const QString schema = buildSchema();
    Document doc = build(b, {path}, schema);
    CHECK(doc.errors.isEmpty(), label + ": loads");
    LogModel& m = *doc.model;

    QVector<QString> heads = log.headOfLine, texts = log.textOfLine;
    using Pred = std::function<bool(const QString& head, const QString& text)>;
    const auto expect = [&](const Pred& pred, const QString& what) {
        QSet<int> want, got;
        for (int line = 1; line < heads.size(); ++line)
            if (pred(heads[line], texts[line]))
                want.insert(line);
        for (int r = 0; r < m.rowCount(); ++r)
            got.insert(m.entryAt(r)->originalLineNumber());
        CHECK(got == want && !want.isEmpty(),
              QStringLiteral("%1: %2 — %3 rows, expected %4").arg(label, what)
                  .arg(got.size()).arg(want.size()));
    };
    const auto apply = [&](FilterRuleSet set, const QString& what) {
        set.bindFields(doc.layout.columns);
        m.setFilterRules(set);
        CHECK(settle(m, 0), label + QStringLiteral(": %1 settles").arg(what));
    };
    const auto has = [](const QString& s, const char* needle) {
        return s.contains(QLatin1String(needle));
    };

    FilterRuleSet include;
    include.rules = { entryRuleOf(QStringLiteral("[main]")) };
    include.bindFields(doc.layout.columns);
    CHECK(include.needsRecord() && !include.needsFields(),
          label + ": a whole-entry rule needs the record cursor, not fields");
    m.fieldSource().resetStats();
    apply(include, QStringLiteral("include"));
    expect([&](const QString& h, const QString&) { return has(h, "[main]"); },
           QStringLiteral("Include keeps the whole entry with its stack trace"));

    FilterRuleSet exclude;
    exclude.rules = { entryRuleOf(QStringLiteral("[main]"), FilterRule::Action::Exclude) };
    apply(exclude, QStringLiteral("exclude"));
    expect([&](const QString& h, const QString&) { return !has(h, "[main]"); },
           QStringLiteral("Exclude removes the entry with its stack trace"));

    FilterRuleSet regex;
    regex.rules = { entryRuleOf(QStringLiteral("\\[ma.n\\].*ERROR"), FilterRule::Action::Include, true) };
    apply(regex, QStringLiteral("regex"));
    expect([&](const QString& h, const QString&) { return has(h, "[main] ERROR"); },
           QStringLiteral("regex rule on the whole entry"));

    // AND с построчным правилом: трейсы записей main.
    FilterRuleSet andLine;
    FilterRule at;
    at.text = QStringLiteral("    at ");
    andLine.rules = { entryRuleOf(QStringLiteral("[main]")), at };
    apply(andLine, QStringLiteral("AND line rule"));
    expect([&](const QString& h, const QString& t) { return has(h, "[main]") && t.startsWith(u' '); },
           QStringLiteral("whole-entry rule AND a per-line rule"));

    // OR с построчным правилом: записи main целиком и строки с «request 7».
    FilterRuleSet orLine;
    FilterRule req;
    req.text = QStringLiteral("request 7");
    req.connector = FilterRule::Connector::Or;
    orLine.rules = { entryRuleOf(QStringLiteral("[main]")), req };
    apply(orLine, QStringLiteral("OR line rule"));
    expect([&](const QString& h, const QString& t) { return has(h, "[main]") || has(t, "request 7"); },
           QStringLiteral("whole-entry rule OR a per-line rule"));

    // AND с правилом по полю: записи io-pool уровня ERROR, целиком.
    FilterRuleSet andField = fieldRule(QStringLiteral("Thread"), QStringLiteral("io-pool"));
    andField.rules << entryRuleOf(QStringLiteral(" ERROR "));
    apply(andField, QStringLiteral("AND field rule"));
    expect([&](const QString& h, const QString&) { return has(h, "[io-pool] ERROR "); },
           QStringLiteral("field rule AND a whole-entry rule"));
    const qint64 fieldExtracts = m.fieldSource().stats().scanExtracts;

    // Только правило на запись — ни одного extract.
    m.fieldSource().resetStats();
    apply(exclude, QStringLiteral("exclude again"));
    apply(include, QStringLiteral("include again"));
    CHECK(m.fieldSource().stats().scanExtracts == 0 && m.fieldSource().stats().guiExtracts == 0,
          QStringLiteral("%1: a whole-entry rule never calls extract (%2 scan, %3 GUI)")
              .arg(label).arg(m.fieldSource().stats().scanExtracts)
              .arg(m.fieldSource().stats().guiExtracts));
    CHECK(fieldExtracts > 0, label + ": the field rule parses fields");

    // Дозапись посреди записи: первая строка — одной порцией, продолжения —
    // другой; затем ещё порция продолжений к последней записи.
    QDateTime ts = fixtureBaseTime().addDays(1);
    for (const QString& thread : { QStringLiteral("main"), QStringLiteral("io-pool") }) {
        const QString head = QStringLiteral("%1 [%2] INFO - tail record")
                                 .arg(ts.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")), thread);
        ts = ts.addSecs(1);
        CHECK(appendTail(b, doc, (head + QLatin1Char('\n')).toUtf8(), schema), label + ": append a head");
        heads.append(head);
        texts.append(head);
        QByteArray trace;
        for (int f = 0; f < 3; ++f) {
            const QString frame = QStringLiteral("    at Tail%1.call [main]").arg(f);
            trace += (frame + QLatin1Char('\n')).toUtf8();
            heads.append(head);
            texts.append(frame);
        }
        CHECK(appendTail(b, doc, trace, schema), label + ": append continuation lines");
    }
    expect([&](const QString& h, const QString&) { return has(h, "[main]"); },
           QStringLiteral("continuation appended mid-entry follows its entry (Include)"));
    apply(exclude, QStringLiteral("exclude after append"));
    expect([&](const QString& h, const QString&) { return !has(h, "[main]"); },
           QStringLiteral("continuation appended mid-entry follows its entry (Exclude)"));
    QByteArray more;
    for (int f = 0; f < 2; ++f) {
        const QString frame = QStringLiteral("    at More%1.call [main]").arg(f);
        more += (frame + QLatin1Char('\n')).toUtf8();
        heads.append(heads.constLast());
        texts.append(frame);
    }
    CHECK(appendTail(b, doc, more, schema), label + ": append more continuation lines");
    expect([&](const QString& h, const QString&) { return !has(h, "[main]"); },
           QStringLiteral("second appended portion under Exclude"));
    CHECK(m.fieldSource().stats().scanExtracts == 0,
          QStringLiteral("%1: appends under a whole-entry rule — no extract (%2)")
              .arg(label).arg(m.fieldSource().stats().scanExtracts));

    // Свободный текст (преамбула до первой записи) — сам себе запись.
    const QByteArray preamble = "plain [main] one\nplain two\nplain [main] three\n"
        "2026-03-05 10:00:00.000 [worker-1] INFO - first record\n"
        "    at Pre.call [main]\n"
        "2026-03-05 10:00:01.000 [main] INFO - second record\n"
        "    at Pre.call\n";
    const QString prePath = writeFile(dir, QStringLiteral("entry-plain-%1.log").arg(name(b)), preamble);
    Document pre = build(b, {prePath}, schema);
    FilterRuleSet preInclude = include;
    preInclude.bindFields(pre.layout.columns);
    pre.model->setFilterRules(preInclude);
    CHECK(settle(*pre.model, 0), label + ": plain-text include settles");
    QList<int> lines;
    for (int r = 0; r < pre.model->rowCount(); ++r)
        lines << pre.model->entryAt(r)->originalLineNumber();
    std::sort(lines.begin(), lines.end());
    QStringList shown;
    for (int l : lines)
        shown << QString::number(l);
    CHECK(lines == QList<int>({ 1, 3, 6, 7 }),
          QStringLiteral("%1: a free-text line is its own entry (got %2)").arg(label, shown.join(u',')));
}

// Колонки нет в схеме вкладки — правило нейтрально; есть — ищет в поле при
// любом показе (галочка показа полей правил не меняет).
void testMissingColumnAndDisplay(Backend b, const QDir& dir)
{
    const QString label = name(b);
    const RecordLog log = recordLog(120, 3);
    const QString path = writeFile(dir, QStringLiteral("missing-%1.log").arg(label), log.bytes);
    Document doc = build(b, {path}, buildSchema());
    LogModel& m = *doc.model;
    const int all = m.rowCount();

    FilterRuleSet missing = fieldRule(QStringLiteral("NoSuchColumn"), QStringLiteral("main"));
    missing.bindFields(doc.layout.columns);
    CHECK(missing.fieldMissing(0) && missing.usableRuleCount() == 0, label + ": missing column — neutral rule");
    m.setFilterRules(missing);
    CHECK(settle(m, 0) && m.rowCount() == all, label + ": neutral rule hides nothing");

    for (const bool shown : { false, true }) {
        m.setFieldDisplaySelection(shown, shown ? QVector<int>{2} : QVector<int>{});
        FilterRuleSet thread = fieldRule(QStringLiteral("Thread"), QStringLiteral("main"));
        thread.bindFields(doc.layout.columns);
        m.setFilterRules(thread);
        CHECK(settle(m, 0), label + ": field rule settles");
        bool ok = m.rowCount() > 0;
        for (int r = 0; r < m.rowCount(); ++r)
            ok = ok && log.threadOfLine.value(m.entryAt(r)->originalLineNumber()) == QLatin1String("main");
        CHECK(ok, QStringLiteral("%1: field rule searches the field with display %2")
                      .arg(label, shown ? "on" : "off"));
    }

    // Нет схемы у файла — правило по полю «не содержит» (Include скрывает всё).
    Document plain = build(b, {path}, QString());
    FilterRuleSet thread = fieldRule(QStringLiteral("Thread"), QStringLiteral("main"));
    thread.bindFields(doc.layout.columns);
    plain.model->setFilterRules(thread);
    CHECK(settle(*plain.model, 0) && plain.model->rowCount() == 0,
          label + ": file without a schema — field rule finds nothing");
}

// Предфильтр по строке не теряет совпадение в значении с экранированием.
void testPrefilterEscapes(Backend b, const QDir& dir)
{
    const QString label = name(b);
    // JSON Lines: значение с \u — кириллица, которой нет в сырой строке.
    {
        QByteArray bytes;
        bytes += R"({"ts":"2026-03-05T10:00:00Z","level":"info","msg":"open файл"})" "\n";
        bytes += R"({"ts":"2026-03-05T10:00:01Z","level":"info","msg":"plain text"})" "\n";
        bytes += R"({"ts":"2026-03-05T10:00:02Z","level":"error","msg":"say \"hi\" there"})" "\n";
        // Формат строк решается на 20 непустых строках (F-17, шаг 7): поля
        // JSON-файла — ключи формата, без схемы.
        for (int i = 0; i < 20; ++i)
            bytes += R"({"ts":"2026-03-05T10:01:00Z","level":"debug","msg":"filler"})" "\n";
        const QString path = writeFile(dir, QStringLiteral("escaped-%1.jsonl").arg(label), bytes);
        Document doc = build(b, {path}, QString());
        CHECK(doc.errors.isEmpty() && doc.model->rowCount() == 23, label + ": JSON loads");
        FilterRuleSet cyr = fieldRule(QStringLiteral("Message"), QStringLiteral("файл"));
        cyr.bindFields(doc.layout.columns);
        doc.model->setFilterRules(cyr);
        CHECK(settle(*doc.model, 0) && doc.model->rowCount() == 1,
              QStringLiteral("%1: \\u value found by the field rule (%2 rows)").arg(label).arg(doc.model->rowCount()));
        FilterRuleSet quote = fieldRule(QStringLiteral("Message"), QStringLiteral("say \"hi\""));
        quote.bindFields(doc.layout.columns);
        doc.model->setFilterRules(quote);
        CHECK(settle(*doc.model, 0) && doc.model->rowCount() == 1, label + ": \\\" value found");
        FilterRuleSet exclude = fieldRule(QStringLiteral("Message"), QStringLiteral("файл"),
                                          FilterRule::Action::Exclude);
        exclude.bindFields(doc.layout.columns);
        doc.model->setFilterRules(exclude);
        CHECK(settle(*doc.model, 0) && doc.model->rowCount() == 22, label + ": \\u value excluded");
    }
    // Шаблон с quoted: «\"» раскодируется.
    {
        QByteArray bytes;
        bytes += "2026-03-05 10:00:00.000 INFO \"Mozilla \\\"x\\\" agent\" first\n";
        bytes += "2026-03-05 10:00:01.000 INFO \"curl\" second\n";
        const QString path = writeFile(dir, QStringLiteral("quoted-%1.log").arg(label), bytes);
        const QString schema = LineTemplateSchema::definition(
            QStringLiteral("{Timestamp:time} {Level:level} {Agent:quoted} {Message}"));
        Document doc = build(b, {path}, schema);
        CHECK(doc.errors.isEmpty() && doc.model->rowCount() == 2, label + ": template log loads");
        CHECK(doc.layout.columns == (QStringList{QStringLiteral("Timestamp"), QStringLiteral("Level"),
                                                 QStringLiteral("Agent"), QStringLiteral("Message")}),
              label + ": template columns: " + doc.layout.columns.join(u','));
        FilterRuleSet agent = fieldRule(QStringLiteral("Agent"), QStringLiteral("Mozilla \"x\""));
        agent.bindFields(doc.layout.columns);
        doc.model->setFilterRules(agent);
        CHECK(settle(*doc.model, 0) && doc.model->rowCount() == 1,
              QStringLiteral("%1: quoted value found (%2 rows)").arg(label).arg(doc.model->rowCount()));
        const auto e = doc.model->entryAt(0);
        CHECK(e && doc.model->fieldsOf(*e).value(2, e->message()) == QStringLiteral("Mozilla \"x\" agent"),
              label + ": quoted value decoded");
    }
}

// Схема-шаблон в каталоге (версия 4): определение, колонки, разбор.
void testTemplateDefinition()
{
    const QString def = LineTemplateSchema::definition(QStringLiteral("{Timestamp:time} {Level:level} {Message}"));
    CHECK(FieldLayout::isTemplateDefinition(def), "template definition recognised");
    CHECK(!FieldLayout::isTemplateDefinition(v3schema::fixtureDefinition()), "block schema is not a template");
    // Блочная схема прежнего формата (F-17, шаг 9) читается переведённой тем
    // же конвертером, что каталог: извлекатель — шаблон.
    {
        FieldLayout layout;
        const FileSchemaPtr legacy = layout.schemaFor(v3schema::fixtureDefinition());
        CHECK(legacy && legacy->isValid()
                  && layout.columns == (QStringList{"Timestamp", "Thread", "Level", "Message"}),
              "a block definition is read through the converter");
    }
    FieldLayout layout;
    const FileSchemaPtr s = layout.schemaFor(def);
    CHECK(s && s->isValid() && s->definition == def, "template schema: extractor and its definition");
    const QString line = QStringLiteral("2026-03-05 10:00:00.000 WARN disk is full");
    const LogEntryFields f = s->extractFields(line);
    CHECK(f.value(1, line) == QStringLiteral("WARN") && f.value(2, line) == QStringLiteral("disk is full"),
          "template schema extracts fields");
    // upTo — только до Level: принята, Level тот же.
    LogEntryFields partial;
    CHECK(FieldExtractor::accepted(s->extract(line, &partial, 1)) && partial.value(1, line) == QStringLiteral("WARN"),
          "extract up to a column");
}

// ---------------------------------------------------------------------------
// Фоновые поля (F-17, шаг 6)
// ---------------------------------------------------------------------------

// Документ без схемы загрузчика + схема вкладки с подставным извлекателем
// (шлагбаум gate) и тот же шаблон без шлагбаума (Inline) — эталон показа.
struct SlowDoc {
    Document doc;
    std::shared_ptr<Gate> gate = std::make_shared<Gate>();
    FileSchemaPtr slow;
    FileSchemaPtr fast;
    QVector<int> shown;   // показанные колонки: Level, Message
};

SlowDoc slowDoc(Backend b, const QString& path, bool showFields = true)
{
    SlowDoc d;
    d.doc = build(b, {path}, QString());
    d.slow = blockingSchema(d.doc.layout, d.gate);
    d.fast = d.doc.layout.schemaFor(LineTemplateSchema::definition(fixtureTemplate()));
    LogModel& m = *d.doc.model;
    m.setAvailableFields(d.doc.layout.columns);
    d.shown = { int(d.doc.layout.columns.indexOf(QStringLiteral("Level"))),
                int(d.doc.layout.columns.indexOf(QStringLiteral("Message"))) };
    if (showFields)
        m.setFieldDisplaySelection(true, d.shown);
    FileSchemaSet set;
    set.fallback = d.slow;
    m.setFileSchemas(set);
    return d;
}

// Что view обязан показать у строки row, когда поля пришли.
QString expectedText(const SlowDoc& d, int row)
{
    const auto e = d.doc.model->entryAt(row);
    if (!e)
        return QString();
    return LogModel::formatDisplayText(e->message(), d.fast->extractFields(e->message()), true,
                                       d.shown, d.fast.get());
}

std::unique_ptr<LogListView> showView(LogModel& m)
{
    auto view = std::make_unique<LogListView>();
    view->resize(900, 400);
    view->setModel(&m);
    view->show();
    view->viewport()->repaint();
    return view;
}

// Задание стоит у закрытого шлагбаума.
bool jobBlocked(const SlowDoc& d)
{
    return waitFor([&] { return d.gate->waiting.load() >= 1; }, 20000);
}

int firstShownRow(const LogListView& view)
{
    return view.indexAt(QPoint(view.viewport()->width() / 2, 2)).row();
}

// Правило на запись при Background-схеме (F-17, шаг 6): извлекатель не
// зовётся вовсе — ни на GUI-потоке, ни в воркере.
void testEntryRuleBackground(Backend b, const QDir& dir)
{
    const QString label = name(b) + QStringLiteral(" / whole-entry rule, background schema");
    const RecordLog log = recordLog(300, 23);
    const QString path = writeFile(dir, QStringLiteral("entry-bg-%1.log").arg(name(b)), log.bytes);
    SlowDoc d = slowDoc(b, path, false);
    LogModel& m = *d.doc.model;
    d.gate->close();
    const qint64 before = d.gate->calls.load();
    FilterRuleSet rules;
    rules.rules = { entryRuleOf(QStringLiteral("[worker-1]"), FilterRule::Action::Exclude) };
    rules.bindFields(d.doc.layout.columns);
    m.setFilterRules(rules);
    CHECK(!m.fieldRulesInBackground(), label + ": not a background field filter");
    CHECK(settle(m, 0), label + ": settles with the extractor blocked");
    QSet<int> want, got;
    for (int line = 1; line < log.headOfLine.size(); ++line)
        if (!log.headOfLine[line].contains(QLatin1String("[worker-1]")))
            want.insert(line);
    for (int r = 0; r < m.rowCount(); ++r)
        got.insert(m.entryAt(r)->originalLineNumber());
    CHECK(got == want, QStringLiteral("%1: entries without worker-1 (%2 rows, expected %3)")
                           .arg(label).arg(got.size()).arg(want.size()));
    CHECK(d.gate->calls.load() == before && d.gate->guiCalls.load() == 0,
          QStringLiteral("%1: no extract calls (%2 total, %3 on the GUI thread)")
              .arg(label).arg(d.gate->calls.load() - before).arg(d.gate->guiCalls.load()));
    d.gate->release();
}

void testBackgroundDisplay(Backend b, const QDir& dir)
{
    const QString label = name(b) + QStringLiteral(" / background display");
    const QString path = writeFile(dir, QStringLiteral("bg-display-%1.log").arg(name(b)),
                                   makeLogBytes(3000, 7, "\n", fixtureBaseTime(), false, true, true));
    SlowDoc d = slowDoc(b, path, /*showFields=*/false);
    LogModel& m = *d.doc.model;
    CHECK(m.fieldSource().hasBackgroundSchema(), label + ": the schema is Background");
    d.gate->close();
    int arrived = 0;
    QObject::connect(&m, &QAbstractItemModel::dataChanged,
                     [&](const QModelIndex&, const QModelIndex&, const QList<int>& roles) {
                         if (roles.contains(int(LogModel::FieldsReadyRole)))
                             ++arrived;
                     });
    m.setFieldDisplaySelection(true, d.shown);
    auto view = showView(m);
    CHECK(jobBlocked(d), label + ": the background job started and waits at the gate");

    // Экран — сырые строки, пока поля не пришли.
    const int top = qMax(0, firstShownRow(*view));
    int differing = 0;
    for (int r = top; r < top + 10 && r < m.rowCount(); ++r) {
        const QString raw = m.entryAt(r)->message();
        CHECK(m.data(m.index(r), Qt::DisplayRole).toString() == raw,
              QStringLiteral("%1: row %2 shown raw while the fields are pending").arg(label).arg(r));
        if (expectedText(d, r) != raw)
            ++differing;
    }
    CHECK(differing > 0, label + ": the fields change the shown text (test is meaningful)");

    // Entry Details: «Computing fields…», затем поля.
    EntryDetailsPanel panel;
    const auto entry = m.entryAt(top + 3);
    const QVector<std::shared_ptr<LogEntry>> lines = m.logicalRecordLines(entry);
    panel.showEntry(entry, lines, m.availableFields(), d.slow, &m);
    CHECK(panel.fieldsPending(), label + ": Entry Details waits for the fields");
    CHECK(panel.fieldsSummary() == QStringLiteral("Computing fields…"),
          label + ": Entry Details says the fields are being computed");
    CHECK(d.gate->guiCalls.load() == 0 && m.fieldSource().stats().guiExtracts == 0,
          label + ": no extract on the GUI thread while pending");

    d.gate->release();
    CHECK(waitFor([&] { return !m.fieldSource().hasPendingWork() && !panel.fieldsPending(); }),
          label + ": the fields arrive after the gate opens");
    CHECK(idleViews(), label + ": views settle");
    CHECK(arrived >= 1, QStringLiteral("%1: merged dataChanged with FieldsReadyRole (%2)").arg(label).arg(arrived));
    for (int r = top; r < top + 10 && r < m.rowCount(); ++r)
        CHECK(m.data(m.index(r), Qt::DisplayRole).toString() == expectedText(d, r),
              QStringLiteral("%1: row %2 shows its fields after they arrived ('%3')")
                  .arg(label).arg(r).arg(m.data(m.index(r), Qt::DisplayRole).toString()));
    // Смена схемы, пока Entry Details ждёт: панель не остаётся в ожидании.
    {
        d.gate->close();
        FileSchemaSet slowAgain;
        slowAgain.fallback = blockingSchema(d.doc.layout, d.gate);
        m.setFileSchemas(slowAgain);
        const auto other = m.entryAt(top + 7);
        panel.showEntry(other, m.logicalRecordLines(other), m.availableFields(), slowAgain.fallback, &m);
        CHECK(panel.fieldsPending(), label + ": Entry Details waits again");
        FileSchemaSet fastSet;
        fastSet.fallback = d.fast;
        m.setFileSchemas(fastSet);
        CHECK(waitFor([&] { return !panel.fieldsPending(); }, 10000),
              label + ": a schema switch while waiting ends the wait (Inline fields now)");
        d.gate->release();
        CHECK(waitFor([&] { return !m.fieldSource().hasPendingWork(); }), label + ": the old job ends");
        panel.showEntry(entry, lines, m.availableFields(), d.fast, &m);
    }
    const QString head = lines.isEmpty() ? QString() : lines.first()->message();
    const LogEntryFields headFields = d.fast->extractFields(head);
    CHECK(!headFields.isEmpty()
              && panel.fieldsSummary().contains(QStringLiteral("Level: ") + headFields.value(2, head)),
          QStringLiteral("%1: Entry Details shows the fields ('%2')").arg(label, panel.fieldsSummary()));
    // (Inline-схема выше законно считала на GUI-потоке — свидетель шлагбаум.)
    CHECK(d.gate->guiCalls.load() == 0,
          QStringLiteral("%1: 0 extract calls on the GUI thread (%2)").arg(label).arg(d.gate->guiCalls.load()));
    CHECK(m.fieldSource().stats().backgroundExtracts > 0, label + ": extracted in the background");
}

void testScrollPrunesQueue(Backend b, const QDir& dir)
{
    const QString label = name(b) + QStringLiteral(" / scroll prunes the queue");
    const QString path = writeFile(dir, QStringLiteral("bg-scroll-%1.log").arg(name(b)),
                                   makeLogBytes(30000, 8, "\n", fixtureBaseTime(), false, true, true));
    SlowDoc d = slowDoc(b, path);
    LogModel& m = *d.doc.model;
    d.gate->close();
    auto view = showView(m);
    CHECK(jobBlocked(d), label + ": the first job waits at the gate");
    QScrollBar* bar = view->verticalScrollBar();
    const int steps = 120;
    for (int i = 1; i <= steps; ++i) {
        bar->setValue(int(qint64(bar->maximum()) * i / steps));
        view->viewport()->repaint();
        QCoreApplication::processEvents();
    }
    const FieldSource::Stats mid = m.fieldSource().stats();
    CHECK(mid.dropped > 0, QStringLiteral("%1: lines scrolled past are dropped (%2 of %3 queued)")
                               .arg(label).arg(mid.dropped).arg(mid.queued));
    CHECK(m.fieldSource().queuedLines() <= FieldSource::kQueueLines,
          QStringLiteral("%1: the queue stays bounded (%2)").arg(label).arg(m.fieldSource().queuedLines()));
    d.gate->release();
    CHECK(waitFor([&] { return !m.fieldSource().hasPendingWork(); }), label + ": the queue drains");
    CHECK(idleViews(), label + ": views settle");
    const FieldSource::Stats end = m.fieldSource().stats();
    CHECK(end.backgroundExtracts < end.queued,
          QStringLiteral("%1: not every requested line was computed (%2 of %3)")
              .arg(label).arg(end.backgroundExtracts).arg(end.queued));
    const int top = qMax(0, firstShownRow(*view));
    for (int r = top; r < top + 5 && r < m.rowCount(); ++r)
        CHECK(m.data(m.index(r), Qt::DisplayRole).toString() == expectedText(d, r),
              QStringLiteral("%1: the final screen shows fields (row %2)").arg(label).arg(r));
    CHECK(d.gate->guiCalls.load() == 0, label + ": 0 extract calls on the GUI thread");
}

void testDiscardMidJob(Backend b, const QDir& dir)
{
    const QString label = name(b) + QStringLiteral(" / discard mid-job");
    const QString path = writeFile(dir, QStringLiteral("bg-discard-%1.log").arg(name(b)),
                                   makeLogBytes(2000, 9, "\n", fixtureBaseTime(), false, true, true));
    SlowDoc d = slowDoc(b, path);
    LogModel& m = *d.doc.model;
    FieldSource& source = m.fieldSource();
    int readySignals = 0;
    QObject::connect(&source, &FieldSource::fieldsReady, [&] { ++readySignals; });

    // 1. Смена схемы посреди расчёта: итог отброшен, показ — новой схемы.
    d.gate->close();
    auto view = showView(m);
    CHECK(jobBlocked(d), label + ": job waits (schema switch)");
    FileSchemaSet fastSet;
    fastSet.fallback = d.fast;
    m.setFileSchemas(fastSet);
    d.gate->release();
    CHECK(waitFor([&] { return !source.hasPendingWork(); }), label + ": the old job ends");
    CHECK(source.stats().discarded >= 1 && readySignals == 0,
          QStringLiteral("%1: schema switch discards the job (%2 discarded, %3 signals)")
              .arg(label).arg(source.stats().discarded).arg(readySignals));
    CHECK(m.data(m.index(4), Qt::DisplayRole).toString() == expectedText(d, 4),
          label + ": the new (Inline) schema's fields shown");
    CHECK(idleViews(), label + ": views settle");

    // 2. Сброс строк файла посреди расчёта.
    FileSchemaSet slowSet;
    slowSet.fallback = d.slow;
    d.gate->close();
    source.resetStats();
    m.setFileSchemas(slowSet);
    view->viewport()->repaint();
    CHECK(jobBlocked(d), label + ": job waits (file reset)");
    m.invalidateFileRows(path);
    d.gate->release();
    // Вкладка за сбросом строк перечитывает файл — view запрашивает строки
    // заново; здесь строки те же, перерисовку видимого просим явно.
    CHECK(waitFor([&] { return source.stats().discarded >= 1 && !source.hasPendingWork(); }),
          QStringLiteral("%1: file reset discards the job (%2)").arg(label).arg(source.stats().discarded));
    CHECK(readySignals == 0, label + ": nothing announced from a discarded job");
    // Строки снова в очереди по запросу показа и приходят.
    m.refreshDisplay();
    view->viewport()->repaint();
    CHECK(waitFor([&] { return !source.hasPendingWork(); }) && idleViews(), label + ": recomputed");
    const int top = qMax(0, firstShownRow(*view));
    CHECK(readySignals >= 1 && m.data(m.index(top), Qt::DisplayRole).toString() == expectedText(d, top),
          label + ": fields arrive after the reset");

    // 3. Полный сброс модели посреди расчёта.
    d.gate->close();
    source.resetStats();
    m.invalidateFileRows(path);
    m.refreshDisplay();
    view->viewport()->repaint();
    CHECK(jobBlocked(d), label + ": job waits (model reset)");
    const int signalsBefore = readySignals;
    m.clear();
    d.gate->release();
    CHECK(waitFor([&] { return !source.hasPendingWork(); }), label + ": job ends after clear");
    CHECK(source.stats().discarded >= 1 && readySignals == signalsBefore,
          label + ": model reset discards the job");
    CHECK(d.gate->guiCalls.load() == 0, label + ": 0 extract calls on the GUI thread");
}

// ---------------------------------------------------------------------------
// Копирование строк, чьи поля считаются в фоне (S-28)
// ---------------------------------------------------------------------------

QString clipboardText()
{
    return QApplication::clipboard()->text();
}

void pressCopy(LogListView& view)
{
    QKeyEvent press(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
    QApplication::sendEvent(&view, &press);
}

// Эталон: строки first..last текстом показа с полями (Inline-шаблон).
QString expectedRows(const SlowDoc& d, int first, int last)
{
    QStringList lines;
    for (int r = first; r <= last; ++r)
        lines << expectedText(d, r);
    return lines.join(QLatin1Char('\n'));
}

QString rawText(const SlowDoc& d, int row)
{
    const auto e = d.doc.model->entryAt(row);
    return e ? e->message() : QString();
}

void testBackgroundCopy(Backend b, const QDir& dir)
{
    const QString label = name(b) + QStringLiteral(" / background copy");
    const QString path = writeFile(dir, QStringLiteral("bg-copy-%1.log").arg(name(b)),
                                   makeLogBytes(4000, 13, "\n", fixtureBaseTime(), false, true, true));
    SlowDoc d = slowDoc(b, path);
    LogModel& m = *d.doc.model;
    FieldSource& source = m.fieldSource();
    QClipboard* clipboard = QApplication::clipboard();
    int clipboardChanges = 0;
    // Отключить в конце: буфер обмена переживает тест (оба бэкенда).
    const QMetaObject::Connection counter =
        QObject::connect(clipboard, &QClipboard::dataChanged, [&] { ++clipboardChanges; });
    const QString sentinel = QStringLiteral("sentinel before copy");

    d.gate->close();
    auto view = showView(m);
    CHECK(jobBlocked(d), label + ": the display job waits at the gate");
    QCoreApplication::processEvents();
    const int top = qMax(0, firstShownRow(*view));
    const int first = top + 1;
    const int last = qMin(m.rowCount() - 1, top + 2500);
    CHECK(m.data(m.index(first), Qt::DisplayRole).toString() == rawText(d, first),
          label + ": the screen is raw while the fields are pending");

    // 1. Выделение мышью через тысячи строк, края — фрагментами: фрагменты
    //    как показаны (сырые), целые строки — с полями из воркера.
    const FieldSource::Stats before = source.stats();
    clipboard->setText(sentinel);
    view->setTextSelection(first, 4, last, 6);
    pressCopy(*view);
    CHECK(view->isCopying(), label + ": the copy runs in the background");
    for (int i = 0; i < 20; ++i)
        QCoreApplication::processEvents();
    CHECK(clipboardText() == sentinel, label + ": the clipboard waits for the result");
    CHECK(view->isCopying(), label + ": still copying while the gate is closed");
    const FieldSource::Stats during = source.stats();
    CHECK(during.queued == before.queued && during.dropped == before.dropped,
          QStringLiteral("%1: the copy does not touch the display queue (queued %2 -> %3, dropped %4 -> %5)")
              .arg(label).arg(before.queued).arg(during.queued).arg(before.dropped).arg(during.dropped));
    CHECK(d.gate->guiCalls.load() == 0, label + ": 0 extract calls on the GUI thread (copy)");
    {
        QStringList lines;
        lines << rawText(d, first).mid(4);
        for (int r = first + 1; r < last; ++r)
            lines << expectedText(d, r);
        lines << rawText(d, last).left(6);
        const QString expected = lines.join(QLatin1Char('\n'));
        d.gate->release();
        CHECK(waitFor([&] { return !view->isCopying(); }), label + ": the copy finishes");
        CHECK(clipboardText() == expected,
              QStringLiteral("%1: the copied text — shown fragments at the edges, fields in between (%2 chars, want %3)")
                  .arg(label).arg(clipboardText().size()).arg(expected.size()));
    }
    CHECK(waitFor([&] { return !source.hasPendingWork(); }) && idleViews(), label + ": settles");

    // 2. Выделение мышью на сыром тексте строки экрана, затем пришли поля:
    //    выделение внутри строки снято, выбор строки — на месте.
    {
        FileSchemaSet again;
        again.fallback = blockingSchema(d.doc.layout, d.gate);
        d.gate->close();
        m.setFileSchemas(again);
        view->viewport()->repaint();
        CHECK(jobBlocked(d), label + ": the display job waits again");
        const int row = qMax(0, firstShownRow(*view)) + 2;
        view->selectionModel()->setCurrentIndex(m.index(row), QItemSelectionModel::ClearAndSelect
                                                                  | QItemSelectionModel::Rows);
        view->setTextSelection(row, 2, row, 9);
        CHECK(view->hasTextSelection(), label + ": text selected on the raw line");
        const QString raw = rawText(d, row).mid(2, 7);
        CHECK(raw.trimmed().isEmpty() || view->highlightedOccurrence() == raw,
              label + ": the selected text is highlighted in visible lines (U-49)");
        d.gate->release();
        CHECK(waitFor([&] { return !source.hasPendingWork(); }) && idleViews(), label + ": fields arrive");
        CHECK(m.data(m.index(row), Qt::DisplayRole).toString() == expectedText(d, row),
              label + ": the line shows its fields");
        CHECK(!view->hasTextSelection(), label + ": the in-line selection is dropped when the fields arrive");
        CHECK(view->highlightedOccurrence().isEmpty() && view->occurrenceSpans(row).isEmpty()
                  && view->occurrenceSpans(row + 1).isEmpty(),
              label + ": and its highlight in visible lines goes with it (U-49)");
        CHECK(view->userSelectedRow() == row, label + ": the selected line stays selected");
    }

    // 3. Ctrl+C без выделения текста — текущая строка вне экрана.
    {
        d.gate->close();
        const int row = qMin(m.rowCount() - 1, 3000);
        view->selectionModel()->setCurrentIndex(m.index(row), QItemSelectionModel::NoUpdate);
        view->clearTextSelection();
        clipboard->setText(sentinel);
        const FieldSource::Stats b2 = source.stats();
        pressCopy(*view);
        CHECK(view->isCopying() && clipboardText() == sentinel,
              label + ": Ctrl+C on a line copies in the background");
        CHECK(source.stats().queued == b2.queued, label + ": the line is not queued for display");
        d.gate->release();
        CHECK(waitFor([&] { return !view->isCopying(); }) && clipboardText() == expectedText(d, row),
              QStringLiteral("%1: Ctrl+C copies the line with its fields ('%2')").arg(label, clipboardText()));
    }

    // 4. Повторное копирование заменяет идущее: в буфере — только второе.
    {
        d.gate->close();
        clipboard->setText(sentinel);
        clipboardChanges = 0;
        view->copyRowsToClipboard(10, 900);
        view->copyRowsToClipboard(1500, 1600);
        CHECK(view->isCopying(), label + ": the second copy runs");
        d.gate->release();
        CHECK(waitFor([&] { return !view->isCopying(); }), label + ": the second copy finishes");
        for (int i = 0; i < 20; ++i)
            QCoreApplication::processEvents();
        CHECK(clipboardText() == expectedRows(d, 1500, 1600) && clipboardChanges == 1,
              QStringLiteral("%1: only the second copy reaches the clipboard (%2 changes)")
                  .arg(label).arg(clipboardChanges));
    }

    // 5. Закрытие view посреди копирования: итог никуда не приходит.
    {
        d.gate->close();
        clipboard->setText(sentinel);
        view->copyRowsToClipboard(0, 2000);
        CHECK(view->isCopying(), label + ": copying before close");
        view.reset();
        d.gate->release();
        CHECK(waitFor([&] { return d.gate->waiting.load() == 0 && !source.hasPendingWork(); }),
              label + ": workers end after close");
        for (int i = 0; i < 20; ++i)
            QCoreApplication::processEvents();
        CHECK(clipboardText() == sentinel, label + ": a closed view does not fill the clipboard");
    }

    // 6. «Whole line» и Inline-схема — сразу, без задания.
    {
        auto plain = showView(m);
        d.gate->close();
        m.setFieldDisplaySelection(false, d.shown);
        clipboard->setText(sentinel);
        plain->copyRowsToClipboard(20, 40);
        QStringList raw;
        for (int r = 20; r <= 40; ++r)
            raw << rawText(d, r);
        CHECK(!plain->isCopying() && clipboardText() == raw.join(QLatin1Char('\n')),
              label + ": Whole line — copied at once, raw");
        d.gate->release();
        m.setFieldDisplaySelection(true, d.shown);
        FileSchemaSet fastSet;
        fastSet.fallback = d.fast;
        m.setFileSchemas(fastSet);
        clipboard->setText(sentinel);
        plain->copyRowsToClipboard(20, 40);
        CHECK(!plain->isCopying() && clipboardText() == expectedRows(d, 20, 40),
              label + ": Inline schema — copied at once with fields");
        plain->setTextSelection(20, 0, 22, 5);
        clipboard->setText(sentinel);
        pressCopy(*plain);
        CHECK(!plain->isCopying() && clipboardText().startsWith(expectedText(d, 20)),
              label + ": Inline schema — the mouse selection at once");
        CHECK(waitFor([&] { return !source.hasPendingWork(); }) && idleViews(), label + ": settles at the end");
    }
    QObject::disconnect(counter);
    CHECK(d.gate->guiCalls.load() == 0,
          QStringLiteral("%1: 0 extract calls on the GUI thread (%2)").arg(label).arg(d.gate->guiCalls.load()));
}

void testBackgroundFilter(Backend b, const QDir& dir)
{
    const QString label = name(b) + QStringLiteral(" / background field filter");
    const RecordLog log = recordLog(400, 21);
    // Два одинаковых файла: дозапись пишет в файл документа.
    const QString path = writeFile(dir, QStringLiteral("bg-filter-%1.log").arg(name(b)), log.bytes);
    const QString refPath = writeFile(dir, QStringLiteral("bg-filter-ref-%1.log").arg(name(b)), log.bytes);
    // Эталон — тот же шаблон Inline (синхронный путь), проверяемый — Background.
    SlowDoc ref = slowDoc(b, refPath, false);
    FileSchemaSet fastSet;
    fastSet.fallback = ref.fast;
    ref.doc.model->setFileSchemas(fastSet);
    SlowDoc d = slowDoc(b, path, false);
    LogModel& m = *d.doc.model;

    const QVector<FilterRuleSet> rules = {
        fieldRule(QStringLiteral("Thread"), QStringLiteral("worker-1")),
        fieldRule(QStringLiteral("Thread"), QStringLiteral("main"), FilterRule::Action::Exclude),
        fieldRule(QStringLiteral("Level"), QStringLiteral("ERR.R"), FilterRule::Action::Include, true),
    };
    int n = 0;
    for (const FilterRuleSet& raw : rules) {
        ++n;
        FilterRuleSet bound = raw;
        bound.bindFields(d.doc.layout.columns);
        ref.doc.model->setFilterRules(bound);
        CHECK(settle(*ref.doc.model, 0), label + ": reference settles");
        m.setFilterRules(bound);
        CHECK(m.isFiltering(), QStringLiteral("%1: rule %2 — the filter is a background job").arg(label).arg(n));
        CHECK(settle(m, 0), label + ": settles");
        CHECK(rowsOf(m, true) == rowsOf(*ref.doc.model, true) && m.rowCount() > 0,
              QStringLiteral("%1: rule %2 — same rows as the synchronous filter (%3 vs %4)")
                  .arg(label).arg(n).arg(m.rowCount()).arg(ref.doc.model->rowCount()));
    }
    // Дозапись под правилом по полю: запись, дописанная частями.
    const QByteArray tail =
        QStringLiteral("2026-03-05 12:00:00.000 [worker-1] ERROR - late request\n"
                       "    at Late.call [main] line 1\n").toUtf8();
    FilterRuleSet bound = rules.first();
    bound.bindFields(d.doc.layout.columns);
    ref.doc.model->setFilterRules(bound);
    m.setFilterRules(bound);
    CHECK(settle(*ref.doc.model, 0) && settle(m, 0), label + ": rule applied");
    int resets = 0, inserts = 0;
    const auto resetConn = QObject::connect(&m, &QAbstractItemModel::modelReset, [&] { ++resets; });
    const auto insertConn = QObject::connect(&m, &QAbstractItemModel::rowsInserted, [&] { ++inserts; });
    const qint64 callsBefore = d.gate->calls.load();
    CHECK(appendTail(b, ref.doc, tail, QString()) && appendTail(b, d.doc, tail, QString()),
          label + ": append");
    QObject::disconnect(resetConn);
    QObject::disconnect(insertConn);
    // Дописанная порция — фоновым фильтром только её строк, вставками: ни
    // reset, ни прохода по всему файлу на каждую дозапись.
    CHECK(resets == 0 && inserts >= 1,
          QStringLiteral("%1: the appended record is inserted, not reset (%2 resets, %3 inserts)")
              .arg(label).arg(resets).arg(inserts));
    CHECK(d.gate->calls.load() - callsBefore <= 4,
          QStringLiteral("%1: the append parses only its own lines (%2 extract calls)")
              .arg(label).arg(d.gate->calls.load() - callsBefore));
    CHECK(settle(m, 0) && settle(*ref.doc.model, 0), label + ": settles after the append");
    if (rowsOf(m, true) != rowsOf(*ref.doc.model, true)) {
        const auto a = rowsOf(m, true), r = rowsOf(*ref.doc.model, true);
        for (auto it = a.cbegin(); it != a.cend(); ++it)
            if (!r.contains(it.key()))
                std::fprintf(stderr, "  only background: %s %s\n", qPrintable(it.key()), qPrintable(it.value()));
        for (auto it = r.cbegin(); it != r.cend(); ++it)
            if (!a.contains(it.key()))
                std::fprintf(stderr, "  only reference: %s %s\n", qPrintable(it.key()), qPrintable(it.value()));
    }
    CHECK(rowsOf(m, true) == rowsOf(*ref.doc.model, true),
          QStringLiteral("%1: same rows after the append (%2 vs %3)")
              .arg(label).arg(m.rowCount()).arg(ref.doc.model->rowCount()));
    CHECK(d.gate->guiCalls.load() == 0 && d.gate->calls.load() > 0,
          QStringLiteral("%1: field filter — 0 extract calls on the GUI thread (%2 of %3)")
              .arg(label).arg(d.gate->guiCalls.load()).arg(d.gate->calls.load()));
}

void testGuiEventBudget(TimingApplication& app, Backend b, const QDir& dir)
{
    const QString label = name(b) + QStringLiteral(" / GUI events while the extractor is blocked");
    const QString path = writeFile(dir, QStringLiteral("bg-budget-%1.log").arg(name(b)),
                                   makeLogBytes(40000, 10, "\n", fixtureBaseTime(), false, true, true));
    SlowDoc d = slowDoc(b, path);
    LogModel& m = *d.doc.model;
    d.gate->close();
    auto view = showView(m);
    CHECK(jobBlocked(d), label + ": the job waits at the gate");
    EntryDetailsPanel panel;
    panel.resize(400, 400);
    panel.show();

    app.reset();
    app.timing = true;
    QRandomGenerator rng(17);
    QScrollBar* bar = view->verticalScrollBar();
    // Прокрутка.
    for (int i = 0; i < 150; ++i) {
        bar->setValue(int(rng.bounded(qMax(1, bar->maximum()))));
        view->viewport()->repaint();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    // Выбор строки (и Entry Details за ней).
    for (int i = 0; i < 30; ++i) {
        const int row = int(rng.bounded(quint32(m.rowCount())));
        view->goToRow(row);
        const auto entry = m.entryAt(row);
        panel.showEntry(entry, m.logicalRecordLines(entry), m.availableFields(), d.slow, &m);
        view->viewport()->repaint();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    // Фильтр: уровни и правило по полю (джоб встанет у шлагбаума в воркере).
    m.setLogLevelFilter({ LogLevel::Error, LogLevel::Warn });
    waitFor([&] { return !m.isFiltering(); }, 20000);
    FilterRuleSet rule = fieldRule(QStringLiteral("Level"), QStringLiteral("ERROR"));
    rule.bindFields(d.doc.layout.columns);
    m.setFilterRules(rule);
    for (int i = 0; i < 20; ++i) {
        bar->setValue(int(rng.bounded(qMax(1, bar->maximum()))));
        view->viewport()->repaint();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    CHECK(m.isFiltering(), label + ": the field filter waits in the background, not on the GUI thread");
    m.setFilterRules(FilterRuleSet());
    m.setLogLevelFilter({});
    for (int i = 0; i < 20; ++i) {
        bar->setValue(int(rng.bounded(qMax(1, bar->maximum()))));
        view->viewport()->repaint();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    app.timing = false;
    std::printf("%s: longest GUI event %lld ms of thread CPU (%s), %lld ms wall (%s); "
                "queued %lld, dropped %lld\n",
                qPrintable(label), (long long)app.maxCpuMs, qPrintable(app.maxCpuWhat),
                (long long)app.maxWallMs, qPrintable(app.maxWallWhat),
                (long long)m.fieldSource().stats().queued,
                (long long)m.fieldSource().stats().dropped);
    CHECK(kSanitized || app.maxCpuMs <= 50,
          QStringLiteral("%1: the longest GUI event %2 ms of thread CPU (%3) ≤ 50 ms")
              .arg(label).arg(app.maxCpuMs).arg(app.maxCpuWhat));
    CHECK(d.gate->guiCalls.load() == 0, label + ": 0 extract calls on the GUI thread");
    d.gate->release();
    CHECK(waitFor([&] { return !m.fieldSource().hasPendingWork() && !m.isFiltering(); }),
          label + ": everything finishes after the gate opens");
    CHECK(idleViews(), label + ": views settle");
}

// Режим замера: field_source --bench <файл> [схема]
// Загрузка обоими путями (время, RSS процесса после загрузки резидентной
// вкладки), затем на каждом бэкенде — текстовый фильтр против фильтра по
// полю с тем же образцом: Level (ранняя остановка) и Message (последнее
// поле — весь разбор на строках, прошедших предфильтр). Схема — путь к файлу
// схемы или сама строка; без неё — схема фикстур (buildSchema).
long rssKb(const char* key)
{
    QFile f(QStringLiteral("/proc/self/status"));
    if (!f.open(QIODevice::ReadOnly))
        return -1;
    for (const QByteArray& line : f.readAll().split('\n'))
        if (line.startsWith(key))
            return line.mid(qstrlen(key)).trimmed().split(' ').value(0).toLong();
    return -1;
}

int runBench(const QString& path, QString schema)
{
    if (QFileInfo::exists(schema)) {
        QFile f(schema);
        if (f.open(QIODevice::ReadOnly))
            schema = QString::fromUtf8(f.readAll());
    }
    if (schema.isEmpty())
        schema = buildSchema();
    for (const Backend b : { Backend::Resident, Backend::Indexed }) {
        QElapsedTimer t;
        t.start();
        Document doc = build(b, {path}, schema);
        const qint64 loadMs = t.elapsed();
        std::printf("%s: load %lld ms, %d rows, RSS %ld kB (peak %ld kB)\n", qPrintable(name(b)),
                    (long long)loadMs, doc.model->rowCount(), rssKb("VmRSS:"), rssKb("VmHWM:"));
        LogModel& m = *doc.model;
        const auto timed = [&](const FilterRuleSet& rules, const char* what) {
            FilterRuleSet bound = rules;
            bound.bindFields(doc.layout.columns);
            m.setFilterRules(FilterRuleSet());
            settle(m, 0);
            m.fieldSource().resetStats();
            QElapsedTimer ft;
            ft.start();
            m.setFilterRules(bound);
            settle(m, 0);
            const qint64 ms = ft.elapsed();
            std::printf("  %-34s %6lld ms  rows %8d  extract %lld\n", what, (long long)ms,
                        m.rowCount(), (long long)m.fieldSource().stats().scanExtracts);
            return ms;
        };
        // Образцы — слово уровня и частое слово сообщения.
        for (int rep = 0; rep < 3; ++rep) {
            timed(fieldRule(QString(), QStringLiteral("ERROR")), "text: ERROR");
            timed(fieldRule(QStringLiteral("Level"), QStringLiteral("ERROR")), "field Level: ERROR");
            timed(fieldRule(QString(), QStringLiteral("timeout")), "text: timeout");
            timed(fieldRule(QStringLiteral("Message"), QStringLiteral("timeout")), "field Message: timeout");
            timed(fieldRule(QStringLiteral("Message"), QStringLiteral("o"), FilterRule::Action::Include),
                  "field Message: o (all lines)");
            timed(fieldRule(QString(), QStringLiteral("o")), "text: o (all lines)");
        }
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    TimingApplication app(argc, argv);
    if (argc >= 3 && qstrcmp(argv[1], "--bench") == 0)
        return runBench(QString::fromLocal8Bit(argv[2]),
                        argc >= 4 ? QString::fromLocal8Bit(argv[3]) : QString());
    QTemporaryDir tmp;
    if (!tmp.isValid()) {
        std::fprintf(stderr, "no temp dir\n");
        return 1;
    }
    const QDir dir(tmp.path());

    testTemplateDefinition();
    testFieldsEqualDirectExtract(dir);
    for (const Backend b : { Backend::Resident, Backend::Indexed }) {
        testSchemaSwitchAndCache(b, dir);
        testRecordRule(b, dir);
        testEntryRule(b, dir);
        testEntryRuleBackground(b, dir);
        testMissingColumnAndDisplay(b, dir);
        testPrefilterEscapes(b, dir);
        testBackgroundDisplay(b, dir);
        testScrollPrunesQueue(b, dir);
        testDiscardMidJob(b, dir);
        testBackgroundFilter(b, dir);
        testBackgroundCopy(b, dir);
        testGuiEventBudget(app, b, dir);
    }

    std::printf("field_source: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
