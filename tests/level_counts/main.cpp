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
//     пределах разрядности;
//   • плотность (U-57): кнопка — ровно по содержимому, поля по краям
//     содержимого равны, подпись целиком, от конца подписи до точки
//     следующей кнопки — не больше 10 px (тулбар как в окне, CompactStyle).
// ============================================================================

#include "appsettings.h"
#include "cardframe.h"
#include "compactstyle.h"
#include "levelbuttons.h"
#include "lineindex.h"
#include "logviewwidget.h"
#include "statisticspanel.h"
#include "testdocuments.h"
#include "viewidle.h"

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>
#include <QStyleFactory>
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
// Жесты кнопок уровней (U-60): «набор, уровень, жест → набор». Пустой набор —
// «показаны все уровни».
static void checkGestures()
{
    using G = LevelButtons::Gesture;
    using L = LogLevel;
    const struct { QSet<L> shown; L level; G gesture; QSet<L> expected; const char* what; } cases[] = {
        {{}, L::Error, G::Toggle, {L::Error}, "toggle on from all"},
        {{L::Error}, L::Error, G::Toggle, {}, "toggle off the only one — all"},
        {{L::Error, L::Warn}, L::Warn, G::Toggle, {L::Error}, "toggle off one of two"},
        {{L::Error}, L::Info, G::Toggle, {L::Error, L::Info}, "toggle adds"},
        {{}, L::Error, G::Only, {L::Error}, "only from all"},
        {{L::Info, L::Warn, L::Error}, L::Warn, G::Only, {L::Warn}, "only from several"},
        {{L::Info}, L::Warn, G::Only, {L::Warn}, "only replaces another single level"},
        {{L::Warn}, L::Warn, G::Only, {}, "only again on the only one — all"},
        {{}, L::Warn, G::AndAbove, {L::Warn, L::Error, L::Fatal}, "Warn and above"},
        {{L::Debug}, L::Error, G::AndAbove, {L::Error, L::Fatal}, "Error and above replaces"},
        {{}, L::Fatal, G::AndAbove, {L::Fatal}, "Fatal and above — Fatal"},
        {{}, L::Trace, G::AndAbove, {L::Trace, L::Debug, L::Info, L::Warn, L::Error, L::Fatal}, "Trace and above"},
        {{L::Warn, L::Error, L::Fatal}, L::Warn, G::AndAbove, {L::Warn, L::Error, L::Fatal}, "and above again — the same"},
    };
    for (const auto& c : cases) {
        const QSet<L> got = LevelButtons::applyGesture(c.shown, c.level, c.gesture);
        QStringList g, e;
        for (L l : got) g << QString::number(int(l));
        for (L l : c.expected) e << QString::number(int(l));
        g.sort(); e.sort();
        CHECK(got == c.expected, QStringLiteral("gesture, %1: {%2} (expected {%3})")
                                     .arg(QLatin1String(c.what), g.join(QLatin1Char(',')), e.join(QLatin1Char(','))));
    }
    CHECK(LevelButtons::gestureFor(Qt::NoModifier) == G::Toggle
              && LevelButtons::gestureFor(Qt::ControlModifier) == G::Only
              && LevelButtons::gestureFor(Qt::ShiftModifier) == G::AndAbove
              && LevelButtons::gestureFor(Qt::AltModifier) == G::Toggle,
          "gesture: modifiers — none / Ctrl / Shift");
    CHECK(LevelButtons::gestureHint().contains(QStringLiteral("Ctrl+click"))
              && LevelButtons::gestureHint().contains(QStringLiteral("Shift+click")),
          "gesture: the hint names both gestures — " + LevelButtons::gestureHint());
}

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
        return button->width();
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

// Столбцы «чернил» кнопки на снимке тулбара: самый левый и самый правый
// столбец внутри рамки кнопки, где пиксель заметно отличается от фона тулбара в
// той же строке (фон — у правого края тулбара, за кнопками; рамка
// неактивной кнопки прозрачна). Столбцы — от левого края кнопки.
static QPair<int, int> inkColumns(const QImage& bar, const QRect& button)
{
    int left = -1, right = -1;
    // Без рамки кнопки (при наведении она видна) и её скруглённых углов.
    for (int y = button.top() + 3; y <= button.bottom() - 3; ++y) {
        const QColor bg = bar.pixelColor(bar.width() - 3, y);
        for (int x = button.left() + 1; x < button.right(); ++x) {
            const QColor c = bar.pixelColor(x, y);
            const int d = qAbs(c.red() - bg.red()) + qAbs(c.green() - bg.green())
                        + qAbs(c.blue() - bg.blue());
            if (d > 60) {
                const int col = x - button.left();
                if (left < 0 || col < left)
                    left = col;
                right = qMax(right, col);
            }
        }
    }
    return {left, right};
}

