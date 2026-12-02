// Мера соответствия схемы строкам SchemaFit и задание SchemaFitJob (F-17,
// шаг 1; docs/design/F-17.md, разделы 1–2).
//
//   1. Таблица «схема × строки → счётчики»: полные, частичные, промахи,
//      loose, запасное правило кандидатов, specificity.
//   2. Схема из одного Message (принимает всё) не выигрывает и не «подходит».
//   3. Корпус встроенных схем (образцы — tests/common/builtinsamples.h, тот
//      же, что у builtin_schemas): каждая встроенная схема первая на своих
//      образцах и «подходит»; на чужих — «не подходит», кроме закреплённых
//      пересечений.
//   4. explain — причина промаха данными.
//   5. Бюджет: по шву часов — проверка каждые 32 строки; настоящий
//      катастрофический регекс — timedOut, проход остановлен раньше конца
//      (решает счётчик строк, а не таймер теста).
//   6. SchemaFitJob на обоих бэкендах = синхронный расчёт по тем же строкам;
//      строки набора — строки файла с их номерами; отмена; reset модели
//      посреди расчёта.
//   (Одна мера в редакторе схем — счётчики окна = SchemaFit::evaluate —
//   проверяет tests/schema_store, F-17, шаг 9.)
//
// Схемы — шаблоны строки (F-17, шаг 9: блочной модели нет).

#include "builtinsamples.h"
#include "builtinschemas.h"
#include "fieldlayout.h"
#include "linetemplate.h"
#include "logscan.h"
#include "schemafit.h"
#include "testdocuments.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QMap>
#include <QPlainTextEdit>
#include <QTableWidget>
#include <QToolButton>
#include <QAction>
#include <QMenu>
#include <QTemporaryDir>

#include <algorithm>
#include <cstdio>

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool ok, const QString& what)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "[FAIL] %s\n", qPrintable(what));
        std::fflush(stderr);
    }
}

QString messageOnlySchema()
{
    return LineTemplateSchema::definition(QStringLiteral("{Message}"));
}

QString templateSchema(const QString& text)
{
    return LineTemplateSchema::definition(text);
}

// Схема по определению за интерфейсом извлекателя; пустая — невалидная.
class Schema {
public:
    explicit Schema(const QString& definition = QString())
        : m_ptr(definition.isEmpty() ? nullptr : FieldLayout::extractorFor(definition))
    {
        if (!m_ptr)
            m_ptr = std::make_shared<const TemplateExtractor>(QString());
    }
    bool isValid() const { return m_ptr->isValid(); }
    operator const FieldExtractor&() const { return *m_ptr; }
    FieldExtractorPtr ptr() const { return m_ptr; }

private:
    FieldExtractorPtr m_ptr;
};

QVector<FieldExtractorPtr> ptrs(const QVector<Schema>& schemas)
{
    QVector<FieldExtractorPtr> out;
    for (const Schema& s : schemas)
        out.append(s.ptr());
    return out;
}

QString describe(const SchemaFit::Result& r)
{
    return QStringLiteral("examined %1 candidates %2 full %3 partial %4 missed %5 loose %6 "
                          "spec %7 cov %8 valid %9 timedOut %10")
        .arg(r.examined).arg(r.candidates).arg(r.full).arg(r.partial).arg(r.missed)
        .arg(r.loose).arg(r.specificity(), 0, 'f', 2).arg(r.coverage(), 0, 'f', 3)
        .arg(r.valid).arg(r.timedOut);
}

// ---------------------------------------------------------------------------
// 1. Таблица
// ---------------------------------------------------------------------------

struct Counts {
    int examined, candidates, full, partial, missed, loose;
};

void expectCounts(const QString& name, const SchemaFit::Result& r, const Counts& c)
{
    const bool ok = r.valid && r.examined == c.examined && r.candidates == c.candidates
        && r.full == c.full && r.partial == c.partial && r.missed == c.missed && r.loose == c.loose;
    check(ok, QStringLiteral("%1: %2; ожидалось examined %3 candidates %4 full %5 partial %6 "
                             "missed %7 loose %8")
                  .arg(name, describe(r)).arg(c.examined).arg(c.candidates).arg(c.full)
                  .arg(c.partial).arg(c.missed).arg(c.loose));
}

