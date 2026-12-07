// Вывод структуры по строкам (F-17, шаг 4; docs/design/F-17.md, раздел 6):
//
//   1. Корпус из 30 форматов (правдоподобные строки, записанные в тесте
//      генераторами с фиксированным зерном):
//      • 9 встроенных: выведенный шаблон даёт те же Timestamp (время), Level
//        и Message, что встроенный шаблон (resources/templates), на ≥ 95 %
//        строк, принятых встроенным;
//      • 6 «трудных границ» (раздел 2): форма следом, padded, width,
//        постоянное число слов, закрытый набор многословных названий —
//        поле нужного вида со значениями-названиями на ≥ 95 % строк;
//        открытый набор — ничего не разбито, заметка NoBoundary;
//      • 15 «диких» форматов: покрытие ≥ 0,95 и ожидаемые виды полей.
//      Печатается таблица; известные неудачи закреплены (kKnownFailures):
//      изменение в любую сторону — провал. Готово — ≥ 26 из 30 и все шесть
//      «трудных границ».
//   2. Отказы данными: нет строк, JSON / logfmt, проза без структуры.
//   3. Заметка «два вида строк».
//   4. Результат всегда компилируется: фаззинг случайными строками и
//      строками случайных шаблонов.
//   5. Линейность: счётчик шагов на 2000 строк ≤ 5 × на 500.
//
// Каталог встроенных шаблонов — define DENDROLOG_TEMPLATES_SOURCE_DIR.

#include "builtinsamples.h"
#include "linetemplate.h"
#include "schemafit.h"
#include "schemainference.h"
#include "inferencecorpus.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QRandomGenerator>
#include <QSet>

#include <atomic>
#include <cstdio>
#include <functional>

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

using namespace inferencecorpus;
using SchemaInference::Note;

// Известные неудачи корпуса (печатаемая таблица закрепляет их: формат,
// который начал проходить или перестал, — провал, ожидание меняется
// осознанно). Причины — в docs/design/F-17.md, «Сделано → шаг 4».
const QSet<QString> kKnownFailures = {
};

// ---------------------------------------------------------------------------
// Проверка формата.
// ---------------------------------------------------------------------------

struct Column {
    int index = -1;
    Kind kind = Kind::Text;
    int count = 0;
    QStringList values;
};

QVector<Column> columnsOf(const LineTemplate& t)
{
    QVector<Column> cols(t.columns().size());
    for (const LineTemplateElement& e : t.elements()) {
        if (e.type == LineTemplateElement::Type::Field && e.column >= 0) {
            cols[e.column].index = e.column;
            cols[e.column].kind = e.kind;
            cols[e.column].count = e.count;
            cols[e.column].values = e.values;
        }
    }
    return cols;
}

int columnOfKind(const LineTemplate& t, Kind kind)
{
    for (const Column& c : columnsOf(t)) {
        if (c.kind == kind)
            return c.index;
    }
    return -1;
}

QString readTemplate(const QString& file)
{
    QFile f(QDir(QStringLiteral(DENDROLOG_TEMPLATES_SOURCE_DIR)).filePath(file));
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    LineTemplateSchema schema;
    if (!LineTemplateSchema::read(f.readAll(), &schema))
        return QString();
    return schema.templateText;
}

QString kindsText(const LineTemplate& t)
{
    QStringList out;
    for (const Column& c : columnsOf(t))
        out.append(LineTemplate::kindName(c.kind));
    return out.join(QLatin1Char(','));
}

struct Outcome {
    bool pass = false;
    QString detail;
    double coverage = 0;
    QString templateText;
};