// Пустые столбцы справа у нарисованной подписи до её ширины (правый отступ
// последнего знака; у «квадратов» без шрифтов метрики его не знают).
static int trailingBlank(const QFont& font, const QString& text)
{
    const QFontMetrics fm(font);
    const int advance = fm.horizontalAdvance(text);
    QImage img(advance + 8, fm.height() + 4, QImage::Format_RGB32);
    img.fill(Qt::white);
    {
        QPainter p(&img);
        p.setFont(font);
        p.setPen(Qt::black);
        p.drawText(QPoint(0, fm.ascent() + 2), text);
    }
    int right = -1;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x)
            if (qGray(img.pixel(x, y)) < 160)
                right = qMax(right, x);
    return qMax(0, advance - 1 - right);
}

// Плотность ряда (U-57): тулбар как в окне (точка 10 px, текст рядом),
// подписи из самых широких цифр — запаса под цифры нет, поля видны как есть.
static void checkDenseRow()
{
    QToolBar bar;
    bar.setIconSize(QSize(10, 10));
    bar.setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    QAction fatal(QStringLiteral("Fatal"), &bar);
    QAction error(QStringLiteral("Error"), &bar);
    bar.addAction(&fatal);
    bar.addAction(&error);
    bar.show();
    auto* b1 = qobject_cast<QToolButton*>(bar.widgetForAction(&fatal));
    auto* b2 = qobject_cast<QToolButton*>(bar.widgetForAction(&error));
    CHECK(b1 && b2, "dense: buttons on the toolbar");
    if (!b1 || !b2)
        return;
    const QFontMetrics fm = b1->fontMetrics();
    // Число из самой широкой ненулевой цифры (запас stableWidth под цифры —
    // только если «0» ещё шире: тогда он и допуск симметрии).
    char widest = '1';
    int widestZero = 0;
    for (char d = '1'; d <= '9'; ++d)
        if (fm.horizontalAdvance(QLatin1Char(d)) > fm.horizontalAdvance(QLatin1Char(widest)))
            widest = d;
    widestZero = qMax(0, fm.horizontalAdvance(QLatin1Char('0'))
                             - fm.horizontalAdvance(QLatin1Char(widest))) * 3;
    const qint64 count = QString(3, QLatin1Char(widest)).toLongLong();
    for (bool hasCount : {true, false}) {
        LevelButtons::dress(&fatal, b1, LogLevel::Fatal, QStringLiteral("Fatal"), false, hasCount,
                            count, bar.palette());
        LevelButtons::dress(&error, b2, LogLevel::Error, QStringLiteral("Error"), false, hasCount,
                            count, bar.palette());
        bar.adjustSize();
        bar.resize(bar.width() + 40, bar.height());
        QCoreApplication::processEvents();
        const QString what = hasCount ? QStringLiteral("with counts") : QStringLiteral("names only");
        const QImage img = bar.grab().toImage();
        const auto ink1 = inkColumns(img, b1->geometry());
        const auto ink2 = inkColumns(img, b2->geometry());
        const int leftMargin = ink1.first;
        // Справа — от конца подписи (её последний знак может не доходить
        // чернилами до своей ширины: правый отступ знака шрифта не в счёт).
        const int bearing = trailingBlank(b1->font(), b1->text());
        const int rightMargin = b1->width() - 1 - ink1.second - bearing;
        const int barGap = b2->x() - (b1->x() + b1->width());
        const int gap = rightMargin + barGap + ink2.first;
        // Нужное содержимому: точка, промежуток штатной отрисовки (4 px),
        // подпись. Кнопка шире на поля, но не на запас штатного sizeHint.
        const int content = 10 + 4 + fm.horizontalAdvance(b1->text());
        const QString nums = QStringLiteral("%1: width %2, content %3, ink %4..%5, margins %6/%7, "
                                            "toolbar gap %8, text end → next dot %9, right bearing %10")
                                 .arg(what).arg(b1->width()).arg(content).arg(ink1.first)
                                 .arg(ink1.second).arg(leftMargin).arg(rightMargin).arg(barGap)
                                 .arg(gap).arg(bearing);
        std::printf("dense: %s\n", qPrintable(nums));
        CHECK(ink1.first >= 0 && ink2.first >= 0, "dense: ink found — " + nums);
        CHECK(b1->width() >= content, "dense: the label fits — " + nums);
        CHECK(qAbs(leftMargin - rightMargin) <= 1 + (hasCount ? widestZero : 0), "dense: symmetric margins — " + nums);
        CHECK(rightMargin >= 2, "dense: the label is not clipped — " + nums);
        CHECK(gap <= 10 + (hasCount ? widestZero : 0), "dense: text end to the next dot at most 10 px — " + nums);
    }
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    // Стиль окна: поля и шаг тулбара — как у пользователя.
    QApplication::setStyle(new CompactStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    QTemporaryDir tmp;
    if (!tmp.isValid())
        return 2;
    const QDir dir(tmp.path());

    checkLineIndex();
    checkGestures();
    checkButton();
    checkDenseRow();
    checkTab(dir, /*indexed=*/false);
    checkTab(dir, /*indexed=*/true);

    if (failures) {
        std::fprintf(stderr, "level_counts: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("level_counts: OK\n");
    return 0;
}