void testTable()
{
    const Schema schema(testdocs::buildSchema());   // Timestamp [Thread] Level - Message
    const Schema message(messageOnlySchema());
    check(schema.isValid() && message.isValid(), QStringLiteral("таблица: схемы валидны"));

    const QStringList lines = {
        QStringLiteral("2026-03-05 10:00:00.000 [w1] INFO - hello"),            // полная
        QStringLiteral("2026-03-05 10:00:01.000 [w2] WARN - second"),           // полная
        QStringLiteral("java.lang.IllegalStateException: boom"),                // продолжение
        QStringLiteral("\tat com.example.Foo.bar(Foo.java:12)"),                // продолжение
        QString(),                                                              // пустая
        QStringLiteral("   "),                                                  // пустая
        QStringLiteral("2026-03-05 10:00:02.000 [w1] ERROR no dash here"),      // деградация
        QStringLiteral("2026-03-05 10:00:03.000 restart marker"),               // ведущая метка
        QStringLiteral("10:00:04.000 time only, no date"),                      // F-11: кандидат
    };
    const SchemaFit::Result r = SchemaFit::evaluate(schema, lines);
    std::fprintf(stderr, "таблица/логическая схема: %s\n", qPrintable(describe(r)));
    // Кандидаты: три полные (разделитель «-» после уровня необязателен —
    // уровень сам себя ограничивает), ведущая метка и время без даты —
    // частичные (сошлась только метка, остальное — в Message).
    expectCounts(QStringLiteral("логическая схема"), r, {7, 5, 3, 2, 0, 0});
    check(r.filled.size() == 4 && r.filled[0] == 5 && r.filled[1] == 3 && r.filled[3] == 5,
          QStringLiteral("filled по колонкам: Timestamp и Message у пяти, Thread у трёх"));
    check(r.misses.size() == 2, QStringLiteral("misses: две частичные — %1").arg(r.misses.size()));
    if (r.misses.size() == 2) {
        check(r.misses[0].partial && r.misses[0].text == lines[7] && r.misses[0].afterBlock >= 0
                  && r.misses[0].stopOffset == 24,
              QStringLiteral("первая в misses — «restart marker»: после метки, с позиции 24"));
        check(r.misses[1].partial && r.misses[1].text == lines[8], QStringLiteral("вторая — время без даты"));
    }
    check(qAbs(r.coverage() - 4.0 / 5) < 1e-9, QStringLiteral("покрытие (3 + 0,5·2) / 5"));
    check(qAbs(r.specificity() - 11.0 / 5) < 1e-9,
          QStringLiteral("specificity: (3·3 + 1 + 1) / 5 = %1").arg(r.specificity()));

    // Константа в начале: строки без неё — промахи.
    const Schema prefixedPattern(templateSchema(QStringLiteral("APP: {Timestamp:time} {Level:level} {Message}")));
    check(prefixedPattern.isValid(), QStringLiteral("схема с константой валидна"));
    const QStringList appLines = {
        QStringLiteral("APP: 2026-03-05 10:00:00.000 INFO started"),
        QStringLiteral("APP: 2026-03-05 10:00:01.000 WARN slow"),
        QStringLiteral("2026-03-05 10:00:02.000 ERROR other component"),
        QStringLiteral("  continuation"),
    };
    const SchemaFit::Result a = SchemaFit::evaluate(prefixedPattern, appLines);
    expectCounts(QStringLiteral("константа в начале"), a, {4, 3, 2, 0, 1, 0});
    check(a.misses.size() == 1 && !a.misses[0].partial && a.misses[0].afterBlock == -1
              && a.misses[0].text == appLines[2],
          QStringLiteral("промах без константы: ни одного блока"));
    check(SchemaFit::verdict(a) == SchemaFit::Verdict::Doubtful,
          QStringLiteral("2 из 3 — «сомнительно» (%1)").arg(describe(a)));

    // Схема из одного Message принимает всё: продолжения — loose.
    const SchemaFit::Result m = SchemaFit::evaluate(message, lines);
    expectCounts(QStringLiteral("один Message"), m, {7, 5, 5, 0, 0, 2});
    check(m.specificity() == 0.0, QStringLiteral("один Message: specificity 0"));
    check(SchemaFit::verdict(m) == SchemaFit::Verdict::NoFit,
          QStringLiteral("один Message не «подходит» при покрытии 100 %"));

    // Только записи в правильном формате — «подходит».
    const QStringList clean = {lines[0], lines[1], lines[2], lines[3]};
    const SchemaFit::Result c = SchemaFit::evaluate(schema, clean);
    expectCounts(QStringLiteral("чистые строки"), c, {4, 2, 2, 0, 0, 0});
    check(SchemaFit::verdict(c) == SchemaFit::Verdict::Fits, QStringLiteral("чистые строки — Fits"));

    // Запасное правило кандидатов: строк с метками меньше 20 % — кандидаты
    // все непустые без отступа.
    const Schema pyPattern(templateSchema(QStringLiteral("{Level:level}:{Logger}:{Message}")));
    check(pyPattern.isValid(), QStringLiteral("схема WARNING:root:… валидна"));
    const QStringList pyLines = {
        QStringLiteral("WARNING:root:disk is almost full"),
        QStringLiteral("INFO:app.web:started"),
        QStringLiteral("  File \"app.py\", line 3, in <module>"),
        QStringLiteral("ERROR:app.db:connection refused"),
        QStringLiteral("free text without structure"),
    };
    const SchemaFit::Corpus pyCorpus = SchemaFit::corpus(pyLines);
    check(pyCorpus.fallbackRule && pyCorpus.candidateCount == 3,
          QStringLiteral("запасное правило: 3 кандидата — без отступа и со словом уровня (%1)")
              .arg(pyCorpus.candidateCount));
    // Слов уровня нет — кандидаты все строки без отступа.
    const SchemaFit::Corpus plainCorpus = SchemaFit::corpus(QStringList{
        QStringLiteral("{\"ts\":1700000000,\"msg\":\"a\"}"), QStringLiteral("{\"ts\":1700000001,\"msg\":\"b\"}"),
        QStringLiteral("  indented"), QStringLiteral("tail text")});
    check(plainCorpus.fallbackRule && plainCorpus.candidateCount == 3,
          QStringLiteral("запасное правило без уровней: 3 кандидата (%1)").arg(plainCorpus.candidateCount));
    const SchemaFit::Result p = SchemaFit::evaluate(pyPattern, pyCorpus);
    std::fprintf(stderr, "таблица/python: %s\n", qPrintable(describe(p)));
    // Строки со словом уровня — не меньше 20 %: кандидаты — только они.
    expectCounts(QStringLiteral("запасное правило"), p, {5, 3, 3, 0, 0, 0});

    // Лог с длинными трассами: записей с метками меньше 20 %, строк со словом
    // уровня — тоже; строки трасс без отступа — не кандидаты (остаются
    // кандидаты основного правила), продолжения — не промахи.
    const QStringList traces = {
        QStringLiteral("2026-03-05 10:00:00.000 [main] ERROR - fail"),
        QStringLiteral("java.lang.IllegalStateException: boom"),
        QStringLiteral("\tat a.B.c(B.java:1)"), QStringLiteral("\tat a.B.d(B.java:2)"),
        QStringLiteral("\tat a.B.e(B.java:3)"), QStringLiteral("Caused by: java.io.IOException: x"),
        QStringLiteral("\tat a.B.f(B.java:4)"), QStringLiteral("\t... 5 more"),
    };
    const SchemaFit::Corpus traceCorpus = SchemaFit::corpus(traces);
    check(!traceCorpus.fallbackRule && traceCorpus.candidateCount == 1,
          QStringLiteral("трассы: кандидат один — запись с меткой (%1)").arg(traceCorpus.candidateCount));
    const SchemaFit::Result t = SchemaFit::evaluate(schema, traceCorpus);
    expectCounts(QStringLiteral("трассы"), t, {8, 1, 1, 0, 0, 0});

    // Подпись процентов: десятые вниз, без ошибки double.
    check(SchemaFit::percent(0.29) == QStringLiteral("29") && SchemaFit::percent(0.57) == QStringLiteral("57")
              && SchemaFit::percent(0.9996) == QStringLiteral("99.9") && SchemaFit::percent(1.0) == QStringLiteral("100")
              && SchemaFit::percent(0.125) == QStringLiteral("12.5"),
          QStringLiteral("percent: 29 / 57 / 99.9 / 100 / 12.5 — %1 %2 %3")
              .arg(SchemaFit::percent(0.29), SchemaFit::percent(0.57), SchemaFit::percent(0.9996)));

    // Проход, дошедший до конца, годен, сколько бы ни шёл: бюджет только
    // останавливает (31 строка — ни одной проверки посреди прохода).
    {
        qint64 fake = 0;
        SchemaFit::Budget slowClock;
        slowClock.maxMs = 1;
        slowClock.clock = [&fake]() { return fake += 1000; };
        QStringList few;
        for (int i = 0; i < 31; ++i)
            few << lines[0];
        const SchemaFit::Result done = SchemaFit::evaluate(schema, few, slowClock);
        check(done.valid && !done.timedOut, QStringLiteral("досчитанный проход не помечается timedOut"));
    }

    // Невалидная схема — результат не годен.
    check(!SchemaFit::evaluate(Schema(), lines).valid, QStringLiteral("невалидная схема — !valid"));
    // Без строк — нет кандидатов, покрытие 0, вердикт «не подходит».
    const SchemaFit::Result empty = SchemaFit::evaluate(schema, QStringList());
    check(empty.valid && empty.candidates == 0 && SchemaFit::verdict(empty) == SchemaFit::Verdict::NoFit,
          QStringLiteral("пустой набор строк"));
}