Outcome judge(const Format& f)
{
    Outcome o;
    const SchemaInference::Result r = SchemaInference::infer(f.lines);
    if (!r.ok()) {
        o.detail = QStringLiteral("no variant: ") + r.failureText;
        return o;
    }
    const SchemaInference::Variant& v = r.variants.first();
    o.coverage = v.fit.coverage();
    o.templateText = v.templateText;
    const LineTemplate inferred(v.templateText);
    check(inferred.isValid(), f.name + QStringLiteral(": variant compiles"));
    for (const SchemaInference::Variant& other : r.variants)
        check(LineTemplate(other.templateText).isValid(), f.name + QStringLiteral(": every variant compiles"));
    LogEntryFields got;

    if (f.group == Group::Builtin) {
        const LineTemplate builtin(readTemplate(f.builtinFile));
        check(builtin.isValid(), f.name + QStringLiteral(": built-in template read"));
        const int bTime = columnOfKind(builtin, Kind::Time);
        const int bLevel = int(builtin.columns().indexOf(QStringLiteral("Level")));
        const int bMsg = builtin.tailColumn();
        const int iTime = columnOfKind(inferred, Kind::Time);
        const int iLevel = int(inferred.columns().indexOf(QStringLiteral("Level")));
        const int iMsg = inferred.tailColumn();
        int total = 0, same = 0;
        LogEntryFields want;
        QString firstBad;
        const SchemaFit::Corpus lines = SchemaFit::corpus(f.lines);
        for (int li = 0; li < lines.samples.size(); ++li) {
            if (!lines.candidate[li])
                continue;
            const QString& line = lines.samples[li].text;
            if (!FieldExtractor::accepted(builtin.match(line, &want)))
                continue;
            ++total;
            const bool acc = FieldExtractor::accepted(inferred.match(line, &got));
            bool ok = acc;
            const auto cmp = [&](int b, int i) {
                if (b < 0)
                    return;
                const QString wv = want.value(b, line);
                const QString gv = i >= 0 ? got.value(i, line) : QString();
                ok = ok && wv == gv;
            };
            cmp(bTime, iTime);
            cmp(bLevel, iLevel);
            cmp(bMsg, iMsg);
            if (ok)
                ++same;
            else if (firstBad.isEmpty())
                firstBad = line;
        }
        o.pass = total > 0 && same >= total * 0.95;
        o.detail = QStringLiteral("same T/L/M %1/%2").arg(same).arg(total);
        if (!o.pass && !firstBad.isEmpty())
            o.detail += QStringLiteral(" first differing: ") + firstBad.left(90);
        return o;
    }

    if (f.group == Group::Wild) {
        QVector<Kind> have;
        for (const Column& c : columnsOf(inferred))
            have.append(c.kind);
        bool kinds = true;
        for (Kind k : f.expectKinds) {
            const int at = int(have.indexOf(k));
            if (at < 0) {
                kinds = false;
                break;
            }
            have.remove(at);
        }
        o.pass = kinds && o.coverage >= 0.95;
        o.detail = QStringLiteral("kinds %1%2").arg(kindsText(inferred), kinds ? QString() : QStringLiteral(" (missing)"));
        return o;
    }

    // Трудная граница.
    if (!f.expectSplit) {
        // Не разбито: за Level сразу Message, заметка NoBoundary.
        const int lvl = int(inferred.columns().indexOf(QStringLiteral("Level")));
        const int msg = inferred.tailColumn();
        int good = 0;
        for (int i = 0; i < f.lines.size(); ++i) {
            if (FieldExtractor::accepted(inferred.match(f.lines[i], &got)) && msg >= 0
                && got.value(msg, f.lines[i]).startsWith(f.hardValues[i] + QLatin1Char(' ')))
                ++good;
        }
        bool noted = false;
        for (const Note& n : v.notes)
            noted = noted || (n.kind == Note::Kind::NoBoundary && n.after == QLatin1String("Level"));
        bool split = false;
        for (const SchemaInference::Variant& other : r.variants)
            split = split || other.hardFields > 0;
        o.pass = lvl >= 0 && good >= f.lines.size() * 0.95 && noted && !split;
        o.detail = QStringLiteral("message keeps name %1/%2, note %3, hard fields %4").arg(good).arg(f.lines.size())
                       .arg(noted ? QStringLiteral("yes") : QStringLiteral("no"), split ? QStringLiteral("yes") : QStringLiteral("no"));
        return o;
    }
    // Поле нужного вида, значения — названия.
    int col = -1;
    for (const Column& c : columnsOf(inferred)) {
        if (c.kind == f.hardKind && (f.hardCount == 0 || c.count == f.hardCount)) {
            col = c.index;
            break;
        }
    }
    int good = 0;
    if (col >= 0) {
        for (int i = 0; i < f.lines.size(); ++i) {
            if (FieldExtractor::accepted(inferred.match(f.lines[i], &got)) && got.value(col, f.lines[i]) == f.hardValues[i])
                ++good;
        }
    }
    bool ofOk = true;
    if (f.hardKind == Kind::Of && col >= 0) {
        QStringList vs = columnsOf(inferred)[col].values;
        QStringList want = f.hardOf;
        vs.sort();
        want.sort();
        ofOk = vs == want;
    }
    // Осторожный вариант: до трудной границы, дальше — Message.
    bool cautious = false;
    for (const SchemaInference::Variant& other : r.variants) {
        if (other.kind == SchemaInference::Variant::Kind::Cautious && other.hardFields == 0) {
            const LineTemplate ct(other.templateText);
            cautious = ct.isValid() && ct.tailColumn() >= 0 && ct.columns().contains(QStringLiteral("Timestamp"))
                && ct.columns().size() < inferred.columns().size();
        }
    }
    check(cautious, f.name + QStringLiteral(": cautious variant up to the hard boundary"));
    o.pass = col >= 0 && ofOk && good >= f.lines.size() * 0.95 && v.hardFields > 0
        && v.kind == SchemaInference::Variant::Kind::Full;
    o.detail = QStringLiteral("field %1 %2/%3").arg(col >= 0 ? inferred.columns().at(col) : QStringLiteral("none"))
                   .arg(good).arg(f.lines.size());
    return o;
}

