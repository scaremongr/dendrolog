// ============================================================================
// filter_summary — что скрывают фильтры вкладки (U-46):
//   • FilterSummary на обоих бэкендах (слитая вкладка из двух файлов):
//     «показано / всего» против модели и перебора строк по файлу, чипы и
//     числа каждого вида (уровни, время, правила, файлы, маркеры), подписи;
//     фоновый фильтр — «Filtering…», а не неверные числа; дозапись; показ
//     полного лога — приостановленные фильтры (paused, строки не скрыты);
//   • надпись «все строки скрыты» поверх лога (FilterEmptyNotice): видна,
//     только когда фильтры скрыли все строки; чипы виновников, щелчок по чипу,
//     крестик и Reset Filters — сигналы вкладки;
//   • FilterChipStrip: раскладка на ширинах от узкой до полной — ничего не
//     вылезает и не перекрывается, ступени сжатия по порядку, активные чипы
//     держатся дольше неактивных; щелчок по чипу и по крестику (QTest);
//   • тулбар в окне: на узком окне виджет не уходит в расширение тулбара.
// ============================================================================

#include "appsettings.h"
#include "filteremptynotice.h"
#include "filterchipstrip.h"
#include "filterpanelwidget.h"
#include "filtersummary.h"
#include "logviewwidget.h"
#include "LogListView.h"
#include "panelflash.h"
#include "testdocuments.h"
#include "viewidle.h"

#include <QApplication>
#include <QComboBox>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QToolButton>
#include <QMainWindow>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>
#include <QToolBar>
#include <cstdio>

static int failures = 0;
#define CHECK(condition, label) do { \
    if (!(condition)) { ++failures; std::fprintf(stderr, "FAIL: %s (line %d)\n", qPrintable(QString(label)), __LINE__); } \
} while (0)

using Kind = FilterSummary::Kind;

static bool settled(LogViewWidget& tab)
{
    return testdocs::waitFor([&] { return !tab.isLoading(); }, 60000)
        && testdocs::settleViews(*tab.model(), [&] { return tab.isLoading() || tab.hasPendingFilterSummary(); });
}

static void checkAgainstModel(LogViewWidget& tab, const QString& label);

// Порция, вставленная многими сериями (слитая резидентная вкладка, дописанный
// файл, чьи строки чередуются по времени со строками другого): сводка
// обновляется единицы раз, а не на серию (инвариант 3), числа после покоя верны.
static void checkSeries(const QDir& dir)
{
    AppSettings::instance().setIndexedThresholdMB(512);
    const QDateTime base = testdocs::fixtureBaseTime();
    const auto line = [&](int sec, const char* file) {
        return base.addSecs(sec).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")).toUtf8()
            + " [main] INFO - line of " + file + " at " + QByteArray::number(sec) + "\n";
    };
    // Серий до 64: больше — резидентный стор перестраивает видимый список
    // reset-ом (insertFilteredSorted), а не вставками.
    const int n = 60;
    QByteArray even, odd;
    for (int i = 0; i < n; ++i)
        even += line(2 * i, "even");
    odd += line(10 * n, "odd");
    const QString a = testdocs::writeFile(dir, QStringLiteral("series-even.log"), even);
    const QString b = testdocs::writeFile(dir, QStringLiteral("series-odd.log"), odd);

    LogViewWidget tab;
    tab.resize(900, 500);
    tab.show();
    tab.addLogFile(a);
    tab.addLogFile(b);
    CHECK(settled(tab), "series: loads");
    LogModel& model = *tab.model();
    CHECK(!model.isIndexedBackend() && model.rowCount() == n + 1, "series: a resident merged tab");

    QByteArray more;
    for (int i = 0; i < n; ++i)
        more += line(2 * i + 1, "odd");
    int series = 0, updates = 0;
    auto c1 = QObject::connect(&model, &QAbstractItemModel::rowsInserted, [&]() { ++series; });
    auto c2 = QObject::connect(&tab, &LogViewWidget::filterSummaryChanged, [&]() { ++updates; });
    const int before = tab.filterSummaryUpdates();
    CHECK(testdocs::appendToFile(b, more) && tab.reloadChangedFiles(true) && settled(tab), "series: append");
    QObject::disconnect(c1);
    QObject::disconnect(c2);
    std::printf("series: %d insert series, %d summary updates\n", series, updates);
    CHECK(series >= n, QStringLiteral("series: the portion went in %1 insert series (expected many)").arg(series));
    CHECK(updates <= 5 && tab.filterSummaryUpdates() - before == updates && updates >= 1,
          QStringLiteral("series: %1 summary updates for %2 insert series").arg(updates).arg(series));
    const FilterSummary s = tab.filterSummary();
    CHECK(model.rowCount() == 2 * n + 1 && s.shown == 2 * n + 1 && s.total == 2 * n + 1,
          QStringLiteral("series: %1 of %2 after the append (expected %3)").arg(s.shown).arg(s.total).arg(2 * n + 1));
    checkAgainstModel(tab, QStringLiteral("series"));
}

