// Шаблоны сообщений (F-15): ядро MessageTemplates и док Patterns.
//
//   1. normalize — таблица (числа, hex, IP, метка времени, кириллица,
//      буквальный «#», строка длиннее предела) и displayStart.
//   2. regexFor — регекс шаблона находит РОВНО строки того же шаблона:
//      заданные строки (спецсимволы регекса, буквальный «#», регистр,
//      кириллица) и 300 случайных против нормализации перебором.
//   3. collect — на обоих бэкендах против перебора записей модели: число
//      записей шаблона, первая и последняя метка, уровень первой, корзины
//      времени («круглая» сетка, F-19 — число в корзине перебором по
//      границам), порядок; под фильтром — только показанные строки; бэкенды
//      согласны; отмена.
//   4. Statistics берёт ту же нормализацию: топ сообщений = первые шаблоны.
//   5. PatternsPanel — таблица, сортировки, поиск, действия (регекс правила
//      оставляет ровно записи шаблона), пересбор на фильтр, скрытая панель не
//      считает; F-19 — подписи диапазона «Over time» = сетке итога и
//      помещаются, подсказка каждого столбика против перебора, подсветка
//      столбика под курсором, щелчок по заголовку и список сортировки — одно
//      состояние, порядок против независимой сортировки.
//   6. Сравнение интервалов (F-24): classify — таблица порогов (4 → 9 — Up,
//      4 → 8 — Same: разница меньше kMinChangeRecords); compare на обоих
//      бэкендах, одна и слитая вкладка — против перебора записей через
//      entryAt (числа, вид, порядок), заданные виды и порядок, граница
//      «было | стало» — в «стало», строки без меток не участвуют, уровни,
//      исключение по тексту и скрытый файл, отмена, пустое «было»; «стало» —
//      шаблоны вкладки под фильтром времени тем же интервалом. Панель: кнопка
//      только при фильтре с обеими границами, таблица = compare, заголовок,
//      Show unchanged, у Gone перехода нет, Show Only оставляет ровно записи
//      шаблона, выход кнопкой и снятием фильтра, надписи вместо таблицы.

#include "filterruleset.h"
#include "logmodel.h"
#include "logscan.h"
#include "messagetemplates.h"
#include "patternspanel.h"
#include "shortcount.h"
#include "statisticspanel.h"
#include "testdocuments.h"
#include "timehistogram.h"
#include "userregex.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QToolButton>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QToolTip>
#include <QTreeView>
#include <QHash>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTest>

#include <cstdio>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const QString& what)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "[FAIL] %s\n", qPrintable(what));
        std::fflush(stderr);
    }
}

// ---------------------------------------------------------------------------
// 1. normalize
// ---------------------------------------------------------------------------

void testNormalize()
{
    const struct {
        QString line;
        QString pattern;
    } table[] = {
        {QStringLiteral("Connection to 10.0.0.7 lost"), QStringLiteral("Connection to #.#.#.# lost")},
        {QStringLiteral("2026-07-10 09:00:00,052 INFO [auth.service] Worker 6 picked task #229259 from queue depth=3906"),
         QStringLiteral("#-#-# #:#:#,# INFO [auth.service] Worker # picked task ## from queue depth=#")},
        {QStringLiteral("req-4f2a done in 153ms"), QStringLiteral("req-# done in #")},
        {QStringLiteral("abc_def x1y user_7"), QStringLiteral("abc_def # #")},
        {QStringLiteral("ошибка 5 раз подряд"), QStringLiteral("ошибка # раз подряд")},
        {QStringLiteral("no digits here"), QStringLiteral("no digits here")},
        {QStringLiteral("id=3f2504e0-4f89-11d3-9a0c-0305e82c3301"), QStringLiteral("id=#-#-#-#-#")},
        {QString(), QString()},
    };
    for (const auto& row : table)
        check(MessageTemplates::normalize(row.line) == row.pattern,
              QStringLiteral("normalize «%1» → «%2» (ждали «%3»)")
                  .arg(row.line, MessageTemplates::normalize(row.line), row.pattern));
    // Длиннее предела — шаблон по началу строки и «…».
    const QString longLine = QStringLiteral("word ").repeated(100) + QStringLiteral("tail 42");
    const QString longPattern = MessageTemplates::normalize(longLine);
    check(longLine.size() > MessageTemplates::kInputCap && longPattern.endsWith(QStringLiteral(" …"))
              && longPattern.size() <= MessageTemplates::kInputCap + 2 && !longPattern.contains(QLatin1Char('#')),
          QStringLiteral("normalize: строка длиннее предела — по началу"));
    const QString stamped = MessageTemplates::normalize(QStringLiteral("2026-07-10 09:00:00,052 INFO started"));
    check(stamped.mid(MessageTemplates::displayStart(stamped)) == QStringLiteral("INFO started"),
          QStringLiteral("displayStart отрезает нормализованную метку: «%1»").arg(stamped));
    // U-63: открывающие знаки вплотную перед первым словом остаются; метка в
    // скобках уходит целиком; шаблон без метки — с начала.
    const struct {
        QString line;   // строка лога (шаблон — normalize) или сразу шаблон
        QString shown;
    } display[] = {
        {QStringLiteral("2026-12-03 09:00:08.269 [main] DEBUG GET /orders 200 id=7185"),
         QStringLiteral("[main] DEBUG GET /orders # id=#")},
        {QStringLiteral("[2026-12-03 09:00:08] INFO started"), QStringLiteral("INFO started")},
        {QStringLiteral("09:00:08 (worker) picked 5"), QStringLiteral("(worker) picked #")},
        {QStringLiteral("2026-12-03T09:00:08Z \"GET /x HTTP/1.1\" 200"), QStringLiteral("\"GET /x HTTP/#.#\" #")},
        {QStringLiteral("2026-12-03 09:00:08 <init> loaded"), QStringLiteral("<init> loaded")},
        {QStringLiteral("2026-12-03 09:00:08 [(nested)] ok"), QStringLiteral("[(nested)] ok")},
        {QStringLiteral("09:00:08 Запуск службы 3"), QStringLiteral("Запуск службы #")},
        {QStringLiteral("09:00:08 [поток-1] готово"), QStringLiteral("[поток-#] готово")},
        {QStringLiteral("GET /orders 200"), QStringLiteral("GET /orders #")},
        {QStringLiteral("/api/v1 called"), QStringLiteral("/api/# called")},
        {QStringLiteral("[main] started"), QStringLiteral("[main] started")},
        {QStringLiteral("-- separator --"), QStringLiteral("-- separator --")},
        {QStringLiteral("12 34 56"), QStringLiteral("# # #")},
        {QString(), QString()},
    };
    for (const auto& row : display) {
        const QString pattern = MessageTemplates::normalize(row.line);
        const QString shown = pattern.mid(MessageTemplates::displayStart(pattern));
        check(shown == row.shown,
              QStringLiteral("displayStart «%1» → «%2» (ждали «%3»)").arg(pattern, shown, row.shown));
    }
}

// ---------------------------------------------------------------------------
// 2. regexFor
// ---------------------------------------------------------------------------

void testRegex()
{
    QStringList lines = {
        QStringLiteral("Connection to 10.0.0.7 lost"),
        QStringLiteral("Connection to 10.0.0.9 lost"),
        QStringLiteral("Connection to host lost"),
        QStringLiteral("connection to 10.0.0.9 lost"),
        QStringLiteral("Connection to 10.0.0.9 lost again"),
        QStringLiteral("picked task #229259 (queue [a|b]) cost $5.00 ^ok*"),
        QStringLiteral("picked task #17 (queue [a|b]) cost $9.99 ^ok*"),
        QStringLiteral("picked task 17 (queue [a|b]) cost $9.99 ^ok*"),
        QStringLiteral("ошибка 5 раз подряд"),
        QStringLiteral("ошибка 12 раз подряд"),
        QStringLiteral("Ошибка 12 раз подряд"),
        QStringLiteral("a.b"),
        QStringLiteral("a1b"),
        QStringLiteral("axb"),
        QStringLiteral("x 1"),
        QStringLiteral("x 1 "),
        QStringLiteral(" x 1"),
        QString(),
        QStringLiteral("tab\there 5"),
        QStringLiteral("back\\slash 5 {brace} 7?"),
    };
    // Случайные строки: слова, числа, смешанные токены, знаки.
    QRandomGenerator rng(20261202);
    const QStringList words = {"open", "close", "user", "Order", "node", "x", "retry", "ошибка", "файл"};
    const QStringList marks = {" ", " ", " ", "=", ": ", " - ", ".", "/", " [", "] ", "#", "(", ")", "|", "*", "+", "?", "$"};
    for (int i = 0; i < 300; ++i) {
        QString line;
        const int tokens = 1 + int(rng.bounded(6));
        for (int t = 0; t < tokens; ++t) {
            switch (rng.bounded(4)) {
            case 0: line += words[int(rng.bounded(quint32(words.size())))]; break;
            case 1: line += QString::number(rng.bounded(100000)); break;
            case 2: line += words[int(rng.bounded(quint32(words.size())))] + QString::number(rng.bounded(100)); break;
            default: line += QString::number(rng.bounded(256), 16) + QStringLiteral("f"); break;
            }
            if (t + 1 < tokens)
                line += marks[int(rng.bounded(quint32(marks.size())))];
        }
        lines << line;
    }
    QVector<QString> patterns;
    for (const QString& line : std::as_const(lines))
        patterns << MessageTemplates::normalize(line);
    int wrong = 0, invalid = 0, matches = 0;
    for (int a = 0; a < lines.size(); ++a) {
        const QRegularExpression re(MessageTemplates::regexFor(lines[a]), UserRegex::options(Qt::CaseSensitive));
        if (!re.isValid()) {
            if (++invalid <= 3)
                std::fprintf(stderr, "  невалидный регекс для «%s»: %s\n", qPrintable(lines[a]), qPrintable(re.pattern()));
            continue;
        }
        for (int b = 0; b < lines.size(); ++b) {
            const bool found = re.match(lines[b]).hasMatch();
            matches += found ? 1 : 0;
            if (found != (patterns[a] == patterns[b])) {
                if (++wrong <= 5)
                    std::fprintf(stderr, "  регекс «%s» (%s) на «%s» (%s): %d\n", qPrintable(lines[a]),
                                 qPrintable(patterns[a]), qPrintable(lines[b]), qPrintable(patterns[b]), int(found));
            }
        }
    }
    check(invalid == 0, QStringLiteral("regexFor: все регексы компилируются (невалидных %1)").arg(invalid));
    check(wrong == 0 && matches > lines.size(),
          QStringLiteral("regexFor находит ровно строки того же шаблона (%1 строк, расхождений %2)")
              .arg(lines.size()).arg(wrong));
    // Закреплённое расхождение: буквальный «#» на месте целого токена шаблон не
    // отличает от заменённого («task ##» и «task #17» — один шаблон «task ##»),
    // а регекс строится по самой строке и отличает. «Только этот шаблон» по
    // строке «task #17» строку «task ##» не покажет.
    {
        const QString token = QStringLiteral("picked task #17 now");
        const QString literal = QStringLiteral("picked task ## now");
        const QRegularExpression re(MessageTemplates::regexFor(token), UserRegex::options(Qt::CaseSensitive));
        check(MessageTemplates::normalize(token) == MessageTemplates::normalize(literal) && re.match(token).hasMatch()
                  && !re.match(literal).hasMatch(),
              QStringLiteral("буквальный «#» на месте токена: шаблон общий, регекс различает (закреплено)"));
    }
    // Строка длиннее предела — по началу: такая же длинная с другим хвостом находится.
    const QString head = QStringLiteral("word ").repeated(90);
    const QRegularExpression longRe(MessageTemplates::regexFor(head + QStringLiteral("tail 1")),
                                    UserRegex::options(Qt::CaseSensitive));
    check(longRe.isValid() && longRe.match(head + QStringLiteral("other tail 22")).hasMatch()
              && !longRe.match(QStringLiteral("word word")).hasMatch(),
          QStringLiteral("regexFor: строка длиннее предела — по началу"));
}

// ---------------------------------------------------------------------------
// 3. collect против перебора
// ---------------------------------------------------------------------------

struct Expected {
    qint64 count = 0;
    qint64 firstMs = kNoTimestampMs;
    qint64 lastMs = kNoTimestampMs;
    qint64 timed = 0;
    LogLevel level = LogLevel::Unknown;
    QVector<qint64> times;   // моменты записей с меткой — корзины считает agrees по сетке итога
};