// ---------------------------------------------------------------------------
// 2. better / rank
// ---------------------------------------------------------------------------

void testRank()
{
    const Schema schema(testdocs::buildSchema());
    const Schema message(messageOnlySchema());
    QStringList lines;
    for (int i = 0; i < 40; ++i)
        lines << QStringLiteral("2026-03-05 10:00:%1.000 [w%2] INFO - line %3")
                     .arg(i % 60, 2, 10, QLatin1Char('0')).arg(i % 3).arg(i);
    lines << QStringLiteral("odd line in the middle");
    const SchemaFit::Corpus corpus = SchemaFit::corpus(lines);

    // Message-only первым в каталоге, но не выигрывает.
    const QVector<SchemaFit::Ranked> ranked = SchemaFit::rank(ptrs({message, schema}), corpus);
    check(ranked.size() == 2 && ranked[0].index == 1,
          QStringLiteral("rank: логическая схема раньше схемы из одного Message"));
    check(SchemaFit::better(ranked[0].result, ranked[1].result)
              && !SchemaFit::better(ranked[1].result, ranked[0].result),
          QStringLiteral("better несимметричен"));
    // Равные — порядок списка (устойчивость).
    const QVector<SchemaFit::Ranked> same = SchemaFit::rank(ptrs({schema, schema}), corpus);
    check(same.size() == 2 && same[0].index == 0 && same[1].index == 1,
          QStringLiteral("rank устойчив на равных"));
    check(!SchemaFit::better(same[0].result, same[1].result), QStringLiteral("равные — не лучше"));

    // Округление покрытия до 0,02: при равном покрытии решает specificity.
    SchemaFit::Result a, b;
    a.valid = b.valid = true;
    a.candidates = b.candidates = 100;
    a.full = 95; b.full = 96;
    a.fieldsOnCandidates = 95 * 4; b.fieldsOnCandidates = 96 * 2;
    check(SchemaFit::better(a, b), QStringLiteral("покрытие 0,95 и 0,96 — одна ступень, specificity 4 > 2"));
    b.full = 99; b.fieldsOnCandidates = 99 * 2;
    check(SchemaFit::better(b, a), QStringLiteral("покрытие 0,99 лучше 0,95"));
    // Меньше partial — лучше при прочих равных.
    SchemaFit::Result c = a;
    c.full = 93; c.partial = 4; c.fieldsOnCandidates = 97 * 4;
    a.fieldsOnCandidates = c.fieldsOnCandidates * 95 / 97;
    SchemaFit::Result d = a;
    d.full = 95; d.partial = 0; d.fieldsOnCandidates = 95 * 4;
    SchemaFit::Result e = d;
    e.full = 94; e.partial = 2; e.fieldsOnCandidates = 96 * 4;
    check(SchemaFit::better(d, e), QStringLiteral("равное покрытие и specificity — меньше partial"));
    // Прерванная — в конце.
    SchemaFit::Result slow = b;
    slow.timedOut = true;
    slow.valid = false;
    check(SchemaFit::better(a, slow) && !SchemaFit::better(slow, a), QStringLiteral("timedOut — хуже"));
}

// ---------------------------------------------------------------------------
// 3. Корпус встроенных схем
// ---------------------------------------------------------------------------