static int rowsOfFile(LogModel& model, const QString& path)
{
    int n = 0;
    for (int r = 0; r < model.rowCount(); ++r)
        n += model.entryAt(r)->sourceFile()->filePath == path ? 1 : 0;
    return n;
}

// Сводка согласна с моделью: числа, флаги и чипы против настроек фильтров.
static void checkAgainstModel(LogViewWidget& tab, const QString& label)
{
    const FilterSummary s = tab.filterSummary();
    LogModel& m = *tab.model();
    CHECK(s.shown == m.rowCount() && s.total == m.totalLineCount() && s.filtering == m.isFiltering(),
          QStringLiteral("%1: %2 of %3 vs the model %4 of %5").arg(label).arg(s.shown).arg(s.total)
              .arg(m.rowCount()).arg(m.totalLineCount()));
    CHECK(s.chips.size() == FilterSummary::kKindCount, label + ": six chips");
    CHECK(s.chip(Kind::Levels).count == m.logLevelFilter().size()
              && s.chip(Kind::Levels).active == !m.logLevelFilter().isEmpty(),
          label + ": levels chip");
    CHECK(s.chip(Kind::Time).active == (m.startTimeFilter().isValid() || m.endTimeFilter().isValid()),
          label + ": time chip");
    int rules = 0;
    for (const FilterRule& r : m.filterRules().rules)
        rules += r.isActive() ? 1 : 0;
    CHECK(s.chip(Kind::Text).count == rules, label + ": text chip counts the rules");
    int hidden = 0;
    for (const LogModel::LabeledFile& f : m.labeledFiles())
        hidden += m.hiddenFiles().contains(f.file->filePath) ? 1 : 0;
    CHECK(s.chip(Kind::Files).count == hidden, label + ": files chip counts the hidden files");
    CHECK(s.chip(Kind::Markers).count == m.rowMarkers().size() && !s.chip(Kind::Markers).hidesLines,
          label + ": markers chip, hides nothing");
    CHECK(s.hidesLines() == m.hasFilters() || s.paused, label + ": hides lines exactly with the model's filters");
}