// Записей с моментом в корзине b сетки — перебором по границам, без binOf.
qint64 inBin(const QVector<qint64>& times, const TimeBins::Grid& grid, int b)
{
    qint64 n = 0;
    for (const qint64 ms : times) {
        const bool first = b == 0 && ms < grid.startMs;
        const bool last = b == grid.count - 1 && ms >= grid.endMs();
        if (first || last || (ms >= grid.binStartMs(b) && ms < grid.binStartMs(b) + grid.stepMs))
            ++n;
    }
    return n;
}

// Перебор записей модели через её обычный API (entryAt), без снапшота.
QHash<QString, Expected> bruteForce(LogModel& model, qint64* records)
{
    QHash<QString, Expected> out;
    *records = 0;
    int prevId = 0;
    const LogFile* prevFile = nullptr;
    bool first = true;
    for (int r = 0; r < model.rowCount(); ++r) {
        const auto entry = model.entryAt(r);
        const LogFile* file = entry->sourceFile().get();
        const bool newRecord = entry->isPlainText() || first || entry->logicalEntryId() != prevId || file != prevFile;
        first = false;
        prevId = entry->logicalEntryId();
        prevFile = file;
        if (!newRecord)
            continue;
        ++*records;
        Expected& e = out[MessageTemplates::normalize(entry->message())];
        ++e.count;
        const qint64 ms = entry->timestamp().isValid() ? entry->timestamp().toMSecsSinceEpoch() : kNoTimestampMs;
        if (e.count == 1)
            e.level = entry->level();
        if (!hasTimestampMs(ms))
            continue;
        ++e.timed;
        e.times << ms;
        if (!hasTimestampMs(e.firstMs) || ms < e.firstMs) {
            e.firstMs = ms;
            e.level = entry->level();
        }
        e.lastMs = hasTimestampMs(e.lastMs) ? qMax(e.lastMs, ms) : ms;
    }
    return out;
}

bool agrees(const MessageTemplates::Result& got, const QHash<QString, Expected>& want, qint64 records, QString* why)
{
    if (got.records != records || got.patterns.size() != want.size()) {
        *why = QStringLiteral("записей %1 / %2, шаблонов %3 / %4").arg(got.records).arg(records)
                   .arg(got.patterns.size()).arg(want.size());
        return false;
    }
    // Сетка корзин (F-19): «круглая», как у таймлайна, покрывает диапазон меток.
    if (got.hasGrid) {
        const TimeBins::Grid& g = got.grid;
        const qint64 local = g.startMs + TimeBins::localOffsetMs(g.startMs);
        if (g.count < 1 || g.count > MessageTemplates::kBins || g.startMs > got.tMinMs || g.endMs() <= got.tMaxMs
            || !TimeBins::niceSteps().contains(g.stepMs) || TimeBins::floorDiv(local, g.stepMs) * g.stepMs != local) {
            *why = QStringLiteral("сетка %1 + %2 × %3 при метках %4…%5").arg(g.startMs).arg(g.count).arg(g.stepMs)
                       .arg(got.tMinMs).arg(got.tMaxMs);
            return false;
        }
    } else if (hasTimestampMs(got.tMinMs) && got.tMinMs != got.tMaxMs) {
        *why = QStringLiteral("метки с разбросом, а сетки нет");
        return false;
    }
    qint64 previous = std::numeric_limits<qint64>::max();
    for (const MessageTemplates::Pattern& p : got.patterns) {
        const auto it = want.constFind(p.text);
        if (it == want.constEnd()) {
            *why = QStringLiteral("лишний шаблон «%1»").arg(p.text);
            return false;
        }
        qint64 inBins = 0;
        for (const quint32 v : p.bins)
            inBins += v;
        bool binsOk = p.bins.isEmpty() ? (it->timed == 0 || got.tMinMs == got.tMaxMs)
                                       : (got.hasGrid && p.bins.size() == got.grid.count && inBins == it->timed);
        for (int b = 0; binsOk && b < p.bins.size(); ++b)
            binsOk = p.bins[b] == inBin(it->times, got.grid, b);
        if (p.count != it->count || p.firstMs != it->firstMs || p.lastMs != it->lastMs || p.level != it->level
            || !binsOk || p.count > previous || MessageTemplates::normalize(p.example) != p.text || !p.firstFile) {
            *why = QStringLiteral("шаблон «%1»: %2 / %3, первая %4 / %5, в корзинах %6 / %7")
                       .arg(p.text).arg(p.count).arg(it->count).arg(p.firstMs).arg(it->firstMs).arg(inBins).arg(it->timed);
            return false;
        }
        previous = p.count;
    }
    return true;
}

void testCollect(const QDir& tmp)
{
    const QByteArray bytes = testdocs::makeLogBytes(4000, 31, "\n", testdocs::fixtureBaseTime(),
                                                    /*withPreamble=*/true, /*trailingNewline=*/true,
                                                    /*monotonic=*/false);
    const QString path = testdocs::writeFile(tmp, QStringLiteral("patterns.log"), bytes);
    const QString other = testdocs::writeFile(
        tmp, QStringLiteral("other.log"),
        testdocs::makeLogBytes(600, 7, "\n", testdocs::fixtureBaseTime().addSecs(90), false, true, true));
    QVector<QHash<QString, qint64>> perBackend;
    for (int backend = 0; backend < 2; ++backend) {
        const QString label = backend == 0 ? QStringLiteral("резидентный") : QStringLiteral("индексный");
        for (int merged = 0; merged < 2; ++merged) {
            const QString name = label + (merged ? QStringLiteral(", слитая вкладка") : QString());
            const QStringList paths = merged ? QStringList{path, other} : QStringList{path};
            testdocs::Document doc = backend == 0 ? testdocs::buildResident(paths, QString())
                                                  : testdocs::buildIndexed(paths, QString());
            check(doc.errors.isEmpty(), name + QStringLiteral(": загрузка ") + doc.errors.join(QLatin1Char(';')));
            LogModel& model = *doc.model;
            QString why;
            qint64 records = 0;
            QHash<QString, Expected> want = bruteForce(model, &records);
            MessageTemplates::Result got = MessageTemplates::collect(model.scanSnapshot(true));
            check(agrees(got, want, records, &why) && got.patterns.size() > 5 && got.patterns.size() < records
                      && !got.capped && !got.cancelled,
                  name + QStringLiteral(": шаблоны = перебор записей (%1 шаблонов, %2 записей) %3")
                             .arg(got.patterns.size()).arg(records).arg(why));
            if (!merged) {
                QHash<QString, qint64> counts;
                for (const auto& p : got.patterns)
                    counts.insert(p.text, p.count);
                perBackend.append(counts);
                // Statistics считает теми же шаблонами: её топ — первые шаблоны.
                const DocumentStats stats = collectDocumentStats(model.scanSnapshot(false), nullptr, 1);
                bool same = stats.valid && !stats.topMessages.isEmpty();
                for (int i = 0; same && i < stats.topMessages.size(); ++i) {
                    const auto it = want.constFind(stats.topMessages[i].text);
                    same = it != want.constEnd() && it->count == stats.topMessages[i].count;
                }
                check(same && stats.topMessages.first().count == got.patterns.first().count,
                      name + QStringLiteral(": топ сообщений Statistics — те же шаблоны и числа"));
            }
            // Под фильтром — только показанные строки.
            model.setLogLevelFilter(QSet<LogLevel>{LogLevel::Error, LogLevel::Warn});
            check(testdocs::settle(model, 0), name + QStringLiteral(": фильтр уровней"));
            want = bruteForce(model, &records);
            got = MessageTemplates::collect(model.scanSnapshot(true));
            check(agrees(got, want, records, &why) && records > 0 && records < 4000,
                  name + QStringLiteral(": под фильтром — шаблоны показанных строк (%1 записей) %2").arg(records).arg(why));
            // Отмена.
            std::atomic_bool cancel{true};
            check(MessageTemplates::collect(model.scanSnapshot(true), &cancel).cancelled, name + QStringLiteral(": отмена"));
        }
    }
    check(perBackend.size() == 2 && perBackend[0] == perBackend[1], QStringLiteral("бэкенды дают одни и те же шаблоны и числа"));
}

// ---------------------------------------------------------------------------
// 5. PatternsPanel
// ---------------------------------------------------------------------------

struct Spy {
    int n = 0;
    QString text;
    bool flag = false;
};

