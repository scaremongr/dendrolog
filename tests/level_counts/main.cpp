// ============================================================================
// level_counts — числа на кнопках уровней (U-48): LogModel::levelCounts.
//   • оба бэкенда, одна и слитая вкладка (живые файлы, LogViewWidget):
//     записи каждого уровня во всей вкладке против перебора строк без
//     фильтра (entryAt: первая строка записи или свободный текст — правило
//     Statistics) и против самой Statistics (collectDocumentStats по
//     scanSnapshot(false));
//   • фильтры уровней, времени, текста и файла чисел не меняют;
//   • дозапись (в том числе продолжение записи отдельной порцией и строка без
//     '\n', дописанная потом), полная перезагрузка (переписанный файл),
//     удаление файла с диска и его возврат, добавление файла во вкладку;
//   • levelCountsChanged приходит, когда числа сменились;
//   • LineIndex::levelCounts по первым N строкам (база блока + проход в
//     блоке) против перебора, в том числе после truncateFrom.
//   • вид кнопки (LevelButtons): подпись, приглушение, ширина не прыгает в
//     пределах разрядности.
// ============================================================================

#include "appsettings.h"
#include "cardframe.h"
#include "levelbuttons.h"
#include "lineindex.h"
#include "logviewwidget.h"
#include "statisticspanel.h"
#include "testdocuments.h"
#include "viewidle.h"

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QSet>
#include <QTemporaryDir>
#include <QToolBar>
#include <QToolButton>
#include <cstdio>

static int failures = 0;
#define CHECK(condition, label) do { \
    if (!(condition)) { ++failures; std::fprintf(stderr, "FAIL: %s (line %d)\n", qPrintable(QString(label)), __LINE__); } \
} while (0)

static bool settled(LogViewWidget& tab)
{
    return testdocs::waitFor([&] { return !tab.isLoading(); }, 60000)
        && testdocs::settleViews(*tab.model(), [&] { return tab.isLoading(); });
}

static QString countsText(const LogLevelCounts& c)
{
    QStringList parts;
    for (qint64 n : c)
        parts << QString::number(n);
    return parts.join(QLatin1Char('/'));
}

// Перебор: все строки модели без фильтра, запись считается по первой строке
// (файл + id записи), свободный текст — каждая строка.
static LogLevelCounts bruteForce(LogModel& model)
{
    LogLevelCounts out{};
    QSet<QPair<const LogFile*, int>> seen;
    for (int r = 0; r < model.rowCount(); ++r) {
        const auto e = model.entryAt(r);
        const QPair<const LogFile*, int> key(e->sourceFile().get(), e->logicalEntryId());
        if (e->isPlainText() || !seen.contains(key)) {
            seen.insert(key);
            ++out[int(e->level())];
        }
    }
    return out;
}

static LogLevelCounts fromStatistics(LogModel& model)
{
    const DocumentStats s = collectDocumentStats(model.scanSnapshot(false), nullptr, 0);
    LogLevelCounts out{};
    for (int i = 0; i < kLogLevelCount; ++i)
        out[i] = s.levelCounts[i];
    return out;
}

// Числа модели против перебора (без фильтра) и Statistics; затем каждый
// фильтр чисел не меняет.
static void checkCounts(LogViewWidget& tab, const QString& label, bool withFilters = false)
{
    LogModel& model = *tab.model();
    CHECK(!model.hasFilters(), label + ": checked without filters");
    const LogLevelCounts expected = bruteForce(model);
    const LogLevelCounts got = model.levelCounts();
    CHECK(got == expected, QStringLiteral("%1: counts %2, brute force %3")
                               .arg(label, countsText(got), countsText(expected)));
    const LogLevelCounts stats = fromStatistics(model);
    CHECK(got == stats, QStringLiteral("%1: counts %2, Statistics %3")
                            .arg(label, countsText(got), countsText(stats)));
    qint64 total = 0;
    for (qint64 n : got)
        total += n;
    CHECK(total > 0, label + ": something counted");
    if (!withFilters)
        return;

    const auto unchanged = [&](const QString& what) {
        CHECK(settled(tab), label + ": " + what + " settles");
        CHECK(model.levelCounts() == expected,
              QStringLiteral("%1: %2 changed the counts to %3 (expected %4)")
                  .arg(label, what, countsText(model.levelCounts()), countsText(expected)));
    };
    model.setLogLevelFilter({LogLevel::Error});
    unchanged(QStringLiteral("level filter"));
    model.setLogLevelFilter({});
    const QDateTime base = testdocs::fixtureBaseTime();
    model.setTimeRangeFilter(base.addSecs(60), base.addSecs(200));
    unchanged(QStringLiteral("time filter"));
    model.setTimeRangeFilter(QDateTime(), QDateTime());
    FilterRuleSet rules;
    FilterRule rule;
    rule.text = QStringLiteral("Disk");
    rules.rules.append(rule);
    model.setFilterRules(rules);
    unchanged(QStringLiteral("text filter"));
    model.setFilterRules(FilterRuleSet());
    if (model.labeledFiles().size() > 1) {
        model.setHiddenFiles({model.labeledFiles().first().file->filePath});
        unchanged(QStringLiteral("file filter"));
        model.setHiddenFiles({});
    }
    CHECK(settled(tab) && !model.hasFilters(), label + ": filters off");
}