static void checkTab(const QDir& dir, bool indexed)
{
    const QString label = indexed ? QStringLiteral("indexed") : QStringLiteral("resident");
    AppSettings& settings = AppSettings::instance();
    settings.setIndexedThresholdMB(indexed ? 0 : 512);
    const QDateTime base = testdocs::fixtureBaseTime();
    const QString a = testdocs::writeFile(dir, QStringLiteral("a-%1.log").arg(label),
        testdocs::makeLogBytes(300, 11, "\n", base, false, true, true));
    const QString b = testdocs::writeFile(dir, QStringLiteral("b-%1.log").arg(label),
        testdocs::makeLogBytes(200, 12, "\n", base.addSecs(30), false, true, true));

    LogViewWidget tab;
    tab.setParserPattern(testdocs::buildSchema());
    tab.resize(900, 500);
    tab.show();
    tab.addLogFile(a);
    tab.addLogFile(b);
    CHECK(settled(tab), label + ": loads");
    LogModel& model = *tab.model();
    CHECK(model.isIndexedBackend() == indexed, label + ": backend");

    const int all = model.rowCount();
    const int ofA = rowsOfFile(model, a);
    const int ofB = rowsOfFile(model, b);
    FilterSummary s = tab.filterSummary();
    qint64 fileLines = 0;
    for (const LogModel::LabeledFile& f : model.labeledFiles())
        fileLines += f.lines;
    CHECK(s.total == all && s.shown == all && fileLines == all && ofA + ofB == all && ofA > 0 && ofB > 0,
          QStringLiteral("%1: no filter — %2 of %3 lines, files %4 + %5").arg(label).arg(s.shown).arg(s.total).arg(ofA).arg(ofB));
    CHECK(!s.anyActive() && !s.hidesLines() && !s.allHidden(), label + ": nothing active");
    CHECK(s.countText() == QStringLiteral("%1 lines").arg(FilterSummary::number(all)),
          label + ": calm count text — " + s.countText());
    checkAgainstModel(tab, label + ", no filter");

    // Файл скрыт: показано ровно строк другого файла (перебор).
    model.setHiddenFiles({b});
    if (model.isFiltering())
        CHECK(tab.filterSummary().filtering && tab.filterSummary().countText() == QStringLiteral("Filtering…"),
              label + ": a filter in flight says so instead of numbers");
    CHECK(settled(tab), label + ": file filter settles");
    s = tab.filterSummary();
    CHECK(s.shown == ofA && s.total == all && s.hiddenLines() == ofB,
          QStringLiteral("%1: B hidden — %2 of %3 (expected %4)").arg(label).arg(s.shown).arg(s.total).arg(ofA));
    CHECK(s.chip(Kind::Files).active && s.chip(Kind::Files).value == QStringLiteral("1") && s.hidesLines(),
          label + ": files chip says 1");
    CHECK(s.countText() == QStringLiteral("Shown %1 of %2").arg(FilterSummary::number(ofA), FilterSummary::number(all)),
          label + ": count text — " + s.countText());
    checkAgainstModel(tab, label + ", file hidden");

    // Уровни, время, правило — числа и значения чипов.
    model.setLogLevelFilter({LogLevel::Error, LogLevel::Fatal});
    CHECK(settled(tab), label + ": level filter settles");
    s = tab.filterSummary();
    CHECK(s.chip(Kind::Levels).value == QStringLiteral("2") && s.chip(Kind::Levels).toolTip.contains(QStringLiteral("Fatal, Error")),
          label + ": levels chip — 2, Fatal and Error: " + s.chip(Kind::Levels).toolTip);
    CHECK(s.shown < ofA, label + ": levels hide more lines");
    checkAgainstModel(tab, label + ", levels");
    const QDateTime from = base.addSecs(60), to = base.addSecs(300);
    model.setTimeRangeFilter(from, to);
    CHECK(settled(tab), label + ": time filter settles");
    s = tab.filterSummary();
    CHECK(s.chip(Kind::Time).value == FilterSummary::timeRangeText(from, to)
              && s.chip(Kind::Time).value == QStringLiteral("%1 – %2").arg(from.toString(QStringLiteral("HH:mm:ss")),
                                                                          to.toString(QStringLiteral("HH:mm:ss"))),
          label + ": time chip shows the interval — " + s.chip(Kind::Time).value);
    checkAgainstModel(tab, label + ", time");
    FilterRuleSet rules;
    FilterRule rule;
    rule.text = QStringLiteral("Timeout");
    FilterRule off = rule;
    off.text = QStringLiteral("disabled");
    off.enabled = false;
    rules.rules = {rule, off};
    rules.bindFields({});
    model.setFilterRules(rules);
    CHECK(settled(tab), label + ": text filter settles");
    s = tab.filterSummary();
    CHECK(s.chip(Kind::Text).value == QStringLiteral("1"), label + ": a disabled rule is not counted");
    checkAgainstModel(tab, label + ", text");

    // Маркеры строк ничего не скрывают.
    HighlightPattern marker;
    marker.text = QStringLiteral("Disk");
    marker.color = QColor(Qt::yellow);
    model.setRowMarkers({marker, marker});
    s = tab.filterSummary();
    CHECK(s.chip(Kind::Markers).active && s.chip(Kind::Markers).value == QStringLiteral("2")
              && !s.chip(Kind::Markers).hidesLines,
          label + ": markers chip — 2, neutral");

    // Показ полного лога: фильтры приостановлены, строки не скрыты.
    CHECK(tab.toggleFullLog() && settled(tab), label + ": full log shown");
    s = tab.filterSummary();
    CHECK(s.paused && s.shown == all && !s.hidesLines() && s.chip(Kind::Levels).active
              && s.chip(Kind::Text).active && s.chip(Kind::Files).active && s.chip(Kind::Time).active,
          label + ": full log — the paused filters stay chips, nothing is hidden");
    CHECK(s.countText().startsWith(QStringLiteral("Full log")), label + ": full log count — " + s.countText());
    CHECK(tab.toggleFullLog() && settled(tab), label + ": back to the filtered view");
    checkAgainstModel(tab, label + ", returned");

    // Все строки скрыты: надпись поверх лога с виновниками.
    FilterEmptyNotice* notice = tab.filterNotice();
    CHECK(notice && notice->isHidden(), label + ": no notice while lines are shown");
    // Шрифт надписи — интерфейса, а не моноширинный шрифт лога (окно ставит его
    // view, как Settings → Font), и смена шрифта лога его не трогает.
    const auto interfaceFont = [&](const QString& step) {
        if (!notice)
            return;
        const QString app = QApplication::font().family();
        const QWidget* title = notice->findChild<QWidget*>(QStringLiteral("filterEmptyTitle"));
        const QWidget* text = notice->findChild<QWidget*>(QStringLiteral("filterEmptyText"));
        CHECK(notice->font().family() == app && title && title->font().family() == app && text
                  && text->font().family() == app && notice->chips()->font().family() == app
                  && notice->font().pointSizeF() == QApplication::font().pointSizeF()
                  && tab.view()->font().family() != app,
              QStringLiteral("%1: notice font %2 (%3 pt) — the interface %4, not the log %5 (%6)")
                  .arg(label, notice->font().family()).arg(notice->font().pointSizeF())
                  .arg(app, tab.view()->font().family(), step));
    };
    QFont logFont(QStringLiteral("DejaVu Sans Mono"), 13);
    logFont.setStyleHint(QFont::TypeWriter);
    logFont.setFamilies({QStringLiteral("DejaVu Sans Mono"), QStringLiteral("Courier New"), QStringLiteral("monospace")});
    tab.view()->setFont(logFont);
    interfaceFont(QStringLiteral("monospace log font"));
    logFont.setFamilies({QStringLiteral("Courier New"), QStringLiteral("Liberation Mono")});
    logFont.setPointSize(17);
    tab.view()->setFont(logFont);
    interfaceFont(QStringLiteral("after the log font changed"));
    model.setRowMarkers({});
    model.setHiddenFiles({});
    model.setLogLevelFilter({});
    model.setTimeRangeFilter(QDateTime(), QDateTime());
    FilterRuleSet nothing;
    FilterRule none;
    none.text = QStringLiteral("no-such-text-anywhere");
    nothing.rules = {none};
    nothing.bindFields({});
    model.setFilterRules(nothing);
    CHECK(settled(tab), label + ": empty filter settles");
    s = tab.filterSummary();
    CHECK(s.shown == 0 && s.allHidden(), label + ": all lines hidden");
    CHECK(notice && testdocs::waitFor([&] { return notice->isVisible(); }, 5000),
          label + ": the log says why it is empty");
    if (notice && notice->isVisible()) {
        FilterChipStrip* chips = notice->chips();
        CHECK(chips->isChipShown(Kind::Text) && !chips->isChipShown(Kind::Levels)
                  && !chips->isChipShown(Kind::Markers) && chips->countRect().isEmpty(),
              label + ": the notice shows only the guilty chips");
        CHECK(notice->geometry().intersects(tab.view()->viewport()->geometry()), label + ": over the log");
        QVector<Kind> opened, closed;
        int resets = 0;
        auto c1 = QObject::connect(&tab, &LogViewWidget::filterChipActivated, [&](Kind k) { opened << k; });
        auto c2 = QObject::connect(&tab, &LogViewWidget::filterChipCloseRequested, [&](Kind k) { closed << k; });
        auto c3 = QObject::connect(&tab, &LogViewWidget::resetFiltersRequested, [&]() { ++resets; });
        QTest::mouseClick(chips, Qt::LeftButton, {}, chips->chipRect(Kind::Text).topLeft() + QPoint(6, 4));
        QTest::mouseClick(chips, Qt::LeftButton, {}, chips->closeRect(Kind::Text).center());
        notice->resetButton()->click();
        CHECK(opened == QVector<Kind>{Kind::Text} && closed == QVector<Kind>{Kind::Text} && resets == 1,
              QStringLiteral("%1: chip, × and Reset reach the tab (%2, %3, %4)").arg(label).arg(opened.size()).arg(closed.size()).arg(resets));
        QObject::disconnect(c1);
        QObject::disconnect(c2);
        QObject::disconnect(c3);
    }
    // Правило снято — надпись уходит; пустая вкладка без фильтров — тоже нет.
    model.setFilterRules(FilterRuleSet());
    CHECK(settled(tab) && notice && notice->isHidden() && !tab.filterSummary().anyActive(),
          label + ": the notice goes with the filter");

    // Дозапись: «всего» растёт, «показано» следует за фильтром.
    model.setHiddenFiles({b});
    CHECK(settled(tab), label + ": file filter again");
    const QByteArray more = QByteArrayLiteral("2026-07-10 09:59:00.000 [main] INFO - appended one\n"
                                              "2026-07-10 09:59:01.000 [main] INFO - appended two\n");
    CHECK(testdocs::appendToFile(a, more) && tab.reloadChangedFiles(true) && settled(tab), label + ": append");
    s = tab.filterSummary();
    CHECK(s.total == all + 2 && s.shown == ofA + 2,
          QStringLiteral("%1: after the append %2 of %3 (expected %4 of %5)").arg(label).arg(s.shown).arg(s.total)
              .arg(ofA + 2).arg(all + 2));
    model.setHiddenFiles({});
    settings.setIndexedThresholdMB(512);
}