void testCorpus()
{
    const QVector<Format> fs = corpus();
    check(fs.size() == 30, QStringLiteral("30 formats in the corpus"));
    int passed = 0, hardPassed = 0, hardTotal = 0;
    std::printf("  %-24s %-4s %-6s %s\n", "format", "ok", "cover", "template / detail");
    for (const Format& f : fs) {
        const Outcome o = judge(f);
        passed += o.pass ? 1 : 0;
        if (f.group == Group::Hard) {
            ++hardTotal;
            hardPassed += o.pass ? 1 : 0;
        }
        std::printf("  %-24s %-4s %5.3f  %s\n      %s\n", qPrintable(f.name), o.pass ? "yes" : "NO", o.coverage,
                    qPrintable(o.templateText), qPrintable(o.detail));
        check(o.pass != kKnownFailures.contains(f.name),
              QStringLiteral("%1: %2 (known failures: %3)").arg(f.name, o.pass ? QStringLiteral("passes") : QStringLiteral("fails"),
                                                                kKnownFailures.contains(f.name) ? QStringLiteral("listed") : QStringLiteral("not listed")));
    }
    std::printf("  passed %d of %d; hard boundaries %d of %d\n", passed, int(fs.size()), hardPassed, hardTotal);
    check(passed >= 26, QStringLiteral("at least 26 of 30 formats pass"));
    check(hardPassed == hardTotal, QStringLiteral("all hard boundaries pass"));
}

// ---------------------------------------------------------------------------
// Отказы, два вида строк.
// ---------------------------------------------------------------------------