static void checkTab(const QDir& dir, bool indexed)
{
    const QString label = indexed ? QStringLiteral("indexed") : QStringLiteral("resident");
    AppSettings::instance().setIndexedThresholdMB(indexed ? 0 : 512);
    const QDateTime base = testdocs::fixtureBaseTime();
    const QString a = testdocs::writeFile(dir, QStringLiteral("a-%1.log").arg(label),
        testdocs::makeLogBytes(400, 21, "\n", base, /*preamble=*/true, true, true));
    const QString b = testdocs::writeFile(dir, QStringLiteral("b-%1.log").arg(label),
        testdocs::makeLogBytes(250, 22, "\r\n", base.addSecs(40), false, true, false));

    LogViewWidget tab;
    tab.resize(900, 500);
    tab.show();
    int signals_ = 0;
    QObject::connect(tab.model(), &LogModel::levelCountsChanged, [&] { ++signals_; });
    tab.addLogFile(a);
    CHECK(settled(tab), label + ": one file loads");
    CHECK(tab.model()->isIndexedBackend() == indexed, label + ": backend");
    CHECK(signals_ > 0, label + ": levelCountsChanged on load");
    checkCounts(tab, label + ", one file", /*withFilters=*/true);

    // Второй файл: слитая вкладка.
    tab.addLogFile(b);
    CHECK(settled(tab), label + ": merged tab loads");
    CHECK(tab.model()->labeledFiles().size() == 2, label + ": two files");
    checkCounts(tab, label + ", merged", /*withFilters=*/true);

    // Дозапись: запись, продолжение отдельной порцией, строка без '\n'.
    const QString ts = base.addSecs(3600).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    LogModel& model = *tab.model();
    signals_ = 0;
    CHECK(testdocs::appendToFile(a, (ts + " [main] ERROR - appended failure\n").toUtf8()), label + ": append");
    tab.reloadChangedFiles(true);
    CHECK(settled(tab), label + ": append settles");
    CHECK(signals_ > 0, label + ": levelCountsChanged on append");
    checkCounts(tab, label + ", appended record");
    const qint64 errors = model.levelCounts()[int(LogLevel::Error)];
    CHECK(testdocs::appendToFile(a, QByteArray("    at com.example.Tail.call(Tail.java:1)\n")),
          label + ": append continuation");
    tab.reloadChangedFiles(true);
    CHECK(settled(tab), label + ": continuation settles");
    CHECK(model.levelCounts()[int(LogLevel::Error)] == errors, label + ": a continuation is not a record");
    checkCounts(tab, label + ", continuation");
    CHECK(testdocs::appendToFile(a, (ts + " [main] WA").toUtf8()), label + ": provisional tail");
    tab.reloadChangedFiles(true);
    CHECK(settled(tab), label + ": provisional settles");
    checkCounts(tab, label + ", provisional tail");
    CHECK(testdocs::appendToFile(a, QByteArray("RN - finished later\n")), label + ": tail finished");
    tab.reloadChangedFiles(true);
    CHECK(settled(tab), label + ": finished tail settles");
    checkCounts(tab, label + ", finished tail", /*withFilters=*/true);

    // Полная перезагрузка: файл переписан другим содержимым.
    testdocs::writeFile(dir, QFileInfo(b).fileName(),
        testdocs::makeLogBytes(120, 77, "\n", base.addSecs(10), false, true, true));
    tab.reloadChangedFiles(true);
    CHECK(settled(tab), label + ": rewrite settles");
    checkCounts(tab, label + ", rewritten file");

    // Удаление файла с диска: его записи уходят из чисел; возврат — снова.
    const LogLevelCounts merged = model.levelCounts();
    QFile fileB(b);
    QByteArray content;
    if (fileB.open(QIODevice::ReadOnly))
        content = fileB.readAll();
    fileB.close();
    CHECK(QFile::remove(b), label + ": file removed");
    tab.reloadChangedFiles(true);
    CHECK(settled(tab), label + ": removal settles");
    checkCounts(tab, label + ", file removed");
    CHECK(model.levelCounts() != merged, label + ": removal changed the counts");
    testdocs::writeFile(dir, QFileInfo(b).fileName(), content);
    tab.reloadChangedFiles(true);
    CHECK(settled(tab), label + ": file back settles");
    checkCounts(tab, label + ", file back");
    CHECK(model.levelCounts() == merged, label + ": file back — the same counts");
}