// Синтетическая сводка: все чипы активны, длинные значения.
static FilterSummary busySummary()
{
    FilterSummary s = FilterSummary::of(nullptr);
    s.shown = 5000;
    s.total = 116384;
    const auto activate = [&](Kind k, const QString& value, bool lines) {
        FilterSummary::Chip& c = s.chips[int(k)];
        c.active = true;
        c.value = value;
        c.count = 1;
        c.hidesLines = lines;
    };
    activate(Kind::Levels, QStringLiteral("2"), true);
    activate(Kind::Time, QStringLiteral("2026-07-10 09:10:00 – 2026-07-11 08:00:00"), true);
    activate(Kind::Text, QStringLiteral("3"), true);
    activate(Kind::Markers, QStringLiteral("1"), false);
    return s;
}

static void checkStrip()
{
    FilterChipStrip strip(FilterChipStrip::Mode::Toolbar);
    strip.setSummary(busySummary());
    strip.show();
    const int full = strip.sizeHint().width();
    const int minimum = strip.minimumSizeHint().width();
    CHECK(minimum < full / 3, QStringLiteral("strip: the minimum (%1) is far below the full width (%2)").arg(minimum).arg(full));
    int lastLevel = 0;
    bool inactiveBeforeActive = false;
    for (int w = full + 20; w >= qMax(40, minimum - 30); w -= 7) {
        strip.resize(w, strip.sizeHint().height());
        QVector<QRect> rects{strip.countRect()};
        for (int k = 0; k < FilterSummary::kKindCount; ++k)
            rects << strip.chipRect(Kind(k));
        bool inside = true, apart = true;
        for (int i = 0; i < rects.size(); ++i) {
            if (rects[i].isEmpty())
                continue;
            if (i > 0)
                inside = inside && rects[i].right() < w && rects[i].left() >= 0;
            for (int j = i + 1; j < rects.size(); ++j)
                apart = apart && (rects[j].isEmpty() || !rects[i].intersects(rects[j]));
        }
        CHECK(inside && apart, QStringLiteral("strip at %1 px: chips inside and apart").arg(w));
        CHECK(!strip.countRect().isEmpty(), QStringLiteral("strip at %1 px: the count is always there").arg(w));
        CHECK(strip.compactLevel() >= lastLevel, QStringLiteral("strip at %1 px: compaction only grows").arg(w));
        lastLevel = strip.compactLevel();
        // Неактивный чип показан, а активный — нет: неверный порядок сжатия.
        if (!strip.isChipShown(Kind::Text) && strip.isChipShown(Kind::Files))
            inactiveBeforeActive = true;
        if (w >= minimum)
            CHECK(strip.isChipShown(Kind::Levels), QStringLiteral("strip at %1 px: the first active chip stays").arg(w));
        if (w >= full)
            CHECK(strip.compactLevel() == 0 && strip.isChipShown(Kind::Files) && strip.isChipShown(Kind::Fields),
                  QStringLiteral("strip at %1 px: everything at full width").arg(w));
    }
    CHECK(!inactiveBeforeActive, "strip: inactive chips go before active ones");

    // Щелчок по чипу и по крестику; у неактивного чипа крестика нет.
    strip.resize(full, strip.sizeHint().height());
    QVector<Kind> clicked, closed;
    QObject::connect(&strip, &FilterChipStrip::chipClicked, [&](Kind k) { clicked << k; });
    QObject::connect(&strip, &FilterChipStrip::closeClicked, [&](Kind k) { closed << k; });
    QTest::mouseClick(&strip, Qt::LeftButton, {}, strip.chipRect(Kind::Time).topLeft() + QPoint(6, 4));
    QTest::mouseClick(&strip, Qt::LeftButton, {}, strip.closeRect(Kind::Text).center());
    QTest::mouseClick(&strip, Qt::LeftButton, {}, strip.chipRect(Kind::Files).center());
    QTest::mouseClick(&strip, Qt::LeftButton, {}, strip.countRect().center());
    CHECK(clicked == (QVector<Kind>{Kind::Time, Kind::Files}) && closed == QVector<Kind>{Kind::Text},
          QStringLiteral("strip: clicks %1, closes %2").arg(clicked.size()).arg(closed.size()));
    CHECK(strip.closeRect(Kind::Files).isEmpty() && !strip.closeRect(Kind::Markers).isEmpty(),
          "strip: × only on active chips (markers too)");

    // Спокойный тулбар: ничего не активно — у чипов нет крестиков.
    FilterSummary calm = FilterSummary::of(nullptr);
    calm.shown = calm.total = 100;
    strip.setSummary(calm);
    bool noClose = true;
    for (int k = 0; k < FilterSummary::kKindCount; ++k)
        noClose = noClose && strip.closeRect(Kind(k)).isEmpty();
    CHECK(noClose && strip.isChipShown(Kind::Text), "strip: calm — every chip shown, none closable");

    // Надпись: только чипы, скрывающие строки, с переносом.
    FilterChipStrip notice(FilterChipStrip::Mode::Notice);
    notice.setSummary(busySummary());
    notice.resize(150, notice.heightForWidth(150));
    CHECK(notice.isChipShown(Kind::Levels) && notice.isChipShown(Kind::Time) && notice.isChipShown(Kind::Text)
              && !notice.isChipShown(Kind::Markers) && notice.countRect().isEmpty(),
          "notice strip: the chips that hide lines");
    CHECK(notice.heightForWidth(150) > notice.heightForWidth(2000), "notice strip: wraps when narrow");
}

