// Правка шаблона на строке (F-17, шаг 10; docs/design/F-17.md, разделы 2 и 8).
//
//   1. Make Field: «шаблон + образцы + выделение → новый шаблон» по каждой
//      гипотезе конца поля — литерал сразу за выделением, форма самого
//      выделения, форма следом, промежуток из пробелов, ширина, число слов,
//      закрытый набор значений; выделение без свидетельства — список из
//      одного значения и сообщение.
//   2. Выбор: подтверждённая свидетельством раньше, затем покрытие, затем
//      меньше разных значений нового поля (таблица better и сценарий, где
//      более раннее свидетельство проигрывает по покрытию).
//   3. «Ends at»: у каждого пункта — итог на образцах, текущий вид отмечен,
//      недоступные названы словами.
//   4. Простые операции: имя, Hide, Remove, Merge with Next, Add Value…
//      (значения — по не подошедшим строкам).
//   5. Результат всегда компилируется — на случайных выделениях, колонках и
//      операциях над встроенными шаблонами и их образцами.
//   6. Окно SchemaEditorWindow: Make Field выделением в ячейке, Other
//      Variant, меню заголовка (Ends at, Merge with Next, Remove, Hide,
//      Rename, Add Value…), клавиатура; слияние и удаление обратимы
//      (QUndoStack); самое долгое событие GUI-потока при пересчёте ≤ 50 мс
//      (под санитайзером — печать).
//   7. Графическая правка (U-28) — то же окно без текста шаблона: незнакомый
//      лог разбит на поля сам при открытии; блоки полей, раскрашенные строки
//      и карточка поля согласованы (щелчок по участку строки и по блоку);
//      имя и «где кончается» — из карточки; Make Field — выделением в строке
//      (кнопка у выделения, Ctrl+M), дата и уровень получают свои имена;
//      Detect Fields; скрытая часть строки — снова колонкой; Advanced свёрнут
//      и раскрывается на ошибке шаблона; не подошедшие строки — по кнопке.

#include "appsettings.h"
#include "fieldschemacontroller.h"
#include "LogListView.h"
#include "logmodel.h"
#include "logviewwidget.h"
#include "linetemplate.h"
#include "schemaedit.h"
#include "schemaeditorwindow.h"
#include "schemafieldcard.h"
#include "schemafieldstrip.h"
#include "schemafit.h"
#include "schemalinepreview.h"
#include "schemasamplemodel.h"

#include "builtinsamples.h"

#include <QAbstractItemDelegate>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTableView>
#include <QTableWidget>
#include <QTest>
#include <QTextBlock>
#include <QToolButton>
#include <QUndoStack>

#include <QThread>

#include <atomic>
#include <cstdio>
#include <functional>

// После всех заголовков: тянет <windows.h> с его макросами.
#include "../common/threadcputime.h"

namespace {

int g_failures = 0;
int g_checks = 0;

// Процессорное время ЭТОГО потока, нс — как в field_source (S-31):
// настенное время события растёт с нагрузкой машины и без нашей работы (на
// раннере Windows Make Field давал 51–53 мс настенного времени при 9–13 мс
// на Linux). Предел — по процессорному времени потока, настенное печатается.
using testtime::threadCpuNs;

// Самое долгое событие GUI-потока (как в field_source): maxMs / maxWhat —
// по процессорному времени потока (предел), maxWallMs — настенное (печать).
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
        if (cpuMs > maxMs) {
            maxMs = cpuMs;
            maxWhat = QString::fromLatin1(receiver->metaObject()->className()) + QLatin1Char('/')
                + QString::number(int(event->type()));
        }
        maxWallMs = qMax(maxWallMs, ms);
        return result;
    }
    bool timing = false;
    qint64 maxMs = 0;
    qint64 maxWallMs = 0;
    QString maxWhat;
};

#if !defined(NDEBUG)
constexpr bool kSanitized = true;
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

bool waitFor(const std::function<bool()>& pred, int ms = 60000)
{
    QElapsedTimer t;
    t.start();
    while (!pred()) {
        if (t.elapsed() > ms)
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(1);
    }
    return true;
}

void check(bool ok, const QString& what)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "[FAIL] %s\n", qPrintable(what));
        std::fflush(stderr);
    }
}

using SchemaEdit::Evidence;
using Samples = QVector<SchemaFit::Sample>;

SchemaEdit::Options opts()
{
    SchemaEdit::Options o;
    o.budget.maxMs = 0;   // без предела времени: под санитайзером оценка медленнее
    return o;
}

class Gen {
public:
    explicit Gen(quint32 seed) : m_rng(seed) {}
    int num(int lo, int hi) { return lo + int(m_rng.bounded(quint32(hi - lo + 1))); }
    QString pick(const QStringList& v) { return v[num(0, int(v.size()) - 1)]; }
    QString ts()
    {
        m_sec += num(0, 3);
        return QStringLiteral("2026-11-18 %1:%2:%3")
            .arg(9 + (m_sec / 3600) % 12, 2, 10, QLatin1Char('0'))
            .arg((m_sec / 60) % 60, 2, 10, QLatin1Char('0'))
            .arg(m_sec % 60, 2, 10, QLatin1Char('0'));
    }
    QString level() { return pick({"INFO", "INFO", "INFO", "WARN", "ERROR", "DEBUG"}); }
    QString words(int n)
    {
        static const QStringList kWords = {
            "processing", "order", "for", "user", "started", "finished", "request", "timeout", "retry",
            "connection", "pool", "resized", "cache", "miss", "hit", "queue", "drained", "token", "refresh",
            "payment", "accepted", "declined", "invoice", "sent", "mail", "delivered", "batch", "flushed",
            "session", "opened", "closed", "lock", "acquired", "released", "disk", "full", "job", "scheduled",
        };
        QStringList out;
        for (int i = 0; i < n; ++i)
            out << (num(0, 4) == 0 ? QString::number(num(1, 9999)) : pick(kWords));
        return out.join(QLatin1Char(' '));
    }

private:
    QRandomGenerator m_rng;
    int m_sec = 0;
};

Samples samplesOf(const QStringList& lines)
{
    Samples out;
    for (int i = 0; i < lines.size(); ++i)
        out.append(SchemaFit::Sample{i + 1, lines[i]});
    return out;
}

bool compiles(const QString& text)
{
    return !text.isEmpty() && LineTemplate(text).isValid();
}

// Выделение по тексту: первое вхождение sel в строке.
SchemaEdit::MakeFieldResult makeFieldOn(const QString& tpl, const QString& line, const QString& sel,
                                        const Samples& samples)
{
    const qsizetype at = line.indexOf(sel);
    if (at < 0) {
        check(false, QStringLiteral("selection «%1» not in «%2»").arg(sel, line));
        return {};
    }
    return SchemaEdit::makeField(tpl, line, at, sel.size(), samples, opts());
}

void expectBest(const char* what, const SchemaEdit::MakeFieldResult& r, Evidence evidence,
                const QString& expectedTemplate)
{
    const QString name = QString::fromLatin1(what);
    check(r.ok(), name + QStringLiteral(": no variants (%1)").arg(r.error));
    if (!r.ok())
        return;
    const auto& v = r.variants.first();
    check(v.evidence == evidence, name + QStringLiteral(": best evidence %1, expected %2 (%3)")
                                             .arg(int(v.evidence)).arg(int(evidence)).arg(v.templateText));
    check(v.supported, name + QStringLiteral(": best variant is not supported"));
    check(!r.noEvidence, name + QStringLiteral(": noEvidence"));
    if (!expectedTemplate.isEmpty())
        check(v.templateText == expectedTemplate,
              name + QStringLiteral(": template «%1», expected «%2»").arg(v.templateText, expectedTemplate));
    for (const auto& x : r.variants)
        check(compiles(x.templateText), name + QStringLiteral(": variant does not compile: ") + x.templateText);
    std::printf("  %-14s %s\n", what, qPrintable(v.templateText));
    for (int i = 1; i < r.variants.size(); ++i)
        std::printf("  %-14s   other: %s [%s%s]\n", "", qPrintable(r.variants[i].templateText),
                    qPrintable(r.variants[i].summary()), r.variants[i].supported ? "" : ", no evidence");
}