// LineIndex::levelCounts по первым N строкам против перебора: границы
// блоков, усечение посреди блока и на границе.
static void checkLineIndex()
{
    LineIndex index;
    index.beginAppend(0);
    QVector<LineIndex::LineRecord> recs;
    quint32 id = 0;
    for (int i = 0; i < 5000; ++i) {
        LineIndex::LineRecord r;
        r.byteLength = 10;
        const bool head = (i % 3) != 1;     // каждая третья — продолжение
        if (head && i > 0)
            ++id;
        r.logicalId = id;
        r.isPrimary = head;
        r.isPlainText = (i % 97) == 5;
        r.level = r.isPlainText ? LogLevel::Unknown : LogLevel(1 + (id % 6));
        recs.append(r);
        index.appendLine(r);
    }
    index.publish();
    const auto expected = [&](qint64 n) {
        LogLevelCounts out{};
        for (qint64 i = 0; i < n; ++i)
            if (recs[i].isPlainText || i == 0 || recs[i].logicalId != recs[i - 1].logicalId)
                ++out[int(recs[i].level)];
        return out;
    };
    for (qint64 n : {qint64(0), qint64(1), qint64(1023), qint64(1024), qint64(1025), qint64(2048),
                     qint64(3333), qint64(5000), qint64(9999)})
        CHECK(index.levelCounts(n) == expected(qMin<qint64>(n, 5000)),
              QStringLiteral("line index: first %1 lines").arg(n));
    for (qint64 cut : {qint64(4321), qint64(4096), qint64(4097)}) {
        index.truncateFrom(cut);
        index.beginAppend(0);
        recs.resize(int(cut));
        for (int i = int(cut); i < 5000; ++i) {
            LineIndex::LineRecord r;
            r.byteLength = 7;
            r.logicalId = recs.last().logicalId + ((i % 2) ? 1 : 0);
            r.level = LogLevel(1 + (i % 6));
            recs.append(r);
            index.appendLine(r);
        }
        index.publish();
        CHECK(index.levelCounts(5000) == expected(5000),
              QStringLiteral("line index: truncated at %1 and appended").arg(cut));
        CHECK(index.levelCounts(cut + 3) == expected(cut + 3),
              QStringLiteral("line index: truncated at %1, first lines after it").arg(cut));
    }
}

// Вид кнопки: подпись с числом, приглушение и ширина.
static void checkButton()
{
    QToolBar bar;
    QAction action(QStringLiteral("Error"), &bar);
    action.setCheckable(true);
    bar.setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    bar.addAction(&action);
    bar.show();
    auto* button = qobject_cast<QToolButton*>(bar.widgetForAction(&action));
    CHECK(button, "button: on the toolbar");
    if (!button)
        return;
    const auto dress = [&](bool hasCount, qint64 n) {
        LevelButtons::dress(&action, button, LogLevel::Error, QStringLiteral("Error"), false,
                            hasCount, n, bar.palette());
        QCoreApplication::processEvents();
        return qMax(button->minimumWidth(), button->sizeHint().width());
    };
    dress(false, 0);
    CHECK(button->text() == QStringLiteral("Error") && action.text() == QStringLiteral("Error"),
          "button: no tab — the name only");
    dress(true, 127);
    CHECK(button->text() == QStringLiteral("Error 127") && action.text() == QStringLiteral("Error"),
          "button: «Error 127», the menu item keeps its text — " + button->text());
    const QString mutedColor = QStringLiteral("color: %1").arg(CardFrame::mutedTextColor(bar.palette()).name());
    CHECK(!button->styleSheet().contains(mutedColor), "button: present level is not muted");
    dress(true, 0);
    CHECK(button->text() == QStringLiteral("Error 0")
              && button->styleSheet().contains(
                  QStringLiteral("color: %1").arg(CardFrame::mutedTextColor(bar.palette()).name())),
          "button: absent level is muted — " + button->styleSheet());
    CHECK(LevelButtons::countText(9999) == QStringLiteral("9999")
              && LevelButtons::countText(12345) == QStringLiteral("12K")
              && LevelButtons::countText(3456789) == QStringLiteral("3.4M"),
          "button: short count");
    CHECK(LevelButtons::toolTipNote(QStringLiteral("Error"), 12345).contains(QStringLiteral("12,345")),
          "button: the exact count in the tooltip");
    // Ширина в пределах разрядности не меняется; растёт с разрядностью.
    int w100 = dress(true, 100);
    bool stable = true;
    for (qint64 n = 100; n < 1000; n += 37)
        stable = stable && dress(true, n) == w100;
    CHECK(stable, "button: three digits — one width");
    const int w1000 = dress(true, 1000);
    CHECK(w1000 > w100, "button: four digits — wider");
    CHECK(dress(true, 8888) == w1000 && dress(true, 1111) == w1000, "button: four digits — one width");
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QTemporaryDir tmp;
    if (!tmp.isValid())
        return 2;
    const QDir dir(tmp.path());

    checkLineIndex();
    checkButton();
    checkTab(dir, /*indexed=*/false);
    checkTab(dir, /*indexed=*/true);

    if (failures) {
        std::fprintf(stderr, "level_counts: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("level_counts: OK\n");
    return 0;
}