// F-19: подписи диапазона и подсказки столбиков против итога и перебора.
void checkPanelTime(PatternsPanel& panel, LogModel& model, const QString& name)
{
    const MessageTemplates::Result& r = panel.result();
    check(r.hasGrid, name + QStringLiteral(": у шаблонов есть сетка корзин"));
    if (!r.hasGrid)
        return;
    // Подписи — начало и конец сетки, по правилу: время, дата — у сетки длиннее суток.
    const QStringList labels = panel.rangeLabels();
    const bool longGrid = r.grid.endMs() - r.grid.startMs > 86400000LL;
    const QString fmt = longGrid ? QStringLiteral("dd.MM HH:mm")
                                 : r.grid.stepMs < 60000 ? QStringLiteral("HH:mm:ss") : QStringLiteral("HH:mm");
    const QStringList want = {QDateTime::fromMSecsSinceEpoch(r.grid.startMs).toString(fmt),
                              QDateTime::fromMSecsSinceEpoch(r.grid.endMs()).toString(fmt)};
    check(labels == want, name + QStringLiteral(": подписи диапазона «%1» = сетке «%2»")
                                     .arg(labels.join(QStringLiteral(" … ")), want.join(QStringLiteral(" … "))));
    // Подписи помещаются под заголовком колонки рядом друг с другом.
    auto* view = panel.findChild<QTreeView*>(QStringLiteral("patternsView"));
    QHeaderView* header = view ? view->header() : nullptr;
    if (header) {
        QFont small = header->font();
        if (small.pointSizeF() > 0)
            small.setPointSizeF(small.pointSizeF() * 0.9);
        const QFontMetrics fm(small);
        const int need = fm.horizontalAdvance(labels.value(0)) + fm.horizontalAdvance(labels.value(1));
        const int width = header->sectionSize(1);
        check(need + 8 <= width && header->height() >= 2 * fm.height(),
              name + QStringLiteral(": подписи помещаются (нужно %1, колонка %2 px; заголовок %3 px)")
                         .arg(need).arg(width).arg(header->height()));
    }

    // Подсказка корзины: интервал и число записей шаблона — против перебора строк модели.
    int checkedBins = 0, wrong = 0;
    for (int row = 0; row < qMin(panel.rowCount(), 6); ++row) {
        const MessageTemplates::Pattern* p = panel.patternAt(row);
        for (int b = 0; b < p->bins.size(); ++b) {
            const QRect rect = panel.binRect(row, b);
            if (rect.isEmpty()) {
                ++wrong;
                continue;
            }
            const QString tip = panel.toolTipAt(rect.center());
            // Перебор: первые строки записей этого шаблона с моментом в корзине.
            qint64 n = 0;
            int prevId = 0;
            const LogFile* prevFile = nullptr;
            const qint64 from = r.grid.binStartMs(b), to = from + r.grid.stepMs;
            for (int i = 0; i < model.rowCount(); ++i) {
                const auto e = model.entryAt(i);
                const bool head = e->isPlainText() || i == 0 || e->logicalEntryId() != prevId
                                  || e->sourceFile().get() != prevFile;
                prevId = e->logicalEntryId();
                prevFile = e->sourceFile().get();
                if (!head || !e->timestamp().isValid() || MessageTemplates::normalize(e->message()) != p->text)
                    continue;
                const qint64 ms = e->timestamp().toMSecsSinceEpoch();
                if (ms >= from && ms < to)
                    ++n;
            }
            const QString entries = n == 1 ? QStringLiteral("1 entry") : QStringLiteral("%1 entries").arg(QLocale().toString(n));
            const QString expected = TimeBins::intervalText(r.grid, b, r.grid.startMs, r.grid.endMs())
                                     + QStringLiteral(" · ") + entries;
            ++checkedBins;
            if (tip != expected && ++wrong <= 3)
                std::fprintf(stderr, "  корзина %d строки %d: «%s», ждали «%s»\n", b, row, qPrintable(tip),
                             qPrintable(expected));
        }
    }
    check(checkedBins > 10 && wrong == 0,
          name + QStringLiteral(": подсказки столбиков = перебор (%1 корзин, расхождений %2)").arg(checkedBins).arg(wrong));
    // Интервал корзины — тем же форматом, что плашка таймлайна: «чч:мм – чч:мм».
    const QString tip0 = panel.toolTipAt(panel.binRect(0, 0).center());
    check(tip0.contains(QStringLiteral(" – ")) && tip0.contains(QStringLiteral(" · ")),
          name + QStringLiteral(": подсказка — «интервал · N entries»: «%1»").arg(tip0));

    // Настоящая подсказка и подсветка столбика под курсором.
    if (view) {
        const int row = 0;
        const MessageTemplates::Pattern* p = panel.patternAt(row);
        const int b = int(p->bins.size()) / 2;
        const QPoint at = panel.binRect(row, b).center();
        QHelpEvent help(QEvent::ToolTip, at, view->viewport()->mapToGlobal(at));
        QCoreApplication::sendEvent(view->viewport(), &help);
        check(QToolTip::isVisible() && QToolTip::text() == panel.toolTipAt(at),
              name + QStringLiteral(": наведение показывает подсказку корзины «%1»").arg(QToolTip::text()));
        QToolTip::hideText();
        QMouseEvent move(QEvent::MouseMove, QPointF(at), view->viewport()->mapToGlobal(QPointF(at)), Qt::NoButton,
                         Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(view->viewport(), &move);
        check(panel.hoveredBar() == qMakePair(row, b), name + QStringLiteral(": столбик под курсором подсвечен"));
        const QPoint outside = view->visualRect(view->model()->index(row, 2)).center();
        QMouseEvent away(QEvent::MouseMove, QPointF(outside), view->viewport()->mapToGlobal(QPointF(outside)),
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(view->viewport(), &away);
        check(panel.hoveredBar() == qMakePair(-1, -1), name + QStringLiteral(": курсор ушёл со столбиков — подсветки нет"));
    }
}

// Порядок строк панели против независимой сортировки.
bool orderedBy(PatternsPanel& panel, PatternsPanel::Sort sort)
{
    QVector<const MessageTemplates::Pattern*> rows;
    for (int r = 0; r < panel.rowCount(); ++r)
        rows << panel.patternAt(r);
    QVector<const MessageTemplates::Pattern*> want;
    for (const auto& p : panel.result().patterns)
        want << &p;
    const auto earlier = [](const MessageTemplates::Pattern* a, const MessageTemplates::Pattern* b) {
        const bool ta = hasTimestampMs(a->firstMs), tb = hasTimestampMs(b->firstMs);
        if (ta != tb)
            return ta;
        if (ta && a->firstMs != b->firstMs)
            return a->firstMs < b->firstMs;
        return a->firstRow < b->firstRow;
    };
    const auto shown = [](const MessageTemplates::Pattern* p) { return p->text.mid(MessageTemplates::displayStart(p->text)); };
    std::stable_sort(want.begin(), want.end(), [&](const MessageTemplates::Pattern* a, const MessageTemplates::Pattern* b) {
        switch (sort) {
        case PatternsPanel::Sort::MostFrequent:
            return a->count != b->count ? a->count > b->count : earlier(a, b);
        case PatternsPanel::Sort::Rarest:
            return a->count != b->count ? a->count < b->count : earlier(a, b);
        case PatternsPanel::Sort::FirstSeen:
            return earlier(a, b);
        case PatternsPanel::Sort::Alphabetical: {
            const int c = shown(a).compare(shown(b), Qt::CaseInsensitive);
            return c != 0 ? c < 0 : earlier(a, b);
        }
        }
        return false;
    });
    return rows == want;
}

// F-19: щелчок по заголовку и выпадающий список — одно состояние.
void checkPanelSortHeader(PatternsPanel& panel, const QString& name)
{
    auto* view = panel.findChild<QTreeView*>(QStringLiteral("patternsView"));
    auto* combo = panel.findChild<QComboBox*>(QStringLiteral("patternsSort"));
    if (!view || !combo) {
        check(false, name + QStringLiteral(": таблица и список сортировки"));
        return;
    }
    QHeaderView* header = view->header();
    const auto click = [&](int section) {
        const QPoint at(header->sectionViewportPosition(section) + header->sectionSize(section) / 2, header->height() / 2);
        QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier, at);
    };
    const auto state = [&](PatternsPanel::Sort sort, int section, Qt::SortOrder order) {
        return panel.sort() == sort && combo->currentIndex() == int(sort) && header->sortIndicatorSection() == section
               && header->sortIndicatorOrder() == order && header->isSortIndicatorShown() && orderedBy(panel, sort);
    };
    check(state(PatternsPanel::Sort::MostFrequent, 0, Qt::DescendingOrder),
          name + QStringLiteral(": по умолчанию — частые первыми, индикатор на Count"));
    const struct {
        int section;
        PatternsPanel::Sort sort;
        int indicator;
        Qt::SortOrder order;
        const char* what;
    } clicks[] = {
        {0, PatternsPanel::Sort::Rarest, 0, Qt::AscendingOrder, "Count ещё раз — редкие первыми"},
        {0, PatternsPanel::Sort::MostFrequent, 0, Qt::DescendingOrder, "Count снова — частые первыми"},
        {2, PatternsPanel::Sort::Alphabetical, 2, Qt::AscendingOrder, "Pattern — по алфавиту"},
        {2, PatternsPanel::Sort::Alphabetical, 2, Qt::AscendingOrder, "Pattern ещё раз — по алфавиту"},
        {1, PatternsPanel::Sort::FirstSeen, 1, Qt::AscendingOrder, "Over time — по первой встрече"},
        {0, PatternsPanel::Sort::MostFrequent, 0, Qt::DescendingOrder, "Count после другой колонки — частые первыми"},
    };
    for (const auto& c : clicks) {
        click(c.section);
        check(state(c.sort, c.indicator, c.order),
              name + QStringLiteral(": щелчок по заголовку: %1 (список %2, индикатор %3/%4)")
                         .arg(QLatin1String(c.what)).arg(combo->currentIndex()).arg(header->sortIndicatorSection())
                         .arg(int(header->sortIndicatorOrder())));
    }
    // Список — индикатор в заголовке.
    const struct {
        PatternsPanel::Sort sort;
        int section;
        Qt::SortOrder order;
    } picks[] = {
        {PatternsPanel::Sort::Rarest, 0, Qt::AscendingOrder},
        {PatternsPanel::Sort::FirstSeen, 1, Qt::AscendingOrder},
        {PatternsPanel::Sort::Alphabetical, 2, Qt::AscendingOrder},
        {PatternsPanel::Sort::MostFrequent, 0, Qt::DescendingOrder},
    };
    for (const auto& pk : picks) {
        combo->setCurrentIndex(int(pk.sort));
        check(state(pk.sort, pk.section, pk.order),
              name + QStringLiteral(": список «%1» — индикатор %2/%3").arg(combo->currentText())
                         .arg(header->sortIndicatorSection()).arg(int(header->sortIndicatorOrder())));
    }
}

void testPanel(const QDir& tmp)
{
    const QByteArray bytes = testdocs::makeLogBytes(3000, 77, "\n", testdocs::fixtureBaseTime(), false, true, true);
    const QString path = testdocs::writeFile(tmp, QStringLiteral("panel.log"), bytes);
    for (int backend = 0; backend < 2; ++backend) {
        const QString name = backend == 0 ? QStringLiteral("панель, резидентный") : QStringLiteral("панель, индексный");
        testdocs::Document doc = backend == 0 ? testdocs::buildResident({path}, QString())
                                              : testdocs::buildIndexed({path}, QString());
        LogModel& model = *doc.model;
        const int allRows = model.rowCount();
        PatternsPanel panel;
        panel.resize(520, 400);
        Spy collected, filter, highlight, next;
        QObject::connect(&panel, &PatternsPanel::collected, [&collected]() { ++collected.n; });
        QObject::connect(&panel, &PatternsPanel::filterRequested, [&filter](const QString& regex, bool exclude) {
            ++filter.n;
            filter.text = regex;
            filter.flag = exclude;
        });
        QObject::connect(&panel, &PatternsPanel::highlightRequested, [&highlight](const QString& regex) {
            ++highlight.n;
            highlight.text = regex;
        });
        QObject::connect(&panel, &PatternsPanel::goToNextRequested, [&next](const QString& regex) {
            ++next.n;
            next.text = regex;
        });
        // Скрытая панель не считает.
        panel.setModel(&model);
        check(!panel.isComputing() && !panel.hasResult(), name + QStringLiteral(": скрытая панель не считает"));
        panel.show();
        check(testdocs::waitFor([&]() { return collected.n == 1 && !panel.isComputing(); }),
              name + QStringLiteral(": показанная — считает"));
        qint64 records = 0;
        const QHash<QString, Expected> want = bruteForce(model, &records);
        QString why;
        check(agrees(panel.result(), want, records, &why) && panel.rowCount() == want.size(),
              name + QStringLiteral(": таблица — шаблоны показанных строк (%1) %2").arg(panel.rowCount()).arg(why));
        // Сортировки.
        const auto counts = [&panel]() {
            QVector<qint64> out;
            for (int r = 0; r < panel.rowCount(); ++r)
                out << panel.patternAt(r)->count;
            return out;
        };
        QVector<qint64> order = counts();
        check(std::is_sorted(order.begin(), order.end(), std::greater<qint64>()), name + QStringLiteral(": частые первыми"));
        panel.setSort(PatternsPanel::Sort::Rarest);
        order = counts();
        check(std::is_sorted(order.begin(), order.end()) && panel.rowCount() == want.size(),
              name + QStringLiteral(": редкие первыми"));
        panel.setSort(PatternsPanel::Sort::FirstSeen);
        bool byTime = true;
        for (int r = 1; r < panel.rowCount() && byTime; ++r)
            byTime = !hasTimestampMs(panel.patternAt(r)->firstMs)
                     || panel.patternAt(r - 1)->firstMs <= panel.patternAt(r)->firstMs;
        check(byTime, name + QStringLiteral(": по первой встрече"));
        panel.setSort(PatternsPanel::Sort::MostFrequent);
        checkPanelTime(panel, model, name);
        checkPanelSortHeader(panel, name);
        // Поиск по тексту шаблонов.
        const QString word = QStringLiteral("timeout");
        int withWord = 0;
        for (auto it = want.constBegin(); it != want.constEnd(); ++it)
            withWord += it.key().contains(word, Qt::CaseInsensitive) ? 1 : 0;
        panel.setSearchText(word);
        check(panel.rowCount() == withWord && withWord > 0 && withWord < want.size(),
              name + QStringLiteral(": поиск по шаблонам (%1 из %2)").arg(panel.rowCount()).arg(want.size()));
        panel.setSearchText(QString());

        // Действия: регекс шаблона оставляет ровно его записи.
        const MessageTemplates::Pattern top = *panel.patternAt(0);
        panel.requestAction(0, PatternsPanel::Action::ShowOnly);
        check(filter.n == 1 && !filter.flag && filter.text == MessageTemplates::regexFor(top.example),
              name + QStringLiteral(": Show Only — регекс шаблона"));
        FilterRule rule;
        rule.text = filter.text;
        rule.isRegex = true;
        rule.caseSensitive = true;
        FilterRuleSet rules;
        rules.rules << rule;
        rules.bindFields(model.availableFields());   // здесь компилируется регекс правила
        model.setFilterRules(rules);
        check(testdocs::settle(model, 0) && model.rowCount() == top.count,
              name + QStringLiteral(": правило оставляет ровно записи шаблона (%1 строк, %2 записей)")
                  .arg(model.rowCount()).arg(top.count));
        // Фильтр сменил показанные строки — панель пересчитала: остался один шаблон.
        check(testdocs::waitFor([&]() { return collected.n >= 2 && !panel.isComputing(); })
                  && panel.rowCount() == 1 && panel.patternAt(0)->text == top.text && panel.patternAt(0)->count == top.count,
              name + QStringLiteral(": панель следует за фильтром (%1 шаблон)").arg(panel.rowCount()));
        panel.requestAction(0, PatternsPanel::Action::Hide);
        check(filter.n == 2 && filter.flag, name + QStringLiteral(": Hide — то же правило, исключением"));
        panel.requestAction(0, PatternsPanel::Action::Highlight);
        panel.requestAction(0, PatternsPanel::Action::GoToNext);
        check(highlight.n == 1 && highlight.text == filter.text && next.n == 1 && next.text == filter.text,
              name + QStringLiteral(": Highlight и переход к следующей строке — тем же регексом"));
        panel.requestAction(0, PatternsPanel::Action::CopyPattern);
        check(QGuiApplication::clipboard()->text() == top.text, name + QStringLiteral(": Copy the Pattern"));
        panel.requestAction(99999, PatternsPanel::Action::ShowOnly);
        check(filter.n == 2, name + QStringLiteral(": действие вне таблицы — ничего"));

        // Скрытая панель не считает на изменения; показанная — досчитывает.
        panel.hide();
        const int before = collected.n;
        model.setFilterRules(FilterRuleSet());
        check(testdocs::settle(model, 0) && model.rowCount() == allRows, name + QStringLiteral(": фильтр снят"));
        QCoreApplication::processEvents();
        check(!panel.isComputing() && collected.n == before, name + QStringLiteral(": скрытая панель не пересчитывает"));
        panel.show();
        check(testdocs::waitFor([&]() { return collected.n > before && !panel.isComputing(); })
                  && panel.rowCount() == want.size(),
              name + QStringLiteral(": после показа — шаблоны всех строк снова"));
        // Модель ушла — таблица пуста, сбор остановлен.
        panel.setModel(nullptr);
        check(panel.rowCount() == 0 && !panel.hasResult(), name + QStringLiteral(": без модели таблица пуста"));
    }
}

// ---------------------------------------------------------------------------
// 6. Сравнение интервалов (F-24)
// ---------------------------------------------------------------------------

QDateTime compareBase()
{
    return QDateTime::fromString(QStringLiteral("2026-03-05 09:00:00.000"), QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
}

// Лог с заданными числами записей шаблонов в «было» [08:50, 09:00) и «стало»
// [09:00, 09:10). Строки — по времени; часть записей — с продолжением
// (стек-трейс), в начале — строки без метки. part / parts — доля строк этого
// файла (слитая вкладка из двух файлов делит записи по очереди).
QByteArray compareLog(int part = 0, int parts = 1)
{
    struct Group {
        const char* level;
        const char* text;   // %1 — число
        int before;
        int after;
        bool trace;
    };
    const Group groups[] = {
        {"INFO", "Steady heartbeat %1", 20, 20, false},
        {"WARN", "Queue drained after %1 ms", 7, 0, false},
        {"INFO", "Timeout on node %1", 4, 20, true},
        {"INFO", "Retry %1 scheduled", 3, 9, false},
        {"DEBUG", "Slow query %1", 30, 10, false},
        {"INFO", "EdgeA %1", 4, 9, false},
        {"INFO", "EdgeB %1", 4, 8, false},
        {"ERROR", "Cache rebuilt for %1", 0, 3, true},
        {"INFO", "Deploy finished, build %1", 0, 1, false},
    };
    struct Line {
        qint64 ms;
        QString text;
        bool trace;
    };
    QVector<Line> lines;
    const qint64 t0 = compareBase().toMSecsSinceEpoch();
    const qint64 tenMin = 600000;
    int g = 0;
    for (const Group& group : groups) {
        for (int side = 0; side < 2; ++side) {
            const int n = side == 0 ? group.before : group.after;
            const qint64 from = side == 0 ? t0 - tenMin : t0;
            for (int k = 0; k < n; ++k) {
                const qint64 ms = from + 1000 + (qint64(k) * 9973 + g * 1777) % (tenMin - 2000);
                lines.append({ms, QStringLiteral("[main] %1 %2").arg(QLatin1String(group.level),
                                                                    QString::fromLatin1(group.text).arg(100 + k)),
                              group.trace && k % 2 == 0});
            }
        }
        ++g;
    }
    // Ровно на границах: 09:00:00.000 — «стало», 08:50:00.000 — «было»,
    // 09:10:00.000 — ни то ни другое; вне интервалов — 08:40.
    lines.append({t0, QStringLiteral("[main] INFO Boundary event"), false});
    lines.append({t0 - tenMin, QStringLiteral("[main] INFO Start event"), false});
    lines.append({t0 + tenMin, QStringLiteral("[main] INFO Late event"), false});
    lines.append({t0 + tenMin, QStringLiteral("[main] INFO Late event"), false});
    for (int k = 0; k < 5; ++k)
        lines.append({t0 - 2 * tenMin + k * 1000, QStringLiteral("[main] INFO Old event %1").arg(k), false});
    std::stable_sort(lines.begin(), lines.end(), [](const Line& a, const Line& b) { return a.ms < b.ms; });

    QByteArray out;
    if (part == 0)
        for (int k = 0; k < 3; ++k)
            out += QStringLiteral("untimed preamble line %1\n").arg(k).toUtf8();
    for (int i = 0; i < lines.size(); ++i) {
        if (i % parts != part)
            continue;
        out += (QDateTime::fromMSecsSinceEpoch(lines[i].ms).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"))
                + QLatin1Char(' ') + lines[i].text + QLatin1Char('\n'))
                   .toUtf8();
        if (lines[i].trace)
            out += "    at com.example.Node.call(Node.java:42)\n    at com.example.Main.run(Main.java:7)\n";
    }
    return out;
}

MessageTemplates::Interval afterInterval()
{
    const qint64 t0 = compareBase().toMSecsSinceEpoch();
    return {t0, t0 + 600000};
}

struct Head {
    QString pattern;
    qint64 ms = kNoTimestampMs;
    LogLevel level = LogLevel::Unknown;
    QString file;
    QString text;
};

// Первые строки записей модели БЕЗ фильтров — перебором через entryAt.
QVector<Head> recordHeads(LogModel& model)
{
    QVector<Head> out;
    int prevId = 0;
    const LogFile* prevFile = nullptr;
    for (int r = 0; r < model.rowCount(); ++r) {
        const auto e = model.entryAt(r);
        const LogFile* file = e->sourceFile().get();
        const bool head = e->isPlainText() || r == 0 || e->logicalEntryId() != prevId || file != prevFile;
        prevId = e->logicalEntryId();
        prevFile = file;
        if (!head)
            continue;
        out.append({MessageTemplates::normalize(e->message()), e->timestampMs(), e->level(), e->sourceFile()->filePath,
                    e->message()});
    }
    return out;
}

struct Counts {
    qint64 before = 0;
    qint64 after = 0;
    bool operator==(const Counts& o) const { return before == o.before && after == o.after; }
};

// Перебор: записи с меткой в интервалах, прошедшие уровни, скрытые файлы и
// исключение по подстроке (без учёта регистра).
QHash<QString, Counts> bruteCompare(const QVector<Head>& heads, const MessageTemplates::Interval& before,
                                    const MessageTemplates::Interval& after, const QSet<LogLevel>& levels = {},
                                    const QSet<QString>& hidden = {}, const QString& exclude = QString())
{
    QHash<QString, Counts> out;
    for (const Head& h : heads) {
        if (!hasTimestampMs(h.ms) || (!levels.isEmpty() && !levels.contains(h.level)) || hidden.contains(h.file)
            || (!exclude.isEmpty() && h.text.contains(exclude, Qt::CaseInsensitive)))
            continue;
        const bool inAfter = h.ms >= after.fromMs && h.ms < after.toMs;
        const bool inBefore = h.ms >= before.fromMs && h.ms < before.toMs;
        if (inAfter)
            ++out[h.pattern].after;
        else if (inBefore)
            ++out[h.pattern].before;
    }
    return out;
}

// Вид изменения — независимо от classify: пороги словами постановки.
MessageTemplates::Change expectedChange(qint64 n, qint64 m)
{
    using C = MessageTemplates::Change;
    if (n == 0)
        return m > 0 ? C::New : C::Same;
    if (m == 0)
        return C::Gone;
    if (m >= 2 * n && m - n >= 5)
        return C::Up;
    if (n >= 2 * m && n - m >= 5)
        return C::Down;
    return C::Same;
}

int rankOf(MessageTemplates::Change c)
{
    using C = MessageTemplates::Change;
    return c == C::New ? 0 : c == C::Up ? 1 : c == C::Down ? 2 : c == C::Gone ? 3 : 4;
}

// Итог против перебора: строки, числа, вид, порядок.
bool comparisonAgrees(const MessageTemplates::Comparison& got, const QHash<QString, Counts>& want, QString* why)
{
    if (got.rows.size() != want.size()) {
        *why = QStringLiteral("шаблонов %1 / %2").arg(got.rows.size()).arg(want.size());
        return false;
    }
    qint64 before = 0, after = 0;
    for (auto it = want.constBegin(); it != want.constEnd(); ++it) {
        before += it->before;
        after += it->after;
    }
    if (got.beforeRecords != before || got.afterRecords != after) {
        *why = QStringLiteral("записей %1 → %2, перебор %3 → %4").arg(got.beforeRecords).arg(got.afterRecords)
                   .arg(before).arg(after);
        return false;
    }
    for (int i = 0; i < got.rows.size(); ++i) {
        const MessageTemplates::ChangeRow& r = got.rows[i];
        const auto it = want.constFind(r.text);
        if (it == want.constEnd() || r.before != it->before || r.after != it->after
            || r.change != expectedChange(it->before, it->after) || MessageTemplates::normalize(r.example) != r.text) {
            *why = QStringLiteral("шаблон «%1»: %2 → %3, перебор %4 → %5, вид %6")
                       .arg(r.text).arg(r.before).arg(r.after).arg(it == want.constEnd() ? -1 : it->before)
                       .arg(it == want.constEnd() ? -1 : it->after).arg(int(r.change));
            return false;
        }
        if (i == 0)
            continue;
        // Порядок: New ↓стало, Up ↓отношение, Down ↓обратное, Gone ↓было, Same ↓стало.
        const MessageTemplates::ChangeRow& p = got.rows[i - 1];
        const int pr = rankOf(p.change), rr = rankOf(r.change);
        bool ok = pr <= rr;
        if (ok && pr == rr) {
            using C = MessageTemplates::Change;
            switch (r.change) {
            case C::New:
            case C::Same: ok = p.after >= r.after; break;
            case C::Gone: ok = p.before >= r.before; break;
            case C::Up: ok = double(p.after) / p.before >= double(r.after) / r.before; break;
            case C::Down: ok = double(p.before) / p.after >= double(r.before) / r.after; break;
            }
        }
        if (!ok) {
            *why = QStringLiteral("порядок: «%1» (%2 → %3) перед «%4» (%5 → %6)")
                       .arg(p.text).arg(p.before).arg(p.after).arg(r.text).arg(r.before).arg(r.after);
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// U-67: ширины колонок в узком доке
// ---------------------------------------------------------------------------

struct ColumnWidths {
    int viewport = 0;
    QVector<int> sections;   // ширины колонок; скрытая — -1
    bool hbar = false;
    int mode = -1;           // PatternsPanel::TimeWidth (у таблицы изменений — -1)
    QString text() const
    {
        QStringList parts;
        for (int w : sections)
            parts << QString::number(w);
        return QStringLiteral("вьюпорт %1, колонки [%2], режим %3%4")
            .arg(viewport).arg(parts.join(QLatin1Char(' '))).arg(mode)
            .arg(hbar ? QStringLiteral(", полоса вбок") : QString());
    }
    bool operator==(const ColumnWidths& o) const
    {
        return viewport == o.viewport && sections == o.sections && hbar == o.hbar && mode == o.mode;
    }
};

ColumnWidths columnWidths(QTreeView* view, int mode)
{
    ColumnWidths w;
    w.viewport = view->viewport()->width();
    for (int c = 0; c < view->header()->count(); ++c)
        w.sections << (view->header()->isSectionHidden(c) ? -1 : view->header()->sectionSize(c));
    w.hbar = view->horizontalScrollBar()->isVisible();
    w.mode = mode;
    return w;
}

// Ширина панели — и ждать, пока заголовок ляжет ровно по вьюпорту (у
// растянутой последней колонки так всегда, если остальным хватает места).
ColumnWidths resizePanel(PatternsPanel& panel, QTreeView* view, int width, bool compare)
{
    panel.resize(width, 400);
    const auto mode = [&]() { return compare ? -1 : int(panel.timeWidth()); };
    testdocs::waitFor([&]() { return view->header()->length() == view->viewport()->width(); }, 5000);
    // Ширина Count — по содержимому, отложенно: ещё круг событий.
    testdocs::pump(0);
    testdocs::waitFor([&]() { return view->header()->length() == view->viewport()->width(); }, 5000);
    return columnWidths(view, mode());
}

// Пороги и инварианты на одной ширине: полосы вбок нет, колонки не шире
// вьюпорта, у шаблона — не меньше kPatternMinChars знаков либо всё, что
// осталось; режим «Over time» — по правилу от нынешней ширины.
void checkWidthRules(PatternsPanel& panel, const ColumnWidths& w, const QString& name)
{
    int sum = 0;
    for (int s : w.sections)
        sum += qMax(0, s);
    check(!w.hbar && sum <= w.viewport, name + QStringLiteral(": без полосы вбок, колонки в вьюпорте — ") + w.text());
    const int count = w.sections.value(0), time = w.sections.value(1), pattern = w.sections.value(2);
    const int rest = w.viewport - count - qMax(0, time);
    check(pattern >= panel.charsWidth(PatternsPanel::kPatternMinChars) || pattern == rest,
          name + QStringLiteral(": шаблону не меньше %1 знаков (%2 px) либо всё оставшееся — ")
                     .arg(PatternsPanel::kPatternMinChars).arg(panel.charsWidth(PatternsPanel::kPatternMinChars))
                 + w.text());
    if (w.mode == int(PatternsPanel::TimeWidth::Full))
        check(pattern >= panel.charsWidth(PatternsPanel::kPatternFullChars),
              name + QStringLiteral(": при полной «Over time» шаблону ≥ %1 px — ")
                         .arg(panel.charsWidth(PatternsPanel::kPatternFullChars)) + w.text());
    if (w.mode == int(PatternsPanel::TimeWidth::Half))
        check(pattern >= panel.charsWidth(PatternsPanel::kPatternMinChars) && time > 0,
              name + QStringLiteral(": при половинной «Over time» шаблону ≥ %1 px — ")
                         .arg(panel.charsWidth(PatternsPanel::kPatternMinChars)) + w.text());
    if (w.mode == int(PatternsPanel::TimeWidth::Hidden))
        check(time == -1 && pattern == w.viewport - count,
              name + QStringLiteral(": «Over time» скрыта, шаблону — всё, кроме Count — ") + w.text());
}

void testPanelWidths(const QDir& tmp)
{
    QByteArray bytes;
    const char* messages[] = {
        "[worker-3] ERROR Failed to reserve stock for order 1042 because the warehouse service did not answer",
        "[main] INFO Heartbeat OK, lag=12ms, peers=4, all replicas are in sync with the primary node",
        "[worker-7] WARN Retrying the payment gateway call for invoice 77 after a timeout of 3000 ms",
    };
    for (int i = 0; i < 300; ++i)
        bytes += QStringLiteral("2026-03-05 09:%1:%2.000 %3\n")
                     .arg(i / 60 * 7 % 60, 2, 10, QLatin1Char('0')).arg(i % 60, 2, 10, QLatin1Char('0'))
                     .arg(QLatin1String(messages[i % 3]))
                     .toUtf8();
    const QString path = testdocs::writeFile(tmp, QStringLiteral("panel-widths.log"), bytes);
    testdocs::Document doc = testdocs::buildResident({path}, QString());
    const auto open = [&doc](PatternsPanel& panel) {
        panel.setAttribute(Qt::WA_ShowWithoutActivating);
        panel.resize(900, 400);
        panel.show();
        panel.setModel(doc.model.get());
        return testdocs::waitFor([&panel]() { return panel.hasResult() && !panel.isComputing(); }, 30000);
    };
    PatternsPanel panel;
    check(open(panel), QStringLiteral("ширины: шаблоны посчитаны"));
    auto* view = panel.findChild<QTreeView*>(QStringLiteral("patternsView"));
    if (!view) {
        check(false, QStringLiteral("ширины: таблица patternsView"));
        return;
    }
    // Полный текст шаблона — в подсказке ячейки (в узком доке он обрезан).
    const QString shown = view->model()->index(0, 2).data().toString();
    check(!shown.isEmpty() && view->model()->index(0, 2).data(Qt::ToolTipRole).toString().startsWith(shown),
          QStringLiteral("ширины: подсказка ячейки шаблона начинается шаблоном целиком «%1»").arg(shown));
    QHash<int, ColumnWidths> byWidth;
    for (int width : {900, 600, 450, 400, 320, 260}) {
        const ColumnWidths w = resizePanel(panel, view, width, false);
        byWidth.insert(width, w);
        checkWidthRules(panel, w, QStringLiteral("ширины, %1 px").arg(width));
    }
    check(byWidth.value(900).mode == int(PatternsPanel::TimeWidth::Full),
          QStringLiteral("ширины: на 900 px «Over time» полная — ") + byWidth.value(900).text());
    check(byWidth.value(260).mode != int(PatternsPanel::TimeWidth::Full),
          QStringLiteral("ширины: на 260 px «Over time» не полная — ") + byWidth.value(260).text());
    // Вернулась при расширении; 260 → 900 → 450 — как свежая панель на 450.
    check(resizePanel(panel, view, 900, false) == byWidth.value(900),
          QStringLiteral("ширины: снова 900 px — как раньше"));
    const ColumnWidths again = resizePanel(panel, view, 450, false);
    PatternsPanel fresh;
    check(open(fresh), QStringLiteral("ширины: свежая панель посчитала"));
    auto* freshView = fresh.findChild<QTreeView*>(QStringLiteral("patternsView"));
    const ColumnWidths first = freshView ? resizePanel(fresh, freshView, 450, false) : ColumnWidths();
    check(again == first, QStringLiteral("ширины: 260 → 900 → 450 (%1) = свежая на 450 (%2)").arg(again.text(), first.text()));
}

void testClassify()
{
    using C = MessageTemplates::Change;
    const struct {
        qint64 before, after;
        C change;
    } table[] = {
        {0, 0, C::Same}, {0, 1, C::New}, {0, 100, C::New}, {1, 0, C::Gone}, {50, 0, C::Gone},
        {4, 9, C::Up},       // вдвое и на 5 — Up
        {4, 8, C::Same},     // вдвое, но только на 4 (< kMinChangeRecords)
        {3, 6, C::Same},     // вдвое, на 3
        {5, 10, C::Up},      // ровно вдвое и ровно на 5
        {10, 19, C::Same},   // ×1.9
        {10, 20, C::Up},
        {9, 4, C::Down}, {8, 4, C::Same}, {20, 10, C::Down}, {19, 10, C::Same}, {6, 3, C::Same},
        {1, 6, C::Up}, {6, 1, C::Down}, {100, 100, C::Same},
    };
    for (const auto& row : table) {
        const C want = row.change;
        check(MessageTemplates::classify(row.before, row.after) == want
                  && want == expectedChange(row.before, row.after),
              QStringLiteral("classify %1 → %2 = %3").arg(row.before).arg(row.after).arg(int(want)));
    }
    const MessageTemplates::Interval after{1000, 4000};
    const MessageTemplates::Interval before = MessageTemplates::previousInterval(after);
    check(before.fromMs == -2000 && before.toMs == 1000 && before.lengthMs() == after.lengthMs(),
          QStringLiteral("previousInterval — той же длины прямо перед"));
    check(after.contains(1000) && !after.contains(4000) && before.contains(-2000) && !before.contains(1000),
          QStringLiteral("интервалы полуоткрытые"));
}

void testCompare(const QDir& tmp)
{
    const QString path = testdocs::writeFile(tmp, QStringLiteral("compare.log"), compareLog());
    const QString partA = testdocs::writeFile(tmp, QStringLiteral("compare-a.log"), compareLog(0, 2));
    const QString partB = testdocs::writeFile(tmp, QStringLiteral("compare-b.log"), compareLog(1, 2));
    const QString noise = testdocs::writeFile(
        tmp, QStringLiteral("noise.log"),
        testdocs::makeLogBytes(4000, 53, "\n", compareBase().addSecs(-1800), true, true, /*monotonic=*/false));
    const MessageTemplates::Interval after = afterInterval();
    const MessageTemplates::Interval before = MessageTemplates::previousInterval(after);
    QVector<QHash<QString, Counts>> perBackend;
    for (int backend = 0; backend < 2; ++backend) {
        const QString label = backend == 0 ? QStringLiteral("сравнение, резидентный") : QStringLiteral("сравнение, индексный");
        for (int merged = 0; merged < 2; ++merged) {
            const QString name = label + (merged ? QStringLiteral(", слитая вкладка") : QString());
            const QStringList paths = merged ? QStringList{partA, partB} : QStringList{path};
            testdocs::Document doc = backend == 0 ? testdocs::buildResident(paths, QString())
                                                  : testdocs::buildIndexed(paths, QString());
            check(doc.errors.isEmpty(), name + QStringLiteral(": загрузка ") + doc.errors.join(QLatin1Char(';')));
            LogModel& model = *doc.model;
            const QVector<Head> heads = recordHeads(model);
            const QHash<QString, Counts> want = bruteCompare(heads, before, after);
            const MessageTemplates::Comparison got = MessageTemplates::compare(model.scanSnapshot(false), before, after);
            QString why;
            check(comparisonAgrees(got, want, &why) && got.hasTimestamps && !got.cancelled,
                  name + QStringLiteral(": = перебор записей (%1 шаблонов) %2").arg(got.rows.size()).arg(why));
            perBackend.append(want);
            // Заданные виды и порядок.
            QStringList order;
            for (const auto& r : got.rows)
                order << QStringLiteral("%1 %2→%3").arg(int(r.change)).arg(r.before).arg(r.after);
            const QStringList expected = {
                QStringLiteral("0 0→3"),  QStringLiteral("0 0→1"), QStringLiteral("0 0→1"),     // New: Cache, Boundary, Deploy
                QStringLiteral("1 4→20"), QStringLiteral("1 3→9"), QStringLiteral("1 4→9"),     // Up: ×5, ×3, ×2.25
                QStringLiteral("2 30→10"),                                                     // Down
                QStringLiteral("3 7→0"),  QStringLiteral("3 1→0"),                              // Gone: Queue, Start
                QStringLiteral("4 20→20"), QStringLiteral("4 4→8"),                             // Same
            };
            check(order == expected, name + QStringLiteral(": виды и порядок «%1»").arg(order.join(QStringLiteral(", "))));
            check(got.rows.size() == 11 && got.rows[0].text.endsWith(QStringLiteral("Cache rebuilt for #"))
                      && got.rows[0].level == LogLevel::Error && got.rows[1].text.endsWith(QStringLiteral("Boundary event"))
                      && got.rows[8].text.endsWith(QStringLiteral("Start event"))
                      && got.rows[7].lastBeforeMs >= before.fromMs && got.rows[7].lastBeforeMs < before.toMs,
                  name + QStringLiteral(": запись на границе — в «стало», на начале «было» — в «было»"));
            // Прочие фильтры: уровни, исключение по подстроке, скрытый файл.
            {
                const QSet<LogLevel> levels{LogLevel::Info, LogLevel::Error, LogLevel::Warn};
                MessageTemplates::RecordFilter filter;
                filter.levels = levels;
                FilterRule rule;
                rule.text = QStringLiteral("timeout");
                rule.action = FilterRule::Action::Exclude;
                filter.rules.rules << rule;
                filter.rules.bindFields(model.availableFields());
                if (merged)
                    filter.hiddenFiles = {partB};
                const QHash<QString, Counts> wantFiltered =
                    bruteCompare(heads, before, after, levels, filter.hiddenFiles, QStringLiteral("timeout"));
                const auto filtered = MessageTemplates::compare(model.scanSnapshot(false), before, after, &filter);
                check(comparisonAgrees(filtered, wantFiltered, &why) && filtered.rows.size() < got.rows.size(),
                      name + QStringLiteral(": уровни, текст и файлы — как перебор (%1 шаблонов) %2")
                                 .arg(filtered.rows.size()).arg(why));
            }
            // Отмена.
            std::atomic_bool cancel{true};
            check(MessageTemplates::compare(model.scanSnapshot(false), before, after, nullptr, &cancel).cancelled,
                  name + QStringLiteral(": отмена"));
            // «Было» до начала лога — пусто.
            const MessageTemplates::Interval first{after.fromMs - 7200000, after.fromMs - 7200000 + 600000};
            const auto early = MessageTemplates::compare(model.scanSnapshot(false), MessageTemplates::previousInterval(first),
                                                         first);
            check(early.hasTimestamps && early.beforeRecords == 0 && early.afterRecords == 0,
                  name + QStringLiteral(": «было» до начала лога — пусто"));
        }
        // Неупорядоченный лог со стек-трейсами и строками без меток: против
        // перебора и против collect под фильтром времени вкладки.
        for (int merged = 0; merged < 2; ++merged) {
            const QString name = label + QStringLiteral(", шумный лог") + (merged ? QStringLiteral(", слитая вкладка") : QString());
            const QStringList paths = merged ? QStringList{noise, path} : QStringList{noise};
            testdocs::Document doc = backend == 0 ? testdocs::buildResident(paths, QString())
                                                  : testdocs::buildIndexed(paths, QString());
            LogModel& model = *doc.model;
            const QVector<Head> heads = recordHeads(model);
            const MessageTemplates::Interval a{compareBase().toMSecsSinceEpoch() - 1200000,
                                               compareBase().toMSecsSinceEpoch() - 600000};
            const MessageTemplates::Interval b = MessageTemplates::previousInterval(a);
            const auto want = bruteCompare(heads, b, a);
            const auto got = MessageTemplates::compare(model.scanSnapshot(false), b, a);
            QString why;
            check(comparisonAgrees(got, want, &why) && got.afterRecords > 100 && got.beforeRecords > 100,
                  name + QStringLiteral(": = перебор (%1 → %2 записей) %3").arg(got.beforeRecords).arg(got.afterRecords).arg(why));
            // «Стало» = шаблоны показанных строк под фильтром времени этим интервалом.
            model.setTimeRangeFilter(QDateTime::fromMSecsSinceEpoch(a.fromMs), QDateTime::fromMSecsSinceEpoch(a.toMs - 1));
            check(testdocs::settle(model, 0), name + QStringLiteral(": фильтр времени"));
            const MessageTemplates::Result shown = MessageTemplates::collect(model.scanSnapshot(true));
            QHash<QString, qint64> afterCounts;
            for (const auto& r : got.rows)
                if (r.after > 0)
                    afterCounts.insert(r.text, r.after);
            QHash<QString, qint64> shownCounts;
            for (const auto& p : shown.patterns)
                shownCounts.insert(p.text, p.count);
            check(afterCounts == shownCounts && shown.records == got.afterRecords,
                  name + QStringLiteral(": «стало» = шаблоны вкладки под фильтром времени (%1 / %2 записей)")
                             .arg(got.afterRecords).arg(shown.records));
        }
    }
    check(perBackend.size() == 4 && perBackend[0] == perBackend[2] && perBackend[1] == perBackend[3]
              && perBackend[0] == perBackend[1],
          QStringLiteral("сравнение: бэкенды и слитая вкладка дают одни и те же числа"));

    // Лог без меток: сравнивать нечего.
    const QString plain = testdocs::writeFile(tmp, QStringLiteral("plain.log"),
                                              QByteArray("alpha 1\nbeta 2\ngamma 3\nalpha 4\n"));
    for (int backend = 0; backend < 2; ++backend) {
        testdocs::Document doc = backend == 0 ? testdocs::buildResident({plain}, QString())
                                              : testdocs::buildIndexed({plain}, QString());
        const auto got = MessageTemplates::compare(doc.model->scanSnapshot(false), before, after);
        check(!got.hasTimestamps && got.rows.isEmpty(), QStringLiteral("сравнение без меток — hasTimestamps = false"));
    }
}

void testComparePanel(const QDir& tmp)
{
    const QString path = testdocs::writeFile(tmp, QStringLiteral("compare-panel.log"), compareLog());
    const QString plain = testdocs::writeFile(tmp, QStringLiteral("compare-plain.log"),
                                              QByteArray("alpha 1\nbeta 2\ngamma 3\nalpha 4\n"));
    const MessageTemplates::Interval after = afterInterval();
    const MessageTemplates::Interval before = MessageTemplates::previousInterval(after);
    for (int backend = 0; backend < 2; ++backend) {
        const QString name = backend == 0 ? QStringLiteral("сравнение в панели, резидентный")
                                          : QStringLiteral("сравнение в панели, индексный");
        testdocs::Document doc = backend == 0 ? testdocs::buildResident({path}, QString())
                                              : testdocs::buildIndexed({path}, QString());
        LogModel& model = *doc.model;
        PatternsPanel panel;
        panel.resize(560, 420);
        Spy collected, filter, next, status, modeChanges;
        QObject::connect(&panel, &PatternsPanel::collected, [&collected]() { ++collected.n; });
        QObject::connect(&panel, &PatternsPanel::filterRequested, [&filter](const QString& regex, bool exclude) {
            ++filter.n;
            filter.text = regex;
            filter.flag = exclude;
        });
        QObject::connect(&panel, &PatternsPanel::goToNextRequested, [&next](const QString& regex) {
            ++next.n;
            next.text = regex;
        });
        QObject::connect(&panel, &PatternsPanel::statusMessage, [&status](const QString& text) {
            ++status.n;
            status.text = text;
        });
        QObject::connect(&panel, &PatternsPanel::compareModeChanged, [&modeChanges](bool on) {
            ++modeChanges.n;
            modeChanges.flag = on;
        });
        panel.setModel(&model);
        panel.show();
        check(testdocs::waitFor([&]() { return collected.n >= 1 && !panel.isComputing(); }),
              name + QStringLiteral(": шаблоны посчитаны"));
        auto* compareButton = panel.findChild<QToolButton*>(QStringLiteral("patternsCompare"));
        auto* back = panel.findChild<QToolButton*>(QStringLiteral("patternsBack"));
        auto* normalView = panel.findChild<QTreeView*>(QStringLiteral("patternsView"));
        auto* compareView = panel.findChild<QTreeView*>(QStringLiteral("patternsCompareView"));
        auto* placeholder = panel.findChild<QLabel*>(QStringLiteral("patternsPlaceholder"));
        if (!compareButton || !back || !normalView || !compareView || !placeholder) {
            check(false, name + QStringLiteral(": элементы режима сравнения"));
            continue;
        }
        // Без фильтра времени — недоступно.
        check(!panel.canCompare() && !compareButton->isEnabled() && compareButton->isVisible(),
              name + QStringLiteral(": без фильтра времени кнопка недоступна"));
        panel.setCompareMode(true);
        check(!panel.isCompareMode() && modeChanges.n == 0, name + QStringLiteral(": без фильтра режим не включается"));
        // Одна граница — тоже нет.
        model.setTimeRangeFilter(QDateTime::fromMSecsSinceEpoch(after.fromMs), QDateTime());
        check(testdocs::settle(model, 0) && !compareButton->isEnabled(),
              name + QStringLiteral(": фильтр с одной границей — кнопка недоступна"));
        // Обе границы: фильтр времени включает конец — «стало» [09:00, 09:10).
        model.setTimeRangeFilter(QDateTime::fromMSecsSinceEpoch(after.fromMs),
                                 QDateTime::fromMSecsSinceEpoch(after.toMs - 1));
        check(testdocs::settle(model, 0) && compareButton->isEnabled(),
              name + QStringLiteral(": фильтр с обеими границами — кнопка доступна"));
        const int before0 = collected.n;
        QTest::mouseClick(compareButton, Qt::LeftButton);
        check(panel.isCompareMode() && modeChanges.n == 1 && modeChanges.flag,
              name + QStringLiteral(": кнопка включает сравнение"));
        check(testdocs::waitFor([&]() { return collected.n > before0 && !panel.isComputing() && panel.hasComparison(); }),
              name + QStringLiteral(": сравнение посчитано"));
        check(panel.compareTitle() == QStringLiteral("09:00–09:10 vs 08:50–09:00"),
              name + QStringLiteral(": заголовок «%1»").arg(panel.compareTitle()));
        check(compareView->isVisible() && !normalView->isVisible() && !compareButton->isVisible() && back->isVisible(),
              name + QStringLiteral(": таблица изменений вместо таблицы шаблонов"));
        // Таблица = compare по тем же строкам, без Same.
        const auto direct = MessageTemplates::compare(model.scanSnapshot(false), before, after);
        QStringList table, want;
        for (int r = 0; r < panel.changeRowCount(); ++r)
            table << panel.changeAt(r)->text + QStringLiteral(" %1→%2").arg(panel.changeAt(r)->before).arg(panel.changeAt(r)->after);
        for (const auto& r : direct.rows)
            if (r.change != MessageTemplates::Change::Same)
                want << r.text + QStringLiteral(" %1→%2").arg(r.before).arg(r.after);
        check(table == want && table.size() == 9, name + QStringLiteral(": таблица = compare без Same (%1 строк)").arg(table.size()));
        check(compareView->model()->columnCount() == 4
                  && compareView->model()->headerData(0, Qt::Horizontal).toString() == QStringLiteral("Change")
                  && compareView->model()->headerData(1, Qt::Horizontal).toString() == QStringLiteral("Before")
                  && compareView->model()->headerData(2, Qt::Horizontal).toString() == QStringLiteral("After")
                  && compareView->model()->index(0, 0).data().toString() == QStringLiteral("+ New")
                  && compareView->model()->index(3, 0).data().toString() == QStringLiteral("▲ Up ×5")
                  && compareView->model()->index(5, 0).data().toString() == QStringLiteral("▲ Up ×2.3")
                  && compareView->model()->index(6, 0).data().toString() == QStringLiteral("▼ Down ×3"),
              name + QStringLiteral(": колонки и подписи изменений («%1», «%2»)")
                         .arg(compareView->model()->index(3, 0).data().toString(),
                              compareView->model()->index(5, 0).data().toString()));
        // U-67: шаблон — всё оставшееся место, полосы вбок нет; узкие колонки — по содержимому.
        for (int width : {260, 450, 900}) {
            const ColumnWidths w = resizePanel(panel, compareView, width, true);
            int sum = 0;
            for (int c : w.sections)
                sum += qMax(0, c);
            check(!w.hbar && sum == w.viewport,
                  name + QStringLiteral(", %1 px: без полосы вбок, шаблон — остаток — ").arg(width) + w.text());
        }
        panel.resize(560, 420);
        panel.setShowUnchanged(true);
        check(panel.changeRowCount() == direct.rows.size(), name + QStringLiteral(": Show unchanged — все шаблоны"));
        panel.setShowUnchanged(false);
        // Gone: перехода нет (причина), Show Only — есть.
        int gone = -1;
        for (int r = 0; r < panel.changeRowCount() && gone < 0; ++r)
            if (panel.changeAt(r)->change == MessageTemplates::Change::Gone)
                gone = r;
        QString why;
        check(gone >= 0 && !panel.canGoToNext(gone, &why) && why.contains(QStringLiteral("time filter")),
              name + QStringLiteral(": у Gone переход недоступен: «%1»").arg(why));
        panel.requestAction(gone, PatternsPanel::Action::GoToNext);
        check(next.n == 0 && status.n == 1 && status.text == why, name + QStringLiteral(": Go to Next у Gone — сообщение"));
        panel.requestAction(gone, PatternsPanel::Action::Hide);
        check(filter.n == 1 && filter.flag && filter.text == MessageTemplates::regexFor(panel.changeAt(gone)->example),
              name + QStringLiteral(": Hide у Gone — регекс шаблона"));
        panel.requestAction(0, PatternsPanel::Action::GoToNext);
        check(next.n == 1 && panel.canGoToNext(0), name + QStringLiteral(": у New переход есть"));
        // Show Only первой строки (New, 3 записи «стало») — ровно её записи.
        const MessageTemplates::ChangeRow top = *panel.changeAt(0);
        panel.requestAction(0, PatternsPanel::Action::ShowOnly);
        check(filter.n == 2 && !filter.flag && filter.text == MessageTemplates::regexFor(top.example),
              name + QStringLiteral(": Show Only — регекс шаблона"));
        FilterRule rule;
        rule.text = filter.text;
        rule.isRegex = true;
        rule.caseSensitive = true;
        rule.wholeEntry = true;
        FilterRuleSet rules;
        rules.rules << rule;
        rules.bindFields(model.availableFields());
        const int before1 = collected.n;
        model.setFilterRules(rules);
        check(testdocs::settle(model, 0), name + QStringLiteral(": правило шаблона"));
        int records = 0;
        for (int r = 0; r < model.rowCount(); ++r)
            records += model.entryAt(r)->message().contains(QStringLiteral("Cache rebuilt")) ? 1 : 0;
        check(top.after == 3 && records == 3 && model.rowCount() >= 3,
              name + QStringLiteral(": Show Only оставляет ровно записи шаблона (%1 строк, %2 записей)")
                         .arg(model.rowCount()).arg(records));
        // Сравнение следует за прочими фильтрами: остался один шаблон.
        check(testdocs::waitFor([&]() { return collected.n > before1 && !panel.isComputing(); })
                  && panel.isCompareMode() && panel.changeRowCount() == 1 && panel.changeAt(0)->text == top.text,
              name + QStringLiteral(": сравнение следует за правилом (%1 строк)").arg(panel.changeRowCount()));
        model.setFilterRules(FilterRuleSet());
        check(testdocs::settle(model, 0), name + QStringLiteral(": правило снято"));
        // Выход кнопкой.
        QTest::mouseClick(back, Qt::LeftButton);
        check(!panel.isCompareMode() && modeChanges.n == 2 && !modeChanges.flag,
              name + QStringLiteral(": Back to Patterns"));
        check(testdocs::waitFor([&]() { return panel.hasResult() && !panel.isComputing(); }) && normalView->isVisible()
                  && !compareView->isVisible() && compareButton->isVisible(),
              name + QStringLiteral(": снова шаблоны показанных строк"));
        // Снятие фильтра времени заканчивает сравнение.
        panel.setCompareMode(true);
        check(panel.isCompareMode(), name + QStringLiteral(": снова сравнение"));
        model.setTimeRangeFilter(QDateTime(), QDateTime());
        check(testdocs::settle(model, 0) && !panel.isCompareMode() && !compareButton->isEnabled(),
              name + QStringLiteral(": снятый фильтр времени заканчивает сравнение"));
        // «Было» до начала лога — надпись вместо таблицы.
        const qint64 early = after.fromMs - 2 * 600000;
        model.setTimeRangeFilter(QDateTime::fromMSecsSinceEpoch(early), QDateTime::fromMSecsSinceEpoch(early + 600000 - 1));
        check(testdocs::settle(model, 0), name + QStringLiteral(": фильтр на начале лога"));
        panel.setCompareMode(true);
        check(testdocs::waitFor([&]() { return panel.hasComparison() && !panel.isComputing(); })
                  && panel.placeholderText().contains(QStringLiteral("Nothing was logged in the previous interval"))
                  && placeholder->isVisible() && !compareView->isVisible(),
              name + QStringLiteral(": пустое «было» — надпись «%1»").arg(panel.placeholderText()));
        panel.setModel(nullptr);
        check(!panel.isCompareMode(), name + QStringLiteral(": без модели — не сравнение"));

        // Лог без меток.
        testdocs::Document plainDoc = backend == 0 ? testdocs::buildResident({plain}, QString())
                                                   : testdocs::buildIndexed({plain}, QString());
        plainDoc.model->setTimeRangeFilter(QDateTime::fromMSecsSinceEpoch(after.fromMs),
                                           QDateTime::fromMSecsSinceEpoch(after.toMs - 1));
        testdocs::settle(*plainDoc.model, 0);
        panel.setModel(plainDoc.model.get());
        panel.setCompareMode(true);
        check(testdocs::waitFor([&]() { return panel.hasComparison() && !panel.isComputing(); })
                  && panel.placeholderText().contains(QStringLiteral("timestamp")) && placeholder->isVisible(),
              name + QStringLiteral(": без меток — надпись «%1»").arg(panel.placeholderText()));
        panel.setModel(nullptr);
    }
}

} // namespace

// Фильтр времени → интервалы и заголовок сравнения: «было» той же показанной
// длины прямо перед фильтром, границы — как их видит пользователь, без
// технического «+1 мс»; точность — какая нужна, дата — только в разных сутках.
void testCompareTitles(const QDir& tmp)
{
    const QDate day(2026, 3, 2);
    const auto at = [](const QDate& d, int h, int m, int s = 0, int ms = 0) {
        return QDateTime(d, QTime(h, m, s, ms)).toMSecsSinceEpoch();
    };
    struct Case {
        const char* label;
        qint64 from, to;              // фильтр, обе границы включительно
        qint64 beforeFrom, beforeTo;  // ожидаемое «было» [from, to)
        QString title;
    };
    const QString dash = QString(QChar(0x2013));
    const auto t = [&dash](const char* a, const char* b, const char* c, const char* d) {
        return QLatin1String(a) + dash + QLatin1String(b) + QStringLiteral(" vs ") + QLatin1String(c) + dash
               + QLatin1String(d);
    };
    const QDate prev = day.addDays(-1);
    const QVector<Case> cases = {
        {"круглый минутный", at(day, 9, 10), at(day, 9, 20), at(day, 9, 0), at(day, 9, 10),
         t("09:10", "09:20", "09:00", "09:10")},
        {"с секундами", at(day, 9, 10, 30), at(day, 9, 12), at(day, 9, 9), at(day, 9, 10, 30),
         t("09:10:30", "09:12:00", "09:09:00", "09:10:30")},
        {"с миллисекундами", at(day, 9, 10, 0, 250), at(day, 9, 10, 1), at(day, 9, 9, 59, 500), at(day, 9, 10, 0, 250),
         t("09:10:00.250", "09:10:01.000", "09:09:59.500", "09:10:00.250")},
        {"корзина таймлайна (To = следующая − 1 мс)", at(day, 9, 10), at(day, 9, 19, 59, 999), at(day, 9, 0),
         at(day, 9, 10), t("09:10", "09:20", "09:00", "09:10")},
        {"секундная корзина таймлайна", at(day, 9, 10, 30), at(day, 9, 10, 59, 999), at(day, 9, 10), at(day, 9, 10, 30),
         t("09:10:30", "09:11:00", "09:10:00", "09:10:30")},
        {"через полночь", at(day, 0, 0), at(day, 0, 10), at(prev, 23, 50), at(day, 0, 0),
         t("02.03 00:00", "02.03 00:10", "01.03 23:50", "02.03 00:00")},
        {"конец ровно в полночь — те же сутки", at(prev, 23, 50), at(day, 0, 0), at(prev, 23, 40), at(prev, 23, 50),
         t("23:50", "00:00", "23:40", "23:50")},
        {"корзина до полуночи", at(prev, 23, 50), at(prev, 23, 59, 59, 999), at(prev, 23, 40), at(prev, 23, 50),
         t("23:50", "00:00", "23:40", "23:50")},
    };
    for (const Case& c : cases) {
        const MessageTemplates::Interval after = MessageTemplates::intervalOfTimeFilter(c.from, c.to);
        const MessageTemplates::Interval before = MessageTemplates::previousInterval(after);
        const QString title = PatternsPanel::intervalsTitle(after, before);
        check(after.fromMs == c.from && after.toMs == c.to + 1 && after.contains(c.from) && after.contains(c.to)
                  && !after.contains(c.to + 1),
              QStringLiteral("заголовок, %1: «стало» — фильтр с обеими границами").arg(QLatin1String(c.label)));
        check(before.fromMs == c.beforeFrom && before.toMs == c.beforeTo && !before.contains(c.from),
              QStringLiteral("заголовок, %1: «было» [%2, %3), ждали [%4, %5)")
                  .arg(QLatin1String(c.label)).arg(before.fromMs).arg(before.toMs).arg(c.beforeFrom).arg(c.beforeTo));
        check(title == c.title, QStringLiteral("заголовок, %1: «%2», ждали «%3»").arg(QLatin1String(c.label), title, c.title));
    }

    // Круглый фильтр 09:00:00.000 – 09:10:00.000 в панели: числа — перебор по
    // тем же границам (записи ровно на 09:00 и 09:10 — «стало», на 08:50 — «было»).
    const QString path = testdocs::writeFile(tmp, QStringLiteral("compare-round.log"), compareLog());
    const qint64 t0 = compareBase().toMSecsSinceEpoch();
    const qint64 tenMin = 600000;
    const MessageTemplates::Interval wantAfter{t0, t0 + tenMin + 1};
    const MessageTemplates::Interval wantBefore{t0 - tenMin, t0};
    for (int backend = 0; backend < 2; ++backend) {
        const QString name = backend == 0 ? QStringLiteral("круглый фильтр, резидентный")
                                          : QStringLiteral("круглый фильтр, индексный");
        testdocs::Document doc = backend == 0 ? testdocs::buildResident({path}, QString())
                                              : testdocs::buildIndexed({path}, QString());
        LogModel& model = *doc.model;
        const QHash<QString, Counts> want = bruteCompare(recordHeads(model), wantBefore, wantAfter);
        model.setTimeRangeFilter(QDateTime::fromMSecsSinceEpoch(t0), QDateTime::fromMSecsSinceEpoch(t0 + tenMin));
        check(testdocs::settle(model, 0), name + QStringLiteral(": фильтр"));
        PatternsPanel panel;
        panel.resize(560, 420);
        panel.setModel(&model);
        panel.show();
        panel.setCompareMode(true);
        check(testdocs::waitFor([&]() { return panel.hasComparison() && !panel.isComputing(); }),
              name + QStringLiteral(": сравнение посчитано"));
        QString why;
        check(comparisonAgrees(panel.comparison(), want, &why),
              name + QStringLiteral(": числа = перебор по [08:50, 09:00) и [09:00, 09:10] %1").arg(why));
        qint64 late = -1, start = -1;
        for (const auto& r : panel.comparison().rows) {
            if (r.text.contains(QStringLiteral("Late event")))
                late = r.after;
            if (r.text.contains(QStringLiteral("Start event")))
                start = r.before;
        }
        check(late == 2 && start == 1,
              name + QStringLiteral(": запись ровно на конце фильтра — «стало» (%1), на начале «было» — «было» (%2)")
                         .arg(late).arg(start));
        const QString title = panel.compareTitle();
        check(title == QStringLiteral("09:00") + dash + QStringLiteral("09:10 vs 08:50") + dash + QStringLiteral("09:00"),
              name + QStringLiteral(": заголовок «%1»").arg(title));
        auto* status = panel.findChild<QLabel*>(QStringLiteral("patternsStatus"));
        check(status && status->text().contains(QStringLiteral(" records")) && !status->text().contains(QStringLiteral(" ms")),
              name + QStringLiteral(": в строке состояния нет «0 ms» («%1»)").arg(status ? status->text() : QString()));
    }
}

void testPluralFormsAndNoPlaceholderS(const QDir& tmpDir)
{
    check(ShortCount::noun(0, u"record", u"records") == QStringLiteral("records"), QStringLiteral("plural 0"));
    check(ShortCount::noun(1, u"record", u"records") == QStringLiteral("record"), QStringLiteral("singular 1"));
    check(ShortCount::noun(2, u"record", u"records") == QStringLiteral("records"), QStringLiteral("plural 2"));
    check(ShortCount::plural(0, u"bookmark", u"bookmarks", true) == QStringLiteral("0 bookmarks"),
          QStringLiteral("plural format 0"));
    check(ShortCount::plural(1, u"bookmark", u"bookmarks", true) == QStringLiteral("1 bookmark"),
          QStringLiteral("plural format 1"));
    check(ShortCount::plural(1234, u"entry", u"entries", true) == QStringLiteral("1,234 entries"),
          QStringLiteral("plural format 1234"));

    // Одна строка и один шаблон в PatternsPanel: «1 pattern in 1 record», без «(s)» и «1 records».
    const QString singlePath = testdocs::writeFile(
        tmpDir, QStringLiteral("single.log"), QByteArray("2026-04-01 10:00:00.000 INFO Single event occurred\n"));
    testdocs::Document doc = testdocs::buildResident({singlePath}, QString());
    PatternsPanel panel;
    panel.resize(700, 400);
    panel.setModel(doc.model.get());
    panel.show();
    check(testdocs::waitFor([&]() { return panel.rowCount() == 1 && !panel.isComputing(); }),
          QStringLiteral("single-record PatternsPanel collects 1 row"));
    auto* status = panel.findChild<QLabel*>(QStringLiteral("patternsStatus"));
    check(status && status->text().startsWith(QStringLiteral("1 pattern in 1 record")),
          QStringLiteral("singular status in PatternsPanel (%1)").arg(status ? status->text() : QString()));
    auto* tree = panel.findChild<QTreeView*>(QStringLiteral("patternsView"));
    const QString tip = tree && tree->model()
        ? tree->model()->data(tree->model()->index(0, 0), Qt::ToolTipRole).toString()
        : QString();
    check(tip.contains(QStringLiteral("1 record")) && !tip.contains(QStringLiteral("1 records"))
              && !tip.contains(QStringLiteral("(s)")),
          QStringLiteral("singular tooltip in PatternsPanel (%1)").arg(tip));

    // Строковые литералы и тексты .ui в src/ не содержат заглушек «word(s)».
    QString srcDir;
#ifdef DENDROLOG_SRC_DIR
    srcDir = QStringLiteral(DENDROLOG_SRC_DIR);
#endif
    if (!srcDir.isEmpty() && QFileInfo::exists(srcDir)) {
        const QRegularExpression strRe(QStringLiteral("\"(?:\\\\.|[^\"\\\\])*\"|<string>[^<]*</string>"));
        const QRegularExpression wordSRe(QStringLiteral("[A-Za-z]{2,}\\(s\\)"));
        QStringList offenders;
        QDirIterator it(srcDir, {QStringLiteral("*.h"), QStringLiteral("*.cpp"), QStringLiteral("*.ui")},
                        QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
                continue;
            const QString content = QString::fromUtf8(f.readAll());
            auto mit = strRe.globalMatch(content);
            while (mit.hasNext()) {
                const QString literal = mit.next().captured(0);
                const auto m = wordSRe.match(literal);
                if (m.hasMatch())
                    offenders << QFileInfo(path).fileName() + QStringLiteral(": ") + m.captured(0);
            }
        }
        check(offenders.isEmpty(),
              QStringLiteral("no word(s) placeholders remain in src/: %1").arg(offenders.join(QStringLiteral(", "))));
    }
    Q_UNUSED(tmpDir);
}

void testTableTsvCopy(const QDir& tmp)
{
    QByteArray bytes;
    const QDateTime base(QDate(2026, 3, 5), QTime(9, 0, 0));
    const qint64 t0 = base.toMSecsSinceEpoch();
    auto appendLines = [&](qint64 ms, const char* msg, int count) {
        const QByteArray ts = QDateTime::fromMSecsSinceEpoch(ms)
                                  .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"))
                                  .toUtf8();
        for (int i = 0; i < count; ++i) {
            bytes += ts;
            bytes += " [main] INFO - ";
            bytes += msg;
            bytes += "\n";
        }
    };
    // [08:50, 09:00) "before": 10 sync task failed + 6 old job stopped.
    appendLines(t0 - 300000, "sync task failed", 10);
    appendLines(t0 - 240000, "old job stopped", 6);
    // [09:00, 09:10) "after": 1050 sync task failed + 25 health check ok + 4 sync worker started.
    appendLines(t0 + 60000, "sync task failed", 1050);
    appendLines(t0 + 120000, "health check ok", 25);
    appendLines(t0 + 180000, "sync worker started", 4);

    const QString path = testdocs::writeFile(tmp, QStringLiteral("patterns-tsv.log"), bytes);
    testdocs::Document doc = testdocs::buildResident({path}, QString());
    check(doc.model != nullptr, QStringLiteral("Patterns TSV: test document loaded"));
    if (!doc.model)
        return;

    PatternsPanel panel;
    panel.resize(640, 420);
    int collectedCount = 0;
    QObject::connect(&panel, &PatternsPanel::collected, [&collectedCount]() { ++collectedCount; });
    panel.setModel(doc.model.get());
    panel.show();
    check(testdocs::waitFor([&]() { return collectedCount >= 1 && panel.hasResult() && !panel.isComputing(); }),
          QStringLiteral("Patterns TSV: initial collection completed"));

    QTreeView* normalView = panel.tableView();
    check(normalView && normalView->selectionMode() == QAbstractItemView::ExtendedSelection,
          QStringLiteral("Patterns TSV: normal table uses ExtendedSelection"));

    // 1. Normal mode: Copy Table omits Over time sparkline column (2 columns: Count\tPattern) & uses ungrouped counts.
    {
        std::unique_ptr<QMenu> menu(panel.createMenu(0));
        QAction* copyTable = menu->findChild<QAction*>(QStringLiteral("patternCopyTable"));
        check(copyTable && copyTable->isEnabled(), QStringLiteral("Patterns TSV: Copy Table enabled"));
        copyTable->trigger();
    }
    const QString fullTsv = QApplication::clipboard()->text();
    const QStringList fullLines = fullTsv.split(QLatin1Char('\n'));
    check(fullLines.size() == panel.rowCount() + 1 && panel.rowCount() == 4,
          QStringLiteral("Patterns TSV: normal Copy Table line count (%1 for %2 rows)")
              .arg(fullLines.size()).arg(panel.rowCount()));
    check(fullLines.value(0) == QStringLiteral("Count\tPattern"),
          QStringLiteral("Patterns TSV: normal header '%1'").arg(fullLines.value(0)));
    for (int r = 0; r < panel.rowCount(); ++r) {
        const auto* pat = panel.patternAt(r);
        const QStringList cells = fullLines.value(r + 1).split(QLatin1Char('\t'));
        const QString wantText = pat->text.mid(MessageTemplates::displayStart(pat->text));
        check(cells.size() == 2 && cells[0] == QString::number(pat->count) && cells[1] == wantText,
              QStringLiteral("Patterns TSV: normal row %1 round-trip '%2'").arg(r).arg(fullLines.value(r + 1)));
    }
    check(fullLines.value(1).startsWith(QStringLiteral("1060\t")),
          QStringLiteral("Patterns TSV: >= 1000 ungrouped count '%1'").arg(fullLines.value(1)));

    // 2. Search + Rarest sort order preserved & Ctrl+C multi-row copy (no header).
    panel.setSort(PatternsPanel::Sort::Rarest);
    panel.setSearchText(QStringLiteral("sync"));
    check(panel.rowCount() == 2 && panel.patternAt(0)->count == 4 && panel.patternAt(1)->count == 1060,
          QStringLiteral("Patterns TSV: Rarest + search 'sync' ordered (%1 rows)").arg(panel.rowCount()));
    {
        std::unique_ptr<QMenu> menu(panel.createMenu(0));
        QAction* copyTable = menu->findChild<QAction*>(QStringLiteral("patternCopyTable"));
        copyTable->trigger();
    }
    const QString filteredTsv = QApplication::clipboard()->text();
    const QStringList filteredLines = filteredTsv.split(QLatin1Char('\n'));
    check(filteredLines.size() == 3 && filteredLines[0] == QStringLiteral("Count\tPattern")
              && filteredLines[1].startsWith(QStringLiteral("4\t"))
              && filteredLines[2].startsWith(QStringLiteral("1060\t")),
          QStringLiteral("Patterns TSV: filtered/sorted Copy Table '%1'").arg(filteredTsv));

    if (normalView && normalView->model()) {
        normalView->selectionModel()->clearSelection();
        normalView->selectionModel()->select(normalView->model()->index(0, 0),
                                             QItemSelectionModel::Select | QItemSelectionModel::Rows);
        normalView->selectionModel()->select(normalView->model()->index(1, 0),
                                             QItemSelectionModel::Select | QItemSelectionModel::Rows);
        std::unique_ptr<QMenu> menu(panel.createMenu(0));
        QAction* copyRow = menu->findChild<QAction*>(QStringLiteral("patternCopyRow"));
        check(copyRow && copyRow->isEnabled() && copyRow->text() == QStringLiteral("Copy Selected Rows"),
              QStringLiteral("Patterns TSV: Copy Selected Rows label (%1)").arg(copyRow ? copyRow->text() : QString()));
        QApplication::clipboard()->clear();
        QKeyEvent copyKey(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
        QApplication::sendEvent(normalView, &copyKey);
        check(QApplication::clipboard()->text() == filteredLines.mid(1).join(QLatin1Char('\n')),
              QStringLiteral("Patterns TSV: normal Ctrl+C multi-row TSV '%1'").arg(QApplication::clipboard()->text()));
    }
    panel.setSearchText(QString());

    // 3. Compare mode: 4 columns Change\tBefore\tAfter\tPattern, ungrouped >= 1000, Ctrl+C & Copy Row.
    doc.model->setTimeRangeFilter(QDateTime::fromMSecsSinceEpoch(t0),
                                  QDateTime::fromMSecsSinceEpoch(t0 + 600000 - 1));
    check(testdocs::settle(*doc.model, 0) && panel.canCompare(),
          QStringLiteral("Patterns TSV: compare mode available after time filter"));
    const int beforeCompare = collectedCount;
    panel.setCompareMode(true);
    check(testdocs::waitFor([&]() {
        return collectedCount > beforeCompare && !panel.isComputing() && panel.hasComparison();
    }), QStringLiteral("Patterns TSV: compare results ready"));

    QTreeView* compareView = panel.compareTableView();
    check(compareView && compareView->selectionMode() == QAbstractItemView::ExtendedSelection,
          QStringLiteral("Patterns TSV: compare table uses ExtendedSelection"));
    {
        std::unique_ptr<QMenu> menu(panel.createMenu(0));
        QAction* copyTable = menu->findChild<QAction*>(QStringLiteral("patternCopyTable"));
        check(copyTable && copyTable->isEnabled(), QStringLiteral("Patterns TSV: compare Copy Table enabled"));
        copyTable->trigger();
    }
    const QString compareTsv = QApplication::clipboard()->text();
    const QStringList compareLines = compareTsv.split(QLatin1Char('\n'));
    check(compareLines.size() == panel.changeRowCount() + 1 && panel.changeRowCount() == 4,
          QStringLiteral("Patterns TSV: compare Copy Table lines (%1 for %2 rows)")
              .arg(compareLines.size()).arg(panel.changeRowCount()));
    check(compareLines.value(0) == QStringLiteral("Change\tBefore\tAfter\tPattern"),
          QStringLiteral("Patterns TSV: compare header '%1'").arg(compareLines.value(0)));
    bool sawUngrouped1050 = false;
    for (int r = 0; r < panel.changeRowCount(); ++r) {
        const auto* ch = panel.changeAt(r);
        const QStringList cells = compareLines.value(r + 1).split(QLatin1Char('\t'));
        const QString wantText = ch->text.mid(MessageTemplates::displayStart(ch->text));
        check(cells.size() == 4 && cells[0] == PatternsPanel::changeText(*ch)
                  && cells[1] == QString::number(ch->before) && cells[2] == QString::number(ch->after)
                  && cells[3] == wantText,
              QStringLiteral("Patterns TSV: compare row %1 round-trip '%2'").arg(r).arg(compareLines.value(r + 1)));
        if (cells.value(2) == QStringLiteral("1050"))
            sawUngrouped1050 = true;
    }
    check(sawUngrouped1050, QStringLiteral("Patterns TSV: compare saw ungrouped 1050"));

    if (compareView && compareView->model()) {
        compareView->selectionModel()->clearSelection();
        {
            std::unique_ptr<QMenu> menu(panel.createMenu(2));
            QAction* copyRow = menu->findChild<QAction*>(QStringLiteral("patternCopyRow"));
            check(copyRow && copyRow->isEnabled() && copyRow->text() == QStringLiteral("Copy Row"),
                  QStringLiteral("Patterns TSV: single Copy Row on compare mode"));
            copyRow->trigger();
            check(QApplication::clipboard()->text() == compareLines.value(3),
                  QStringLiteral("Patterns TSV: compare single Copy Row '%1'").arg(QApplication::clipboard()->text()));
        }
        compareView->selectionModel()->select(compareView->model()->index(0, 0),
                                              QItemSelectionModel::Select | QItemSelectionModel::Rows);
        compareView->selectionModel()->select(compareView->model()->index(1, 0),
                                              QItemSelectionModel::Select | QItemSelectionModel::Rows);
        QApplication::clipboard()->clear();
        QKeyEvent copyKey(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
        QApplication::sendEvent(compareView, &copyKey);
        check(QApplication::clipboard()->text() == compareLines.mid(1, 2).join(QLatin1Char('\n')),
              QStringLiteral("Patterns TSV: compare Ctrl+C multi-row TSV '%1'").arg(QApplication::clipboard()->text()));
    }

    QApplication::clipboard()->clear();
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QTemporaryDir tmpDir;
    testNormalize();
    testRegex();
    testCollect(QDir(tmpDir.path()));
    testPanel(QDir(tmpDir.path()));
    testPanelWidths(QDir(tmpDir.path()));
    testClassify();
    testCompare(QDir(tmpDir.path()));
    testComparePanel(QDir(tmpDir.path()));
    testCompareTitles(QDir(tmpDir.path()));
    testPluralFormsAndNoPlaceholderS(QDir(tmpDir.path()));
    testTableTsvCopy(QDir(tmpDir.path()));
    std::fprintf(stderr, "message_templates: %d проверок, %d провалов\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