// Тулбар в окне рядом с другим тулбаром: на узком окне виджет остаётся в
// тулбаре (не в расширении «»») и не шире его.
static void checkToolbar()
{
    QMainWindow win;
    QToolBar* other = win.addToolBar(QStringLiteral("Other"));
    for (int i = 0; i < 6; ++i)
        other->addAction(QStringLiteral("Action %1").arg(i));
    QToolBar* tb = win.addToolBar(QStringLiteral("Filters"));
    auto* strip = new FilterChipStrip(FilterChipStrip::Mode::Toolbar, tb);
    strip->setSummary(busySummary());
    tb->addWidget(strip);
    win.setCentralWidget(new QWidget(&win));
    win.show();
    for (int w : {1600, 1100, 900, 700, 560, 480}) {
        win.resize(w, 400);
        testdocs::waitFor([&] { return win.width() == w; }, 2000);
        QCoreApplication::processEvents();
        CHECK(strip->isVisible() && strip->width() >= strip->minimumSizeHint().width()
                  && strip->geometry().right() < tb->width() && !strip->countRect().isEmpty(),
              QStringLiteral("window %1 px: the strip stays in its toolbar (%2 px of %3, visible %4)")
                  .arg(w).arg(strip->width()).arg(tb->width()).arg(strip->isVisible()));
    }
}