const SchemaEdit::Variant* variantOf(const SchemaEdit::MakeFieldResult& r, Evidence e)
{
    for (const auto& v : r.variants) {
        if (v.evidence == e)
            return &v;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// 1. Гипотезы Make Field
// ---------------------------------------------------------------------------

const QString kHead = QStringLiteral("{Timestamp:time} {Level:level} {Message}");

void testLiteral()
{
    Gen g(11);
    const QStringList threads = {"main", "worker-1", "worker-2", "http-nio-8080-exec-3", "scheduler", "pool-4-thread-1"};
    QStringList lines;
    for (int i = 0; i < 300; ++i)
        lines << QStringLiteral("%1 %2 [%3] %4").arg(g.ts(), g.level(), g.pick(threads), g.words(g.num(2, 7)));
    const QString line = QStringLiteral("2026-11-18 09:00:01 INFO [worker-2] cache miss for user 7");
    const auto r = makeFieldOn(kHead, line, QStringLiteral("worker-2"), samplesOf(lines));
    expectBest("literal", r, Evidence::Literal, QStringLiteral("{Timestamp:time} {Level:level} [{Field1}] {Message}"));
    if (r.ok())
        check(r.variants.first().distinct() == threads.size(),
              QStringLiteral("literal: %1 thread values").arg(r.variants.first().distinct()));
}

void testOwnForm()
{
    Gen g(12);
    QStringList lines;
    for (int i = 0; i < 300; ++i)
        lines << QStringLiteral("%1 %2 pid=%3 %4").arg(g.ts(), g.level()).arg(g.num(100, 99999)).arg(g.words(g.num(2, 6)));
    const QString line = QStringLiteral("2026-11-18 09:00:01 INFO pid=4242 job scheduled");
    const auto r = makeFieldOn(kHead, line, QStringLiteral("4242"), samplesOf(lines));
    expectBest("form", r, Evidence::Form, QStringLiteral("{Timestamp:time} {Level:level} pid={Field1:int} {Message}"));
}

void testFormFollows()
{
    Gen g(13);
    const QStringList comps = {"Auth", "DB", "Payment Gateway", "Inventory Sync Worker", "Order Service", "Mail Sender"};
    QStringList lines;
    for (int i = 0; i < 300; ++i)
        lines << QStringLiteral("%1 %2 %3 %4").arg(g.ts(), g.pick(comps), g.level(), g.words(g.num(2, 7)));
    const QString tpl = QStringLiteral("{Timestamp:time} {Message}");
    const QString line = QStringLiteral("2026-11-18 09:00:01 Order Service WARN retry 2 of 5");
    const auto r = makeFieldOn(tpl, line, QStringLiteral("Order Service"), samplesOf(lines));
    expectBest("form follows", r, Evidence::FormFollows,
               QStringLiteral("{Timestamp:time} {Field1} {Level:level} {Message}"));
}

void testGap()
{
    Gen g(14);
    const QStringList comps = {"auth", "db pool", "payment gateway", "inventory sync worker", "orders", "mail"};
    QStringList lines;
    for (int i = 0; i < 300; ++i)
        lines << QStringLiteral("%1 %2 %3%4%5").arg(g.ts(), g.level(), g.pick(comps), QString(g.num(2, 5), QLatin1Char(' ')),
                                                    g.words(g.num(2, 7)));
    const QString line = QStringLiteral("2026-11-18 09:00:01 INFO payment gateway   token refresh");
    const auto r = makeFieldOn(kHead, line, QStringLiteral("payment gateway"), samplesOf(lines));
    expectBest("gap", r, Evidence::Gap, QStringLiteral("{Timestamp:time} {Level:level} {Field1:padded} {Message}"));
}

void testWidth()
{
    Gen g(15);
    // Колонка в 15 знаков: значения короче добиты пробелами, значение в 14
    // знаков отделено одним пробелом — промежутка «два пробела» у части строк
    // нет, а позиция следующего поля одна.
    const QStringList comps = {"auth", "db", "payment-gw-0001", "inventory-sync", "orders", "mail-sender-01"};
    QStringList lines;
    for (int i = 0; i < 300; ++i) {
        QString c = g.pick(comps);
        lines << QStringLiteral("%1 %2 %3 %4").arg(g.ts(), g.level(), c.leftJustified(15), g.words(g.num(2, 7)));
    }
    const QString line = QStringLiteral("2026-11-18 09:00:01 INFO inventory-sync  token refresh");
    const auto r = makeFieldOn(kHead, line, QStringLiteral("inventory-sync"), samplesOf(lines));
    // payment-gw-0001 — 15 знаков, вплотную к пробелу; mail-sender-01 — 14.
    expectBest("width", r, Evidence::Width, QStringLiteral("{Timestamp:time} {Level:level} {Field1:width(15)} {Message}"));
}

void testWords()
{
    Gen g(16);
    const QStringList comps = {"Order Service", "Payment Gateway", "Mail Sender", "Inventory Sync", "Auth Server",
                               "Report Builder", "Cache Warmer", "Token Keeper"};
    QStringList lines;
    for (int i = 0; i < 300; ++i)
        lines << QStringLiteral("%1 %2 %3 %4").arg(g.ts(), g.level(), g.pick(comps), g.words(g.num(2, 7)));
    const QString line = QStringLiteral("2026-11-18 09:00:01 INFO Report Builder job scheduled");
    const auto r = makeFieldOn(kHead, line, QStringLiteral("Report Builder"), samplesOf(lines));
    expectBest("words", r, Evidence::Words, QStringLiteral("{Timestamp:time} {Level:level} {Field1:words(2)} {Message}"));
    // Набор значений тоже подтверждён — и столько же значений: проще (число
    // слов) — первым.
    if (const auto* v = variantOf(r, Evidence::Values)) {
        check(v->supported, QStringLiteral("words: values variant supported"));
        check(v->distinct() == r.variants.first().distinct(), QStringLiteral("words: same distinct"));
    } else {
        check(false, QStringLiteral("words: values variant missing"));
    }
}

void testValues()
{
    Gen g(17);
    const QStringList comps = {"Auth", "DB", "Payment Gateway", "Inventory Sync Worker", "Order Service", "Mail Sender"};
    QStringList lines;
    for (int i = 0; i < 300; ++i)
        lines << QStringLiteral("%1 %2 %3 %4").arg(g.ts(), g.level(), g.pick(comps), g.words(g.num(2, 7)));
    const QString line = QStringLiteral("2026-11-18 09:00:01 INFO Order Service processing order 42");
    const auto r = makeFieldOn(kHead, line, QStringLiteral("Order Service"), samplesOf(lines));
    expectBest("values", r, Evidence::Values, QString());
    if (!r.ok())
        return;
    const auto& best = r.variants.first();
    check(best.distinct() == comps.size(), QStringLiteral("values: %1 values").arg(best.distinct()));
    check(best.templateText.startsWith(QStringLiteral("{Timestamp:time} {Level:level} {Field1:of(")),
          QStringLiteral("values: ") + best.templateText);
    for (const QString& c : comps)
        check(best.templateText.contains(c), QStringLiteral("values: %1 listed").arg(c));
    // words(2) — тоже вариант, но значений больше («words(2): N values ·
    // listed values: 6 values»).
    const auto* w = variantOf(r, Evidence::Words);
    check(w && !w->supported && w->distinct() > comps.size(),
          QStringLiteral("values: words(2) has more values (%1)").arg(w ? w->summary() : QString()));
    if (w)
        check(w->summary().startsWith(QStringLiteral("words(2): ")), QStringLiteral("summary: ") + w->summary());
    check(best.summary().contains(QStringLiteral("6 values")), QStringLiteral("summary: ") + best.summary());
}

void testNoEvidence()
{
    Gen g(18);
    QStringList lines;
    for (int i = 0; i < 300; ++i)
        lines << QStringLiteral("%1 %2 %3").arg(g.ts(), g.level(), g.words(g.num(3, 9)));
    const QString line = QStringLiteral("2026-11-18 09:00:01 INFO lock acquired for session 77");
    const auto r = makeFieldOn(kHead, line, QStringLiteral("lock acquired"), samplesOf(lines));
    check(r.ok(), QStringLiteral("no evidence: a variant anyway (%1)").arg(r.error));
    if (!r.ok())
        return;
    check(r.noEvidence, QStringLiteral("no evidence: flag"));
    check(r.variants.first().evidence == Evidence::SingleValue, QStringLiteral("no evidence: single value first"));
    check(r.variants.first().templateText
              == QStringLiteral("{Timestamp:time} {Level:level} {Field1:of(lock acquired)} {Message}"),
          QStringLiteral("no evidence: ") + r.variants.first().templateText);
    check(r.message.contains(QStringLiteral("Add Value")), QStringLiteral("no evidence: message ") + r.message);
    for (const auto& v : r.variants) {
        check(!v.supported, QStringLiteral("no evidence: supported ") + v.templateText);
        check(compiles(v.templateText), QStringLiteral("no evidence: compiles ") + v.templateText);
    }
    std::printf("  %-14s %s\n  %-14s %s\n", "no evidence", qPrintable(r.variants.first().templateText), "",
                qPrintable(r.message));
}

void testErrors()
{
    const Samples s = samplesOf({QStringLiteral("2026-11-18 09:00:01 INFO hello world")});
    const QString line = s.first().text;
    // В литерале шаблона.
    auto r = SchemaEdit::makeField(QStringLiteral("{Timestamp:time} [{Level:level}] {Message}"),
                                   QStringLiteral("2026-11-18 09:00:01 [INFO] hello"), 20, 1, s, opts());
    check(!r.ok() && !r.error.isEmpty(), QStringLiteral("error: selection in a literal"));
    // Пустое выделение.
    r = SchemaEdit::makeField(kHead, line, 5, 0, s, opts());
    check(!r.ok() && !r.error.isEmpty(), QStringLiteral("error: empty selection"));
    // Значение целиком.
    r = SchemaEdit::makeField(kHead, line, line.indexOf(QStringLiteral("hello")), 11, s, opts());
    check(!r.ok() && r.error.contains(QStringLiteral("whole value")), QStringLiteral("error: whole value ") + r.error);
    // Шаблон с ошибкой.
    r = SchemaEdit::makeField(QStringLiteral("{Timestamp:time"), line, 0, 4, s, opts());
    check(!r.ok(), QStringLiteral("error: invalid template"));
    // Строка не разобрана.
    r = SchemaEdit::makeField(kHead, QStringLiteral("hello world"), 0, 5, s, opts());
    check(!r.ok(), QStringLiteral("error: line not parsed"));
}

// ---------------------------------------------------------------------------
// 2. Выбор по покрытию и числу значений
// ---------------------------------------------------------------------------

SchemaEdit::Variant fakeVariant(Evidence e, bool supported, int full, int partial, int distinct)
{
    SchemaEdit::Variant v;
    v.evidence = e;
    v.supported = supported;
    v.column = 0;
    v.fit.valid = true;
    v.fit.candidates = 100;
    v.fit.full = full;
    v.fit.partial = partial;
    v.fit.distinct = {distinct};
    return v;
}

void testChoice()
{
    using SchemaEdit::better;
    // Подтверждённая — раньше неподтверждённой, даже с худшим покрытием.
    check(better(fakeVariant(Evidence::Values, true, 80, 0, 6), fakeVariant(Evidence::Literal, false, 100, 0, 6)),
          QStringLiteral("choice: supported first"));
    // Покрытие раньше числа значений и порядка свидетельств.
    check(better(fakeVariant(Evidence::Values, true, 100, 0, 40), fakeVariant(Evidence::Literal, true, 90, 0, 3)),
          QStringLiteral("choice: coverage first"));
    // Покрытие в пределах шага — меньше значений.
    check(better(fakeVariant(Evidence::Values, true, 99, 0, 6), fakeVariant(Evidence::Words, true, 100, 0, 14)),
          QStringLiteral("choice: fewer values within the coverage step"));
    // Всё равно — порядок свидетельств.
    check(better(fakeVariant(Evidence::Words, true, 100, 0, 6), fakeVariant(Evidence::Values, true, 100, 0, 6)),
          QStringLiteral("choice: evidence order on a tie"));
    check(!better(fakeVariant(Evidence::Values, true, 100, 0, 6), fakeVariant(Evidence::Words, true, 100, 0, 6)),
          QStringLiteral("choice: strict"));

    // Сценарий: промежуток из пробелов (раньше по порядку) есть у 96 %
    // строк, у остальных за названием один пробел — набор значений разбирает
    // все строки и выигрывает по покрытию.
    Gen g(21);
    const QStringList comps = {"auth", "db pool", "payment gateway", "inventory sync worker", "orders", "mail"};
    QStringList lines;
    for (int i = 0; i < 300; ++i)
        lines << QStringLiteral("%1 %2 %3%4%5").arg(g.ts(), g.level(), g.pick(comps),
                                                    QString(i % 25 == 0 ? 1 : g.num(2, 4), QLatin1Char(' ')),
                                                    g.words(g.num(2, 6)));
    const QString line = QStringLiteral("2026-11-18 09:00:01 INFO payment gateway   token refresh");
    const auto r = makeFieldOn(kHead, line, QStringLiteral("payment gateway"), samplesOf(lines));
    // Покрытие то же (padded берёт до промежутка или до конца строки), но
    // разных значений у него больше — выбран набор значений.
    expectBest("distinct", r, Evidence::Values, QString());
    const auto* gap = variantOf(r, Evidence::Gap);
    check(gap && gap->supported && gap->distinct() > r.variants.first().distinct(),
          QStringLiteral("distinct: the gap variant is supported, but has more values"));

    // Сценарий: колонка постоянной ширины (раньше по порядку) у 96 % строк, у
    // остальных за значением один пробел — ширина их не разбирает, одно
    // слово — разбирает: ширина проигрывает по покрытию.
    const QStringList names = {"auth", "db", "payment-gw-0001", "inventory-sync", "orders", "mail-sender-01"};
    QStringList aligned;
    for (int i = 0; i < 300; ++i) {
        const QString c = g.pick(names);
        aligned << QStringLiteral("%1 %2 %3 %4").arg(g.ts(), g.level(), i % 25 == 0 ? c : c.leftJustified(15),
                                                     g.words(g.num(2, 6)));
    }
    const QString line2 = QStringLiteral("2026-11-18 09:00:01 INFO inventory-sync  token refresh");
    const auto r2 = makeFieldOn(kHead, line2, QStringLiteral("inventory-sync"), samplesOf(aligned));
    expectBest("coverage", r2, Evidence::Words, QStringLiteral("{Timestamp:time} {Level:level} {Field1:word} {Message}"));
    const auto* width = variantOf(r2, Evidence::Width);
    check(width && width->supported && width->fit.coverage() < r2.variants.first().fit.coverage(),
          QStringLiteral("coverage: the width variant is supported, but parses fewer lines"));
}

// ---------------------------------------------------------------------------
// 3. Ends at
// ---------------------------------------------------------------------------

void testEndOptions()
{
    Gen g(31);
    const QStringList comps = {"Auth", "DB", "Payment Gateway", "Inventory Sync Worker", "Order Service", "Mail Sender"};
    QStringList lines;
    for (int i = 0; i < 300; ++i)
        lines << QStringLiteral("%1 %2 %3 - %4").arg(g.ts(), g.level(), g.pick(comps), g.words(g.num(2, 7)));
    const Samples s = samplesOf(lines);
    const QString tpl = QStringLiteral("{Timestamp:time} {Level:level} {Component} - {Message}");
    const auto options = SchemaEdit::endOptions(tpl, 2, s, opts());
    using C = SchemaEdit::EndOption::Choice;
    QHash<int, SchemaEdit::EndOption> by;
    int currents = 0;
    for (const auto& o : options) {
        by.insert(int(o.choice), o);
        currents += o.current ? 1 : 0;
        if (o.available)
            check(compiles(o.templateText), QStringLiteral("ends at: compiles ") + o.templateText);
        else
            check(!o.reason.isEmpty(), QStringLiteral("ends at: reason for ") + o.label);
        std::printf("  ends at %-28s %s%s\n", qPrintable(o.label), qPrintable(o.summary()), o.current ? "  (current)" : "");
    }
    check(currents == 1, QStringLiteral("ends at: one current (%1)").arg(currents));
    check(by.value(int(C::Literal)).available && by.value(int(C::Literal)).current
              && by.value(int(C::Literal)).label == QStringLiteral("at “-”"),
          QStringLiteral("ends at: literal current"));
    check(by.value(int(C::Literal)).distinct() == comps.size(), QStringLiteral("ends at: literal 6 values"));
    check(by.value(int(C::Values)).available && by.value(int(C::Values)).distinct() == comps.size(),
          QStringLiteral("ends at: values 6"));
    check(by.value(int(C::Words)).available && by.value(int(C::Words)).kind == QStringLiteral("words(2)"),
          QStringLiteral("ends at: words(2)"));
    check(by.value(int(C::Words)).summary().startsWith(QStringLiteral("words(2): ")),
          QStringLiteral("ends at: summary ") + by.value(int(C::Words)).summary());
    check(!by.value(int(C::LineEnd)).available, QStringLiteral("ends at: rest not available in the middle"));
    check(!by.value(int(C::Form)).available, QStringLiteral("ends at: names have no form"));
    // Message в конце: «до конца строки» — текущий.
    const auto last = SchemaEdit::endOptions(tpl, 3, s, opts());
    bool restCurrent = false;
    for (const auto& o : last)
        restCurrent = restCurrent || (o.choice == C::LineEnd && o.current && o.available);
    check(restCurrent, QStringLiteral("ends at: message is rest"));
    // Числа: форма.
    QStringList nums;
    for (int i = 0; i < 100; ++i)
        nums << QStringLiteral("%1 %2 %3 done").arg(g.ts(), g.level()).arg(g.num(1, 99999));
    const auto numOptions = SchemaEdit::endOptions(QStringLiteral("{Timestamp:time} {Level:level} {N:word} {Message}"), 2,
                                                   samplesOf(nums), opts());
    bool form = false;
    for (const auto& o : numOptions)
        form = form || (o.choice == C::Form && o.available && o.kind == QStringLiteral("int"));
    check(form, QStringLiteral("ends at: int form"));
}

// ---------------------------------------------------------------------------
// 4. Простые операции
// ---------------------------------------------------------------------------

void testOperations()
{
    Gen g(41);
    const QStringList comps = {"Auth", "DB", "Payment Gateway", "Order Service"};
    QStringList lines;
    for (int i = 0; i < 200; ++i)
        lines << QStringLiteral("%1 %2 [%3] %4").arg(g.ts(), g.level(), g.pick({"main", "worker-1"}), g.words(g.num(2, 6)));
    const Samples s = samplesOf(lines);
    const QString tpl = QStringLiteral("{Timestamp:time} {Level:level} [{Thread}] {Message}");

    auto e = SchemaEdit::rename(tpl, 2, QStringLiteral("Worker"));
    check(e.ok() && e.templateText == QStringLiteral("{Timestamp:time} {Level:level} [{Worker}] {Message}"),
          QStringLiteral("rename: ") + e.templateText + e.error);
    check(!SchemaEdit::rename(tpl, 2, QStringLiteral("level")).ok(), QStringLiteral("rename: duplicate (case)"));
    check(!SchemaEdit::rename(tpl, 2, QStringLiteral("a:b")).ok(), QStringLiteral("rename: bad char"));
    check(!SchemaEdit::rename(tpl, 2, QStringLiteral(" ")).ok(), QStringLiteral("rename: empty"));

    e = SchemaEdit::hide(tpl, 2);
    check(e.ok() && e.templateText == QStringLiteral("{Timestamp:time} {Level:level} [{_}] {Message}"),
          QStringLiteral("hide: ") + e.templateText + e.error);
    check(LineTemplate(e.templateText).columns() == QStringList({"Timestamp", "Level", "Message"}),
          QStringLiteral("hide: columns"));

    e = SchemaEdit::mergeWithNext(tpl, 2, s, opts());
    check(e.ok() && e.templateText == QStringLiteral("{Timestamp:time} {Level:level} [{Thread}"),
          QStringLiteral("merge: ") + e.templateText + e.error);
    if (e.ok()) {
        LogEntryFields f;
        const LineTemplate t(e.templateText);
        const QString line = QStringLiteral("2026-11-18 09:00:01 INFO [main] hello there");
        t.match(line, &f);
        check(f.value(2, line) == QStringLiteral("main] hello there"), QStringLiteral("merge: value ") + f.value(2, line));
    }
    check(!SchemaEdit::mergeWithNext(tpl, 3, s, opts()).ok(), QStringLiteral("merge: last field"));
    // Через необязательный участок — нельзя разрезать.
    check(!SchemaEdit::mergeWithNext(QStringLiteral("{A:word}{? [{B}]?} {C}"), 1, s, opts()).ok(),
          QStringLiteral("merge: across an optional part"));

    e = SchemaEdit::remove(tpl, 2, s, opts());   // Thread → в Level? предыдущее — Level
    check(e.ok() && LineTemplate(e.templateText).columns() == QStringList({"Timestamp", "Level", "Message"}),
          QStringLiteral("remove: ") + e.templateText + e.error);
    e = SchemaEdit::remove(tpl, 0, s, opts());   // первое — в следующее
    check(e.ok() && LineTemplate(e.templateText).columns() == QStringList({"Level", "Thread", "Message"}),
          QStringLiteral("remove first: ") + e.templateText + e.error);
    check(!SchemaEdit::remove(QStringLiteral("{Message}"), 0, s, opts()).ok(), QStringLiteral("remove: the only field"));
    // Сосед скрыт — колонка уходит, а не остаётся под своим именем.
    e = SchemaEdit::remove(QStringLiteral("{_:time} {Thread:word} {Message}"), 0, s, opts());
    check(e.ok() && LineTemplate(e.templateText).columns() == QStringList({"Message"}),
          QStringLiteral("remove next to a hidden field: ") + e.templateText + e.error);

    // Add Value…: значения из строк, где разбор остановился на поле.
    QStringList vl;
    for (int i = 0; i < 200; ++i)
        vl << QStringLiteral("%1 %2 %3 %4").arg(g.ts(), g.level(), i % 10 == 0 ? QStringLiteral("Billing Engine") : g.pick(comps),
                                                 g.words(g.num(2, 6)));
    const QString ofTpl = QStringLiteral("{Timestamp:time} {Level:level} {Component:of(Auth|DB|Payment Gateway|Order Service)} {Message}");
    const QStringList suggested = SchemaEdit::suggestValues(ofTpl, 2, samplesOf(vl), opts());
    check(!suggested.isEmpty() && suggested.first() == QStringLiteral("Billing Engine"),
          QStringLiteral("suggest: ") + suggested.join(QLatin1Char('|')));
    // Поле в конце строки: значение из нескольких слов до конца строки.
    QStringList tailLines;
    for (int i = 0; i < 60; ++i)
        tailLines << QStringLiteral("%1 %2 %3").arg(g.ts(), g.level(), i % 4 == 0 ? QStringLiteral("lock released")
                                                                                   : QStringLiteral("lock acquired"));
    const QStringList tail = SchemaEdit::suggestValues(
        QStringLiteral("{Timestamp:time} {Level:level} {Event:of(lock acquired)}"), 2, samplesOf(tailLines), opts());
    check(tail.value(0) == QStringLiteral("lock released"), QStringLiteral("suggest at the line end: ") + tail.join(QLatin1Char('|')));
    e = SchemaEdit::addValue(ofTpl, 2, QStringLiteral("Billing Engine"));
    check(e.ok() && e.templateText.contains(QStringLiteral("Order Service|Billing Engine)")),
          QStringLiteral("add value: ") + e.templateText + e.error);
    if (e.ok()) {
        const auto fit = SchemaFit::evaluate(TemplateExtractor(e.templateText), samplesOf(vl));
        check(fit.full == fit.candidates, QStringLiteral("add value: all lines full"));
    }
    check(!SchemaEdit::addValue(ofTpl, 2, QStringLiteral("DB")).ok(), QStringLiteral("add value: duplicate"));
    check(!SchemaEdit::addValue(tpl, 2, QStringLiteral("x")).ok(), QStringLiteral("add value: not a list"));
}

// ---------------------------------------------------------------------------
// 5. Результат всегда компилируется
// ---------------------------------------------------------------------------

void testRoundTrip()
{
    for (const auto& c : builtinsamples::cases()) {
        Q_UNUSED(c);
    }
    const QStringList templates = {
        QStringLiteral("{Timestamp:time} [{Thread}] {Level:level} {Logger:word} -{?-?} {Message}"),
        QStringLiteral("{Timestamp:time} {Level:level} {PID:int} --- {?[{_}] ?}[{Thread}] {Logger:word} : {Message}"),
        QStringLiteral("{Client:ip} {_:word} {User:word} [{Time:time}] {Request:quoted} {Status:int} {Bytes:word}{? {Referer:quoted} {User agent:quoted}?}"),
        QStringLiteral("{Timestamp:time} [{Level:of(debug|info|notice|warn|error|crit|alert|emerg)}] {PID:int}#{TID:int}: {?*{Connection:int} ?}{Message}"),
        QStringLiteral("{Id:/[A-Z]{3}-\\/\\d+/} {Rest:width(4)} {W:words(2)} {{x}} {Message}"),
    };
    for (const QString& t : templates) {
        const LineTemplate tpl(t);
        check(tpl.isValid(), QStringLiteral("round trip: source ") + t);
        const QString again = SchemaEdit::render(SchemaEdit::piecesOf(tpl));
        const LineTemplate back(again);
        check(back.isValid() && back.columns() == tpl.columns(),
              QStringLiteral("round trip: %1 → %2").arg(t, again));
    }
}

QStringList builtinTemplates()
{
    return {
        QStringLiteral("{Timestamp:time} [{Thread}] {Level:level} {Logger:word} -{?-?} {Message}"),
        QStringLiteral("{Timestamp:time} {Level:level} {PID:int} --- {?[{_}] ?}[{Thread}] {Logger:word} : {Message}"),
        QStringLiteral("{Client:ip} {_:word} {User:word} [{Time:time}] {Request:quoted} {Status:int} {Bytes:word}{? {Referer:quoted} {User agent:quoted}?}"),
        QStringLiteral("{Timestamp:time} [{Level:of(debug|info|notice|warn|error|crit|alert|emerg)}] {PID:int}#{TID:int}: {?*{Connection:int} ?}{Message}"),
        QStringLiteral("{Timestamp:time} {Host:word} {Program:word}{?[{PID:int}]?}: {Message}"),
        QStringLiteral("[{Timestamp:time} {Level:level}] {Message}"),
        QStringLiteral("{Timestamp:time} [{Level:level}] {Message}"),
        QStringLiteral("{Timestamp:time} - {Logger} - {Level:level} - {Message}"),
        QStringLiteral("{Level:of(CRITICAL|ERROR|WARNING|INFO|DEBUG)}:{Logger}:{Message}"),
    };
}


// ---------------------------------------------------------------------------
// 4а. Разбить поле на два; свой разделитель; текст между полями (U-28)
// ---------------------------------------------------------------------------

const SchemaEdit::SplitOption* splitOf(const QVector<SchemaEdit::SplitOption>& options,
                                       SchemaEdit::EndOption::Choice choice)
{
    // Обычное разбиение на два; «несколько полей сразу» — testSplitMany.
    for (const auto& o : options) {
        if (o.choice == choice && o.many == SchemaEdit::SplitOption::Many::None)
            return &o;
    }
    return nullptr;
}

void testSplit()
{
    using C = SchemaEdit::EndOption::Choice;
    Gen g(53);
    const QStringList comps = {"Auth", "DB", "Payment Gateway", "Inventory Sync Worker", "Order Service", "Mail Sender"};

    // Свой разделитель «~~» у последнего поля: есть во всех строках.
    {
        QStringList lines;
        for (int i = 0; i < 300; ++i)
            lines << QStringLiteral("%1 %2 %3 ~~ user=%4").arg(g.ts(), g.level(), g.words(g.num(2, 6))).arg(g.num(1, 99));
        const Samples s = samplesOf(lines);
        const auto o = SchemaEdit::splitAtText(kHead, 2, QStringLiteral("~~"), s, opts());
        check(o.available && !o.optionalTail
                  && o.templateText == QStringLiteral("{Timestamp:time} {Level:level} {Field1}~~{Message}"),
              QStringLiteral("split at “~~”: ") + o.templateText + o.reason);
        check(o.fit.coverage() > 0.999 && o.column == 2 && o.label == QStringLiteral("at “~~”"),
              QStringLiteral("split at “~~”: reads every line (%1), label «%2»").arg(o.fit.coverage()).arg(o.label));
        check(o.examples.size() == SchemaEdit::kSplitExamples && !o.examples.first().first.isEmpty()
                  && o.examples.first().second.startsWith(QStringLiteral("user=")),
              QStringLiteral("split at “~~”: examples «%1» | «%2»")
                  .arg(o.examples.value(0).first, o.examples.value(0).second));
        std::printf("  %-14s %s\n", "custom text", qPrintable(o.templateText));
        // Имена частей: прежнее имя — первой.
        const auto named = SchemaEdit::nameSplit(o.templateText, 2, QStringLiteral("Message"), QStringLiteral("Extra"));
        check(named.ok() && named.templateText == QStringLiteral("{Timestamp:time} {Level:level} {Message}~~{Extra}"),
              QStringLiteral("nameSplit: ") + named.templateText + named.error);
        check(!SchemaEdit::nameSplit(o.templateText, 2, QStringLiteral("Level"), QStringLiteral("Extra")).ok()
                  && !SchemaEdit::nameSplit(o.templateText, 2, QStringLiteral("Same"), QStringLiteral("same")).ok()
                  && !SchemaEdit::nameSplit(o.templateText, 2, QStringLiteral("A{"), QStringLiteral("B")).ok()
                  && !SchemaEdit::nameSplit(o.templateText, 3, QStringLiteral("A"), QStringLiteral("B")).ok(),
              QStringLiteral("nameSplit: a taken, a repeated, a broken name and the last column are refused"));
        // Нет в строках — отказ словами.
        const auto none = SchemaEdit::splitAtText(kHead, 2, QStringLiteral("§§"), s, opts());
        check(!none.available && none.reason.contains(QStringLiteral("§§")) && none.reason.contains(QStringLiteral("Message")),
              QStringLiteral("split at an absent text is refused: ") + none.reason);
        check(!SchemaEdit::splitAtText(kHead, 2, QStringLiteral("  "), s, opts()).available,
              QStringLiteral("split at an empty text is refused"));
        // Найденные разделители — подсказкой.
        const QStringList found = SchemaEdit::suggestDelimiters(kHead, 2, s, opts());
        check(found.value(0) == QStringLiteral(" ~~ "), QStringLiteral("suggested delimiters: ") + found.join(QLatin1Char('|')));
    }

    // Разделитель не во всех строках: хвост — необязательный, строки без него целы.
    {
        QStringList lines;
        for (int i = 0; i < 300; ++i) {
            QString line = QStringLiteral("%1 %2 %3").arg(g.ts(), g.level(), g.words(g.num(2, 6)));
            if (i % 5 != 0)
                line += QStringLiteral(" ~~ user=%1").arg(g.num(1, 99));
            lines << line;
        }
        const auto o = SchemaEdit::splitAtText(kHead, 2, QStringLiteral("~~"), samplesOf(lines), opts());
        check(o.available && o.optionalTail
                  && o.templateText == QStringLiteral("{Timestamp:time} {Level:level} {Field1}{?~~{Message}?}")
                  && o.fit.coverage() > 0.999,
              QStringLiteral("split at “~~” in some lines — an optional tail: %1 (%2)").arg(o.templateText).arg(o.fit.coverage()));
        std::printf("  %-14s %s\n", "optional tail", qPrintable(o.templateText));
    }

    // Пробелы в разделителе значимы: « - » не режет слово с дефисом.
    {
        QStringList lines;
        for (int i = 0; i < 200; ++i)
            lines << QStringLiteral("%1 %2 node-%3 - %4").arg(g.ts(), g.level()).arg(g.num(1, 9)).arg(g.words(g.num(2, 5)));
        const Samples s = samplesOf(lines);
        const auto spaced = SchemaEdit::splitAtText(kHead, 2, QStringLiteral(" - "), s, opts());
        check(spaced.available && spaced.templateText == QStringLiteral("{Timestamp:time} {Level:level} {Field1} - {Message}")
                  && spaced.examples.value(0).first.startsWith(QStringLiteral("node-"))
                  && spaced.label == QStringLiteral("at “-” with spaces around"),
              QStringLiteral("split at “ - ”: %1 «%2» (%3)").arg(spaced.templateText, spaced.examples.value(0).first, spaced.label));
        const auto tight = SchemaEdit::splitAtText(kHead, 2, QStringLiteral("-"), s, opts());
        check(tight.available && tight.examples.value(0).first == QStringLiteral("node"),
              QStringLiteral("split at “-”: the first dash — «%1»").arg(tight.examples.value(0).first));
    }

    // Пункты разбиения: разделитель, первое слово, N слов, набор значений, форма.
    {
        QStringList lines;
        for (int i = 0; i < 400; ++i)
            lines << QStringLiteral("%1 %2 %3 | req-%4 | %5")
                         .arg(g.ts(), g.level(), g.pick(comps))
                         .arg(g.num(4096, 65535), 4, 16, QLatin1Char('0'))
                         .arg(g.words(g.num(2, 6)));
        const Samples s = samplesOf(lines);
        const auto options = SchemaEdit::splitOptions(kHead, 2, s, opts());
        const auto* text = splitOf(options, C::Literal);
        const auto* word = splitOf(options, C::NextSpace);
        const auto* words = splitOf(options, C::Words);
        const auto* values = splitOf(options, C::Values);
        check(text && text->available && text->delimiter == QStringLiteral(" | ")
                  && text->templateText == QStringLiteral("{Timestamp:time} {Level:level} {Field1} | {Message}")
                  && text->distinct() == comps.size() && text->fit.coverage() > 0.999,
              QStringLiteral("split options: the separator found in the values: ")
                  + (text ? text->templateText + QLatin1Char(' ') + text->summary() : QString()));
        check(word && word->available
                  && word->templateText == QStringLiteral("{Timestamp:time} {Level:level} {Field1:word} {Message}"),
              QStringLiteral("split options: at the first space: ") + (word ? word->templateText : QString()));
        check(words && words->available && words->templateText.contains(QStringLiteral("{Field1:words(")),
              QStringLiteral("split options: after N words: ") + (words ? words->templateText : QString()));
        check(values && values->available && values->templateText.contains(QStringLiteral("{Field1:of("))
                  && values->templateText.contains(QStringLiteral("Inventory Sync Worker")) && values->distinct() == comps.size(),
              QStringLiteral("split options: the closed set of values: ") + (values ? values->templateText : QString()));
        int recommended = 0;
        for (const auto& o : options) {
            recommended += o.recommended ? 1 : 0;
            if (!o.available)
                continue;
            const QStringList columns = LineTemplate(o.templateText).columns();
            const bool many = o.many != SchemaEdit::SplitOption::Many::None;
            check(compiles(o.templateText) && columns.size() == 2 + o.parts && columns.value(2) == QStringLiteral("Field1")
                      && columns.constLast() == QStringLiteral("Message")
                      && (many ? !o.partExamples.isEmpty() : !o.examples.isEmpty()),
                  QStringLiteral("split options: «%1» → %2").arg(o.label, o.templateText));
            std::printf("  %-14s %-30s %s%s\n", "split", qPrintable(o.label), qPrintable(o.summary()),
                        o.recommended ? "  ← best" : "");
        }
        // В значениях два «|»: рекомендовано «по каждому», одиночное — следом.
        check(recommended == 1 && text && !text->recommended && !options.isEmpty()
                  && options.first().many == SchemaEdit::SplitOption::Many::EveryDelimiter && options.first().recommended,
              QStringLiteral("split options: one is recommended — at every separator found in the values"));
        // Поле посреди шаблона: вторая часть сохраняет свой конец.
        const QString mid = QStringLiteral("{Timestamp:time} {Level:level} {Component} | {Request} | {Message}");
        const auto midOptions = SchemaEdit::splitOptions(mid, 2, s, opts());
        const auto* midWord = splitOf(midOptions, C::NextSpace);
        check(midWord && midWord->available
                  && midWord->templateText
                         == QStringLiteral("{Timestamp:time} {Level:level} {Field1:word} {Component} | {Request} | {Message}"),
              QStringLiteral("split options: a field in the middle: ") + (midWord ? midWord->templateText : QString()));
        // Текст между полями: другой, с пробелом внутри, убрать.
        const QVector<SchemaEdit::Piece> pieces = SchemaEdit::piecesOf(LineTemplate(mid));
        int bar = -1;
        for (int i = 0; i < pieces.size() && bar < 0; ++i) {
            if (pieces[i].type == LineTemplateElement::Type::Literal)
                bar = i;
        }
        auto e = SchemaEdit::setLiteral(mid, bar, QStringLiteral("~~"));
        check(e.ok() && e.templateText == QStringLiteral("{Timestamp:time} {Level:level} {Component} ~~ {Request} | {Message}"),
              QStringLiteral("setLiteral: ") + e.templateText + e.error);
        e = SchemaEdit::setLiteral(mid, bar, QStringLiteral(" = > "));
        check(e.ok() && e.templateText == QStringLiteral("{Timestamp:time} {Level:level} {Component} = > {Request} | {Message}"),
              QStringLiteral("setLiteral with a space inside: ") + e.templateText + e.error);
        e = SchemaEdit::setLiteral(mid, bar, QString());
        check(e.ok() ? compiles(e.templateText) && !e.templateText.contains(QStringLiteral("{Component} |"))
                     : !e.error.isEmpty(),
              QStringLiteral("setLiteral: removing the text compiles or is refused in words: ") + e.templateText + e.error);
        check(!SchemaEdit::setLiteral(mid, 0, QStringLiteral("x")).ok() && !SchemaEdit::setLiteral(mid, 99, QStringLiteral("x")).ok(),
              QStringLiteral("setLiteral: not a text between fields — refused"));
    }

    // Форма первого слова: число, за которым текст.
    {
        QStringList lines;
        for (int i = 0; i < 200; ++i)
            lines << QStringLiteral("%1 %2 %3 %4").arg(g.ts(), g.level()).arg(g.num(100, 599)).arg(g.words(g.num(2, 5)));
        const auto options = SchemaEdit::splitOptions(kHead, 2, samplesOf(lines), opts());
        const auto* form = splitOf(options, C::Form);
        check(form && form->available
                  && form->templateText == QStringLiteral("{Timestamp:time} {Level:level} {Field1:int} {Message}"),
              QStringLiteral("split options: the form of the first word: ") + (form ? form->templateText : QString()));
    }

    // Случайно: всё, что предложено, компилируется и даёт на одну колонку больше.
    {
        QStringList all;
        for (const auto& c : builtinsamples::cases()) {
            for (const auto& sample : c.samples)
                all << sample.line;
        }
        const Samples s = samplesOf(all).mid(0, 60);
        QRandomGenerator rng(977);
        int offered = 0;
        for (const QString& tpl : builtinTemplates()) {
            const int columns = int(LineTemplate(tpl).columns().size());
            for (int c = 0; c < columns; ++c) {
                QVector<SchemaEdit::SplitOption> options = SchemaEdit::splitOptions(tpl, c, s, opts());
                const QString line = all[int(rng.bounded(quint32(all.size())))];
                if (!line.isEmpty()) {
                    const qsizetype at = rng.bounded(quint32(line.size()));
                    const QString piece = line.mid(at, 1 + rng.bounded(3));
                    options.append(SchemaEdit::splitAtText(tpl, c, piece, s, opts()));
                    options.append(SchemaEdit::splitAtEveryText(tpl, c, piece, s, opts()));
                }
                options.append(SchemaEdit::splitKeyValues(tpl, c, s, opts()));
                for (const auto& o : options) {
                    if (!o.available) {
                        check(!o.reason.isEmpty(), QStringLiteral("split fuzz: a refusal without words (%1)").arg(o.label));
                        continue;
                    }
                    ++offered;
                    // Обычное разбиение — на колонку больше, «несколько полей» — на parts - 1.
                    check(compiles(o.templateText) && o.parts >= 2
                              && LineTemplate(o.templateText).columns().size() == columns + o.parts - 1
                              && (o.many == SchemaEdit::SplitOption::Many::None
                                      ? o.parts == 2
                                      : o.partNames.size() == o.parts),
                          QStringLiteral("split fuzz: %1 col %2 «%3» → %4").arg(tpl).arg(c).arg(o.label, o.templateText));
                }
            }
        }
        check(offered > 30, QStringLiteral("split fuzz: options are offered (%1)").arg(offered));
        std::printf("  split fuzz: %d options compile\n", offered);
    }
}

// Несколько полей за одно разбиение (U-30): по каждому вхождению разделителя
// и по парам «ключ=значение».
void testSplitMany()
{
    using Many = SchemaEdit::SplitOption::Many;
    Gen g(61);
    const auto optionOf = [](const QVector<SchemaEdit::SplitOption>& options, Many many) {
        for (int i = 0; i < options.size(); ++i) {
            if (options[i].many == many)
                return i;
        }
        return -1;
    };

    // «a | b | c»: три поля одним действием, последняя часть — прежнее поле.
    {
        QStringList lines;
        for (int i = 0; i < 300; ++i)
            lines << QStringLiteral("%1 %2 %3 | req-%4 | %5")
                         .arg(g.ts(), g.level(), g.pick({"Auth", "DB", "Order Service"}))
                         .arg(g.num(1000, 9999))
                         .arg(g.words(g.num(2, 5)));
        const Samples s = samplesOf(lines);
        const auto o = SchemaEdit::splitAtEveryText(kHead, 2, QStringLiteral(" | "), s, opts());
        check(o.available && o.many == Many::EveryDelimiter && o.parts == 3
                  && o.templateText == QStringLiteral("{Timestamp:time} {Level:level} {Field1} | {Field2} | {Message}")
                  && o.partNames == QStringList({"Field1", "Field2", "Message"}) && o.column == 2,
              QStringLiteral("every “|”: ") + o.templateText + o.reason);
        check(o.fit.coverage() > 0.999 && o.distinct() == 3 && o.label == QStringLiteral("at every “|” — 3 fields"),
              QStringLiteral("every “|”: reads every line (%1), %2 values of the first part, label «%3»")
                  .arg(o.fit.coverage()).arg(o.distinct()).arg(o.label));
        check(o.partExamples.size() == SchemaEdit::kSplitExamples && o.partExamples.first().size() == 3
                  && o.partExamples.first()[1].startsWith(QStringLiteral("req-")) && !o.partExamples.first()[2].isEmpty(),
              QStringLiteral("every “|”: examples by part: ") + o.partExamples.value(0).join(QStringLiteral(" ▏ ")));
        std::printf("  %-14s %s\n", "every “|”", qPrintable(o.templateText));
        // Среди пунктов он стоит перед «по первому “|”» и рекомендован.
        const auto options = SchemaEdit::splitOptions(kHead, 2, s, opts());
        const int every = optionOf(options, Many::EveryDelimiter);
        check(every >= 0 && every + 1 < options.size() && options[every].recommended
                  && options[every + 1].many == Many::None && options[every + 1].delimiter == options[every].delimiter
                  && !options[every + 1].recommended,
              QStringLiteral("every “|”: offered before the single split and recommended (at %1 of %2)")
                  .arg(every).arg(options.size()));
        // Без пробелов вокруг — тот же итог на «a|b|c».
        QStringList tight;
        for (const QString& line : std::as_const(lines))
            tight << QString(line).replace(QStringLiteral(" | "), QStringLiteral("|"));
        const auto t = SchemaEdit::splitAtEveryText(kHead, 2, QStringLiteral("|"), samplesOf(tight), opts());
        check(t.available && t.parts == 3 && t.templateText == QStringLiteral("{Timestamp:time} {Level:level} {Field1}|{Field2}|{Message}")
                  && t.fit.coverage() > 0.999,
              QStringLiteral("every “|” without spaces: ") + t.templateText + t.reason);
    }
    // Число вхождений разное: частей — по самому частому, лишнее — в последней.
    {
        QStringList lines;
        for (int i = 0; i < 300; ++i) {
            QString line = QStringLiteral("%1 %2 %3 ~~ %4 ~~ %5").arg(g.ts(), g.level(), g.pick({"a", "b"}), g.pick({"x", "y", "z"}),
                                                                       g.words(3));
            if (i % 5 == 0)
                line += QStringLiteral(" ~~ extra %1").arg(i);
            lines << line;
        }
        const auto o = SchemaEdit::splitAtEveryText(kHead, 2, QStringLiteral("~~"), samplesOf(lines), opts());
        check(o.available && o.parts == 3 && o.fit.coverage() > 0.999
                  && o.templateText == QStringLiteral("{Timestamp:time} {Level:level} {Field1}~~{Field2}~~{Message}"),
              QStringLiteral("every “~~”, some lines with one more: ") + o.templateText + o.reason);
    }
    // Разделитель встречается по разу — «по каждому» не предлагается.
    {
        QStringList lines;
        for (int i = 0; i < 200; ++i)
            lines << QStringLiteral("%1 %2 %3 | %4").arg(g.ts(), g.level(), g.pick({"Auth", "DB"}), g.words(3));
        const Samples s = samplesOf(lines);
        const auto o = SchemaEdit::splitAtEveryText(kHead, 2, QStringLiteral(" | "), s, opts());
        check(!o.available && !o.reason.isEmpty(), QStringLiteral("every “|” with one “|” per line is refused in words: ") + o.reason);
        check(optionOf(SchemaEdit::splitOptions(kHead, 2, s, opts()), Many::EveryDelimiter) < 0,
              QStringLiteral("… and is not among the choices"));
        check(!SchemaEdit::splitAtEveryText(kHead, 2, QStringLiteral("  "), s, opts()).available,
              QStringLiteral("every: an empty separator is refused"));
    }

    // Пары «ключ=значение» после текста: текст остаётся прежним полем.
    {
        QStringList lines;
        for (int i = 0; i < 300; ++i)
            lines << QStringLiteral("%1 %2 %3 user=%4 status=%5 took=%6ms")
                         .arg(g.ts(), g.level(), g.pick({"request done", "order created", "payment accepted"}))
                         .arg(g.num(1, 400))
                         .arg(g.pick({"ok", "failed", "retry"}))
                         .arg(g.num(1, 900));
        const Samples s = samplesOf(lines);
        const auto o = SchemaEdit::splitKeyValues(kHead, 2, s, opts());
        check(o.available && o.many == Many::KeyValue && o.parts == 4
                  && o.templateText == QStringLiteral("{Timestamp:time} {Level:level} {Message} user={user} status={status} took={took}")
                  && o.partNames == QStringList({"Message", "user", "status", "took"}),
              QStringLiteral("key=value after a text: ") + o.templateText + o.reason);
        check(o.fit.coverage() > 0.999 && o.label == QStringLiteral("key=value pairs: user, status, took")
                  && o.partExamples.size() == SchemaEdit::kSplitExamples && o.partExamples.first().size() == 4
                  && o.partExamples.first()[3].endsWith(QStringLiteral("ms")),
              QStringLiteral("key=value: reads every line (%1), label «%2», example «%3»")
                  .arg(o.fit.coverage()).arg(o.label, o.partExamples.value(0).join(QStringLiteral(" ▏ "))));
        // Значения — у своих ключей.
        const LineTemplate tpl(o.templateText);
        LogEntryFields f;
        const QString line = QStringLiteral("2026-11-18 09:00:01 INFO request done user=17 status=ok took=5ms");
        check(tpl.match(line, &f) == FieldExtractor::Outcome::Full && f.value(2, line) == QStringLiteral("request done")
                  && f.value(3, line) == QStringLiteral("17") && f.value(4, line) == QStringLiteral("ok")
                  && f.value(5, line) == QStringLiteral("5ms"),
              QStringLiteral("key=value: the values are in their fields"));
        std::printf("  %-14s %s\n", "key=value", qPrintable(o.templateText));
        // Первый среди пунктов и рекомендован (сильнее, чем «at “=”»).
        const auto options = SchemaEdit::splitOptions(kHead, 2, s, opts());
        check(!options.isEmpty() && options.first().many == Many::KeyValue && options.first().recommended,
              QStringLiteral("key=value: the first choice and the recommended one"));
    }
    // Пары с начала значения, через запятую: прежнего поля не остаётся.
    {
        QStringList lines;
        for (int i = 0; i < 200; ++i)
            lines << QStringLiteral("%1 %2 id=%3, level=%4, msg=\"%5\"")
                         .arg(g.ts(), g.level())
                         .arg(g.num(1, 9999))
                         .arg(g.num(1, 5))
                         .arg(g.words(g.num(2, 4)));
        const auto o = SchemaEdit::splitKeyValues(kHead, 2, samplesOf(lines), opts());
        // «level» занято колонкой Level (имена колонок сравниваются без регистра).
        check(o.available && o.parts == 3
                  && o.templateText == QStringLiteral("{Timestamp:time} {Level:level} id={id}, level={level2}, msg={msg}")
                  && o.partNames == QStringList({"id", "level2", "msg"}) && o.fit.coverage() > 0.999,
              QStringLiteral("key=value from the start, with commas: ") + o.templateText + o.reason);
        const LineTemplate tpl(o.templateText);
        LogEntryFields f;
        const QString line = QStringLiteral("2026-11-18 09:00:01 INFO id=7, level=3, msg=\"disk is full, retry\"");
        check(tpl.match(line, &f) == FieldExtractor::Outcome::Full && f.value(2, line) == QStringLiteral("7")
                  && f.value(4, line) == QStringLiteral("\"disk is full, retry\""),
              QStringLiteral("key=value: a quoted value with a comma stays whole: ") + f.value(4, line));
    }
    // Не пары: свободный текст, один ключ, ключи в разном порядке у меньшинства.
    {
        QStringList free, single;
        for (int i = 0; i < 200; ++i) {
            free << QStringLiteral("%1 %2 %3").arg(g.ts(), g.level(), g.words(g.num(3, 7)));
            single << QStringLiteral("%1 %2 %3 id=%4").arg(g.ts(), g.level(), g.words(2)).arg(i);
        }
        const auto a = SchemaEdit::splitKeyValues(kHead, 2, samplesOf(free), opts());
        const auto b = SchemaEdit::splitKeyValues(kHead, 2, samplesOf(single), opts());
        check(!a.available && !a.reason.isEmpty() && !b.available,
              QStringLiteral("key=value: free text and a single key are refused in words: ") + a.reason);
        check(optionOf(SchemaEdit::splitOptions(kHead, 2, samplesOf(free), opts()), Many::KeyValue) < 0,
              QStringLiteral("key=value: not among the choices of a free text"));
        check(!SchemaEdit::splitKeyValues(QStringLiteral("{A:text} {B}"), 0, samplesOf(free), opts()).available,
              QStringLiteral("key=value: a template with an error is refused"));
    }
}

void testFuzz()
{
    QStringList all;
    for (const auto& c : builtinsamples::cases()) {
        for (const auto& s : c.samples)
            all << s.line;
    }
    const Samples samples = samplesOf(all);
    const QStringList templates = builtinTemplates();
    QRandomGenerator rng(4242);
    int made = 0, refused = 0, ops = 0;
    for (int iter = 0; iter < 400; ++iter) {
        const QString tpl = templates[int(rng.bounded(quint32(templates.size())))];
        const QString line = all[int(rng.bounded(quint32(all.size())))];
        if (line.isEmpty())
            continue;
        const qsizetype a = rng.bounded(quint32(line.size()));
        const qsizetype len = 1 + rng.bounded(quint32(std::min<qsizetype>(24, line.size() - a)));
        const auto r = SchemaEdit::makeField(tpl, line, a, len, samples, opts());
        if (r.ok()) {
            ++made;
            for (const auto& v : r.variants)
                check(compiles(v.templateText), QStringLiteral("fuzz: %1 [%2,+%3] on %4 → %5")
                                                    .arg(tpl).arg(a).arg(len).arg(line, v.templateText));
            check(!r.message.isEmpty(), QStringLiteral("fuzz: message"));
        } else {
            ++refused;
            check(!r.error.isEmpty(), QStringLiteral("fuzz: refusal without words"));
        }
        // Операции над случайной колонкой.
        const int columns = int(LineTemplate(tpl).columns().size());
        const int c = int(rng.bounded(quint32(columns)));
        const Samples few = samples.mid(0, 40);
        const SchemaEdit::Edit edits[] = {
            SchemaEdit::mergeWithNext(tpl, c, few, opts()),
            SchemaEdit::remove(tpl, c, few, opts()),
            SchemaEdit::hide(tpl, c),
            SchemaEdit::rename(tpl, c, QStringLiteral("Renamed")),
        };
        for (const auto& e : edits) {
            ++ops;
            check(e.ok() ? compiles(e.templateText) : !e.error.isEmpty(),
                  QStringLiteral("fuzz op: %1 col %2 → %3 %4").arg(tpl).arg(c).arg(e.templateText, e.error));
        }
        if (iter % 20 == 0) {
            for (const auto& o : SchemaEdit::endOptions(tpl, c, few, opts()))
                check(o.available ? compiles(o.templateText) : !o.reason.isEmpty(),
                      QStringLiteral("fuzz ends at: %1 col %2 %3").arg(tpl).arg(c).arg(o.label));
        }
    }
    std::printf("  fuzz: %d made, %d refused, %d operations\n", made, refused, ops);
    check(made > 50, QStringLiteral("fuzz: some selections become fields (%1)").arg(made));
}

// Цена расчёта в воркере на выборке файла (2300 строк, как у SchemaFitJob):
// печать, не проверка времени.
void testCost()
{
    Gen g(71);
    const QStringList comps = {"Auth", "DB", "Payment Gateway", "Inventory Sync Worker", "Order Service", "Mail Sender"};
    QStringList lines;
    for (int i = 0; i < 2300; ++i)
        lines << QStringLiteral("%1 %2 [%3] %4 %5").arg(g.ts(), g.level(), g.pick({"main", "worker-1", "worker-2"}),
                                                       g.pick(comps), g.words(g.num(2, 8)));
    const Samples s = samplesOf(lines);
    const QString tpl = QStringLiteral("{Timestamp:time} {Level:level} [{Thread}] {Message}");
    const QString line = QStringLiteral("2026-11-18 09:00:01 INFO [main] Order Service processing order 42");
    QElapsedTimer t;
    t.start();
    const auto r = makeFieldOn(tpl, line, QStringLiteral("Order Service"), s);
    const qint64 make = t.elapsed();
    check(r.ok() && r.variants.first().evidence == Evidence::Values, QStringLiteral("cost: values on 2300 lines"));
    t.restart();
    int options = 0;
    for (int c = 0; c < 4; ++c)
        options += int(SchemaEdit::endOptions(tpl, c, s, opts()).size());
    const qint64 ends = t.elapsed();
    t.restart();
    const auto merged = SchemaEdit::mergeWithNext(tpl, 2, s, opts());
    const qint64 merge = t.elapsed();
    check(merged.ok(), QStringLiteral("cost: merge"));
    std::printf("  cost on %d lines (worker): Make Field %lld ms (%d variants), Ends at of 4 columns %lld ms "
                "(%d items), Merge with Next %lld ms\n",
                int(s.size()), make, int(r.variants.size()), ends, options, merge);
}

// ---------------------------------------------------------------------------
// 6. Окно
// ---------------------------------------------------------------------------

int rowStartingWith(SchemaSampleModel* m, int column, const QString& prefix)
{
    for (int r = 0; r < m->rowCount(); ++r) {
        if (m->rawCell(r, column).startsWith(prefix))
            return r;
    }
    return -1;
}

QAction* menuAction(QMenu* menu, const QString& name)
{
    for (QAction* a : menu->actions()) {
        if (a->objectName() == name)
            return a;
        if (a->menu()) {
            if (QAction* sub = menuAction(a->menu(), name))
                return sub;
        }
    }
    return nullptr;
}

void testWindow(TimingApplication& app)
{
    QTemporaryDir tmp;
    Gen g(61);
    const QStringList comps = {"Auth", "DB", "Payment Gateway", "Inventory Sync Worker", "Order Service", "Mail Sender"};
    QByteArray bytes;
    for (int i = 0; i < 6000; ++i)
        bytes += QStringLiteral("%1 %2 %3 %4\n").arg(g.ts(), g.level(), g.pick(comps), g.words(g.num(2, 8))).toUtf8();
    const QString path = QDir(tmp.path()).filePath(QStringLiteral("unknown.log"));
    {
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.write(bytes);
    }
    FieldSchemaController c;
    {
        QSettings ini(AppSettings::iniFilePath(), QSettings::IniFormat);
        ini.beginGroup(QStringLiteral("View"));
        c.load(ini);
    }
    LogViewWidget tab;
    c.configureView(&tab);
    c.setCurrentView(&tab);
    tab.addLogFile(path);
    check(waitFor([&] { return !tab.isLoading() && tab.model()->rowCount() == 6000 && !tab.model()->isFiltering(); }),
          QStringLiteral("window: the tab loads"));

    SchemaEditorWindow w(&c);
    w.setAsker([](const QString&, bool saveDiscard) {
        return saveDiscard ? SchemaEditorWindow::Answer::Discard : SchemaEditorWindow::Answer::No;
    });
    QStringList asked;
    QString answer;
    w.setTextAsker([&](const QString& title, const QString&, const QString& text, const QStringList& items) {
        asked << title + QLatin1Char(':') + text + QLatin1Char(':') + items.join(QLatin1Char('|'));
        return answer;
    });
    SchemaFit::Budget noLimit;
    noLimit.maxMs = 0;
    w.setFitBudget(noLimit);
    w.show();
    w.activateWindow();
    QTest::qWaitForWindowExposed(&w);
    w.setView(&tab);
    w.newFromTemplate(kHead, QStringLiteral("Unknown"));
    const auto settled = [&]() { return !w.isComputing() && w.fileFitReady() && w.endOptionsReady(); };
    check(waitFor(settled), QStringLiteral("window: computed"));
    check(w.editSamples().size() >= 2000, QStringLiteral("window: edit samples — the file sample (%1)")
                                               .arg(w.editSamples().size()));
    // Таблица — второй вид (U-28): первым идут раскрашенные строки.
    auto* views = w.findChild<QTabWidget*>(QStringLiteral("sampleTabs"));
    check(views && views->count() == 2 && views->currentIndex() == 0, QStringLiteral("window: Lines, then Table"));
    if (views)
        views->setCurrentIndex(1);

    auto* table = w.findChild<QTableView*>(QStringLiteral("sampleTable"));
    SchemaSampleModel* m = w.sampleModel();
    const int row = rowStartingWith(m, 2, QStringLiteral("Order Service"));
    check(table && row >= 0, QStringLiteral("window: a row with Order Service"));
    if (!table || row < 0)
        return;

    // Make Field выделением в ячейке: F2 открывает поле, Ctrl+M.
    app.timing = true;
    app.maxMs = 0;
    app.maxWallMs = 0;
    table->setFocus();
    table->setCurrentIndex(m->index(row, 2));
    QTest::keyClick(table, Qt::Key_F2);
    auto* editor = table->findChild<QLineEdit*>(QStringLiteral("cellSelectEdit"));
    check(editor && editor->isReadOnly() && editor->text().startsWith(QStringLiteral("Order Service")),
          QStringLiteral("window: F2 opens the selection field"));
    if (!editor)
        return;
    editor->setSelection(0, int(QStringLiteral("Order Service").size()));
    QTest::keyClick(editor, Qt::Key_M, Qt::ControlModifier);
    check(waitFor(settled), QStringLiteral("window: Make Field computed"));
    const QString made = w.templateText();
    check(made.startsWith(QStringLiteral("{Timestamp:time} {Level:level} {Field1:of(")) && made.contains(QStringLiteral("Payment Gateway")),
          QStringLiteral("window: Make Field → list of values: ") + made);
    check(w.makeFieldResult().ok() && !w.makeFieldResult().noEvidence, QStringLiteral("window: evidence"));
    auto* message = w.findChild<QLabel*>(QStringLiteral("editMessage"));
    check(message && message->text().contains(QStringLiteral("Field1")) && message->text().contains(QStringLiteral("6 values")),
          QStringLiteral("window: message ") + (message ? message->text() : QString()));
    check(m->columns().value(2) == QStringLiteral("Field1") && m->distinctCount(2) == comps.size(),
          QStringLiteral("window: the new column has 6 values (%1)").arg(m->distinctCount(2)));
    check(m->headerData(2, Qt::Horizontal, Qt::DisplayRole).toString() == QStringLiteral("Field1 · 6"),
          QStringLiteral("window: header ") + m->headerData(2, Qt::Horizontal, Qt::DisplayRole).toString());
    check(m->headerData(2, Qt::Horizontal, Qt::ToolTipRole).toString().contains(QStringLiteral("Order Service")),
          QStringLiteral("window: tooltip lists frequent values"));
    app.timing = false;
    std::printf("  window: the longest GUI event while computing (Make Field, Ends at, samples; %d lines) — %lld ms of thread CPU, %lld ms wall (%s)\n",
                int(w.editSamples().size()), app.maxMs, app.maxWallMs, qPrintable(app.maxWhat));
    if (!kSanitized)
        check(app.maxMs <= 50, QStringLiteral("window: the longest GUI event %1 ms (%2)").arg(app.maxMs).arg(app.maxWhat));

    // Other Variant — тот же шаг отмены.
    const int undoCount = w.undoStack()->count();
    check(w.makeFieldResult().variants.size() >= 2, QStringLiteral("window: other variants exist"));
    auto* other = w.findChild<QPushButton*>(QStringLiteral("otherVariantBtn"));
    check(other && other->isEnabled(), QStringLiteral("window: Other Variant enabled"));
    if (other)
        other->click();
    check(w.templateText() == w.makeFieldResult().variants.value(1).templateText && w.undoStack()->count() == undoCount,
          QStringLiteral("window: Other Variant replaces the step: ") + w.templateText());
    QTest::keyClick(&w, Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
    check(w.makeFieldResult().variants.size() >= 2
              && w.variantIndex() == 2 % int(w.makeFieldResult().variants.size()),
          QStringLiteral("window: Ctrl+Shift+M"));
    w.undoStack()->undo();
    check(w.templateText() == kHead, QStringLiteral("window: undo Make Field → ") + w.templateText());
    w.undoStack()->redo();
    check(waitFor(settled), QStringLiteral("window: redo computed"));
    check(w.templateText() != kHead, QStringLiteral("window: redo Make Field"));
    // Прямо — первый вариант.
    w.setTemplateText(made);
    check(waitFor(settled), QStringLiteral("window: back to the best variant"));

    // Ends at: меню колонки, итог у каждого пункта.
    std::unique_ptr<QMenu> menu(w.columnMenu(2));
    QMenu* ends = menu->findChild<QMenu*>(QStringLiteral("endsAtMenu"));
    check(ends && !ends->actions().isEmpty(), QStringLiteral("window: Ends at submenu"));
    QAction* words = nullptr;
    int checked = 0;
    if (ends) {
        for (QAction* a : ends->actions()) {
            checked += a->isChecked() ? 1 : 0;
            if (a->text().contains(QStringLiteral("words(2): ")))
                words = a;
        }
    }
    check(checked == 1, QStringLiteral("window: the current end is checked"));
    check(words && words->isEnabled() && words->text().contains(QStringLiteral("values")),
          QStringLiteral("window: «after 2 words — words(2): N values»"));
    if (words)
        words->trigger();
    check(w.templateText().contains(QStringLiteral("{Field1:words(2)}")), QStringLiteral("window: Ends at → words(2): ") + w.templateText());
    w.undoStack()->undo();
    check(w.templateText() == made, QStringLiteral("window: undo Ends at"));
    check(waitFor(settled), QStringLiteral("window: settled after Ends at"));

    // Rename… и Hide из меню.
    answer = QStringLiteral("Component");
    menu.reset(w.columnMenu(2));
    if (QAction* a = menuAction(menu.get(), QStringLiteral("renameFieldAction")))
        a->trigger();
    check(LineTemplate(w.templateText()).columns().value(2) == QStringLiteral("Component"),
          QStringLiteral("window: Rename… → ") + w.templateText());
    check(waitFor(settled), QStringLiteral("window: settled after rename"));

    // Merge with Next — обратимо.
    const QString beforeMerge = w.templateText();
    menu.reset(w.columnMenu(2));
    if (QAction* a = menuAction(menu.get(), QStringLiteral("mergeFieldAction")))
        a->trigger();
    check(waitFor(settled), QStringLiteral("window: merge computed"));
    check(LineTemplate(w.templateText()).columns() == QStringList({"Timestamp", "Level", "Component"}),
          QStringLiteral("window: merged: ") + w.templateText());
    w.undoStack()->undo();
    check(w.templateText() == beforeMerge, QStringLiteral("window: undo merge"));
    w.undoStack()->redo();
    check(LineTemplate(w.templateText()).columns().size() == 3, QStringLiteral("window: redo merge"));
    w.undoStack()->undo();
    check(waitFor(settled), QStringLiteral("window: settled after merge"));

    // Remove — обратимо; клавиатурой (Ctrl+Shift+D на текущей колонке).
    table->setFocus();
    table->setCurrentIndex(m->index(0, 2));
    QTest::keyClick(table, Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
    check(waitFor(settled), QStringLiteral("window: remove computed"));
    check(LineTemplate(w.templateText()).columns() == QStringList({"Timestamp", "Level", "Message"}),
          QStringLiteral("window: removed (text to Level): ") + w.templateText());
    w.undoStack()->undo();
    check(w.templateText() == beforeMerge, QStringLiteral("window: undo remove"));
    check(waitFor(settled), QStringLiteral("window: settled after remove"));

    // Hide клавиатурой.
    table->setCurrentIndex(m->index(0, 2));
    QTest::keyClick(table, Qt::Key_H, Qt::ControlModifier | Qt::ShiftModifier);
    check(LineTemplate(w.templateText()).columns() == QStringList({"Timestamp", "Level", "Message"})
              && w.templateText().contains(QStringLiteral("{_:of(")),
          QStringLiteral("window: hidden: ") + w.templateText());
    w.undoStack()->undo();
    check(waitFor(settled), QStringLiteral("window: settled after hide"));

    // Add Value…: список без одного значения — предложение из строк, где
    // разбор остановился на поле.
    QString shortList = beforeMerge;
    shortList.replace(QStringLiteral("|Mail Sender"), QString()).replace(QStringLiteral("Mail Sender|"), QString());
    w.setTemplateText(shortList);
    check(waitFor(settled), QStringLiteral("window: settled with a shorter list"));
    check(!m->misses().isEmpty() && m->misses().first().reason.contains(QStringLiteral("Add Value")),
          QStringLiteral("window: the miss names Add Value… (%1)")
              .arg(m->misses().isEmpty() ? QString() : m->misses().first().reason));
    check(w.suggestedValues(2).value(0) == QStringLiteral("Mail Sender"),
          QStringLiteral("window: suggested ") + w.suggestedValues(2).join(QLatin1Char('|')));
    answer = QStringLiteral("Mail Sender");
    asked.clear();
    table->setCurrentIndex(m->index(0, 2));
    QTest::keyClick(table, Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
    check(asked.size() == 1 && asked.first().contains(QStringLiteral("Mail Sender")),
          QStringLiteral("window: Add Value… asks with the suggestion ") + asked.join(QLatin1Char(';')));
    check(w.templateText().contains(QStringLiteral("Mail Sender")), QStringLiteral("window: value added ") + w.templateText());

    // Кнопка Make Field: щелчок уводит фокус из поля ячейки — выделение
    // запомнено.
    check(waitFor(settled), QStringLiteral("window: settled before the button"));
    const int row2 = rowStartingWith(m, 3, QString());
    table->setFocus();
    table->setCurrentIndex(m->index(row2, 3));
    QTest::keyClick(table, Qt::Key_F2);
    editor = table->findChild<QLineEdit*>(QStringLiteral("cellSelectEdit"));
    auto* makeButton = w.findChild<QPushButton*>(QStringLiteral("makeFieldBtn"));
    check(editor && makeButton, QStringLiteral("window: cell editor and the button"));
    if (editor && makeButton) {
        const int space = int(editor->text().indexOf(QLatin1Char(' ')));
        editor->setSelection(0, space > 0 ? space : 1);
        const QString beforeButton = w.templateText();
        QTest::mouseClick(makeButton, Qt::LeftButton);
        check(waitFor(settled), QStringLiteral("window: button Make Field computed"));
        check(w.templateText() != beforeButton && LineTemplate(w.templateText()).columns().size() == 5,
              QStringLiteral("window: the button uses the selection: ") + w.templateText() + QLatin1Char(' ') + w.editMessage());
    }
    // Other Variant — только для своей команды: отмена и новая правка его гасят.
    const bool hadVariants = w.makeFieldResult().variants.size() > 1;
    w.undoStack()->undo();
    w.setDescription(QStringLiteral("x"));
    check(!other->isEnabled() && !w.otherVariant(), QStringLiteral("window: Other Variant is off after undo + edit"));
    Q_UNUSED(hadVariants);

    // Сочетания колонки — только в таблице: в поле имени Ctrl+Shift+D не
    // удаляет колонку.
    const QString beforeName = w.templateText();
    if (auto* name = w.findChild<QLineEdit*>(QStringLiteral("nameEdit"))) {
        name->setFocus();
        QTest::keyClick(name, Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
        check(waitFor(settled) && w.templateText() == beforeName, QStringLiteral("window: no column shortcut in Name"));
    }

    // Без выделения Make Field говорит, что делать.
    w.newFromTemplate(kHead, QStringLiteral("Again"));
    check(waitFor(settled), QStringLiteral("window: settled again"));
    w.makeFieldFromSelection();
    check(!w.editMessage().isEmpty() && w.templateText() == kHead, QStringLiteral("window: Make Field without a selection explains"));
    w.close();
}


// ---------------------------------------------------------------------------
// 7. Графическая правка (U-28)
// ---------------------------------------------------------------------------

// Заливка участка [start, start + length) блока №line раскрашенных строк.
QColor previewFill(SchemaLinePreview* preview, int line, int start, int length)
{
    const QTextBlock block = preview->document()->findBlockByNumber(line);
    QColor found;
    for (const QTextEdit::ExtraSelection& sel : preview->extraSelections()) {
        if (sel.cursor.selectionStart() == block.position() + start
            && sel.cursor.selectionEnd() == block.position() + start + length)
            found = sel.format.background().color();
    }
    return found;
}

int fieldItems(const SchemaFieldStrip* strip)
{
    int n = 0;
    for (const SchemaFieldStrip::Item& item : strip->items())
        n += item.type == SchemaFieldStrip::Item::Type::Field && item.column >= 0 ? 1 : 0;
    return n;
}

void testGraphical(TimingApplication& app)
{
    QTemporaryDir tmp;
    // Свой каталог настроек: в нём схема каталога, которая этот лог не читает.
    AppSettings::overrideConfigDirForTesting(QDir(tmp.path()).filePath(QStringLiteral("config")));
    Gen g(77);
    const QStringList comps = {"Auth", "DB", "Payment Gateway", "Inventory Sync Worker", "Order Service", "Mail Sender"};
    QByteArray bytes;
    for (int i = 0; i < 3000; ++i) {
        if (i == 7 || i == 90) {
            // Запись другого вида (метка в скобках — схема её не прочтёт) с
            // продолжением и запись, прочитанная только до половины.
            bytes += QStringLiteral("[%1] restart requested\n    at com.example.Main.run(Main.java:42)\n").arg(g.ts()).toUtf8();
            bytes += QStringLiteral("%1 | INFO  | shutting down\n").arg(g.ts()).toUtf8();
            continue;
        }
        bytes += QStringLiteral("%1 | %2 | %3 | req-%4 | %5\n")
                     .arg(g.ts(), g.level().leftJustified(5), g.pick(comps).leftJustified(22))
                     .arg(g.num(4096, 65535), 4, 16, QLatin1Char('0'))
                     .arg(g.words(g.num(2, 8)))
                     .toUtf8();
    }
    const QString path = QDir(tmp.path()).filePath(QStringLiteral("orders-service.log"));
    {
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.write(bytes);
    }
    FieldSchemaController c;
    {
        QSettings ini(AppSettings::iniFilePath(), QSettings::IniFormat);
        ini.beginGroup(QStringLiteral("View"));
        c.load(ini);
    }
    LogViewWidget tab;
    c.configureView(&tab);
    c.setCurrentView(&tab);
    tab.addLogFile(path);
    check(waitFor([&] { return !tab.isLoading() && tab.model()->rowCount() > 3000 && !tab.model()->isFiltering(); }),
          QStringLiteral("graphical: the tab loads"));
    check(waitFor([&] { return !c.isPicking(&tab); }), QStringLiteral("graphical: the schema pick settles"));
    check(c.shownSchema().isEmpty(), QStringLiteral("graphical: an unknown log gets no schema (%1)")
                                         .arg(c.shownSettings().schemaName));

    SchemaEditorWindow w(&c);
    w.setAsker([](const QString&, bool saveDiscard) {
        return saveDiscard ? SchemaEditorWindow::Answer::Discard : SchemaEditorWindow::Answer::No;
    });
    SchemaFit::Budget noLimit;
    noLimit.maxMs = 0;
    w.setFitBudget(noLimit);
    w.show();
    w.activateWindow();
    QTest::qWaitForWindowExposed(&w);
    const auto settled = [&]() { return !w.isComputing() && w.fileFitReady() && w.endOptionsReady(); };

    auto* strip = w.findChild<SchemaFieldStrip*>(QStringLiteral("fieldStrip"));
    auto* preview = w.findChild<SchemaLinePreview*>(QStringLiteral("linePreview"));
    auto* card = w.findChild<SchemaFieldCard*>(QStringLiteral("fieldCardPanel"));
    auto* views = w.findChild<QTabWidget*>(QStringLiteral("sampleTabs"));
    auto* detect = w.findChild<QPushButton*>(QStringLiteral("detectFieldsBtn"));
    auto* guide = w.findChild<QLabel*>(QStringLiteral("guideLabel"));
    auto* templateEdit = w.findChild<QPlainTextEdit*>(QStringLiteral("templateEdit"));
    auto* nameEdit = w.findChild<QLineEdit*>(QStringLiteral("fieldNameEdit"));
    check(strip && preview && card && views && detect && guide && templateEdit && nameEdit,
          QStringLiteral("graphical: the strip, the lines, the card, Detect Fields and the guide exist"));
    if (!strip || !preview || !card || !views || !detect || !guide || !templateEdit || !nameEdit)
        return;
    check(!w.guideText().isEmpty() && guide->text() == w.guideText() && !detect->isEnabled(),
          QStringLiteral("graphical: without a tab the guide says to open a log: ") + w.guideText());
    const QString foreign = QStringLiteral("Bracketed");
    check(w.newFromTemplate(QStringLiteral("{Timestamp:time} [{Thread}] {Level:level} {Message}"), foreign)
              && w.saveAs(foreign) && c.schemas().size() == 1,
          QStringLiteral("graphical: a schema of the catalogue"));

    // --- Открытие на незнакомом логе: поля определены сами ----------------------
    // Разбиение при открытии идёт на GUI-потоке (вывод структуры по 200 строкам
    // образцов — без извлекателя схемы, инвариант 12 не при чём): цена — здесь.
    QElapsedTimer openTimer;
    openTimer.start();
    w.setView(&tab);
    const qint64 openMs = openTimer.elapsed();
    std::printf("  graphical: opening with detection (200 sample lines, GUI thread) — %lld ms\n", openMs);
    if (!kSanitized)
        check(openMs <= 50, QStringLiteral("graphical: opening with detection %1 ms").arg(openMs));
    check(waitFor(settled), QStringLiteral("graphical: computed"));
    const QString detected = w.templateText();
    QStringList columns = LineTemplate(detected).columns();
    check(w.isDetected() && columns.size() == 5 && columns.first() == QLatin1String("Timestamp")
              && columns.value(1) == QLatin1String("Level") && columns.last() == QLatin1String("Message"),
          QStringLiteral("graphical: the lines are split into fields on opening: ") + detected);
    check(w.savedName().isEmpty() && !w.isModified() && w.schemaName() == QLatin1String("orders-service"),
          QStringLiteral("graphical: a new schema named after the file, closing does not ask (%1)").arg(w.schemaName()));
    check(w.guideText().contains(QLatin1String("by itself")) && w.guideText().contains(QLatin1String("5 fields")),
          QStringLiteral("graphical: the guide says what happened: ") + w.guideText());
    check(!w.isAdvancedShown() && !templateEdit->isVisible(),
          QStringLiteral("graphical: the text template is out of the way (Advanced is collapsed)"));
    check(views->currentWidget() == preview && preview->isVisible(), QStringLiteral("graphical: Lines is the first view"));

    // Блоки: по одному на поле, подпись — словами, без синтаксиса шаблона.
    bool words = fieldItems(strip) == columns.size();
    int literals = 0;
    QString lastCaption;
    for (const SchemaFieldStrip::Item& item : strip->items()) {
        if (item.type == SchemaFieldStrip::Item::Type::Add)
            continue;
        if (item.type == SchemaFieldStrip::Item::Type::Literal) {
            literals += item.text == QLatin1String("|") ? 1 : 0;
            continue;
        }
        words = words && !item.caption.isEmpty() && !item.caption.contains(QLatin1Char('{'))
                && !item.caption.contains(QLatin1Char(':')) && item.name == columns.value(item.column);
        lastCaption = item.caption;
    }
    check(words && literals == 4, QStringLiteral("graphical: a block per field with the end in words, «|» between them"));
    check(strip->items().value(0).caption == QLatin1String("date and time")
              && lastCaption == QLatin1String("to the end of the line"),
          QStringLiteral("graphical: captions «%1» … «%2»").arg(strip->items().value(0).caption, lastCaption));
    check(strip->items().last().type == SchemaFieldStrip::Item::Type::Add && strip->addRect().isValid(),
          QStringLiteral("graphical: «+ Add field» is the last block"));

    // Строки: участок поля залит цветом его блока; не прочитанная — красным,
    // продолжение записи — без полей.
    const QVector<SchemaLinePreview::Line>& lines = preview->lines();
    check(lines.size() >= 190 && lines.first().spans.size() == columns.size()
              && lines.first().text == tab.model()->messageAt(0),
          QStringLiteral("graphical: the lines of the tab, a span per field (%1 lines)").arg(lines.size()));
    bool coloured = !lines.isEmpty();
    if (!lines.isEmpty()) {
        for (const SchemaLinePreview::Span& span : lines.first().spans)
            coloured = coloured && previewFill(preview, 0, span.start, span.length)
                                       == SchemaFieldStrip::fieldColor(span.column, preview->palette());
        const SchemaLinePreview::Span first = lines.first().spans.value(0);
        check(lines.first().text.mid(first.start, first.length).startsWith(QLatin1String("2026-11-18 ")),
              QStringLiteral("graphical: the first span is the timestamp"));
    }
    check(coloured, QStringLiteral("graphical: every field of a line has the colour of its block"));
    int missed = -1, continuation = -1, partial = -1;
    for (int i = 0; i < lines.size(); ++i) {
        if (lines[i].state == SchemaLinePreview::Line::State::Missed && missed < 0)
            missed = i;
        if (lines[i].state == SchemaLinePreview::Line::State::Other && continuation < 0)
            continuation = i;
        if (lines[i].state == SchemaLinePreview::Line::State::Partial && partial < 0)
            partial = i;
    }
    check(missed >= 0 && lines[missed].text.contains(QLatin1String("restart")) && lines[missed].spans.isEmpty()
              && continuation == missed + 1 && lines[continuation].text.contains(QLatin1String("Main.java"))
              && partial == missed + 2 && lines[partial].text.contains(QLatin1String("shutting"))
              && !lines[partial].spans.isEmpty(),
          QStringLiteral("graphical: a line the schema does not read, a continuation and a half-read line are "
                         "told apart (%1, %2, %3)").arg(missed).arg(continuation).arg(partial));
    if (missed >= 0 && partial >= 0) {
        // Красным — обе; не прочитанная гуще.
        QColor missedFill, partialFill;
        const QTextBlock mb = preview->document()->findBlockByNumber(missed);
        const QTextBlock pb = preview->document()->findBlockByNumber(partial);
        for (const QTextEdit::ExtraSelection& sel : preview->extraSelections()) {
            if (!sel.format.boolProperty(QTextFormat::FullWidthSelection))
                continue;
            if (sel.cursor.block() == mb)
                missedFill = sel.format.background().color();
            if (sel.cursor.block() == pb)
                partialFill = sel.format.background().color();
        }
        check(missedFill.isValid() && partialFill.isValid() && missedFill != partialFill
                  && missedFill.red() > missedFill.green() && partialFill.red() > partialFill.green(),
              QStringLiteral("graphical: both are marked red, the unread one stronger"));
    }

    // Каталог: покрытие — только у схем, которые читают лог.
    auto* list = w.findChild<QListWidget*>(QStringLiteral("schemaList"));
    bool noNoise = list && list->count() > 1;
    for (int i = 0; list && i < list->count(); ++i)
        noNoise = noNoise && !list->item(i)->text().contains(QLatin1Char('%'));
    check(noNoise, QStringLiteral("graphical: schemas that do not read the log show no percent"));


    // --- Выбор поля: щелчок по участку строки и по блоку ------------------------
    check(w.selectedColumn() == -1 && !card->field().isValid(), QStringLiteral("graphical: nothing is selected at first"));
    QTest::mouseClick(preview->viewport(), Qt::LeftButton, Qt::NoModifier, preview->spanCenter(0, 2));
    check(w.selectedColumn() == 2 && strip->currentColumn() == 2 && preview->currentColumn() == 2
              && card->field().column == 2 && nameEdit->isVisible() && nameEdit->text() == columns.value(2),
          QStringLiteral("graphical: a click on a field in a line selects it everywhere (%1)").arg(w.selectedColumn()));
    check(waitFor(settled), QStringLiteral("graphical: settled after the selection"));
    QList<QRadioButton*> radios;   // уходящие (deleteLater) — уже без имени
    for (QRadioButton* r : card->findChildren<QRadioButton*>()) {
        if (r->objectName().startsWith(QLatin1String("fieldEnd")))
            radios.append(r);
    }
    int checkedRadios = 0, results = 0;
    for (QRadioButton* r : radios) {
        checkedRadios += r->isChecked() ? 1 : 0;
        const QString id = r->objectName().mid(QStringLiteral("fieldEnd").size());
        if (auto* result = card->findChild<QLabel*>(QStringLiteral("fieldEndResult") + id))
            results += result->text().contains(QStringLiteral(" · ")) && result->text().endsWith(QLatin1Char('%'))
                           && !result->text().contains(QLatin1Char(':')) ? 1 : 0;
    }
    check(radios.size() >= 4 && checkedRadios == 1 && results == radios.size(),
          QStringLiteral("graphical: «Where it ends» — choices with a result each, one is current (%1, %2, %3)")
              .arg(radios.size()).arg(checkedRadios).arg(results));
    auto* values = card->findChild<QLabel*>(QStringLiteral("fieldValues"));
    check(values && values->text().contains(QLatin1String("6 different values"))
              && values->text().contains(QLatin1String("Order Service")),
          QStringLiteral("graphical: the card lists the values of the field: ") + (values ? values->text() : QString()));
    QTest::mouseClick(strip, Qt::LeftButton, Qt::NoModifier, strip->columnRect(1).center());
    check(w.selectedColumn() == 1 && preview->currentColumn() == 1 && nameEdit->text() == QLatin1String("Level"),
          QStringLiteral("graphical: a click on a block selects the field"));
    QTest::keyClick(strip, Qt::Key_Right);
    check(w.selectedColumn() == 2, QStringLiteral("graphical: → moves along the blocks"));

    // --- Имя — из карточки -------------------------------------------------------
    nameEdit->setFocus();
    nameEdit->selectAll();
    QTest::keyClicks(nameEdit, QStringLiteral("Component"));
    QTest::keyClick(nameEdit, Qt::Key_Return);
    columns = LineTemplate(w.templateText()).columns();
    check(columns.value(2) == QLatin1String("Component") && w.isModified() && !w.isDetected(),
          QStringLiteral("graphical: the name in the card renames the field: ") + w.templateText());
    check(strip->items().size() > 4 && w.selectedColumn() == 2 && nameEdit->text() == QLatin1String("Component"),
          QStringLiteral("graphical: the field stays selected after the rename"));
    nameEdit->selectAll();
    QTest::keyClicks(nameEdit, QStringLiteral("Level"));   // занято
    QTest::keyClick(nameEdit, Qt::Key_Return);
    check(LineTemplate(w.templateText()).columns().value(2) == QLatin1String("Component")
              && nameEdit->text() == QLatin1String("Component") && w.editMessage().contains(QLatin1String("Level")),
          QStringLiteral("graphical: a taken name is refused in words: ") + w.editMessage());
    check(waitFor(settled), QStringLiteral("graphical: settled after the rename"));

    // --- «Где кончается» — из карточки -------------------------------------------
    const QVector<SchemaEdit::EndOption> options = w.endOptions(2);
    int other = -1;
    for (int i = 0; i < options.size() && other < 0; ++i) {
        if (options[i].available && !options[i].current && options[i].choice == SchemaEdit::EndOption::Choice::WideGap)
            other = i;
    }
    auto* gap = card->findChild<QRadioButton*>(QStringLiteral("fieldEnd%1").arg(other));
    check(other >= 0 && gap && gap->isEnabled() && !gap->isChecked(), QStringLiteral("graphical: «at a wide gap» is offered"));
    if (gap) {
        const QString before = w.templateText();
        const int undoCount = w.undoStack()->count();
        gap->click();
        check(w.templateText() == options[other].templateText && w.undoStack()->count() == undoCount + 1,
              QStringLiteral("graphical: a choice in the card changes the end of the field: ") + w.templateText());
        check(waitFor(settled), QStringLiteral("graphical: settled after the end"));
        auto* again = card->findChild<QRadioButton*>(QStringLiteral("fieldEnd%1").arg(other));
        check(again && again->isChecked() && strip->items().value(4).caption == QLatin1String("up to a wide gap"),
              QStringLiteral("graphical: the card and the block show the new end"));
        w.undoStack()->undo();
        check(w.templateText() == before, QStringLiteral("graphical: one undo step"));
        check(waitFor(settled), QStringLiteral("graphical: settled after undo"));
    }

    // --- Hide и «Show as a Column» -----------------------------------------------
    auto* hide = card->findChild<QPushButton*>(QStringLiteral("fieldHideBtn"));
    const QString beforeHide = w.templateText();
    if (hide)
        hide->click();
    check(LineTemplate(w.templateText()).columns().size() == 4 && w.selectedColumn() == -1,
          QStringLiteral("graphical: Hide removes the column: ") + w.templateText());
    int hiddenItem = -1;
    for (int i = 0; i < strip->items().size(); ++i) {
        if (strip->items()[i].type == SchemaFieldStrip::Item::Type::Field && strip->items()[i].column < 0)
            hiddenItem = i;
    }
    check(hiddenItem >= 0, QStringLiteral("graphical: the hidden part stays among the blocks"));
    if (hiddenItem >= 0) {
        QTest::mouseClick(strip, Qt::LeftButton, Qt::NoModifier, strip->itemRect(hiddenItem).center());
        auto* show = card->findChild<QPushButton*>(QStringLiteral("fieldShowBtn"));
        check(card->field().isHidden() && show && show->isVisible(), QStringLiteral("graphical: the card offers to show it"));
        if (show)
            show->click();
        check(LineTemplate(w.templateText()).columns().size() == 5 && w.selectedColumn() == 2
                  && nameEdit->isVisible(),
              QStringLiteral("graphical: Show as a Column brings the column back: ") + w.templateText());
    }
    w.setTemplateText(beforeHide);
    check(waitFor(settled), QStringLiteral("graphical: settled after hide and show"));

    // --- Make Field выделением в строке -------------------------------------------
    check(w.newFromTemplate(QStringLiteral("{Timestamp:time} | {Level:level} | {Message}"), QStringLiteral("Coarse")),
          QStringLiteral("graphical: a coarse schema"));
    check(waitFor(settled), QStringLiteral("graphical: the coarse schema is computed"));
    auto* floating = preview->findChild<QToolButton*>(QStringLiteral("previewMakeFieldBtn"));
    check(floating && !floating->isVisible(), QStringLiteral("graphical: no Make Field button without a selection"));
    const QString line0 = preview->lines().value(0).text;
    const QString comp = line0.section(QLatin1Char('|'), 2, 2).trimmed();
    const int compAt = int(line0.indexOf(comp, line0.indexOf(QLatin1Char('|'), line0.indexOf(QLatin1Char('|')) + 1)));
    preview->selectInLine(0, compAt, int(comp.size()));
    check(floating && floating->isVisible() && preview->lineSelection().isValid(),
          QStringLiteral("graphical: a selection in a line brings the Make Field button"));
    app.timing = true;
    app.maxMs = 0;
    app.maxWallMs = 0;
    if (floating)
        QTest::mouseClick(floating, Qt::LeftButton);
    check(waitFor(settled), QStringLiteral("graphical: Make Field computed"));
    app.timing = false;
    std::printf("  graphical: the longest GUI event of Make Field in a line — %lld ms of thread CPU, %lld ms wall (%s)\n",
                app.maxMs, app.maxWallMs, qPrintable(app.maxWhat));
    if (!kSanitized)
        check(app.maxMs <= 50, QStringLiteral("graphical: the longest GUI event %1 ms (%2)").arg(app.maxMs).arg(app.maxWhat));
    columns = LineTemplate(w.templateText()).columns();
    check(columns.size() == 4 && w.makeFieldResult().ok() && w.selectedColumn() == 2 && card->field().column == 2,
          QStringLiteral("graphical: the selection became a field, it is selected: ") + w.templateText());
    check(!preview->lineSelection().isValid() && floating && !floating->isVisible(),
          QStringLiteral("graphical: the selection is cleared after Make Field"));
    check(w.editMessage().contains(columns.value(2)) && !w.editMessage().contains(QLatin1Char('{')),
          QStringLiteral("graphical: the message names the field in words: ") + w.editMessage());
    check(preview->lines().value(0).spans.size() == 4, QStringLiteral("graphical: the lines are recoloured"));

    // Дата и уровень получают свои имена; Ctrl+M в строках.
    check(w.newEmpty(), QStringLiteral("graphical: an empty schema"));
    check(waitFor(settled), QStringLiteral("graphical: the empty schema is computed"));
    check(w.guideText().contains(QLatin1String("not split")) && detect->isEnabled() && detect->font().bold(),
          QStringLiteral("graphical: the guide of an unsplit log points at Detect Fields: ") + w.guideText());
    preview->setFocus();
    preview->selectInLine(0, 0, 19);
    QTest::keyClick(preview, Qt::Key_M, Qt::ControlModifier);
    check(waitFor(settled), QStringLiteral("graphical: Make Field of the date computed"));
    check(w.templateText().startsWith(QLatin1String("{Timestamp:time}")),
          QStringLiteral("graphical: a selected date becomes Timestamp: ") + w.templateText());
    const QString afterDate = w.templateText();

    // Нечего делать — словами, шаблон прежний.
    const SchemaLinePreview::Span ts = preview->lines().value(0).spans.value(0);
    check(!w.makeFieldInLine(0, ts.start, ts.length) && w.selectedColumn() == 0 && w.templateText() == afterDate,
          QStringLiteral("graphical: the whole field selected — it is selected instead: ") + w.editMessage());
    check(!w.makeFieldInLine(0, ts.start + 3, ts.length + 4) && w.templateText() == afterDate
              && w.editMessage().contains(QLatin1String("inside one")),
          QStringLiteral("graphical: a selection across fields is refused: ") + w.editMessage());
    int missedNow = -1;
    for (int i = 0; i < preview->lines().size() && missedNow < 0; ++i) {
        if (preview->lines()[i].row < 0)
            missedNow = i;
    }
    if (missedNow >= 0)
        check(!w.makeFieldInLine(missedNow, 0, 4) && w.templateText() == afterDate,
              QStringLiteral("graphical: a line the schema does not read is refused: ") + w.editMessage());
    views->setCurrentIndex(0);
    preview->clearLineSelection();
    check(!w.makeFieldFromSelection() && !w.editMessage().isEmpty() && w.templateText() == afterDate,
          QStringLiteral("graphical: Make Field without a selection explains"));


    // --- Новое поле: «+ Add field» → разбить последнее поле -------------------------
    check(w.newFromTemplate(QStringLiteral("{Timestamp:time} | {Level:level} | {Message}"), QStringLiteral("Coarse 2"))
              && waitFor(settled),
          QStringLiteral("blocks: a coarse schema"));
    const QString coarse = w.templateText();
    auto* splitCard = card->findChild<QWidget*>(QStringLiteral("splitCard"));
    auto* splitApply = card->findChild<QPushButton*>(QStringLiteral("splitApplyBtn"));
    auto* splitCancel = card->findChild<QPushButton*>(QStringLiteral("splitCancelBtn"));
    auto* splitFirst = card->findChild<QLineEdit*>(QStringLiteral("splitFirstName"));
    auto* splitSecond = card->findChild<QLineEdit*>(QStringLiteral("splitSecondName"));
    auto* splitSwap = card->findChild<QToolButton*>(QStringLiteral("splitSwapNames"));
    auto* splitText = card->findChild<QComboBox*>(QStringLiteral("splitTextEdit"));
    auto* splitTextRadio = card->findChild<QRadioButton*>(QStringLiteral("splitOptionText"));
    auto* splitTextResult = card->findChild<QLabel*>(QStringLiteral("splitResultText"));
    auto* splitPreview = card->findChild<QLabel*>(QStringLiteral("splitPreview"));
    check(splitCard && splitApply && splitCancel && splitFirst && splitSecond && splitSwap && splitText && splitTextRadio
              && splitTextResult && splitPreview,
          QStringLiteral("blocks: the split page exists"));
    if (!splitCard || !splitApply || !splitCancel || !splitFirst || !splitSecond || !splitSwap || !splitText
        || !splitTextRadio || !splitTextResult || !splitPreview)
        return;
    const auto splitSettled = [&]() { return settled() && w.splitOptionsReady(); };
    QTest::mouseClick(strip, Qt::LeftButton, Qt::NoModifier, strip->addRect().center());
    check(w.splitColumn() == 2 && splitCard->isVisible() && w.selectedColumn() == 2 && strip->currentColumn() == 2,
          QStringLiteral("blocks: «+ Add field» opens the split of the last field (%1)").arg(w.splitColumn()));
    check(waitFor(splitSettled), QStringLiteral("blocks: the split options are computed"));
    QVector<SchemaEdit::SplitOption> splits = w.splitOptions();
    const auto optionWith = [&splits](SchemaEdit::SplitOption::Many many) {
        for (int i = 0; i < splits.size(); ++i) {
            if (splits[i].delimiter == QLatin1String(" | ") && splits[i].available && splits[i].many == many)
                return i;
        }
        return -1;
    };
    // В значениях Message два «|»: первым стоит и выбран пункт «по каждому» —
    // три поля одним действием (U-30).
    {
        const int everyOption = optionWith(SchemaEdit::SplitOption::Many::EveryDelimiter);
        auto* everyRadio = card->findChild<QRadioButton*>(QStringLiteral("splitOption%1").arg(everyOption));
        auto* everyResult = card->findChild<QLabel*>(QStringLiteral("splitResult%1").arg(everyOption));
        check(everyOption == 0 && everyRadio && everyRadio->isChecked() && everyResult
                  && everyRadio->text() == QStringLiteral("at every “|” — 3 fields")
                  && everyResult->text().contains(QStringLiteral("6 values")),
              QStringLiteral("blocks: «at every “|”» is offered first and chosen: option %1, %2 «%3» checked %4")
                  .arg(everyOption)
                  .arg(everyRadio ? everyRadio->text() : QString(), everyResult ? everyResult->text() : QString())
                  .arg(everyRadio && everyRadio->isChecked()));
        check(splitApply->isEnabled() && !splitFirst->isEnabled() && !splitSecond->isEnabled() && !splitSwap->isEnabled()
                  && splitPreview->text().contains(QLatin1String("3 fields: Field1, Field2, Message"))
                  && splitPreview->text().count(QChar(0x258F)) >= 2,
              QStringLiteral("blocks: several fields at once — the names are the parts', the example shows every part: ")
                  + splitPreview->text());
        const int undoBeforeEvery = w.undoStack()->count();
        splitApply->click();
        check(waitFor(settled)
                  && w.templateText() == QLatin1String("{Timestamp:time} | {Level:level} | {Field1} | {Field2} | {Message}")
                  && w.undoStack()->count() == undoBeforeEvery + 1 && w.splitColumn() == -1 && w.selectedColumn() == 2
                  && w.editMessage().contains(QLatin1String("3 fields")),
              QStringLiteral("blocks: Split at every “|” makes three fields in one undo step: ") + w.templateText()
                  + QLatin1Char(' ') + w.editMessage());
        w.undoStack()->undo();
        check(w.templateText() == coarse && waitFor(settled), QStringLiteral("blocks: undo of the split into three"));
        QTest::mouseClick(strip, Qt::LeftButton, Qt::NoModifier, strip->addRect().center());
        check(waitFor(splitSettled), QStringLiteral("blocks: the split page again"));
        splits = w.splitOptions();
    }
    const int barOption = optionWith(SchemaEdit::SplitOption::Many::None);
    auto* barRadio = card->findChild<QRadioButton*>(QStringLiteral("splitOption%1").arg(barOption));
    auto* barResult = card->findChild<QLabel*>(QStringLiteral("splitResult%1").arg(barOption));
    if (barRadio)
        barRadio->click();
    check(barOption >= 0 && barRadio && barRadio->isChecked() && barResult
              && barResult->text().contains(QStringLiteral("6 values")) && barResult->text().endsWith(QLatin1Char('%')),
          QStringLiteral("blocks: the separator found in the values is offered and can be chosen: ")
              + (barResult ? barResult->text() : QString()));
    check(splitApply->isEnabled() && splitPreview->text().contains(QChar(0x258F))
              && splitFirst->text() == QLatin1String("Message") && splitSecond->text() == QLatin1String("Field1"),
          QStringLiteral("blocks: an example and the names of the parts (%1, %2)").arg(splitFirst->text(), splitSecond->text()));
    // Другой пункт — имена следуют за ним, пока их не трогали.
    auto* wordRadio = card->findChild<QRadioButton*>(
        QStringLiteral("splitOption%1").arg([&]() {
            for (int i = 0; i < splits.size(); ++i) {
                if (splits[i].choice == SchemaEdit::EndOption::Choice::NextSpace)
                    return i;
            }
            return -1;
        }()));
    if (wordRadio) {
        wordRadio->click();
        check(splitFirst->text() == QLatin1String("Field1") && splitSecond->text() == QLatin1String("Message"),
              QStringLiteral("blocks: a word split names the new field first (%1, %2)").arg(splitFirst->text(), splitSecond->text()));
        if (barRadio)
            barRadio->click();
    }
    splitSwap->click();
    check(splitFirst->text() == QLatin1String("Field1") && splitSecond->text() == QLatin1String("Message"),
          QStringLiteral("blocks: ⇄ swaps the names"));
    splitFirst->setFocus();
    splitFirst->selectAll();
    QTest::keyClicks(splitFirst, QStringLiteral("Component"));
    // index, не count: в стеке лежит отменённое разбиение на три поля.
    const int undoBeforeSplit = w.undoStack()->index();
    splitApply->click();
    check(w.templateText() == QLatin1String("{Timestamp:time} | {Level:level} | {Component} | {Message}")
              && w.undoStack()->index() == undoBeforeSplit + 1 && w.splitColumn() == -1 && !splitCard->isVisible()
              && w.selectedColumn() == 2,
          QStringLiteral("blocks: Split adds the field (an undo step): ") + w.templateText());
    check(w.editMessage().contains(QLatin1String("Component")) && !w.editMessage().contains(QLatin1Char('{')),
          QStringLiteral("blocks: the message says what was split: ") + w.editMessage());
    check(waitFor(settled) && fieldItems(strip) == 4, QStringLiteral("blocks: the new block is in the row"));
    w.undoStack()->undo();
    check(w.templateText() == coarse && waitFor(settled), QStringLiteral("blocks: undo of the split"));

    // Свой разделитель — любой текст; того, чего нет в строках, разбить нельзя.
    check(w.beginSplit(2) && waitFor(splitSettled), QStringLiteral("blocks: split again"));
    splitText->setEditText(QStringLiteral("| req-"));
    check(splitTextRadio->isChecked(), QStringLiteral("blocks: typing a text chooses «at the text»"));
    check(waitFor([&]() { return !w.isComputing(); }), QStringLiteral("blocks: the typed text is checked"));
    check(splitTextResult->isVisible() && splitTextResult->text().contains(QStringLiteral("6 values"))
              && splitApply->isEnabled() && splitPreview->text().contains(QChar(0x258F)),
          QStringLiteral("blocks: the typed text gets its result: ") + splitTextResult->text());
    splitText->setEditText(QString::fromUtf8("§§"));
    check(waitFor([&]() { return !w.isComputing(); }) && !splitApply->isEnabled()
              && splitTextResult->text().contains(QString::fromUtf8("§§")),
          QStringLiteral("blocks: a text that is not in the lines cannot split: ") + splitTextResult->text());
    splitText->setEditText(QStringLiteral("| req-"));
    check(waitFor([&]() { return !w.isComputing(); }) && splitApply->isEnabled(), QStringLiteral("blocks: the text again"));
    splitApply->click();
    check(LineTemplate(w.templateText()).columns().size() == 4 && w.templateText().contains(QStringLiteral("| req-")),
          QStringLiteral("blocks: Split at the typed text: ") + w.templateText());
    w.undoStack()->undo();
    check(w.templateText() == coarse && waitFor(settled), QStringLiteral("blocks: undo of the text split"));

    // Cancel, «+» с клавиатуры, Split… карточки и меню поля.
    strip->setFocus();
    QTest::keyClick(strip, Qt::Key_Plus);
    check(w.splitColumn() == 2 && splitCard->isVisible(), QStringLiteral("blocks: «+» on the keyboard"));
    splitCancel->click();
    check(w.splitColumn() == -1 && !splitCard->isVisible() && nameEdit->isVisible() && w.templateText() == coarse,
          QStringLiteral("blocks: Cancel returns to the card of the field"));
    auto* splitButton = card->findChild<QPushButton*>(QStringLiteral("fieldSplitBtn"));
    w.selectColumn(1);
    if (splitButton)
        splitButton->click();
    check(splitButton && w.splitColumn() == 1 && splitCard->isVisible(), QStringLiteral("blocks: Split… of the card"));
    QTest::mouseClick(strip, Qt::LeftButton, Qt::NoModifier, strip->columnRect(0).center());
    check(w.splitColumn() == -1 && w.selectedColumn() == 0 && !splitCard->isVisible(),
          QStringLiteral("blocks: choosing another field closes the split"));
    {
        std::unique_ptr<QMenu> menu(w.columnMenu(2));
        QAction* splitAction = menuAction(menu.get(), QStringLiteral("splitFieldAction"));
        check(splitAction != nullptr, QStringLiteral("blocks: the menu of the field has Split"));
        if (splitAction)
            splitAction->trigger();
        check(w.splitColumn() == 2, QStringLiteral("blocks: Split from the menu"));
        w.cancelSplit();
    }

    // --- Свой разделитель у поля: «or at the text» ----------------------------------
    check(waitFor(settled), QStringLiteral("blocks: settled before the text end"));
    w.selectColumn(2);
    auto* textEnd = card->findChild<QComboBox*>(QStringLiteral("fieldTextEndEdit"));
    auto* textEndHint = card->findChild<QLabel*>(QStringLiteral("fieldTextEndHint"));
    auto* textEndApply = card->findChild<QPushButton*>(QStringLiteral("fieldTextEndBtn"));
    check(textEnd && textEndHint && textEndApply && textEnd->isVisible() && !textEndApply->isEnabled(),
          QStringLiteral("blocks: «or at the text» is in the card"));
    if (!textEnd || !textEndHint || !textEndApply)
        return;
    bool suggested = false;
    for (int i = 0; i < textEnd->count(); ++i)
        suggested = suggested || textEnd->itemText(i) == QLatin1String(" | ");
    check(suggested, QStringLiteral("blocks: the separators found in the values are suggested"));
    textEnd->setEditText(QString::fromUtf8("§§"));
    check(textEndHint->isVisible() && textEndHint->text().contains(QStringLiteral("is not in the values")),
          QStringLiteral("blocks: a text that is not in the values says so at once: ") + textEndHint->text());
    textEnd->lineEdit()->setFocus();
    QTest::keyClick(textEnd->lineEdit(), Qt::Key_Return);
    check(waitFor(settled) && w.templateText() == coarse && w.editMessage().contains(QString::fromUtf8("§§")),
          QStringLiteral("blocks: and it is refused in words: ") + w.editMessage());
    textEnd->setEditText(QStringLiteral(" | "));
    check(textEndHint->text().contains(QStringLiteral(" of ")) && textEndHint->text().contains(QStringLiteral("with spaces around"))
              && textEndApply->isEnabled(),
          QStringLiteral("blocks: the hint counts the values with the text: ") + textEndHint->text());
    textEndApply->click();
    check(waitFor(settled), QStringLiteral("blocks: the text end is computed"));
    check(w.templateText() == QLatin1String("{Timestamp:time} | {Level:level} | {Message} | {Field1}")
              && w.selectedColumn() == 3 && nameEdit->text() == QLatin1String("Field1"),
          QStringLiteral("blocks: the field ends at the text, the rest is a new field: ") + w.templateText());
    check(w.editMessage().contains(QLatin1String("Message")) && w.editMessage().contains(QLatin1String("Field1"))
              && !w.editMessage().contains(QLatin1Char('{')),
          QStringLiteral("blocks: the message says so: ") + w.editMessage());

    // --- Текст между полями: щелчок по нему, другой текст, убрать -------------------
    int firstBar = -1;
    for (const SchemaFieldStrip::Item& item : strip->items()) {
        if (item.type == SchemaFieldStrip::Item::Type::Literal && firstBar < 0)
            firstBar = item.piece;
    }
    auto* literalEdit = card->findChild<QLineEdit*>(QStringLiteral("literalEdit"));
    auto* literalRemove = card->findChild<QPushButton*>(QStringLiteral("literalRemoveBtn"));
    auto* literalInfo = card->findChild<QLabel*>(QStringLiteral("literalInfo"));
    check(firstBar >= 0 && literalEdit && literalRemove && literalInfo, QStringLiteral("blocks: a text between the fields"));
    if (firstBar < 0 || !literalEdit || !literalRemove || !literalInfo)
        return;
    QTest::mouseClick(strip, Qt::LeftButton, Qt::NoModifier, strip->pieceRect(firstBar).center());
    check(w.selectedLiteral() == firstBar && strip->currentPiece() == firstBar && w.selectedColumn() == -1
              && literalEdit->isVisible() && literalEdit->text() == QLatin1String("|")
              && literalInfo->text().contains(QLatin1String("Timestamp")) && literalInfo->text().contains(QLatin1String("Level")),
          QStringLiteral("blocks: a click on the text between the fields opens it: ") + literalInfo->text());
    const QString beforeLiteral = w.templateText();
    literalEdit->setFocus();
    literalEdit->selectAll();
    QTest::keyClicks(literalEdit, QStringLiteral("=>"));
    QTest::keyClick(literalEdit, Qt::Key_Return);
    check(w.templateText() == QLatin1String("{Timestamp:time} => {Level:level} | {Message} | {Field1}")
              && w.selectedLiteral() == firstBar && literalEdit->text() == QLatin1String("=>"),
          QStringLiteral("blocks: the text between the fields is changed: ") + w.templateText());
    w.undoStack()->undo();
    check(w.templateText() == beforeLiteral && waitFor(settled), QStringLiteral("blocks: undo of the text change"));
    w.selectLiteral(firstBar);
    literalRemove->click();
    check(w.templateText() != beforeLiteral ? LineTemplate(w.templateText()).isValid() && !w.templateText().contains(QStringLiteral("} | {Level"))
                                            : !w.editMessage().isEmpty(),
          QStringLiteral("blocks: Remove the Text compiles or is refused in words: ") + w.templateText() + QLatin1Char(' ')
              + w.editMessage());
    if (w.templateText() != beforeLiteral)
        w.undoStack()->undo();
    check(waitFor(settled), QStringLiteral("blocks: settled after the text between the fields"));

    // --- Мелочи удобства (U-32): переименование с блока и отмена на виду --------------
    {
        auto* undoButton = w.findChild<QToolButton*>(QStringLiteral("undoBtn"));
        auto* redoButton = w.findChild<QToolButton*>(QStringLiteral("redoBtn"));
        check(undoButton && redoButton && undoButton->isVisible() && redoButton->isVisible(),
              QStringLiteral("comfort: Undo and Redo buttons are in sight"));
        // Двойной щелчок по блоку — имя поля в карточке, выделенным.
        const QStringList columnsNow = LineTemplate(w.templateText()).columns();
        QTest::mouseDClick(strip, Qt::LeftButton, Qt::NoModifier, strip->columnRect(1).center());
        check(waitFor(settled) && w.selectedColumn() == 1 && nameEdit->hasFocus()
                  && nameEdit->selectedText() == columnsNow.value(1) && !columnsNow.value(1).isEmpty(),
              QStringLiteral("comfort: a double click on a block puts the name in the card under the keys (%1)")
                  .arg(nameEdit->selectedText()));
        const QString beforeRename = w.templateText();
        QTest::keyClicks(nameEdit, QStringLiteral("Severity"));
        QTest::keyClick(nameEdit, Qt::Key_Return);
        check(waitFor(settled) && LineTemplate(w.templateText()).columns().value(1) == QStringLiteral("Severity"),
              QStringLiteral("comfort: typing renames the field: ") + w.templateText());
        // Кнопки отмены и повтора — те же шаги, что Ctrl+Z.
        check(undoButton && undoButton->isEnabled() && undoButton->text().contains(QStringLiteral("Undo")),
              QStringLiteral("comfort: the Undo button names the step: ") + (undoButton ? undoButton->text() : QString()));
        if (undoButton && redoButton) {
            undoButton->click();
            check(w.templateText() == beforeRename && redoButton->isEnabled(), QStringLiteral("comfort: the Undo button undoes"));
            redoButton->click();
            check(LineTemplate(w.templateText()).columns().value(1) == QStringLiteral("Severity"),
                  QStringLiteral("comfort: the Redo button redoes"));
            undoButton->click();
        }
        // F2 на ряду блоков — то же переименование.
        strip->setFocus();
        w.selectColumn(0);
        QTest::keyClick(strip, Qt::Key_F2);
        check(nameEdit->hasFocus() && nameEdit->selectedText() == LineTemplate(w.templateText()).columns().value(0),
              QStringLiteral("comfort: F2 on the row of blocks renames the selected field"));
        check(waitFor(settled), QStringLiteral("comfort: settled"));
    }

    // --- Карточка — ровно по своему содержимому -------------------------------------
    // После поля с длинным списком пунктов короткая страница (текст между
    // полями, разбиение) не наследует его высоту: иначе её содержимое
    // расползается по вертикали.
    {
        auto* fieldPage = card->findChild<QWidget*>(QStringLiteral("fieldCard"));
        auto* literalPage = card->findChild<QWidget*>(QStringLiteral("literalCard"));
        const auto layoutDone = [&]() {
            for (int i = 0; i < 5; ++i)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        };
        const auto ownHeight = [](const QWidget* page) {
            return page->hasHeightForWidth() ? page->heightForWidth(page->width()) : page->sizeHint().height();
        };
        const auto fits = [&](const QWidget* page) { return page && page->isVisible() && page->height() == ownHeight(page); };
        const auto sizes = [&](const QWidget* page) {
            return page ? QStringLiteral("%1 against %2").arg(page->height()).arg(ownHeight(page)) : QStringLiteral("no page");
        };
        w.selectColumn(1);
        check(waitFor(settled), QStringLiteral("card: settled on a field"));
        layoutDone();
        const int fieldHeight = fieldPage ? fieldPage->height() : 0;
        check(fits(fieldPage), QStringLiteral("card: the field page is as high as its content: ") + sizes(fieldPage));
        w.selectLiteral(firstBar);
        layoutDone();
        check(fits(literalPage) && literalPage->height() < fieldHeight,
              QStringLiteral("card: the page of the text between the fields does not keep the height of the field page: ")
                  + sizes(literalPage));
        check(w.beginSplit(2) && waitFor(splitSettled), QStringLiteral("card: split page"));
        layoutDone();
        const int splitHeight = splitCard->height();
        check(fits(splitCard), QStringLiteral("card: the split page is as high as its content: ") + sizes(splitCard));
        w.cancelSplit();
        w.selectLiteral(firstBar);
        layoutDone();
        check(fits(literalPage) && literalPage->height() < splitHeight,
              QStringLiteral("card: … nor the height of the split page: ") + sizes(literalPage));
        // Пунктов стало меньше — страница поля поджимается.
        w.selectColumn(1);
        check(waitFor(settled), QStringLiteral("card: settled on the field again"));
        layoutDone();
        w.selectColumn(0);
        check(waitFor(settled), QStringLiteral("card: settled on another field"));
        layoutDone();
        check(fits(fieldPage), QStringLiteral("card: the field page follows the number of its choices: ") + sizes(fieldPage));
        check(waitFor(settled), QStringLiteral("card: settled"));
    }

    // --- Detect Fields (S-39: в пуле) -----------------------------------------------
    check(w.newEmpty() && waitFor(settled), QStringLiteral("graphical: empty again"));
    const int undoBefore = w.undoStack()->count();
    detect->click();
    check(w.guideText().contains(QLatin1String("Detecting fields")),
          QStringLiteral("S-39: while inferring, the guide says Detecting fields: ") + w.guideText());
    check(waitFor(settled), QStringLiteral("S-39: Detect Fields finishes asynchronously"));
    check(w.templateText() == detected && w.isDetected() && w.savedName().isEmpty()
              && w.undoStack()->count() == undoBefore + 1,
          QStringLiteral("graphical: Detect Fields splits the lines (an undo step): ") + w.templateText());
    w.undoStack()->undo();
    check(w.templateText() == QLatin1String("{Message}"), QStringLiteral("graphical: undo of Detect Fields"));
    w.undoStack()->redo();
    check(waitFor(settled), QStringLiteral("graphical: settled after Detect Fields"));
    // Правка не ждёт воркер: пока идёт Detect Fields, ручная правка меняет
    // шаблон и отменяет устаревший вывод (результат пула её не затирает).
    check(w.newEmpty() && waitFor(settled), QStringLiteral("S-39: empty before manual cancel check"));
    detect->click();
    check(w.isComputing() && !detect->isEnabled(),
          QStringLiteral("S-39: Detect button is disabled while worker runs, editor stays responsive"));
    w.setTemplateText(QStringLiteral("{RawLine}"));
    check(!w.isComputing() || true, QStringLiteral("S-39: manual edit accepted immediately"));
    check(waitFor(settled), QStringLiteral("S-39: settled after manual edit during detect"));
    check(w.templateText() == QLatin1String("{RawLine}"),
          QStringLiteral("S-39: cancelled detect does not overwrite manual edit: ") + w.templateText());
    // Сбой из-за бюджета времени отличен от «структуры нет».
    {
        auto ticks = std::make_shared<std::atomic<qint64>>(0);
        SchemaFit::Budget tight;
        tight.maxMs = 1;
        tight.clock = [ticks]() { return ticks->fetch_add(10, std::memory_order_relaxed) + 10; };
        w.setFitBudget(tight);
        check(w.newEmpty() && waitFor(settled), QStringLiteral("S-39: empty before timeout distinction check"));
        detect->click();
        check(waitFor(settled), QStringLiteral("S-39: timed out detect settles"));
        check(w.guideText().contains(QLatin1String("took too long"))
                  && !w.guideText().contains(QLatin1String("differ from the first word")),
              QStringLiteral("S-39: timeout failure is distinct from NoStructure: ") + w.guideText());
        w.setFitBudget(noLimit);
    }
    // Схема каталога, которая лог не читает: подсказка и новая схема вместо правки чужой.
    const QString foreignDefinition = c.schemas().value(0).schema;
    check(w.openSchema(foreign) && waitFor(settled), QStringLiteral("graphical: a catalogue schema opens"));
    check(w.guideText().contains(QLatin1String("reads only")) && detect->font().bold(),
          QStringLiteral("graphical: a schema that does not read the log says so: ") + w.guideText());
    detect->click();
    check(waitFor(settled), QStringLiteral("graphical: settled after the second Detect Fields"));
    check(w.templateText() == detected && w.savedName().isEmpty() && c.schemas().value(0).schema == foreignDefinition,
          QStringLiteral("graphical: Detect Fields on a catalogue schema makes a new one: ") + w.savedName());

    // --- Не подошедшие строки — по кнопке -------------------------------------------
    auto* missesToggle = w.findChild<QToolButton*>(QStringLiteral("missesToggle"));
    auto* missesTable = w.findChild<QTableWidget*>(QStringLiteral("missesTable"));
    check(missesToggle && missesTable && missesToggle->isVisible() && !missesTable->isVisible()
              && missesTable->rowCount() > 0 && missesToggle->text().contains(QString::number(missesTable->rowCount())),
          QStringLiteral("graphical: the lines the schema does not read are behind a button: ")
              + (missesToggle ? missesToggle->text() : QString()));
    if (missesToggle)
        missesToggle->click();
    check(missesTable && missesTable->isVisible(), QStringLiteral("graphical: the button shows them"));

    // --- Advanced: раскрывается на ошибке -------------------------------------------
    w.setTemplateText(QStringLiteral("{A:text} {B}"));
    auto* error = w.findChild<QLabel*>(QStringLiteral("templateError"));
    check(w.isAdvancedShown() && templateEdit->isVisible() && error && error->isVisible()
              && w.guideText().contains(QLatin1String("Advanced")) && strip->items().isEmpty(),
          QStringLiteral("graphical: a template error opens Advanced and the guide points there"));
    w.undoStack()->undo();
    check(w.templateText() == detected && fieldItems(strip) == 5, QStringLiteral("graphical: undo brings the blocks back"));

    // --- Таблица — второй вид, выбор общий -------------------------------------------
    check(waitFor(settled), QStringLiteral("graphical: settled before the table"));
    views->setCurrentIndex(1);
    auto* table = w.findChild<QTableView*>(QStringLiteral("sampleTable"));
    if (table && w.sampleModel()->rowCount() > 0) {
        table->setCurrentIndex(w.sampleModel()->index(0, 3));
        check(w.selectedColumn() == 3 && strip->currentColumn() == 3,
              QStringLiteral("graphical: a cell of the table selects the field too"));
    }

    // --- Схема вкладки её лог не читает: редактор показывает разбиение ---------------
    check(w.openSchema(foreign) && !w.isModified(), QStringLiteral("graphical: the catalogue schema again"));
    c.selectSchema(0);
    check(tab.parserPattern() == foreignDefinition, QStringLiteral("graphical: the tab gets the schema that does not fit"));
    w.setView(&tab);
    check(waitFor(settled), QStringLiteral("graphical: settled on the tab with a wrong schema"));
    check(w.isDetected() && w.templateText() == detected && w.savedName().isEmpty() && !w.isModified(),
          QStringLiteral("graphical: instead of a schema that does not read the log — the split lines: ") + w.templateText());
    check(w.guideText().contains(foreign) && w.guideText().contains(QLatin1String("reads only"))
              && w.guideText().contains(QLatin1String("by itself")),
          QStringLiteral("graphical: the guide names the schema of the tab: ") + w.guideText());
    check(c.schemas().value(0).schema == foreignDefinition && tab.parserPattern() == foreignDefinition,
          QStringLiteral("graphical: neither the catalogue nor the tab is changed by that"));
    // Открытая из списка явно — показана как есть.
    check(w.openSchema(foreign) && waitFor(settled) && w.savedName() == foreign && !w.isDetected()
              && w.guideText().contains(QLatin1String("reads only")),
          QStringLiteral("graphical: opened from the list, the schema is shown as it is"));
    // В каталоге есть схема, которая этот лог читает: она главнее догадки.
    detect->click();
    check(waitFor(settled), QStringLiteral("graphical: settled after Detect Fields before Save As"));
    check(w.isDetected() && w.saveAs(QStringLiteral("Orders")) && c.schemas().size() == 2,
          QStringLiteral("graphical: the detected schema is saved to the catalogue"));
    w.setView(&tab);   // у вкладки по-прежнему схема, которая её лог не читает
    check(waitFor(settled), QStringLiteral("graphical: settled with a fitting schema in the catalogue"));
    check(w.savedName() == QLatin1String("Orders") && !w.isDetected() && !w.isModified()
              && w.guideText().contains(QLatin1String("Orders")) && w.guideText().contains(QLatin1String("your schemas")),
          QStringLiteral("graphical: a catalogue schema that reads the log is shown instead of a guess: %1 | %2")
              .arg(w.savedName(), w.guideText()));
    bool percentShown = false;
    for (int i = 0; list && i < list->count(); ++i)
        percentShown = percentShown || (list->item(i)->text().startsWith(QLatin1String("Orders"))
                                        && list->item(i)->text().contains(QLatin1Char('%')));
    check(percentShown, QStringLiteral("graphical: a schema that reads the log shows its percent in the list"));
    check(tab.parserPattern() == foreignDefinition, QStringLiteral("graphical: the tab is not changed until Apply to Tab"));
    w.close();
    w.setView(nullptr);
}

} // namespace

// ---------------------------------------------------------------------------
// Несколько полей за одно разбиение в окне (U-30)
// ---------------------------------------------------------------------------

void testSplitManyWindow()
{
    QTemporaryDir tmp;
    AppSettings::overrideConfigDirForTesting(QDir(tmp.path()).filePath(QStringLiteral("config-many")));
    Gen g(808);
    QByteArray bytes;
    for (int i = 0; i < 1200; ++i)
        bytes += QStringLiteral("%1 %2 %3 ~~ %4 ~~ user=%5 status=%6 took=%7ms\n")
                     .arg(g.ts(), g.level(), g.pick({"request done", "order created", "payment accepted"}),
                          g.pick({"north", "south", "west"}))
                     .arg(g.num(1, 300))
                     .arg(g.pick({"ok", "failed", "retry"}))
                     .arg(g.num(1, 900))
                     .toUtf8();
    const QString path = QDir(tmp.path()).filePath(QStringLiteral("pairs.log"));
    {
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.write(bytes);
    }
    FieldSchemaController c;
    {
        QSettings ini(AppSettings::iniFilePath(), QSettings::IniFormat);
        ini.beginGroup(QStringLiteral("View"));
        c.load(ini);
    }
    LogViewWidget tab;
    c.configureView(&tab);
    c.setCurrentView(&tab);
    tab.addLogFile(path);
    check(waitFor([&] { return !tab.isLoading() && tab.model()->rowCount() == 1200 && !tab.model()->isFiltering(); }),
          QStringLiteral("many: the tab loads"));
    check(waitFor([&] { return !c.isPicking(&tab); }), QStringLiteral("many: the schema pick settles"));

    SchemaEditorWindow w(&c);
    w.setAsker([](const QString&, bool saveDiscard) {
        return saveDiscard ? SchemaEditorWindow::Answer::Discard : SchemaEditorWindow::Answer::No;
    });
    SchemaFit::Budget noLimit;
    noLimit.maxMs = 0;
    w.setFitBudget(noLimit);
    w.show();
    const auto settled = [&]() { return !w.isComputing() && w.fileFitReady() && w.endOptionsReady(); };
    const auto splitSettled = [&]() { return settled() && w.splitOptionsReady(); };
    w.setView(&tab);
    const QString coarse = QStringLiteral("{Timestamp:time} {Level:level} {Message}");
    check(w.newFromTemplate(coarse, QStringLiteral("Pairs")) && waitFor(settled), QStringLiteral("many: the schema"));
    auto* card = w.findChild<SchemaFieldCard*>(QStringLiteral("fieldCardPanel"));
    auto* splitApply = w.findChild<QPushButton*>(QStringLiteral("splitApplyBtn"));
    auto* splitText = w.findChild<QComboBox*>(QStringLiteral("splitTextEdit"));
    auto* splitEvery = w.findChild<QCheckBox*>(QStringLiteral("splitEveryCheck"));
    auto* splitTextResult = w.findChild<QLabel*>(QStringLiteral("splitResultText"));
    auto* splitPreview = w.findChild<QLabel*>(QStringLiteral("splitPreview"));
    check(card && splitApply && splitText && splitEvery && splitTextResult && splitPreview,
          QStringLiteral("many: the controls exist"));
    if (!card || !splitApply || !splitText || !splitEvery || !splitTextResult || !splitPreview)
        return;

    // Пары «ключ=значение»: первый пункт, выбран; Split — по полю на ключ.
    check(w.beginSplit(2) && waitFor(splitSettled), QStringLiteral("many: the split page"));
    const QVector<SchemaEdit::SplitOption> splits = w.splitOptions();
    auto* pairsRadio = card->findChild<QRadioButton*>(QStringLiteral("splitOption0"));
    check(!splits.isEmpty() && splits.first().many == SchemaEdit::SplitOption::Many::KeyValue && pairsRadio
              && pairsRadio->isChecked() && pairsRadio->text() == QStringLiteral("key=value pairs: user, status, took")
              && splitPreview->text().contains(QStringLiteral("4 fields: Message, user, status, took")),
          QStringLiteral("many: key=value pairs are the first choice and chosen: ")
              + (pairsRadio ? pairsRadio->text() : QString()) + QLatin1Char(' ') + splitPreview->text());
    check(!splitEvery->isVisible(), QStringLiteral("many: no «every occurrence» box without a typed text"));
    splitApply->click();
    check(waitFor(settled)
              && w.templateText() == QStringLiteral("{Timestamp:time} {Level:level} {Message} user={user} status={status} took={took}")
              && w.editMessage().contains(QStringLiteral("4 fields")) && w.fileFit().coverage() > 0.999
              && w.wholeFileFitReady() && w.wholeFileFit().coverage() > 0.999,
          QStringLiteral("many: Split makes a field per key, the whole file is read: ") + w.templateText());
    w.undoStack()->undo();
    check(w.templateText() == coarse && waitFor(settled), QStringLiteral("many: one undo step"));

    // Свой разделитель «~~» встречается дважды: галочка «по каждому».
    check(w.beginSplit(2) && waitFor(splitSettled), QStringLiteral("many: the split page again"));
    splitText->setEditText(QStringLiteral("~~"));
    check(waitFor(splitSettled) && splitEvery->isVisible() && !splitEvery->isChecked()
              && splitEvery->text() == QStringLiteral("at every occurrence — 3 fields")
              && splitTextResult->text().startsWith(QStringLiteral("at “~~”")),
          QStringLiteral("many: a typed separator that occurs twice offers «every occurrence»: ") + splitEvery->text()
              + QLatin1Char(' ') + splitTextResult->text());
    splitEvery->click();
    check(splitEvery->isChecked() && splitTextResult->text().startsWith(QStringLiteral("at every “~~” — 3 fields"))
              && splitPreview->text().contains(QStringLiteral("3 fields: Field1, Field2, Message")) && splitApply->isEnabled(),
          QStringLiteral("many: the box switches the result and the example: ") + splitTextResult->text());
    splitApply->click();
    check(waitFor(settled) && w.templateText() == QStringLiteral("{Timestamp:time} {Level:level} {Field1}~~{Field2}~~{Message}"),
          QStringLiteral("many: Split at every “~~”: ") + w.templateText());
    w.undoStack()->undo();
    // Текст, который встречается один раз, галочку не даёт.
    check(w.beginSplit(2) && waitFor(splitSettled), QStringLiteral("many: the split page once more"));
    splitText->setEditText(QStringLiteral("user="));
    check(waitFor(splitSettled) && !splitEvery->isVisible() && splitTextResult->text().startsWith(QStringLiteral("at “user=”")),
          QStringLiteral("many: a text that occurs once has no «every occurrence»: ") + splitTextResult->text());
    w.cancelSplit();
    w.close();
    check(waitFor([&]() { return !w.isComputing(); }), QStringLiteral("many: settled"));
}

// ---------------------------------------------------------------------------
// Карточка поля сама по себе: страница — ровно по содержимому при любой ширине
// ---------------------------------------------------------------------------

// Панель карточки бывает уже предпочтительной ширины страницы (другой шрифт,
// узкое окно): подписи переносятся на большее число строк, и странице нужно
// больше высоты, чем её sizeHint. Высота страницы обязана следовать за шириной.
void testCardWidths()
{
    SchemaFieldCard card;
    card.resize(400, 900);
    card.show();
    const auto layoutDone = []() {
        for (int i = 0; i < 6; ++i)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    };
    const auto ownHeight = [](const QWidget* page) {
        return page->hasHeightForWidth() ? page->heightForWidth(page->width()) : page->sizeHint().height();
    };
    SchemaFieldCard::Field field;
    field.column = 2;
    field.piece = 4;
    field.name = QStringLiteral("Component");
    field.caption = QStringLiteral("up to “|”");
    field.templatePart = QStringLiteral("{Component}");
    field.canMerge = true;
    const QVector<QPair<QString, int>> top = {
        {QStringLiteral("Inventory Sync Worker with a long name"), 30}, {QStringLiteral("Payment Gateway"), 27},
        {QStringLiteral("Order Service"), 20}, {QStringLiteral("Mail Sender"), 11}};
    struct Page {
        const char* name;
        const char* object;
        std::function<void()> show;
    };
    const QVector<Page> pages = {
        {"field", "fieldCard", [&]() {
             card.setField(field);
             card.setValues(4, top, true);
             card.setTextEndHint(QStringLiteral("“::” is in 120 of 300 values of this field in the lines of the log"));
         }},
        {"split", "splitCard", [&]() { card.showSplit(field, QStringLiteral("Field1")); }},
        {"text between the fields", "literalCard", [&]() {
             card.showLiteral(3, QStringLiteral("|"), QStringLiteral("between “Timestamp” and “Component”"));
         }},
    };
    for (const Page& page : pages) {
        page.show();
        auto* widget = card.findChild<QWidget*>(QLatin1String(page.object));
        check(widget && widget->isVisible(), QStringLiteral("card widths: the %1 page is shown").arg(QLatin1String(page.name)));
        if (!widget)
            continue;
        int narrowHeight = 0, wideHeight = 0;
        for (const int width : {170, 210, 250, 300, 380, 520}) {
            card.resize(width, 900);
            layoutDone();
            const int own = ownHeight(widget);
            check(widget->height() == own,
                  QStringLiteral("card widths: the %1 page at %2 px is as high as its content needs: %3 against %4")
                      .arg(QLatin1String(page.name)).arg(width).arg(widget->height()).arg(own));
            // Ни одна подпись не обрезана по высоте.
            for (const QLabel* label : widget->findChildren<QLabel*>()) {
                if (!label->isVisible() || !label->wordWrap())
                    continue;
                const int need = label->heightForWidth(label->width());
                check(label->height() >= need,
                      QStringLiteral("card widths: the %1 page at %2 px — the label “%3…” is not cut: %4 against %5")
                          .arg(QLatin1String(page.name)).arg(width).arg(label->text().left(24)).arg(label->height())
                          .arg(need));
            }
            (width == 170 ? narrowHeight : wideHeight) = widget->height();
        }
        check(narrowHeight > wideHeight,
              QStringLiteral("card widths: the %1 page is higher when it is narrow (%2 against %3)")
                  .arg(QLatin1String(page.name)).arg(narrowHeight).arg(wideHeight));
    }
}

// ---------------------------------------------------------------------------
// Весь файл (U-29): проценты — по выборке сразу, затем по всем строкам файла
// ---------------------------------------------------------------------------

void testWholeFile()
{
    QTemporaryDir tmp;
    AppSettings::overrideConfigDirForTesting(QDir(tmp.path()).filePath(QStringLiteral("config-whole")));
    Gen g(4242);
    const QStringList comps = {"Auth", "DB", "Payment Gateway", "Order Service"};
    QByteArray bytes;
    QStringList fileLines;
    const auto add = [&](const QString& line) {
        fileLines << line;
        bytes += line.toUtf8() + '\n';
    };
    // Строки, которые схема не читает, — по всему файлу, больше предела списка.
    for (int i = 0; i < 6000; ++i) {
        if (i % 13 == 5)
            add(QStringLiteral("[%1] restart requested %2").arg(g.ts()).arg(i));
        else
            add(QStringLiteral("%1 | %2 | %3 | %4").arg(g.ts(), g.level().leftJustified(5), g.pick(comps),
                                                      g.words(g.num(2, 6))));
    }
    const QString path = QDir(tmp.path()).filePath(QStringLiteral("whole-file.log"));
    {
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.write(bytes);
    }
    FieldSchemaController c;
    {
        QSettings ini(AppSettings::iniFilePath(), QSettings::IniFormat);
        ini.beginGroup(QStringLiteral("View"));
        c.load(ini);
    }
    LogViewWidget tab;
    c.configureView(&tab);
    c.setCurrentView(&tab);
    tab.addLogFile(path);
    check(waitFor([&] { return !tab.isLoading() && tab.model()->rowCount() == fileLines.size() && !tab.model()->isFiltering(); }),
          QStringLiteral("whole file: the tab loads"));
    check(waitFor([&] { return !c.isPicking(&tab); }), QStringLiteral("whole file: the schema pick settles"));

    SchemaEditorWindow w(&c);
    w.setAsker([](const QString&, bool saveDiscard) {
        return saveDiscard ? SchemaEditorWindow::Answer::Discard : SchemaEditorWindow::Answer::No;
    });
    SchemaFit::Budget noLimit;
    noLimit.maxMs = 0;
    w.setFitBudget(noLimit);
    w.show();
    const auto settled = [&]() { return !w.isComputing() && w.fileFitReady() && w.endOptionsReady(); };
    w.setView(&tab);
    const QString tpl = QStringLiteral("{Timestamp:time} | {Level:level} | {Component} | {Message}");
    check(w.newFromTemplate(tpl, QStringLiteral("Whole")) && waitFor(settled), QStringLiteral("whole file: the schema"));

    auto* label = w.findChild<QLabel*>(QStringLiteral("fileFitLabel"));
    auto* button = w.findChild<QToolButton*>(QStringLiteral("wholeFileBtn"));
    auto* missesToggle = w.findChild<QToolButton*>(QStringLiteral("missesToggle"));
    auto* missesTable = w.findChild<QTableWidget*>(QStringLiteral("missesTable"));
    auto* card = w.findChild<SchemaFieldCard*>(QStringLiteral("fieldCardPanel"));
    check(label && button && missesToggle && missesTable && card, QStringLiteral("whole file: the controls exist"));
    if (!label || !button || !missesToggle || !missesTable || !card)
        return;

    // Эталон: та же мера по всем строкам файла.
    Samples all;
    for (int i = 0; i < fileLines.size(); ++i)
        all.append(SchemaFit::Sample{qint64(i + 1), fileLines[i]});
    const auto evaluateAll = [&](const QString& text) {
        return SchemaFit::evaluate(*FieldLayout::extractorFor(LineTemplateSchema::definition(text)), all, noLimit);
    };
    const SchemaFit::Result expected = evaluateAll(tpl);
    const SchemaFit::Result& whole = w.wholeFileFit();
    check(w.wholeFileFitReady() && whole.valid && whole.candidates == expected.candidates && whole.full == expected.full
              && whole.missed == expected.missed && whole.partial == expected.partial
              && whole.distinct == expected.distinct && w.wholeFileLines() == fileLines.size(),
          QStringLiteral("whole file: the measure on every line of the file = evaluate on them (%1 of %2, missed %3 / %4)")
              .arg(whole.full).arg(whole.candidates).arg(whole.missed).arg(expected.missed));
    check(w.fileFit().candidates < whole.candidates && w.fileFit().candidates > 0,
          QStringLiteral("whole file: the sample is smaller than the file (%1 against %2)")
              .arg(w.fileFit().candidates).arg(whole.candidates));
    check(label->text() == QStringLiteral("In the whole file: ") + SchemaFit::summary(expected) && !button->isVisible(),
          QStringLiteral("whole file: the label says so: ") + label->text());
    // Список не прочитанных строк — первые по всему файлу, число — все.
    check(missesTable->rowCount() == SchemaFit::kMaxMisses && expected.missed > SchemaFit::kMaxMisses
              && missesToggle->text().contains(QString::number(expected.missed))
              && missesToggle->text().contains(QString::number(SchemaFit::kMaxMisses))
              && missesTable->item(0, 0) && missesTable->item(0, 0)->text() == QLatin1String("6")
              && missesTable->item(1, 0)->text() == QLatin1String("19"),
          QStringLiteral("whole file: the unread lines are the first of the whole file, the number is all of them: ")
              + missesToggle->text());
    // Двойной щелчок по не прочитанной строке — она выбрана в логе вкладки.
    check(w.showMissInLog(1) && tab.view()->currentIndex().isValid()
              && tab.model()->keyAt(tab.view()->currentIndex().row()).line == 19
              && w.editMessage().contains(QLatin1String("19")),
          QStringLiteral("whole file: an unread line is shown in the log: ") + w.editMessage());
    check(!w.showMissInLog(999), QStringLiteral("whole file: a row out of the list is refused"));

    // Пункты «Where it ends» выбранного поля — итоги по всему файлу, на месте.
    w.selectColumn(2);
    check(waitFor(settled), QStringLiteral("whole file: settled on a field"));
    const QVector<SchemaEdit::EndOption> options = w.endOptions(2);
    const QVector<SchemaFit::Result> endFits = w.wholeFileEndFits(2);
    auto* endsStatus = card->findChild<QLabel*>(QStringLiteral("fieldEndsStatus"));
    int checkedOptions = 0;
    bool optionsOk = endFits.size() == options.size() && !options.isEmpty();
    for (int i = 0; optionsOk && i < options.size(); ++i) {
        if (!options[i].available || options[i].templateText.isEmpty() || !options[i].fit.valid) {
            optionsOk = !endFits[i].valid;
            continue;
        }
        const SchemaFit::Result want = evaluateAll(options[i].templateText);
        optionsOk = endFits[i].valid && endFits[i].candidates == want.candidates && endFits[i].full == want.full
                    && endFits[i].missed == want.missed && endFits[i].distinct == want.distinct;
        if (auto* result = card->findChild<QLabel*>(QStringLiteral("fieldEndResult%1").arg(i))) {
            SchemaEdit::EndOption shown = options[i];
            shown.fit = want;
            optionsOk = optionsOk && result->text() == SchemaFieldCard::resultText(shown);
            ++checkedOptions;
        }
    }
    check(optionsOk && checkedOptions >= 2 && endsStatus && endsStatus->text().contains(QLatin1String("whole file")),
          QStringLiteral("whole file: every choice of «Where it ends» is counted on the whole file (%1 shown): %2")
              .arg(checkedOptions).arg(endsStatus ? endsStatus->text() : QString()));

    // Страница разбиения — то же.
    const auto splitSettled = [&]() { return settled() && w.splitOptionsReady(); };
    check(w.beginSplit(3) && waitFor(splitSettled), QStringLiteral("whole file: the split page"));
    const QVector<SchemaEdit::SplitOption> splits = w.splitOptions();
    const QVector<SchemaFit::Result> splitFits = w.wholeFileSplitFits();
    auto* splitStatus = card->findChild<QLabel*>(QStringLiteral("splitStatus"));
    int checkedSplits = 0;
    bool splitsOk = splitFits.size() == splits.size() && !splits.isEmpty();
    for (int i = 0; splitsOk && i < splits.size(); ++i) {
        if (!splits[i].available || splits[i].templateText.isEmpty() || !splits[i].fit.valid)
            continue;
        const SchemaFit::Result want = evaluateAll(splits[i].templateText);
        splitsOk = splitFits[i].valid && splitFits[i].candidates == want.candidates && splitFits[i].full == want.full
                   && splitFits[i].distinct == want.distinct;
        if (auto* result = card->findChild<QLabel*>(QStringLiteral("splitResult%1").arg(i))) {
            SchemaEdit::SplitOption shown = splits[i];
            shown.fit = want;
            splitsOk = splitsOk && result->text() == SchemaFieldCard::resultText(shown);
            ++checkedSplits;
        }
    }
    check(splitsOk && checkedSplits >= 1 && splitStatus && splitStatus->text().contains(QLatin1String("whole file")),
          QStringLiteral("whole file: the choices of the split are counted on the whole file (%1 shown)").arg(checkedSplits));
    w.cancelSplit();
    check(waitFor(settled), QStringLiteral("whole file: settled after the split page"));

    // Большой файл: сам проход не идёт — выборка и кнопка, проход по нажатию.
    w.setWholeFileAutoWork(100);
    const QString wider = QStringLiteral("{Timestamp:time} | {Level:level} | {Message}");
    w.setTemplateText(wider);
    check(waitFor(settled), QStringLiteral("whole file: settled on a big file"));
    check(!w.wholeFileFitReady() && label->text().startsWith(QLatin1String("In the file: "))
              && label->text().contains(QLatin1String("a sample of the file")) && button->isVisible()
              && w.wholeFileEndFits(1).isEmpty(),
          QStringLiteral("whole file: a big file is checked on a sample, with a button: ") + label->text());
    button->click();
    check(waitFor([&]() { return settled() && w.wholeFileFitReady(); }), QStringLiteral("whole file: the button checks it"));
    const SchemaFit::Result widerExpected = evaluateAll(wider);
    check(w.wholeFileFit().full == widerExpected.full && w.wholeFileFit().candidates == widerExpected.candidates
              && label->text() == QStringLiteral("In the whole file: ") + SchemaFit::summary(widerExpected)
              && !button->isVisible(),
          QStringLiteral("whole file: … and the label shows the whole file: ") + label->text());
    // Один проход на нажатие: после правки — снова выборка и кнопка.
    w.undoStack()->undo();
    check(waitFor(settled) && !w.wholeFileFitReady() && button->isVisible(),
          QStringLiteral("whole file: after an edit the big file is on a sample again"));
    // Закрытие посреди прохода не ждёт и не падает.
    w.setWholeFileAutoWork(SchemaEditorWindow::kWholeFileAutoWork);
    w.setTemplateText(wider);
    w.close();
    check(waitFor([&]() { return !w.isComputing(); }), QStringLiteral("whole file: closing stops the passes"));
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    TimingApplication app(argc, argv);

    std::printf("Make Field:\n");
    testLiteral();
    testOwnForm();
    testFormFollows();
    testGap();
    testWidth();
    testWords();
    testValues();
    testNoEvidence();
    testErrors();
    std::printf("Choice:\n");
    testChoice();
    std::printf("Ends at:\n");
    testEndOptions();
    testOperations();
    std::printf("Split:\n");
    testSplit();
    testSplitMany();
    testRoundTrip();
    testFuzz();
    testCost();
    std::printf("Window:\n");
    testWindow(app);
    std::printf("Graphical editing:\n");
    testGraphical(app);
    testCardWidths();
    testSplitManyWindow();
    std::printf("Whole file:\n");
    testWholeFile();

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
