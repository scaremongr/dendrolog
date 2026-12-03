// Шаблоны сообщений (F-15): ядро MessageTemplates и док Patterns.
//
//   1. normalize — таблица (числа, hex, IP, метка времени, кириллица,
//      буквальный «#», строка длиннее предела) и displayStart.
//   2. regexFor — регекс шаблона находит РОВНО строки того же шаблона:
//      заданные строки (спецсимволы регекса, буквальный «#», регистр,
//      кириллица) и 300 случайных против нормализации перебором.
//   3. collect — на обоих бэкендах против перебора записей модели: число
//      записей шаблона, первая и последняя метка, уровень первой, корзины
//      времени, порядок; под фильтром — только показанные строки; бэкенды
//      согласны; отмена.
//   4. Statistics берёт ту же нормализацию: топ сообщений = первые шаблоны.
//   5. PatternsPanel — таблица, сортировки, поиск, действия (регекс правила
//      оставляет ровно записи шаблона), пересбор на фильтр, скрытая панель не
//      считает.

#include "filterruleset.h"
#include "logmodel.h"
#include "logscan.h"
#include "messagetemplates.h"
#include "patternspanel.h"
#include "statisticspanel.h"
#include "testdocuments.h"
#include "userregex.h"

#include <QApplication>
#include <QClipboard>
#include <QHash>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTemporaryDir>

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
};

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
        const bool binsOk = p.bins.isEmpty() ? (it->timed == 0 || got.tMinMs == got.tMaxMs)
                                             : (p.bins.size() == MessageTemplates::kBins && inBins == it->timed);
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

} // namespace

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QTemporaryDir tmpDir;
    testNormalize();
    testRegex();
    testCollect(QDir(tmpDir.path()));
    testPanel(QDir(tmpDir.path()));
    std::fprintf(stderr, "message_templates: %d проверок, %d провалов\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