void testFailures()
{
    using SchemaInference::Failure;
    {
        const auto r = SchemaInference::infer(QStringList{});
        check(!r.ok() && r.failure == Failure::NoLines, QStringLiteral("empty input — NoLines"));
        const auto r2 = SchemaInference::infer(QStringList{ QString(), QStringLiteral("   ") });
        check(!r2.ok() && r2.failure == Failure::NoLines, QStringLiteral("blank lines — NoLines"));
    }
    {
        QStringList json;
        Gen g(401);
        for (int i = 0; i < 100; ++i) {
            g.tick();
            json.append(QStringLiteral("{\"time\":\"2026-11-18T%1Z\",\"level\":\"info\",\"msg\":\"%2\"}").arg(g.clock(), g.message()));
        }
        const auto r = SchemaInference::infer(json);
        check(!r.ok() && r.failure == Failure::KeyedLines, QStringLiteral("JSON Lines — KeyedLines"));
        QStringList logfmt;
        for (int i = 0; i < 100; ++i)
            logfmt.append(QStringLiteral("time=2026-11-18T%1Z level=info msg=\"%2\"").arg(g.clock(), g.message()));
        const auto r2 = SchemaInference::infer(logfmt);
        check(!r2.ok() && r2.failure == Failure::KeyedLines, QStringLiteral("logfmt — KeyedLines"));
    }
    {
        // Проза: слова из словаря в случайном порядке — структуры нет.
        const QStringList vocab = QStringLiteral(
            "the a system user request failed started cache order payment node disk file network timeout "
            "retry queue worker thread memory process service config update delete create read write lock "
            "token session client server port host value key index table record batch job task event "
            "metric alert error warning notice debug trace info data stream buffer socket packet frame").split(QLatin1Char(' '));
        QStringList prose;
        Gen g(402);
        for (int i = 0; i < 400; ++i) {
            QStringList w;
            const int len = g.num(3, 12);
            for (int k = 0; k < len; ++k)
                w.append(g.pickS(vocab));
            w[0][0] = w[0][0].toUpper();
            prose.append(w.join(QLatin1Char(' ')));
        }
        const auto r = SchemaInference::infer(prose);
        bool structure = false;
        for (const auto& v : r.variants)
            structure = structure || v.fit.specificity() >= 1.0;
        check(!structure, QStringLiteral("prose — no structure (%1)").arg(r.ok() ? r.variants.first().templateText : r.failureText));
    }
}

void testCancelAndBudget()
{
    using SchemaInference::Failure;
    const QStringList lines = generate(901, 300, [](Gen& g) {
        return QStringLiteral("%1 %2.%3 [main] %4 %5 - %6").arg(g.isoDate(), g.clock(), g.msPart(), pad(g.level(), 5),
                                                              g.javaLogger(), g.message());
    });
    {
        std::atomic_bool cancel{true};
        SchemaInference::Options o;
        o.cancel = &cancel;
        const auto r = SchemaInference::infer(lines, o);
        check(!r.ok() && r.failure == Failure::Cancelled, QStringLiteral("cancel before start — Cancelled"));
    }
    {
        // Отмена посреди оценки: часы бюджета поднимают флаг на первой проверке.
        std::atomic_bool cancel{false};
        SchemaInference::Options o;
        o.cancel = &cancel;
        o.budget.clock = [&cancel]() { cancel.store(true); return qint64(0); };
        const auto r = SchemaInference::infer(lines, o);
        check(!r.ok() && r.failure == Failure::Cancelled, QStringLiteral("cancel during the fit — Cancelled"));
    }
    {
        // Бюджет исчерпан у каждого варианта — TimedOut, а не «нет структуры».
        qint64 now = 0;
        SchemaInference::Options o;
        o.budget.maxMs = 10;
        o.budget.clock = [&now]() { now += 1000; return now; };
        const auto r = SchemaInference::infer(lines, o);
        check(!r.ok() && r.failure == Failure::TimedOut, QStringLiteral("budget exhausted — TimedOut (%1)").arg(int(r.failure)));
    }
}