static void checkFlash()
{
    QWidget panel;
    panel.resize(200, 100);
    panel.show();
    CHECK(!PanelFlash::isFlashing(&panel), "flash: off at first");
    PanelFlash::flash(&panel);
    CHECK(PanelFlash::isFlashing(&panel), "flash: on at once");
    CHECK(testdocs::waitFor([&] { return !PanelFlash::isFlashing(&panel); }, 5000), "flash: goes off by itself");
    PanelFlash::flash(&panel);
    PanelFlash::flash(&panel);
    CHECK(PanelFlash::isFlashing(&panel), "flash: a repeat keeps it on");
    CHECK(testdocs::waitFor([&] { return !PanelFlash::isFlashing(&panel); }, 5000), "flash: off again");
}

// Правило с подписью (U-68): ядро, карточка Text Filters, чип Text.
static void checkRuleLabel()
{
    const QString regex = QStringLiteral(R"(^\[main\]\ ERROR\ Failed\ to\ reserve\ stock\ for\ order\ \w*\d\w*$)");
    const QString label = QStringLiteral("[main] ERROR Failed to reserve stock for order #");
    // Ядро: подпись держится, пока текст и вид те же.
    FilterRule rule;
    rule.text = regex;
    rule.isRegex = true;
    rule.caseSensitive = true;
    rule.wholeEntry = true;
    rule.setLabel(label);
    CHECK(rule.label() == label && rule.hasLabel(), "label: set on the rule");
    FilterRule edited = rule;
    edited.text += QStringLiteral("x");
    CHECK(edited.label().isEmpty() && !edited.hasLabel(), "label: another text has no label");
    FilterRule literal = rule;
    literal.isRegex = false;
    CHECK(literal.label().isEmpty(), "label: the regex turned off drops the label");
    FilterRule toggled = rule;
    toggled.action = FilterRule::Action::Exclude;
    toggled.enabled = false;
    toggled.wholeEntry = false;
    toggled.caseSensitive = false;
    CHECK(toggled.label() == label, "label: Include / Exclude, enabled, whole entry keep it");
    const QJsonObject json = rule.toJson();
    CHECK(json.value(QStringLiteral("label")).toString() == label && FilterRule::fromJson(json).label() == label,
          "label: JSON round trip");
    FilterRule plain;
    plain.text = QStringLiteral("Timeout");
    CHECK(!plain.toJson().contains(QStringLiteral("label")) && FilterRule::fromJson(plain.toJson()).label().isEmpty(),
          "label: no key without a label");
    FilterRuleSet a, b;
    a.rules = {rule};
    FilterRule unlabelled = rule;
    unlabelled.setLabel(QString());
    b.rules = {unlabelled};
    CHECK(!(a == b), "label: a rule set with a label differs from one without");

    // Карточка: подпись вместо поля, регекс — в подсказке.
    FilterPanelWidget panel(FilterPanelWidget::Mode::Filter);
    panel.resize(320, 400);
    panel.addQuickRule(regex, /*exclude=*/true, QString(), /*regex=*/true, /*wholeEntry=*/true, label);
    // Карточка — последняя созданная: стартовая пустая удаляется отложенно.
    const auto lastCard = [](const FilterPanelWidget& p) {
        const QList<FilterRuleCard*> cards = p.findChildren<FilterRuleCard*>();
        return cards.isEmpty() ? nullptr : cards.last();
    };
    CHECK(panel.ruleSet().rules.size() == 1, QStringLiteral("label: one rule (%1)").arg(panel.ruleSet().rules.size()));
    FilterRuleCard* card = lastCard(panel);
    if (!card)
        return;
    auto* row = card->findChild<QWidget*>(QStringLiteral("filterRuleLabelRow"));
    auto* text = card->findChild<QLabel*>(QStringLiteral("filterRuleLabel"));
    auto* edit = card->findChild<QLineEdit*>(QStringLiteral("filterRuleText"));
    auto* editAsRegex = card->findChild<QToolButton*>(QStringLiteral("filterRuleEditAsRegex"));
    CHECK(row && text && edit && editAsRegex, "label: card controls");
    if (!row || !text || !edit || !editAsRegex)
        return;
    panel.show();
    QApplication::setActiveWindow(&panel);
    CHECK(row->isVisible() && !edit->isVisible() && text->text() == QStringLiteral("Pattern: ") + label
              && text->toolTip().contains(label) && text->toolTip().contains(regex),
          QStringLiteral("label: the card shows «%1», the regex in the tooltip").arg(text->text()));
    CHECK(panel.ruleSet().rules.value(0).label() == label && panel.ruleSet().rules.value(0).text == regex,
          "label: the panel's rule keeps the label and the regex");
    // Профиль: сохранить и загрузить — подпись цела.
    FilterPanelWidget other(FilterPanelWidget::Mode::Filter);
    other.profilesFromJson(panel.profilesToJson());
    CHECK(other.ruleSet().rules.value(0).label() == label && lastCard(other) && lastCard(other)->label() == label,
          "label: a saved and loaded profile keeps it");
    // Переключатели подпись не снимают.
    for (QComboBox* combo : card->findChildren<QComboBox*>())
        if (combo->findText(QStringLiteral("Contains")) >= 0)
            combo->setCurrentIndex(combo->findText(QStringLiteral("Contains")));
    CHECK(card->label() == label && panel.ruleSet().rules.value(0).action == FilterRule::Action::Include
              && panel.ruleSet().rules.value(0).label() == label,
          "label: Contains / Not contains keeps it");
    // Edit as Regex: поле с регексом, фокус, подписи нет.
    QTest::mouseClick(editAsRegex, Qt::LeftButton);
    CHECK(!row->isVisible() && edit->isVisible() && edit->text() == regex && edit->hasFocus()
              && card->label().isEmpty() && panel.ruleSet().rules.value(0).label().isEmpty()
              && panel.ruleSet().rules.value(0).text == regex,
          "label: Edit as Regex — the field with the regex, in focus, no label");
    // Правка текста (и программная) подпись снимает.
    FilterPanelWidget third(FilterPanelWidget::Mode::Filter);
    third.addQuickRule(regex, false, QString(), true, true, label);
    FilterRuleCard* card3 = lastCard(third);
    auto* edit3 = card3 ? card3->findChild<QLineEdit*>(QStringLiteral("filterRuleText")) : nullptr;
    if (edit3)
        edit3->setText(regex + QStringLiteral("|Timeout"));
    CHECK(card3 && edit3 && card3->label().isEmpty() && third.ruleSet().rules.value(0).label().isEmpty()
              && !edit3->isHidden(),
          "label: an edit of the text drops it");
    FilterRuleSet changed;
    FilterRule changedRule = rule;
    changedRule.text = QStringLiteral("Timeout");
    changed.rules = {changedRule};
    third.setRuleSet(changed);
    CHECK(lastCard(third) && lastCard(third)->label().isEmpty() && third.ruleSet().rules.value(0).label().isEmpty(),
          "label: a rule whose text changed in code comes without it");

    // Чип Text: подписью, а не регексом.
    FilterSummary::Paused paused;
    paused.rules.rules = {rule};
    FilterSummary s = FilterSummary::of(nullptr, &paused);
    const FilterSummary::Chip& chip = s.chip(FilterSummary::Kind::Text);
    CHECK(chip.active && chip.value.startsWith(QStringLiteral("Pattern: [main] ERROR"))
              && chip.toolTip.contains(QStringLiteral("Pattern: ") + label) && !chip.toolTip.contains(regex)
              && !chip.value.contains(QLatin1Char('\\')),
          QStringLiteral("label: Text chip «%1», tooltip «%2»").arg(chip.value, chip.toolTip));
    paused.rules.rules = {rule, plain};
    s = FilterSummary::of(nullptr, &paused);
    CHECK(s.chip(FilterSummary::Kind::Text).value == QStringLiteral("2")
              && s.chip(FilterSummary::Kind::Text).toolTip.contains(QStringLiteral("Pattern: ") + label)
              && s.chip(FilterSummary::Kind::Text).toolTip.contains(QStringLiteral("“Timeout”")),
          QStringLiteral("label: two rules — the number, each in the tooltip «%1»")
              .arg(s.chip(FilterSummary::Kind::Text).toolTip));
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    AppSettings::instance().load();
    QTemporaryDir tmp;
    CHECK(tmp.isValid(), "temporary directory");
    const QDir dir(tmp.path());

    checkStrip();
    checkToolbar();
    checkFlash();
    checkRuleLabel();
    checkTab(dir, false);
    checkTab(dir, true);
    checkSeries(dir);

    if (failures) {
        std::fprintf(stderr, "filter_summary: %d failure(s)\n", failures);
        return 1;
    }
    std::fprintf(stderr, "filter_summary: OK\n");
    return 0;
}