QByteArray readAll(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// Известные пересечения: (схема, корпус) → вердикт, отличный от NoFit.
// Пересечение закреплено: изменилось — тест падает и таблицу правят руками.
const QMap<QPair<QString, QString>, SchemaFit::Verdict>& knownOverlaps()
{
    // Syslog RFC 3164 и Syslog ISO — одна и та же цепочка блоков (метку
    // любой формы читает блок Timestamp): подходят друг другу. Их Host /
    // Program / PID разбирают и строку nginx error («[error] 1234#1234:»),
    // но там выигрывает nginx error (rank — своя первая). JSON Lines и logfmt
    // — формат строк файла, а не схема (F-17, шаг 7): в корпусе их нет.
    // Шаблон Serilog file «{Timestamp:time} [{Level:level}] {Message}» (F-17,
    // шаг 9) читает и строку nginx error («2026/11/18 … [error] …»): там он
    // «сомнителен» (нет PID#TID — частичная), выигрывает nginx error.
    static const QMap<QPair<QString, QString>, SchemaFit::Verdict> overlaps = {
        {{QStringLiteral("syslog-iso.json"), QStringLiteral("syslog-rfc3164.json")}, SchemaFit::Verdict::Fits},
        {{QStringLiteral("syslog-rfc3164.json"), QStringLiteral("syslog-iso.json")}, SchemaFit::Verdict::Fits},
        {{QStringLiteral("syslog-rfc3164.json"), QStringLiteral("nginx-error.json")}, SchemaFit::Verdict::Fits},
        {{QStringLiteral("syslog-iso.json"), QStringLiteral("nginx-error.json")}, SchemaFit::Verdict::Fits},
        {{QStringLiteral("serilog-file.json"), QStringLiteral("nginx-error.json")}, SchemaFit::Verdict::Doubtful},
    };
    return overlaps;
}

const char* verdictName(SchemaFit::Verdict v)
{
    switch (v) {
    case SchemaFit::Verdict::Fits: return "Fits";
    case SchemaFit::Verdict::Doubtful: return "Doubtful";
    case SchemaFit::Verdict::NoFit: return "NoFit";
    }
    return "?";
}

void testBuiltinCorpus()
{
    const QString dir = QStringLiteral(DENDROLOG_PATTERNS_SOURCE_DIR);
    QVector<Schema> schemas;
    QStringList files;
    for (const builtinsamples::SchemaCase& sc : builtinsamples::cases()) {
        // Две syslog-схемы прежнего выпуска — один шаблон syslog.json (F-17,
        // шаг 9): у обоих корпусов одна и та же схема.
        const QString file = sc.file.startsWith(QLatin1String("syslog-")) ? QStringLiteral("syslog.json") : sc.file;
        QString name, canonical;
        BuiltinSchemas::parseSchemaFile(readAll(QDir(dir).filePath(file)), file, &name, &canonical);
        schemas.append(Schema(canonical));
        files.append(sc.file);
        check(schemas.constLast().isValid(), QStringLiteral("встроенная схема %1 валидна").arg(sc.file));
    }
    // Схема из одного Message в начале каталога — не мешает никому.
    schemas.prepend(Schema(messageOnlySchema()));
    files.prepend(QStringLiteral("(message only)"));

    const QVector<builtinsamples::SchemaCase> all = builtinsamples::cases();
    for (int ci = 0; ci < all.size(); ++ci) {
        const builtinsamples::SchemaCase& sc = all[ci];
        QStringList lines;
        for (const builtinsamples::Sample& s : sc.samples)
            lines.append(s.line);
        const SchemaFit::Corpus corpus = SchemaFit::corpus(lines);
        const QVector<SchemaFit::Ranked> ranked = SchemaFit::rank(ptrs(schemas), corpus);
        const int own = ci + 1;
        // Своя — первая; одинаковое определение (Syslog RFC 3164 и ISO —
        // одна цепочка блоков) делит место, порядок решает каталог.
        const auto ownAt = std::find_if(ranked.begin(), ranked.end(),
                                        [own](const SchemaFit::Ranked& r) { return r.index == own; });
        check(!ranked.isEmpty() && ownAt != ranked.end()
                  && (ranked[0].index == own || !SchemaFit::better(ranked[0].result, ownAt->result)),
              QStringLiteral("корпус %1: первой стала %2 (%3)")
                  .arg(sc.file, files.value(ranked.isEmpty() ? -1 : ranked[0].index),
                       ranked.isEmpty() ? QString() : describe(ranked[0].result)));
        for (const SchemaFit::Ranked& rk : ranked) {
            const SchemaFit::Verdict v = SchemaFit::verdict(rk.result);
            if (rk.index == own) {
                check(v == SchemaFit::Verdict::Fits,
                      QStringLiteral("корпус %1: своя схема — %2 (%3)")
                          .arg(sc.file, QLatin1String(verdictName(v)), describe(rk.result)));
                continue;
            }
            const SchemaFit::Verdict expected =
                knownOverlaps().value({files[rk.index], sc.file}, SchemaFit::Verdict::NoFit);
            if (v != expected)
                std::fprintf(stderr, "    {{QStringLiteral(\"%s\"), QStringLiteral(\"%s\")}, SchemaFit::Verdict::%s},\n",
                             qPrintable(files[rk.index]), qPrintable(sc.file), verdictName(v));
            check(v == expected,
                  QStringLiteral("корпус %1: чужая схема %2 — %3, ожидалось %4 (%5)")
                      .arg(sc.file, files[rk.index], QLatin1String(verdictName(v)),
                           QLatin1String(verdictName(expected)), describe(rk.result)));
        }
    }
}

// ---------------------------------------------------------------------------
// 4. explain
// ---------------------------------------------------------------------------

void testExplain()
{
    const Schema schema(testdocs::buildSchema());
    const auto reasonOf = [&](const QString& line) {
        return SchemaFit::explain(static_cast<const FieldExtractor&>(schema), line);
    };
    using E = SchemaFit::Reason::Expect;

    const SchemaFit::Reason ok = reasonOf(QStringLiteral("2026-03-05 10:00:00.000 [w1] INFO - hello"));
    check(ok.expect == E::Nothing, QStringLiteral("explain: принятая строка — Nothing"));

    // После метки ожидалась обёртка «[» поля Thread (номер — элемента шаблона).
    const SchemaFit::Reason bracket = reasonOf(QStringLiteral("2026-03-05 10:00:03.000 restart marker"));
    check(bracket.afterBlock >= 0 && bracket.expectedBlock > bracket.afterBlock && bracket.expect == E::Literal
              && bracket.literal == QStringLiteral("[") && bracket.stopOffset == 24
              && bracket.found == QStringLiteral("restart marker"),
          QStringLiteral("explain: после метки — «[», в строке «%1» (after %2, expect %3, literal %4)")
              .arg(bracket.found).arg(bracket.afterBlock).arg(int(bracket.expect)).arg(bracket.literal));

    // Литерал после поля: Logger до « - », в строке его нет.
    const Schema sep(templateSchema(QStringLiteral("{Timestamp:time} {Level:level} {Logger} - {Message}")));
    const QString sepLine = QStringLiteral("2026-03-05 10:00:00.000 INFO component without dash");
    const SchemaFit::Reason afterLevel = SchemaFit::explain(static_cast<const FieldExtractor&>(sep), sepLine);
    check(afterLevel.partial && afterLevel.expect == E::Literal && afterLevel.literal.trimmed() == QStringLiteral("-"),
          QStringLiteral("explain: после Level поле Logger до « - », разделителя в строке нет (expect %1, «%2», found «%3»)")
              .arg(int(afterLevel.expect)).arg(afterLevel.literal, afterLevel.found));

    // Ни один элемент не сошёлся — ожидалась метка с начала строки.
    const SchemaFit::Reason none = reasonOf(QStringLiteral("restart marker"));
    check(none.afterBlock == -1 && none.expectedBlock == 0 && none.expect == E::Timestamp
              && none.stopOffset == 0 && none.found == QStringLiteral("restart marker"),
          QStringLiteral("explain: строка без метки — ожидалась метка (after %1, expect %2)")
              .arg(none.afterBlock).arg(int(none.expect)));

    // Ключевой извлекатель (колонки формата строк JSON, F-17, шаг 7):
    // строка не запись.
    const QString plain = QStringLiteral("plain text line");
    const MatchReport rec = KeyedExtractor(KeyedDefinition()).explain(plain);
    check(rec.expect == MatchReport::Expect::Record && plain.startsWith(rec.found),
          QStringLiteral("explain: ключевой — Record"));
}

// ---------------------------------------------------------------------------
// 5. Бюджет
// ---------------------------------------------------------------------------

void testBudget()
{
    const Schema schema(testdocs::buildSchema());
    QStringList lines;
    for (int i = 0; i < 1000; ++i)
        lines << QStringLiteral("2026-03-05 10:00:00.000 [w1] INFO - line %1").arg(i);

    // Шов часов: каждое обращение — плюс 1 мс. Проверка каждые 32 строки:
    // 6-я проверка (строка 192) видит 6 мс > 5 мс.
    {
        qint64 fake = 0;
        SchemaFit::Budget budget;
        budget.maxMs = 5;
        budget.clock = [&fake]() { return ++fake; };
        const SchemaFit::Result r = SchemaFit::evaluate(schema, lines, budget);
        check(r.timedOut && !r.valid && r.examined == 192,
              QStringLiteral("бюджет по шву часов: остановка на строке 192 (%1)").arg(describe(r)));
        check(SchemaFit::verdict(r) == SchemaFit::Verdict::NoFit, QStringLiteral("timedOut — NoFit"));
    }
    // Без предела — до конца.
    {
        qint64 fake = 0;
        SchemaFit::Budget budget;
        budget.maxMs = 0;
        budget.clock = [&fake]() { return fake += 1000; };
        const SchemaFit::Result r = SchemaFit::evaluate(schema, lines, budget);
        check(r.valid && !r.timedOut && r.examined == 1000, QStringLiteral("maxMs 0 — без предела"));
    }
    // Флаг отмены.
    {
        std::atomic_bool cancel{true};
        SchemaFit::Budget budget;
        budget.cancel = &cancel;
        const SchemaFit::Result r = SchemaFit::evaluate(schema, lines, budget);
        check(r.cancelled && !r.valid && r.examined == 32, QStringLiteral("отмена — на первой проверке"));
    }
    // Настоящий катастрофический регекс: (\w|\w\w)+\d на строках из букв —
    // каждая строка упирается в предел PCRE2. Время — настоящее, но решает
    // счётчик: проход обязан остановиться задолго до конца набора.
    {
        const Schema bad(templateSchema(QStringLiteral("{Bad:/(\\w|\\w\\w)+\\d/} {Message}")));
        check(bad.isValid(), QStringLiteral("катастрофическая схема компилируется"));
        QStringList slow;
        for (int i = 0; i < 4000; ++i)
            slow << QString(40, QLatin1Char('a')) + QStringLiteral("!");
        SchemaFit::Budget budget;
        budget.maxMs = 50;
        const SchemaFit::Result r = SchemaFit::evaluate(bad, slow, budget);
        check(r.timedOut && r.examined < slow.size(),
              QStringLiteral("катастрофический регекс — timedOut до конца набора (%1)").arg(describe(r)));
        // rank ставит такую схему в конец.
        const QVector<SchemaFit::Ranked> ranked =
            SchemaFit::rank(ptrs({bad, Schema(messageOnlySchema())}), SchemaFit::corpus(slow.mid(0, 200)), budget);
        check(ranked.size() == 2 && ranked[0].index == 1 && ranked[1].result.timedOut,
              QStringLiteral("rank: схема с timedOut — в конце"));
    }
}

// ---------------------------------------------------------------------------
// 6. SchemaFitJob
// ---------------------------------------------------------------------------

// Счётчик сигнала (Qt Test тест не линкует).
struct Spy {
    int n = 0;
    void hit() { ++n; }
    int count() const { return n; }
    bool isEmpty() const { return n == 0; }
    void clear() { n = 0; }
};

bool sameResult(const SchemaFit::Result& a, const SchemaFit::Result& b)
{
    if (a.examined != b.examined || a.candidates != b.candidates || a.full != b.full
            || a.partial != b.partial || a.missed != b.missed || a.loose != b.loose
            || a.filled != b.filled || a.valid != b.valid || a.misses.size() != b.misses.size()
            || a.fieldsOnCandidates != b.fieldsOnCandidates)
        return false;
    for (int i = 0; i < a.misses.size(); ++i) {
        if (a.misses[i].line != b.misses[i].line || a.misses[i].text != b.misses[i].text)
            return false;
    }
    return true;
}

void testJob(const QDir& tmp)
{
    // Лог с многострочными записями; метки монотонны и преамбулы без меток
    // нет — порядок строк обоих бэкендов одинаков (одно-файловая индексная
    // вкладка не сортирует).
    const QByteArray bytes = testdocs::makeLogBytes(6000, 17, "\n", testdocs::fixtureBaseTime(),
                                                    /*withPreamble=*/false, /*trailingNewline=*/true,
                                                    /*monotonic=*/true);
    const QString path = testdocs::writeFile(tmp, QStringLiteral("job.log"), bytes);
    const QStringList physical = testdocs::expectedPhysicalLines(bytes);
    const QVector<Schema> schemaList = {Schema(testdocs::buildSchema()), Schema(messageOnlySchema())};
    const QVector<FieldExtractorPtr> schemas = ptrs(schemaList);

    QVector<QVector<SchemaFit::Sample>> sampleSets;
    for (int backend = 0; backend < 2; ++backend) {
        const QString label = backend == 0 ? QStringLiteral("резидентный") : QStringLiteral("индексный");
        testdocs::Document doc = backend == 0 ? testdocs::buildResident({path}, QString())
                                              : testdocs::buildIndexed({path}, QString());
        check(doc.errors.isEmpty(), label + QStringLiteral(": загрузка ") + doc.errors.join(QLatin1Char(';')));

        // Синхронный эталон: те же строки, та же функция.
        const QVector<SchemaFit::Sample> samples =
            SchemaFitJob::sampleLines(doc.model->scanSnapshot(false), nullptr);
        sampleSets.append(samples);
        check(samples.size() > SchemaFitJob::kHeadLines && samples.size() <= SchemaFitJob::kHeadLines
                                                                            + SchemaFitJob::kSpreadLines,
              label + QStringLiteral(": строк в наборе %1").arg(samples.size()));
        bool linesOk = true;
        qint64 lastLine = 0;
        for (const SchemaFit::Sample& s : samples) {
            if (s.line <= lastLine || s.line > physical.size() || physical[s.line - 1] != QStringLiteral("%1: %2").arg(s.line).arg(s.text)) {
                if (linesOk)
                    std::fprintf(stderr, "  строка набора %lld (после %lld): «%s» / файл «%s»\n",
                                 s.line, lastLine, qPrintable(s.text),
                                 qPrintable(physical.value(s.line - 1)));
                linesOk = false;
            }
            lastLine = s.line;
        }
        check(linesOk, label + QStringLiteral(": строки набора — строки файла с их номерами, по порядку"));
        check(!samples.isEmpty() && samples.first().line == 1
                  && samples.constLast().line > physical.size() * 9 / 10,
              label + QStringLiteral(": набор — с начала файла и до его конца"));

        // Сравнение без предела времени: под санитайзером и ctest -j бюджет
        // мог бы остановить один из двух проходов (ждать состояние, а не время).
        SchemaFit::Budget noLimit;
        noLimit.maxMs = 0;
        const SchemaFit::Corpus corpus = SchemaFit::corpus(samples);
        QVector<SchemaFit::Result> expected;
        for (const FieldExtractorPtr& p : schemas)
            expected.append(SchemaFit::evaluate(*p, corpus, noLimit));

        SchemaFitJob job;
        job.setModel(doc.model.get());
        Spy finished;
        QObject::connect(&job, &SchemaFitJob::finished, [&finished]() { finished.hit(); });
        job.start(schemas, nullptr, noLimit);
        check(testdocs::waitFor([&]() { return finished.count() > 0; }),
              label + QStringLiteral(": задание закончилось"));
        const SchemaFitJob::Outcome& out = job.outcome();
        check(job.hasOutcome() && out.sampled == samples.size() && out.results.size() == 2,
              label + QStringLiteral(": итог задания"));
        for (int i = 0; i < out.results.size() && i < expected.size(); ++i)
            check(sameResult(out.results[i], expected[i]),
                  label + QStringLiteral(": схема %1 — задание = синхронный расчёт: %2 / %3")
                              .arg(i).arg(describe(out.results[i]), describe(expected[i])));
        check(SchemaFit::verdict(out.results.value(0)) == SchemaFit::Verdict::Fits,
              label + QStringLiteral(": схема фикстуры подходит её файлу (%1)").arg(describe(out.results.value(0))));

        // Отмена: итога нет, finished не приходит.
        finished.clear();
        job.start(schemas);
        job.cancel();
        check(testdocs::waitFor([&]() { return !job.isRunning(); }), label + QStringLiteral(": отмена"));
        QCoreApplication::processEvents();
        check(finished.isEmpty(), label + QStringLiteral(": отменённое задание не доставлено"));

        // Reset модели посреди расчёта — invalidated, итог отброшен.
        Spy invalidated;
        QObject::connect(&job, &SchemaFitJob::invalidated, [&invalidated]() { invalidated.hit(); });
        finished.clear();
        job.start(schemas);
        doc.model->clear();
        check(invalidated.count() == 1 && !job.hasOutcome(),
              label + QStringLiteral(": reset — invalidated, итога нет"));
        check(testdocs::waitFor([&]() { return !job.isRunning(); }), label + QStringLiteral(": reset — расчёт остановлен"));
        QCoreApplication::processEvents();
        check(finished.isEmpty(), label + QStringLiteral(": расчёт до reset не доставлен"));
        // Заново — по новым (пустым) строкам.
        job.start(schemas);
        check(testdocs::waitFor([&]() { return finished.count() > 0; }) && job.outcome().sampled == 0,
              label + QStringLiteral(": после reset — заново, строк нет"));
    }
    if (sampleSets.size() == 2) {
        bool same = sampleSets[0].size() == sampleSets[1].size();
        for (int i = 0; same && i < sampleSets[0].size(); ++i)
            same = sampleSets[0][i].line == sampleSets[1][i].line && sampleSets[0][i].text == sampleSets[1][i].text;
        check(same, QStringLiteral("набор строк одинаков на обоих бэкендах"));
    }
}

// ---------------------------------------------------------------------------
// 7. Мера потоком (весь файл) = evaluate на тех же строках
// ---------------------------------------------------------------------------

// Всё, что есть в Result: счётчики, колонки, промахи с местом остановки.
bool sameResultFully(const SchemaFit::Result& a, const SchemaFit::Result& b)
{
    if (!sameResult(a, b) || a.distinct != b.distinct || a.keyedRoles != b.keyedRoles || a.keyed != b.keyed
            || a.timedOut != b.timedOut || a.cancelled != b.cancelled)
        return false;
    for (int i = 0; i < a.misses.size(); ++i) {
        if (a.misses[i].partial != b.misses[i].partial || a.misses[i].afterBlock != b.misses[i].afterBlock
                || a.misses[i].stopOffset != b.misses[i].stopOffset)
            return false;
    }
    return true;
}

SchemaFit::Result streamed(const FieldExtractorPtr& schema, const QVector<SchemaFit::Sample>& lines)
{
    SchemaFit::StreamCorpus corpus;
    SchemaFit::Stream stream(schema);
    for (const SchemaFit::Sample& s : lines)
        stream.add(corpus.classify(s.text), s.line, s.text);
    return stream.result(corpus);
}

void testStream()
{
    SchemaFit::Budget noLimit;
    noLimit.maxMs = 0;
    const QVector<Schema> schemaList = {
        Schema(testdocs::buildSchema()),
        Schema(messageOnlySchema()),
        Schema(templateSchema(QStringLiteral("{Level:level}:{Logger}:{Message}"))),
        Schema(templateSchema(QStringLiteral("{Timestamp:time} [{Thread}] {Level:level} - {Message}"))),
        Schema(templateSchema(QStringLiteral("{A:word} {B:int} {Message}"))),
        Schema(),   // невалидная
    };
    // Виды строк: записи с меткой, без метки со словом уровня, без того и
    // другого, продолжения с отступом, пустые — из них собираются наборы с
    // разными долями, так что срабатывает каждая ветка правила кандидата.
    const QStringList timed = {
        QStringLiteral("2026-03-05 10:00:00.000 [main] ERROR - fail %1"),
        QStringLiteral("2026-03-05 10:00:01.250 [worker-%1] INFO - done in %1 ms"),
        QStringLiteral("2026-03-05 10:00:02.000 odd line %1"),
    };
    const QStringList levelled = {
        QStringLiteral("WARNING:root:disk is almost full %1"),
        QStringLiteral("ERROR:app.db:connection refused %1"),
        QStringLiteral("INFO:app.web:started"),
    };
    const QStringList bare = {
        QStringLiteral("java.lang.IllegalStateException: boom %1"),
        QStringLiteral("free text %1 without structure"),
        QStringLiteral("word %1 tail"),
    };
    const QStringList indented = {
        QStringLiteral("\tat a.B.c(B.java:%1)"),
        QStringLiteral("  File \"app.py\", line %1, in <module>"),
        QStringLiteral("    ERROR inside a continuation %1"),
    };
    quint32 seed = 20261202;
    const auto next = [&seed](int bound) {
        seed = seed * 1664525u + 1013904223u;
        return int((seed >> 8) % quint32(bound));
    };
    int sets = 0, fallbackSets = 0, primarySets = 0, failures = 0;
    for (int round = 0; round < 240; ++round) {
        // Веса видов строк — случайные, включая нули: лог с метками, без
        // меток, почти из одних трасс.
        const int weights[5] = {next(4) == 0 ? 0 : next(10), next(3) == 0 ? 0 : next(10), next(10), next(12),
                                next(3)};
        const int total = weights[0] + weights[1] + weights[2] + weights[3] + weights[4];
        if (total == 0)
            continue;
        const int count = 1 + next(round % 3 == 0 ? 400 : 40);
        QVector<SchemaFit::Sample> lines;
        for (int i = 0; i < count; ++i) {
            int pick = next(total);
            int kind = 0;
            while (pick >= weights[kind]) {
                pick -= weights[kind];
                ++kind;
            }
            QString text;
            const int variant = next(3);
            const int number = next(round % 2 == 0 ? 5 : 2000);
            switch (kind) {
            case 0: text = timed[variant].arg(number); break;
            case 1: text = levelled[variant].contains(QLatin1String("%1")) ? levelled[variant].arg(number)
                                                                           : levelled[variant]; break;
            case 2: text = bare[variant].arg(number); break;
            case 3: text = indented[variant].arg(number); break;
            default: text = variant == 0 ? QString() : QStringLiteral("   "); break;
            }
            lines.append(SchemaFit::Sample{qint64(i + 1), text});
        }
        const SchemaFit::Corpus corpus = SchemaFit::corpus(lines);
        ++sets;
        if (corpus.fallbackRule)
            ++fallbackSets;
        else if (corpus.candidateCount > 0)
            ++primarySets;
        for (int k = 0; k < schemaList.size(); ++k) {
            const SchemaFit::Result expected = SchemaFit::evaluate(schemaList[k], corpus, noLimit);
            const SchemaFit::Result got = streamed(schemaList[k].ptr(), lines);
            if (!sameResultFully(got, expected)) {
                if (++failures <= 3)
                    std::fprintf(stderr, "  набор %d, схема %d: поток %s / набор %s\n", round, k,
                                 qPrintable(describe(got)), qPrintable(describe(expected)));
            }
        }
    }
    check(failures == 0, QStringLiteral("поток = evaluate на тех же строках (%1 наборов, расхождений %2)")
                             .arg(sets).arg(failures));
    check(fallbackSets > 20 && primarySets > 20,
          QStringLiteral("наборы покрывают обе ветки правила кандидата: запасное %1, основное %2")
              .arg(fallbackSets).arg(primarySets));

    // Промахов больше предела: первые kMaxMisses по порядку строк, счётчик — все.
    QVector<SchemaFit::Sample> many;
    for (int i = 0; i < 400; ++i)
        many.append(SchemaFit::Sample{qint64(i + 1), i % 2 == 0 ? timed[2].arg(i) : timed[0].arg(i)});
    const SchemaFit::Result manyStream = streamed(schemaList[3].ptr(), many);
    const SchemaFit::Result manyEval = SchemaFit::evaluate(schemaList[3], many, noLimit);
    check(sameResultFully(manyStream, manyEval) && manyStream.misses.size() == SchemaFit::kMaxMisses
              && manyStream.missed + manyStream.partial == 200 && manyStream.misses.first().line == 1,
          QStringLiteral("поток: промахов %1 (+%2 частичных), в списке первые %3")
              .arg(manyStream.missed).arg(manyStream.partial).arg(manyStream.misses.size()));
    // Пустой поток — как пустой набор.
    check(sameResultFully(streamed(schemaList[0].ptr(), {}), SchemaFit::evaluate(schemaList[0], QStringList())),
          QStringLiteral("поток без строк = пустой набор"));
}

// ---------------------------------------------------------------------------
// 8. Проход по всему файлу (SchemaFitJob::startWholeFile)
// ---------------------------------------------------------------------------

void testWholeFile(const QDir& tmp)
{
    // Многострочные записи и строки, которые схема не читает, по всему файлу
    // (вне выборки тоже): итог по всему файлу отличается от итога выборки.
    QByteArray bytes = testdocs::makeLogBytes(9000, 23, "\n", testdocs::fixtureBaseTime(),
                                              /*withPreamble=*/false, /*trailingNewline=*/true,
                                              /*monotonic=*/true);
    const QString path = testdocs::writeFile(tmp, QStringLiteral("whole.log"), bytes);
    const QString otherPath = testdocs::writeFile(
        tmp, QStringLiteral("other.log"),
        testdocs::makeLogBytes(700, 5, "\n", testdocs::fixtureBaseTime().addSecs(7), false, true, true));
    const QVector<Schema> schemaList = {
        Schema(testdocs::buildSchema()), Schema(messageOnlySchema()),
        Schema(templateSchema(QStringLiteral("{Timestamp:time} {Worker:word} {Message}"))), Schema()};
    const QVector<FieldExtractorPtr> schemas = ptrs(schemaList);
    SchemaFit::Budget noLimit;
    noLimit.maxMs = 0;

    for (int backend = 0; backend < 2; ++backend) {
        const QString label = backend == 0 ? QStringLiteral("весь файл, резидентный")
                                           : QStringLiteral("весь файл, индексный");
        for (int merged = 0; merged < 2; ++merged) {
            const QString name = label + (merged ? QStringLiteral(", слитая вкладка") : QString());
            const QStringList paths = merged ? QStringList{path, otherPath} : QStringList{path};
            testdocs::Document doc = backend == 0 ? testdocs::buildResident(paths, QString())
                                                  : testdocs::buildIndexed(paths, QString());
            check(doc.errors.isEmpty(), name + QStringLiteral(": загрузка ") + doc.errors.join(QLatin1Char(';')));
            // Эталон: все строки файла в порядке снапшота, та же evaluate.
            const LogScanSnapshot snapshot = doc.model->scanSnapshot(false);
            const LogFile* target = nullptr;
            for (qint64 row = 0; row < snapshot.rowCount() && !target; ++row) {
                const LogFile* f = nullptr;
                snapshot.lineAt(row, &f);
                if (f && f->filePath == path)
                    target = f;
            }
            QVector<SchemaFit::Sample> all;
            for (qint64 row = 0; row < snapshot.rowCount(); ++row) {
                const LogFile* f = nullptr;
                const qint64 line = snapshot.lineAt(row, &f);
                if (f == target)
                    all.append(SchemaFit::Sample{line, snapshot.textAt(row)});
            }
            const SchemaFit::Corpus corpus = SchemaFit::corpus(all);
            QVector<SchemaFit::Result> expected;
            for (const Schema& schema : schemaList)
                expected.append(SchemaFit::evaluate(schema, corpus, noLimit));

            SchemaFitJob job;
            job.setModel(doc.model.get());
            Spy finished, progressed;
            QObject::connect(&job, &SchemaFitJob::finished, [&finished]() { finished.hit(); });
            QObject::connect(&job, &SchemaFitJob::progressChanged, [&progressed]() { progressed.hit(); });
            check(job.modelRows() == snapshot.rowCount(), name + QStringLiteral(": modelRows"));
            job.startWholeFile(schemas, target, /*maxMs=*/0);
            check(job.isRunning(), name + QStringLiteral(": идёт"));
            check(testdocs::waitFor([&]() { return finished.count() > 0; }), name + QStringLiteral(": закончился"));
            const SchemaFitJob::Outcome& out = job.outcome();
            check(job.hasOutcome() && out.wholeFile && out.lines == all.size() && out.samples.isEmpty()
                      && out.results.size() == schemas.size() && !job.isRunning() && job.progress() == 1.0,
                  name + QStringLiteral(": итог — все %1 строк файла (%2)").arg(all.size()).arg(out.lines));
            for (int i = 0; i < out.results.size() && i < expected.size(); ++i)
                check(sameResultFully(out.results[i], expected[i]),
                      name + QStringLiteral(": схема %1 — проход = evaluate по всем строкам: %2 / %3")
                                 .arg(i).arg(describe(out.results[i]), describe(expected[i])));
            if (!merged) {
                // Выборка видит меньше строк, чем весь файл.
                const QVector<SchemaFit::Sample> samples = SchemaFitJob::sampleLines(snapshot, nullptr);
                check(samples.size() < all.size() && out.results.value(0).candidates
                                                         > SchemaFit::evaluate(schemaList[0], samples, noLimit).candidates,
                      name + QStringLiteral(": во всём файле записей больше, чем в выборке"));
            }

            // Отмена: итог не доставлен.
            finished.clear();
            job.startWholeFile(schemas, target, 0);
            job.cancel();
            check(testdocs::waitFor([&]() { return !job.isRunning(); }), name + QStringLiteral(": отмена"));
            QCoreApplication::processEvents();
            check(finished.isEmpty(), name + QStringLiteral(": отменённый проход не доставлен"));
            // Общий предел времени: проход остановлен, итог помечен.
            job.startWholeFile(schemas, target, /*maxMs=*/1);
            const bool done = testdocs::waitFor([&]() { return !job.isRunning(); });
            // Быстрый проход мог уложиться в 1 мс — тогда итог обычный.
            check(done && (!job.hasOutcome() || job.outcome().results.value(0).valid
                           || job.outcome().results.value(0).timedOut),
                  name + QStringLiteral(": предел времени — итог годный или помечен timedOut"));
            // Reset модели посреди прохода.
            Spy invalidated;
            QObject::connect(&job, &SchemaFitJob::invalidated, [&invalidated]() { invalidated.hit(); });
            finished.clear();
            job.startWholeFile(schemas, target, 0);
            doc.model->clear();
            check(invalidated.count() == 1 && !job.hasOutcome(), name + QStringLiteral(": reset — invalidated"));
            check(testdocs::waitFor([&]() { return !job.isRunning(); }), name + QStringLiteral(": reset — остановлен"));
            QCoreApplication::processEvents();
            check(finished.isEmpty(), name + QStringLiteral(": проход до reset не доставлен"));
        }
    }
}

// Режим замера: schema_fit --bench <file> [шаблон] — цена прохода по всему
// файлу (SchemaFitJob::startWholeFile) на обоих бэкендах: одна схема и шесть
// сразу (столько пунктов у «Where it ends»).
int runBench(const QStringList& args)
{
    const QString path = args.value(2);
    const QString tpl = args.value(3, QStringLiteral("{Timestamp:time} {Level:level} [{Logger}] {Message}"));
    const FieldExtractorPtr schema = FieldLayout::extractorFor(templateSchema(tpl));
    if (path.isEmpty() || !schema || !schema->isValid()) {
        std::fprintf(stderr, "schema_fit --bench <file> [template]\n");
        return 2;
    }
    for (int backend = 0; backend < 2; ++backend) {
        testdocs::Document doc = backend == 0 ? testdocs::buildResident({path}, QString())
                                              : testdocs::buildIndexed({path}, QString());
        for (const int count : {1, 6}) {
            SchemaFitJob job;
            job.setModel(doc.model.get());
            bool finished = false;
            QObject::connect(&job, &SchemaFitJob::finished, [&finished]() { finished = true; });
            QElapsedTimer timer;
            timer.start();
            job.startWholeFile(QVector<FieldExtractorPtr>(count, schema), nullptr, 0);
            testdocs::waitFor([&]() { return finished; }, 600000);
            const qint64 ms = timer.elapsed();
            const SchemaFit::Result r = job.outcome().results.value(0);
            std::printf("%-10s %d schema(s): %6lld ms, %lld lines (%.0f ns/line/schema) — %s\n",
                        backend == 0 ? "resident" : "indexed", count, ms, job.outcome().lines,
                        job.outcome().lines > 0 ? ms * 1e6 / double(job.outcome().lines) / count : 0.0,
                        qPrintable(SchemaFit::summary(r)));
        }
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    if (app.arguments().value(1) == QLatin1String("--bench"))
        return runBench(app.arguments());
    QTemporaryDir tmpDir;

    testTable();
    testRank();
    testBuiltinCorpus();
    testExplain();
    testBudget();
    testJob(QDir(tmpDir.path()));
    testStream();
    testWholeFile(QDir(tmpDir.path()));

    std::fprintf(stderr, "schema_fit: %d проверок, %d провалов\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