void testFarBracket()
{
    // Закрывающая скобка дальше четырёх слов — всё равно якорь.
    const QStringList threads = { QStringLiteral("main"), QStringLiteral("a b c d e f"), QStringLiteral("pool worker one two three four five"),
                                  QStringLiteral("x y z w v u t s") };
    QStringList lines;
    QStringList want;
    Gen g(902);
    for (int i = 0; i < 300; ++i) {
        g.tick();
        const QString t = g.pickS(threads);
        lines.append(QStringLiteral("%1 %2 [%3] %4 %5").arg(g.isoDate(), g.clock(), t, g.level(), g.message()));
        want.append(t);
    }
    const auto r = SchemaInference::infer(lines);
    check(r.ok(), QStringLiteral("far bracket: a variant"));
    if (!r.ok())
        return;
    const LineTemplate t(r.variants.first().templateText);
    const int thread = int(t.columns().indexOf(QStringLiteral("Thread")));
    const int level = int(t.columns().indexOf(QStringLiteral("Level")));
    int good = 0;
    LogEntryFields f;
    for (int i = 0; i < lines.size(); ++i) {
        if (FieldExtractor::accepted(t.match(lines[i], &f)) && thread >= 0 && level >= 0 && f.value(thread, lines[i]) == want[i])
            ++good;
    }
    check(good == lines.size(), QStringLiteral("far bracket: Thread and Level (%1, %2/%3)").arg(t.text()).arg(good).arg(lines.size()));
}

void testTwoKinds()
{
    // 70 % — Logback, 30 % — Python logging.
    QStringList lines;
    Gen g(501);
    for (int i = 0; i < 400; ++i) {
        g.tick();
        if (g.chance(0.7))
            lines.append(QStringLiteral("%1 %2.%3 [main] %4 %5 - %6").arg(g.isoDate(), g.clock(), g.msPart(), pad(g.level(), 5),
                                                                        g.javaLogger(), g.message()));
        else
            lines.append(QStringLiteral("%1 %2,%3 - %4 - %5 - %6").arg(g.isoDate(), g.clock(), g.msPart(), QStringLiteral("app.db"),
                                                                     g.pickS({ "INFO", "WARNING", "ERROR" }), g.message()));
    }
    const auto r = SchemaInference::infer(lines);
    check(r.ok(), QStringLiteral("two kinds: a variant"));
    bool noted = false;
    for (const auto& v : r.variants) {
        for (const Note& n : v.notes) {
            if (n.kind == Note::Kind::TwoKinds) {
                noted = true;
                check(LineTemplate(n.otherTemplate).isValid(), QStringLiteral("two kinds: other template compiles"));
                check(n.otherShare > 0.2 && n.otherShare < 0.4,
                      QStringLiteral("two kinds: share of the other kind %1").arg(n.otherShare));
            }
        }
    }
    check(noted, QStringLiteral("two kinds: note TwoKinds (%1)").arg(r.ok() ? r.variants.first().templateText : QString()));
}

// ---------------------------------------------------------------------------
// Фаззинг: результат всегда компилируется.
// ---------------------------------------------------------------------------

void testFuzz()
{
    QRandomGenerator rng(601);
    const QString alphabet = QStringLiteral("abcXYZ019 \t[](){}<>:;,.-_/\\|\"'=*#@!?%{}йж");
    int variants = 0;
    for (int round = 0; round < 300; ++round) {
        QStringList lines;
        const int n = 1 + int(rng.bounded(80u));
        for (int i = 0; i < n; ++i) {
            QString s;
            const int len = int(rng.bounded(60u));
            for (int k = 0; k < len; ++k)
                s += alphabet[int(rng.bounded(quint32(alphabet.size())))];
            lines.append(s);
        }
        const auto r = SchemaInference::infer(lines);
        for (const auto& v : r.variants) {
            ++variants;
            const LineTemplate t(v.templateText);
            check(t.isValid(), QStringLiteral("fuzz random: compiles: %1 — %2").arg(v.templateText, t.error().message));
        }
    }
    // Строки из случайной последовательности токенов (структура есть).
    const QStringList pieces = { QStringLiteral("{ts}"), QStringLiteral("[{lvl}]"), QStringLiteral("{lvl}"), QStringLiteral("{n}"),
                                 QStringLiteral("[{w}]"), QStringLiteral("{w}"), QStringLiteral("-"), QStringLiteral(":"),
                                 QStringLiteral("|"), QStringLiteral("\"{w} {w}\""), QStringLiteral("{ip}"), QStringLiteral("<{n}>"),
                                 QStringLiteral("{w}:{n}"), QStringLiteral("({w})") };
    for (int round = 0; round < 300; ++round) {
        QStringList shape;
        const int parts = 1 + int(rng.bounded(7u));
        for (int k = 0; k < parts; ++k)
            shape.append(pieces[int(rng.bounded(quint32(pieces.size())))]);
        const QString sep = rng.bounded(4u) == 0 ? QStringLiteral("  ") : QStringLiteral(" ");
        Gen g(700 + round);
        QStringList lines;
        for (int i = 0; i < 120; ++i) {
            g.tick();
            QString line;
            for (const QString& p : shape) {
                QString t = p;
                t.replace(QStringLiteral("{ts}"), QStringLiteral("%1 %2").arg(g.isoDate(), g.clock()));
                while (t.contains(QStringLiteral("{lvl}")))
                    t.replace(t.indexOf(QStringLiteral("{lvl}")), 5, g.level());
                while (t.contains(QStringLiteral("{n}")))
                    t.replace(t.indexOf(QStringLiteral("{n}")), 3, QString::number(g.num(0, 99999)));
                while (t.contains(QStringLiteral("{w}")))
                    t.replace(t.indexOf(QStringLiteral("{w}")), 3, g.word());
                t.replace(QStringLiteral("{ip}"), g.ip());
                line += t + sep;
            }
            line += g.message();
            lines.append(line);
        }
        const auto r = SchemaInference::infer(lines);
        for (const auto& v : r.variants) {
            ++variants;
            const LineTemplate t(v.templateText);
            check(t.isValid(), QStringLiteral("fuzz shaped: compiles: %1 — %2").arg(v.templateText, t.error().message));
        }
        if (shape.join(QString()).contains(QLatin1Char('{')))
            check(r.ok(), QStringLiteral("fuzz shaped: a variant for %1").arg(shape.join(sep)));
    }
    std::printf("  %d variants checked\n", variants);
}

// ---------------------------------------------------------------------------
// Линейность по счётчику.
// ---------------------------------------------------------------------------

void testLinear()
{
    const auto lines = [](int n) {
        return generate(801, n, [](Gen& g) {
            return QStringLiteral("%1 %2.%3 [%4] %5 %6 - %7").arg(g.isoDate(), g.clock(), g.msPart(),
                g.pickS({ "main", "worker-1", "worker-2" }), pad(g.level(), 5), g.javaLogger(), g.message());
        });
    };
    const auto small = SchemaInference::infer(lines(500));
    const auto big = SchemaInference::infer(lines(2000));
    std::printf("  steps: 500 lines — %lld, 2000 lines — %lld (x%.2f)\n", (long long)small.steps, (long long)big.steps,
                double(big.steps) / std::max<qint64>(1, small.steps));
    check(small.steps > 0 && big.steps <= small.steps * 5, QStringLiteral("steps grow linearly with lines"));
    // Длинные строки: окно, а не вся строка.
    const auto longLines = [](int len) {
        QStringList out;
        Gen g(802);
        for (int i = 0; i < 300; ++i) {
            g.tick();
            QString tail;
            while (tail.size() < len)
                tail += g.message() + QLatin1Char(' ');
            out.append(QStringLiteral("%1 %2 %3 %4").arg(g.isoDate(), g.clock(), g.level(), tail));
        }
        return out;
    };
    const auto shortL = SchemaInference::infer(longLines(200));
    const auto longL = SchemaInference::infer(longLines(20000));
    std::printf("  steps: 200-char lines — %lld, 20000-char lines — %lld\n", (long long)shortL.steps, (long long)longL.steps);
    check(longL.steps <= shortL.steps * 3, QStringLiteral("steps do not grow with line length (except the fit)"));
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    std::printf("1. корпус из 30 форматов\n");
    testCorpus();
    std::printf("2. отказы\n");
    testFailures();
    std::printf("3. два вида строк, отмена, бюджет, скобка вдали\n");
    testTwoKinds();
    testCancelAndBudget();
    testFarBracket();
    std::printf("4. фаззинг — всегда компилируется\n");
    testFuzz();
    std::printf("5. линейность\n");
    testLinear();
    std::printf("%d проверок, %d провалов\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
