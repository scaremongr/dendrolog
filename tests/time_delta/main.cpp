// ============================================================================
// time_delta — дельта времени (F-8, docs/design/F-8.md) на обоих бэкендах:
//   • TimeDelta::format — таблица (мс, с, мин, ч, сутки, знак, годы
//     0001–9999 без переполнения, ширина не больше kMaxChars);
//   • колонка Δ и TimeDelta::forRow против перебора entryAt: одна и слитая
//     вкладка, фильтр уровней и текста, многострочные записи, метки до 1970,
//     строки без меток; предел прохода назад;
//   • «нулевая»: дельты от неё, повтор снимает, строка без метки не ставится,
//     переживает фильтр (скрытая работает), дозапись, полную перезагрузку и
//     переход порога;
//   • колонка: ширина постоянная, текст сдвигается ровно на неё, выбранная
//     строка на своём месте экрана при включении и выключении, [View]
//     timeDelta;
//   • Entry Details — обе дельты;
//   • сводка выделения (U-51): TimeDelta::summarizeSelection против
//     перебора entryAt — одна и слитая вкладка, фильтры, многострочные
//     записи, строки без меток по краям, несмежные и пересекающиеся
//     диапазоны, метки до 1970, «не по порядку», предел прохода от краёв;
//   • разрывы во времени (U-25): порог — таблица (ступени, авто, настройка),
//     черты строк экрана против перебора entryAt на обоих бэкендах (фильтр,
//     многострочные записи, строки без меток, «не по порядку», настройка
//     порога), картинка: черта и подпись есть, высоты и место выбранной
//     строки не меняются, выключили — снимок как до включения; [View]
//     timeGaps / timeGapSeconds; у view без вкладки (выдача Search) нет.
// ============================================================================

#include "appsettings.h"
#include "entrydetailspanel.h"
#include "logviewwidget.h"
#include "LogListView.h"
#include "testdocuments.h"
#include "timedelta.h"
#include "viewidle.h"

#include <QApplication>
#include <QImage>
#include <QRegularExpression>
#include "apptheme.h"
#include <algorithm>
#include <QSettings>
#include <QTemporaryDir>
#include <QLocale>
#include <cstdio>
#include <set>
#include <vector>

static int failures = 0;
#define CHECK(condition, label) do { \
    if (!(condition)) { ++failures; std::fprintf(stderr, "FAIL: %s (line %d)\n", qPrintable(QString(label)), __LINE__); } \
} while (0)

static bool settled(LogViewWidget& tab)
{
    return testdocs::waitFor([&] { return !tab.isLoading(); }, 60000)
        && testdocs::settleViews(*tab.model(), [&] { return tab.isLoading(); });
}

static QByteArray line(const char* ts, const char* level, const QByteArray& text)
{
    return QByteArray(ts) + " [w] " + level + " - " + text + '\n';
}

// Строки без меток в начале, метки до 1970 и ровно эпоха, многострочная
// запись, метки не по порядку (одно-файловая индексная их не сортирует).
static QByteArray fileA()
{
    return QByteArray("preamble without a timestamp\n")
         + "another preamble line\n"
         + line("1965-06-01 12:00:00.000", "INFO", "before the epoch")
         + line("1970-01-01 00:00:00.000", "WARN", "at the epoch")
         + "    continuation one\n"
         + "    continuation two needle\n"
         + line("2026-03-05 10:00:00.000", "ERROR", "first error needle")
         + line("2026-03-05 10:00:00.250", "INFO", "quarter second later")
         + line("2026-03-05 10:01:05.000", "INFO", "a minute later needle")
         + line("2026-03-05 09:00:00.000", "WARN", "an hour earlier")
         + line("2026-03-07 15:30:00.000", "ERROR", "two days later")
         + "    trace line needle\n";
}

static QByteArray fileB()
{
    return line("2026-03-05 10:00:00.100", "INFO", "b first")
         + line("2026-03-05 10:00:30.000", "ERROR", "b error needle")
         + "    b continuation\n"
         + line("1969-12-31 23:59:59.999", "WARN", "b just before the epoch");
}

// Ожидаемое — перебором записей строк.
struct Expected {
    QString column;
    bool hasPrevious = false;
    qint64 fromPrevious = 0;
};

static QVector<Expected> expectedDeltas(const LogModel& model)
{
    QVector<Expected> out(model.rowCount());
    for (int r = 0; r < model.rowCount(); ++r) {
        const auto e = model.entryAt(r);
        const bool timed = e->timestamp().isValid();
        const auto sameRecord = [&](int other) {
            const auto o = model.entryAt(other);
            return o->sourceFile() == e->sourceFile() && o->logicalEntryId() == e->logicalEntryId();
        };
        const bool first = r == 0 || !sameRecord(r - 1);
        int prev = -1;
        for (int p = r - 1; p >= 0; --p) {
            if (model.entryAt(p)->timestamp().isValid() && !sameRecord(p)) {
                prev = p;
                break;
            }
        }
        Expected x;
        const qint64 ms = timed ? e->timestamp().toMSecsSinceEpoch() : 0;
        if (timed && prev >= 0) {
            x.hasPrevious = true;
            x.fromPrevious = ms - model.entryAt(prev)->timestamp().toMSecsSinceEpoch();
        }
        if (model.hasTimeZero()) {
            const bool zero = model.isTimeZeroRow(r);
            x.column = zero ? QStringLiteral("= 0")
                     : timed && first ? TimeDelta::format(ms - model.timeZero().ms) : QString();
        } else {
            x.column = timed && first && x.hasPrevious ? TimeDelta::format(x.fromPrevious) : QString();
        }
        out[r] = x;
    }
    return out;
}

static void checkAgainstBruteForce(LogViewWidget& tab, const QString& label)
{
    const LogModel& model = *tab.model();
    const QVector<Expected> want = expectedDeltas(model);
    int bad = 0;
    QString first;
    for (int r = 0; r < model.rowCount(); ++r) {
        const TimeDelta::RowDelta d = TimeDelta::forRow(model, r);
        const QString text = tab.view()->timeDeltaText(r);
        const bool ok = text == want[r].column && d.hasPrevious == want[r].hasPrevious
                     && (!d.hasPrevious || d.fromPrevious == want[r].fromPrevious);
        if (!ok && bad++ == 0)
            first = QStringLiteral("row %1 '%2': '%3' vs '%4'").arg(r).arg(model.messageAt(r), text, want[r].column);
    }
    CHECK(bad == 0, QStringLiteral("%1: deltas match brute force (%2 bad; %3)").arg(label).arg(bad).arg(first));
}

static int rowWithText(const LogModel& model, const QString& text)
{
    for (int r = 0; r < model.rowCount(); ++r)
        if (model.messageAt(r).contains(text))
            return r;
    return -1;
}

// ---- Сводка выделения (U-51) против перебора entryAt ----------------------

using Ranges = QVector<TimeDelta::RowRange>;

static TimeDelta::SelectionSummary bruteSelection(const LogModel& model, const Ranges& ranges, int limit)
{
    std::set<int> set;
    for (const auto& r : ranges)
        for (int row = qMax(0, r.first); row <= qMin(r.last, model.rowCount() - 1); ++row)
            set.insert(row);
    const std::vector<int> rows(set.begin(), set.end());
    TimeDelta::SelectionSummary s;
    s.lines = qint64(rows.size());
    const auto timed = [&](int row) { return model.entryAt(row)->timestamp().isValid(); };
    for (int i = 0; i < int(rows.size()) && i < limit; ++i)
        if (timed(rows[i])) { s.firstTimedRow = rows[i]; break; }
    for (int i = int(rows.size()) - 1, n = 0; i >= 0 && n < limit; --i, ++n)
        if (timed(rows[i])) { s.lastTimedRow = rows[i]; break; }
    if (s.firstTimedRow >= 0 && s.lastTimedRow >= 0 && s.firstTimedRow != s.lastTimedRow) {
        const qint64 a = model.entryAt(s.firstTimedRow)->timestamp().toMSecsSinceEpoch();
        const qint64 b = model.entryAt(s.lastTimedRow)->timestamp().toMSecsSinceEpoch();
        s.hasTime = true;
        s.fromMs = qMin(a, b);
        s.toMs = qMax(a, b);
        s.durationMs = s.toMs - s.fromMs;
    }
    return s;
}

static QString rangesText(const Ranges& ranges)
{
    QStringList parts;
    for (const auto& r : ranges)
        parts << QStringLiteral("%1-%2").arg(r.first).arg(r.last);
    return parts.join(QLatin1Char(','));
}

static void checkSelectionCase(const LogModel& model, const Ranges& ranges, int limit, const QString& label)
{
    const TimeDelta::SelectionSummary want = bruteSelection(model, ranges, limit);
    const TimeDelta::SelectionSummary got = TimeDelta::summarizeSelection(model, ranges, limit);
    const bool ok = got.lines == want.lines && got.hasTime == want.hasTime
        && (!want.hasTime || (got.fromMs == want.fromMs && got.toMs == want.toMs
                              && got.durationMs == want.durationMs && got.durationMs >= 0));
    CHECK(ok, QStringLiteral("%1 [%2] limit %3: %4 lines/%5 %6 ms vs %7 lines/%8 %9 ms").arg(label, rangesText(ranges))
                  .arg(limit).arg(got.lines).arg(got.hasTime).arg(got.durationMs)
                  .arg(want.lines).arg(want.hasTime).arg(want.durationMs));
    // Подпись.
    const QString text = TimeDelta::selectionText(got);
    if (!got.shown()) {
        CHECK(text.isEmpty(), label + ": no summary for one line: " + text);
    } else {
        const QString lines = QLocale().toString(got.lines) + QStringLiteral(" lines selected");
        const QString expect = got.hasTime ? lines + QStringLiteral(" · ") + TimeDelta::format(got.durationMs).mid(1) : lines;
        CHECK(text == expect, label + ": text '" + text + "' vs '" + expect + "'");
        CHECK(got.hasTime == !TimeDelta::selectionToolTip(got).isEmpty(), label + ": a tooltip only with time");
    }
}

static void checkSelection(const LogModel& model, const QString& label)
{
    const int n = model.rowCount();
    std::vector<Ranges> cases = {
        {{0, n - 1}},
        {{0, 0}},
        {{n - 1, n - 1}},
        {{0, 1}},
        {{1, 3}},
        {{0, 1}, {n - 2, n - 1}},          // несмежные
        {{n - 2, n - 1}, {0, 1}},          // не по порядку
        {{2, 5}, {4, 8}},                  // пересекаются
        {{3, 4}, {3, 4}},                  // повтор
        {{1, 1}, {3, 3}, {n - 1, n - 1}},
        {{5, 2}},                          // пустой диапазон
        {},
    };
    // Все пары краёв.
    for (int a = 0; a < n; ++a)
        for (int b = a; b < n; ++b)
            cases.push_back({{a, b}});
    for (const Ranges& c : cases) {
        checkSelectionCase(model, c, TimeDelta::kMaxBackScan, label);
        checkSelectionCase(model, c, 1, label + " (limit 1)");
        checkSelectionCase(model, c, 2, label + " (limit 2)");
    }
}

static void checkSelectionSpecial(const LogModel& model, bool indexed, const QString& label)
{
    // Метки до 1970: от 1965 до ровно эпохи.
    const int before = rowWithText(model, QStringLiteral("before the epoch"));
    const int epoch = rowWithText(model, QStringLiteral("at the epoch"));
    const TimeDelta::SelectionSummary s = TimeDelta::summarizeSelection(model, {{before, epoch + 2}});
    const qint64 ms1965 = QDateTime(QDate(1965, 6, 1), QTime(12, 0)).toMSecsSinceEpoch();
    const qint64 ms1970 = QDateTime(QDate(1970, 1, 1), QTime(0, 0)).toMSecsSinceEpoch();
    CHECK(s.hasTime && s.lines == 4 && s.fromMs == ms1965 && s.toMs == ms1970 && s.durationMs == ms1970 - ms1965,
          label + ": from 1965 to the epoch: " + TimeDelta::selectionText(s));
    // Без единой метки — только число строк.
    const int pre = rowWithText(model, QStringLiteral("preamble without"));
    const TimeDelta::SelectionSummary none = TimeDelta::summarizeSelection(model, {{pre, pre + 1}});
    CHECK(none.shown() && !none.hasTime && TimeDelta::selectionText(none) == QStringLiteral("2 lines selected"),
          label + ": no timestamps — the count only: " + TimeDelta::selectionText(none));
    if (indexed) {
        // Одно-файловая индексная не сортирует: длительность неотрицательна.
        const int minute = rowWithText(model, QStringLiteral("a minute later"));
        const int earlier = rowWithText(model, QStringLiteral("an hour earlier"));
        const TimeDelta::SelectionSummary o = TimeDelta::summarizeSelection(model, {{minute, earlier}});
        CHECK(earlier == minute + 1 && o.hasTime && o.durationMs == 3665000
                  && TimeDelta::selectionText(o) == QStringLiteral("2 lines selected · 1 h 01 m"),
              label + ": lines out of order — a duration: " + TimeDelta::selectionText(o));
    }
    const TimeDelta::SelectionSummary huge = TimeDelta::summarizeSelection(model, {{0, model.rowCount() - 1}, {0, 3}});
    CHECK(huge.lines == model.rowCount(), label + ": overlapping ranges count once");
}

static void checkFormat()
{
    const struct { qint64 ms; const char* text; } table[] = {
        {0, "+0 ms"},
        {7, "+7 ms"},
        {999, "+999 ms"},
        {1000, "+1.000 s"},
        {12345, "+12.345 s"},
        {59999, "+59.999 s"},
        {60000, "+1 m 00 s"},
        {123456, "+2 m 03 s"},
        {3599999, "+59 m 59 s"},
        {3600000, "+1 h 00 m"},
        {5 * 3600000LL + 7 * 60000 + 59999, "+5 h 07 m"},
        {86400000LL, "+1 d 00 h"},
        {12 * 86400000LL + 5 * 3600000LL, "+12 d 05 h"},
        {999 * 86400000LL + 23 * 3600000LL, "+999 d 23 h"},
        {1000 * 86400000LL, "+1000 d"},
    };
    for (const auto& t : table) {
        CHECK(TimeDelta::format(t.ms) == QString::fromUtf8(t.text),
              QStringLiteral("format %1 = '%2' (got '%3')").arg(t.ms).arg(t.text, TimeDelta::format(t.ms)));
        const QString neg = QString(QChar(0x2212)) + QString::fromUtf8(t.text).mid(1);
        if (t.ms > 0)
            CHECK(TimeDelta::format(-t.ms) == neg, QStringLiteral("format -%1 = '%2' (got '%3')")
                                                         .arg(t.ms).arg(neg, TimeDelta::format(-t.ms)));
    }
    // Годы 0001–9999: разность моментов — без переполнения, ширина в пределе.
    const qint64 y1 = QDateTime(QDate(1, 1, 1), QTime(0, 0), QTimeZone::UTC).toMSecsSinceEpoch();
    const qint64 y9999 = QDateTime(QDate(9999, 12, 31), QTime(23, 59, 59, 999), QTimeZone::UTC).toMSecsSinceEpoch();
    const QString wide = TimeDelta::format(y9999 - y1);
    const QString wideNeg = TimeDelta::format(y1 - y9999);
    CHECK(wide == QStringLiteral("+3652058 d") && wideNeg == QString(QChar(0x2212)) + QStringLiteral("3652058 d"),
          "format: years 0001–9999 do not overflow: " + wide + " / " + wideNeg);
    int longest = 0;
    for (qint64 ms = 1; ms < (y9999 - y1); ms = ms * 3 + 7)
        longest = qMax(longest, int(qMax(TimeDelta::format(ms).size(), TimeDelta::format(-ms).size())));
    CHECK(longest <= TimeDelta::kMaxChars, QStringLiteral("format: no longer than %1 chars (%2)")
                                              .arg(TimeDelta::kMaxChars).arg(longest));
    CHECK(TimeDelta::format((std::numeric_limits<qint64>::min)() + 1).startsWith(QChar(0x2212)),
          "format: the extreme value keeps its sign");
    CHECK(TimeDelta::formatDetailed(123456) == QStringLiteral("+2 m 03 s (123456 ms)")
              && TimeDelta::formatDetailed(-250) == QString(QChar(0x2212)) + QStringLiteral("250 ms"),
          "formatDetailed: exact ms from a minute on");
}

// ---- Разрывы во времени (U-25) ---------------------------------------------

static void checkGapThreshold()
{
    constexpr qint64 s = 1000, m = 60 * s, h = 60 * m, d = 24 * h;
    const struct { qint64 ms; qint64 want; } rounding[] = {
        {0, m}, {1, m}, {m, m}, {m + 1, 2 * m}, {3 * m, 5 * m}, {5 * m, 5 * m}, {6 * m, 10 * m},
        {11 * m, 15 * m}, {16 * m, 30 * m}, {31 * m, h}, {90 * m, 2 * h}, {3 * h, 6 * h},
        {7 * h, 12 * h}, {13 * h, d}, {d, d}, {d + 1, 2 * d}, {10 * d + 5, 11 * d},
    };
    for (const auto& t : rounding)
        CHECK(TimeDelta::roundGapThreshold(t.ms) == t.want,
              QStringLiteral("gaps: round %1 → %2 (got %3)").arg(t.ms).arg(t.want)
                  .arg(TimeDelta::roundGapThreshold(t.ms)));
    const struct { QVector<qint64> gaps; int setting; qint64 want; const char* what; } table[] = {
        {{}, 0, m, "no gaps — a minute"},
        {{h, 2 * h}, 0, m, "fewer than three gaps — a minute"},
        {{s, 2 * s, 3 * s}, 0, m, "10 × 2 s is below a minute"},
        {{30 * s, 30 * s, 30 * s}, 0, 5 * m, "10 × 30 s = 5 min"},
        {{31 * s, 31 * s, 31 * s}, 0, 10 * m, "10 × 31 s → 10 min"},
        {{7 * m, 7 * m, 7 * m}, 0, 2 * h, "10 × 7 min → 2 h"},
        {{3 * h, 3 * h, 3 * h}, 0, 2 * d, "10 × 3 h → 2 days"},
        {{s, s, s, s, 2 * h}, 0, m, "one long gap does not move the median"},
        {{1 * s, 2 * s, 9 * s, 3 * h}, 0, 2 * m, "even count — the upper median (9 s)"},
        {{s, s, s}, 30, 30 * s, "the setting in seconds"},
        {{}, 7200, 2 * h, "the setting without gaps"},
    };
    for (const auto& t : table)
        CHECK(TimeDelta::gapThreshold(t.gaps, t.setting) == t.want,
              QStringLiteral("gaps: threshold, %1: %2 (got %3)").arg(QLatin1String(t.what)).arg(t.want)
                  .arg(TimeDelta::gapThreshold(t.gaps, t.setting)));
}

// Разрывы строк first..last — перебором entryAt (U-25).
static QVector<TimeDelta::TimeGap> bruteGaps(const LogModel& model, int first, int last, int setting,
                                             qint64* threshold)
{
    QVector<TimeDelta::TimeGap> all;
    for (int r = first; r <= last; ++r) {
        const auto e = model.entryAt(r);
        if (!e->timestamp().isValid())
            continue;
        const auto same = [&](int o) {
            const auto x = model.entryAt(o);
            return x->sourceFile() == e->sourceFile() && x->logicalEntryId() == e->logicalEntryId();
        };
        if (r > 0 && same(r - 1))
            continue;
        for (int p = r - 1; p >= 0; --p) {
            if (model.entryAt(p)->timestamp().isValid() && !same(p)) {
                const qint64 delta = e->timestamp().toMSecsSinceEpoch()
                                   - model.entryAt(p)->timestamp().toMSecsSinceEpoch();
                if (delta > 0)
                    all.push_back({r, p, delta});
                break;
            }
        }
    }
    QVector<qint64> values;
    for (const auto& g : all)
        values.push_back(g.ms);
    std::sort(values.begin(), values.end());
    qint64 limit = 60000;
    if (setting > 0)
        limit = qint64(setting) * 1000;
    else if (values.size() >= 3)
        limit = TimeDelta::roundGapThreshold(values[values.size() / 2] * 10);
    *threshold = limit;
    QVector<TimeDelta::TimeGap> out;
    for (const auto& g : all)
        if (g.ms > limit)
            out.push_back(g);
    return out;
}

static QString gapsText(const QVector<TimeDelta::TimeGap>& gaps)
{
    QStringList parts;
    for (const auto& g : gaps)
        parts << QStringLiteral("%1<%2:%3").arg(g.row).arg(g.previousRow).arg(g.ms);
    return parts.join(QLatin1Char(' '));
}

static void checkGapsOnScreen(LogViewWidget& tab, const QString& label)
{
    LogListView& view = *tab.view();
    const LogModel& model = *tab.model();
    const int rows = model.rowCount();
    CHECK(rows > 0 && view.visualRect(model.index(rows - 1, 0)).bottom() < view.viewport()->height(),
          label + ": all lines are on the screen");
    qint64 got = 0, want = 0;
    const QVector<TimeDelta::TimeGap> gaps = view.timeGapsOnScreen(&got);
    const QVector<TimeDelta::TimeGap> expected =
        bruteGaps(model, 0, rows - 1, AppSettings::instance().timeGapSeconds(), &want);
    CHECK(got == want && gapsText(gaps) == gapsText(expected),
          QStringLiteral("%1: gaps %2 (threshold %3) vs brute force %4 (threshold %5)")
              .arg(label, gapsText(gaps)).arg(got).arg(gapsText(expected)).arg(want));
}

// Записи раз в секунду, разрывы 6 m 58 s и 2 h, многострочная запись,
// строки без меток, запись «не по порядку».
static QByteArray gapFile()
{
    return QByteArray("no timestamp here\n")
         + line("2026-03-05 10:00:00.000", "INFO", "g0")
         + line("2026-03-05 10:00:01.000", "INFO", "g1")
         + line("2026-03-05 10:00:02.000", "ERROR", "g2 with a trace")
         + "    at frame one\n"
         + "    at frame two\n"
         + line("2026-03-05 10:07:00.000", "INFO", "g3 after a pause")
         + line("2026-03-05 10:07:01.000", "WARN", "g4")
         + "an untimed line in between\n"
         + line("2026-03-05 10:07:02.000", "INFO", "g5")
         + line("2026-03-05 12:07:02.000", "ERROR", "g6 two hours later")
         + line("2026-03-05 12:07:03.000", "INFO", "g7")
         + line("2026-03-05 12:07:04.000", "INFO", "g8")
         + line("2026-03-05 11:00:00.000", "WARN", "g9 out of order")
         + line("2026-03-05 12:07:05.000", "INFO", "g10");
}

// Имя записи «gN» строки.
static QString gapName(const LogModel& model, int row)
{
    static const QRegularExpression re(QStringLiteral("\\bg\\d+\\b"));
    return re.match(model.messageAt(row)).captured();
}

static int gapRow(const LogModel& model, const QString& name)
{
    for (int r = 0; r < model.rowCount(); ++r)
        if (gapName(model, r) == name)
            return r;
    return -1;
}

static int colorPixels(const QImage& image, const QColor& color, int y)
{
    int n = 0;
    if (y < 0 || y >= image.height())
        return 0;
    for (int x = 0; x < image.width(); ++x)
        n += image.pixelColor(x, y) == color;
    return n;
}

static QImage grabViewport(LogListView& view)
{
    return view.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
}

static void checkGaps(const QDir& dir, bool indexed)
{
    const QString label = indexed ? QStringLiteral("gaps, indexed") : QStringLiteral("gaps, resident");
    AppSettings& settings = AppSettings::instance();
    settings.setIndexedThresholdMB(indexed ? 0 : 512);
    settings.setTimeDelta(false);
    settings.setTimeGaps(false);
    settings.setTimeGapSeconds(0);
    const QString path = testdocs::writeFile(dir, QStringLiteral("gaps-%1.log").arg(indexed), gapFile());
    LogViewWidget tab;
    tab.setParserPattern(testdocs::buildSchema());
    tab.resize(900, 700);
    tab.show();
    tab.addLogFile(path);
    CHECK(settled(tab), label + ": loads");
    LogListView& view = *tab.view();
    LogModel& model = *tab.model();
    CHECK(model.isIndexedBackend() == indexed, label + ": backend");
    CHECK(!view.timeGapsShown(), label + ": off — not shown");

    const int selected = gapRow(model, QStringLiteral("g4"));
    view.goToRow(selected);
    CHECK(testdocs::settleViews(model), label + ": go to");
    QVector<QRect> rectsBefore;
    for (int r = 0; r < model.rowCount(); ++r)
        rectsBefore << view.visualRect(model.index(r, 0));
    const QImage off = grabViewport(view);

    settings.setTimeGaps(true);
    CHECK(testdocs::settleViews(model) && view.timeGapsShown(), label + ": on");
    checkGapsOnScreen(tab, label);
    // Порог авто — минута (медиана — секунда). Резидентная сортирует по
    // времени: «g9» (11:00) встаёт за «g5» — черты над g3, g9, g6. Индексная
    // одно-файловая — порядок файла: «g9» — отрицательный разрыв, черты нет,
    // «g10» после него — +1 h 07 m.
    const QVector<TimeDelta::TimeGap> gaps = view.timeGapsOnScreen();
    QStringList names;
    for (const auto& g : gaps)
        names << gapName(model, g.row);
    const QStringList want = indexed
        ? QStringList{QStringLiteral("g3"), QStringLiteral("g6"), QStringLiteral("g10")}
        : QStringList{QStringLiteral("g3"), QStringLiteral("g9"), QStringLiteral("g6")};
    CHECK(names == want, QStringLiteral("%1: lines with a gap above: %2 (expected %3)")
                             .arg(label, names.join(QLatin1Char(',')), want.join(QLatin1Char(','))));
    // Высоты строк и место выбранной не меняются.
    bool same = true;
    for (int r = 0; r < model.rowCount(); ++r)
        same = same && view.visualRect(model.index(r, 0)) == rectsBefore[r];
    CHECK(same && view.userSelectedRow() == selected, label + ": the lines and the selected one keep their place");
    const QImage on = grabViewport(view);
    CHECK(on.size() == off.size() && on != off, label + ": the picture changes when on");
    // Черта — цветом AppTheme::timeGapLine по верху строки «g3», подпись —
    // справа, на черте; вне полос подписей снимок прежний.
    const int g3 = gapRow(model, QStringLiteral("g3"));
    const QColor lineColor = AppTheme::timeGapLine(view.palette());
    const int y3 = view.visualRect(model.index(g3, 0)).top();
    const int linePx = colorPixels(on, lineColor, y3);
    CHECK(linePx > view.viewport()->width() / 2,
          QStringLiteral("%1: a line over g3 at y=%2 (%3 px of the line colour, viewport %4)")
              .arg(label).arg(y3).arg(linePx).arg(view.viewport()->width()));
    const QRect labelRect = view.timeGapLabelRect(g3, 418000);
    CHECK(labelRect.right() < view.viewport()->width() && labelRect.left() > view.viewport()->width() / 2
              && labelRect.top() <= y3 && labelRect.bottom() >= y3,
          QStringLiteral("%1: the label sits on the line at the right (%2,%3 %4x%5)")
              .arg(label).arg(labelRect.x()).arg(labelRect.y()).arg(labelRect.width()).arg(labelRect.height()));
    {
        QVector<QPair<int, int>> bands;
        for (const auto& g : gaps) {
            const QRect r = view.timeGapLabelRect(g.row, g.ms);
            bands.push_back({r.top(), r.bottom()});
        }
        int outside = 0;
        for (int y = 0; y < on.height(); ++y) {
            bool inBand = false;
            for (const auto& b : bands)
                inBand = inBand || (y >= b.first && y <= b.second);
            if (inBand)
                continue;
            for (int x = 0; x < on.width(); ++x)
                outside += on.pixel(x, y) != off.pixel(x, y);
        }
        CHECK(outside == 0, QStringLiteral("%1: outside the gap bands the picture is the same (%2 px)")
                                .arg(label).arg(outside));
    }

    // Фильтр уровней: пары — по показанным строкам.
    model.setLogLevelFilter({LogLevel::Error, LogLevel::Warn});
    CHECK(settled(tab), label + ": level filter");
    checkGapsOnScreen(tab, label + ", Error + Warn");
    model.setLogLevelFilter({});
    CHECK(settled(tab), label + ": filter off");
    // Порог настройкой.
    for (const int seconds : {3600, 1}) {
        settings.setTimeGapSeconds(seconds);
        CHECK(testdocs::settleViews(model), label + ": setting");
        checkGapsOnScreen(tab, QStringLiteral("%1, %2 s").arg(label).arg(seconds));
    }
    settings.setTimeGapSeconds(0);

    // Выключили — как до включения.
    settings.setTimeGaps(false);
    CHECK(testdocs::settleViews(model), label + ": off again");
    CHECK(grabViewport(view) == off, label + ": off — the picture is as before");
    settings.setTimeGaps(true);
    settings.save();
    {
        QSettings ini(AppSettings::iniFilePath(), QSettings::IniFormat);
        CHECK(ini.value(QStringLiteral("View/timeGaps")).toBool()
                  && ini.contains(QStringLiteral("View/timeGapSeconds"))
                  && ini.value(QStringLiteral("View/timeGapSeconds")).toInt() == 0,
              label + ": stored in [View] timeGaps / timeGapSeconds");
    }
    // View без вкладки (выдача Search) разрывов не рисует.
    LogListView bare;
    bare.setModel(&model);
    CHECK(!bare.timeGapsShown(), label + ": a view outside a tab has no gaps");
    settings.setIndexedThresholdMB(512);
}

static void checkTab(const QDir& dir, bool indexed)
{
    const QString label = indexed ? QStringLiteral("indexed") : QStringLiteral("resident");
    AppSettings& settings = AppSettings::instance();
    settings.setIndexedThresholdMB(indexed ? 0 : 512);
    settings.setTimeDelta(true);
    const QString a = testdocs::writeFile(dir, QStringLiteral("a-%1.log").arg(label), fileA());
    LogViewWidget tab;
    tab.setParserPattern(testdocs::buildSchema());
    tab.resize(900, 500);
    tab.show();
    tab.addLogFile(a);
    CHECK(settled(tab), label + ": loads");
    LogModel& model = *tab.model();
    LogListView& view = *tab.view();
    CHECK(model.isIndexedBackend() == indexed, label + ": backend");
    CHECK(model.rowCount() == 12, QStringLiteral("%1: 12 lines (%2)").arg(label).arg(model.rowCount()));

    checkAgainstBruteForce(tab, label + ", one file");
    checkSelection(model, label + ", selection, one file");
    checkSelectionSpecial(model, indexed, label + ", selection");
    // Многострочная запись: дельта у первой строки, у продолжений — пусто.
    const int epoch = rowWithText(model, QStringLiteral("at the epoch"));
    const int cont = rowWithText(model, QStringLiteral("continuation one"));
    const int before = rowWithText(model, QStringLiteral("before the epoch"));
    CHECK(epoch >= 0 && cont == epoch + 1 && view.timeDeltaText(cont).isEmpty()
              && view.timeDeltaText(epoch) == TimeDelta::format(
                     QDateTime(QDate(1970, 1, 1), QTime(0, 0)).toMSecsSinceEpoch()
                     - QDateTime(QDate(1965, 6, 1), QTime(12, 0)).toMSecsSinceEpoch())
              && before == epoch - 1,
          label + ": the epoch line counts from the 1965 line, its continuation is blank: "
              + view.timeDeltaText(epoch));
    // Строка продолжения: в Entry Details дельты записи.
    const TimeDelta::RowDelta contDelta = TimeDelta::forRow(model, cont);
    CHECK(contDelta.hasPrevious && !contDelta.firstOfRecord && contDelta.previousRow == before,
          label + ": a continuation line has its record's delta for Entry Details");
    // Строки без метки — пусто.
    const int preamble = rowWithText(model, QStringLiteral("preamble without"));
    CHECK(preamble >= 0 && view.timeDeltaText(preamble).isEmpty()
              && !TimeDelta::forRow(model, preamble).hasTimestamp,
          label + ": a line without a timestamp has no delta");
    if (indexed) {
        // Одно-файловая индексная не сортирует: дельта назад — со знаком.
        const int earlier = rowWithText(model, QStringLiteral("an hour earlier"));
        CHECK(view.timeDeltaText(earlier) == QString(QChar(0x2212)) + QStringLiteral("1 h 01 m"),
              label + ": a line out of order has a negative delta: " + view.timeDeltaText(earlier));
    }

    // Предел прохода назад: упёрлись — «предыдущей нет».
    {
        // Вторая строка продолжения: две строки выше — своя запись.
        const int two = rowWithText(model, QStringLiteral("continuation two"));
        bool exhausted = false;
        const int prev = TimeDelta::previousTimedRow(model, two, 2, &exhausted);
        CHECK(two == epoch + 2 && prev == -1 && exhausted
                  && TimeDelta::previousTimedRow(model, two, 3) == before,
              label + ": the back scan stops at its limit");
    }

    // Фильтры уровней и текста.
    model.setLogLevelFilter({LogLevel::Error, LogLevel::Warn});
    CHECK(settled(tab), label + ": level filter");
    checkAgainstBruteForce(tab, label + ", levels");
    checkSelection(model, label + ", selection, levels");
    FilterRuleSet rules;
    FilterRule needle;
    needle.action = FilterRule::Action::Include;
    needle.text = QStringLiteral("needle");
    rules.rules << needle;
    rules.bindFields(model.availableFields());
    model.setLogLevelFilter({});
    model.setFilterRules(rules);
    CHECK(settled(tab), label + ": text filter");
    checkAgainstBruteForce(tab, label + ", text");
    checkSelection(model, label + ", selection, text");
    model.setFilterRules(FilterRuleSet());
    CHECK(settled(tab), label + ": filters off");

    // «Нулевая».
    const int err = rowWithText(model, QStringLiteral("first error"));
    CHECK(!model.setTimeZero(preamble) && !model.hasTimeZero(), label + ": a line without time is no zero");
    CHECK(model.toggleTimeZero(err) && model.isTimeZeroRow(err) && view.timeDeltaText(err) == QStringLiteral("= 0"),
          label + ": the zero is set");
    checkAgainstBruteForce(tab, label + ", zero");
    const int minute = rowWithText(model, QStringLiteral("a minute later"));
    CHECK(view.timeDeltaText(minute) == QStringLiteral("+1 m 05 s"), label + ": delta from the zero: " + view.timeDeltaText(minute));
    {
        EntryDetailsPanel panel;
        panel.showEntry(model.entryAt(minute), model.logicalRecordLines(model.entryAt(minute)), {});
        panel.setTimeDelta(TimeDelta::forRow(model, minute));
        const QString s = panel.timeDeltaSummary();
        CHECK(s.contains(QStringLiteral("Δ previous: +1 m 04 s (64750 ms)"))
                  && s.contains(QStringLiteral("Δ time zero: +1 m 05 s (65000 ms)")),
              label + ": Entry Details shows both deltas: " + s);
        panel.setTimeDelta(TimeDelta::forRow(model, err));
        CHECK(panel.timeDeltaSummary().contains(QStringLiteral("time zero")), label + ": Entry Details on the zero");
    }
    // Скрыта фильтром — дельты от её момента, отметки нет.
    model.setLogLevelFilter({LogLevel::Info});
    CHECK(settled(tab), label + ": zero hidden");
    bool anyZero = false;
    for (int r = 0; r < model.rowCount(); ++r)
        anyZero = anyZero || model.isTimeZeroRow(r);
    CHECK(!anyZero && model.hasTimeZero(), label + ": a hidden zero is not shown but still set");
    checkAgainstBruteForce(tab, label + ", hidden zero");
    CHECK(view.timeDeltaText(rowWithText(model, QStringLiteral("a minute later"))) == QStringLiteral("+1 m 05 s"),
          label + ": deltas from a hidden zero");
    model.setLogLevelFilter({});
    CHECK(settled(tab), label + ": filter off again");
    CHECK(model.isTimeZeroRow(rowWithText(model, QStringLiteral("first error"))), label + ": the zero shows again");

    // Дозапись.
    CHECK(testdocs::appendToFile(a, line("2026-03-05 10:00:01.500", "INFO", "appended")), label + ": append");
    tab.reloadChangedFiles(true);
    CHECK(settled(tab) && model.rowCount() == 13, label + ": appended");
    CHECK(model.isTimeZeroRow(rowWithText(model, QStringLiteral("first error"))), label + ": the zero survives an append");
    CHECK(view.timeDeltaText(rowWithText(model, QStringLiteral("appended"))) == QStringLiteral("+1.500 s"),
          label + ": the appended line counts from the zero");
    checkAgainstBruteForce(tab, label + ", appended");

    // Полная перезагрузка: переписано начало той же длины.
    {
        QByteArray bytes = fileA() + line("2026-03-05 10:00:01.500", "INFO", "appended");
        bytes[0] = 'P';
        QFile f(a);
        CHECK(f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size(), label + ": rewrite");
        f.close();
        tab.reloadChangedFiles(true);
        CHECK(settled(tab) && rowWithText(model, QStringLiteral("Preamble")) >= 0, label + ": full reload");
        CHECK(model.isTimeZeroRow(rowWithText(model, QStringLiteral("first error"))),
              label + ": the zero survives a full reload");
        checkAgainstBruteForce(tab, label + ", reloaded");
    }

    // Переписан с другой меткой на той же строке: «нулевая» задана (дельты
    // от прежнего момента), но эта строка «= 0» не показывает.
    {
        QByteArray bytes = fileA() + line("2026-03-05 10:00:01.500", "INFO", "appended");
        bytes[0] = 'P';
        bytes.replace("2026-03-05 10:00:00.000 [w] ERROR", "2026-03-05 11:00:00.000 [w] ERROR");
        QFile f(a);
        CHECK(f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size(), label + ": rewrite the zero's time");
        f.close();
        tab.reloadChangedFiles(true);
        CHECK(settled(tab), label + ": reload with another time");
        const int moved = rowWithText(model, QStringLiteral("first error"));
        CHECK(model.hasTimeZero() && !model.isTimeZeroRow(moved)
                  && view.timeDeltaText(moved) == QStringLiteral("+1 h 00 m"),
              label + ": a line with another moment is not the zero: " + view.timeDeltaText(moved));
        bytes.replace("2026-03-05 11:00:00.000 [w] ERROR", "2026-03-05 10:00:00.000 [w] ERROR");
        CHECK(f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size(), label + ": rewrite back");
        f.close();
        tab.reloadChangedFiles(true);
        CHECK(settled(tab) && model.isTimeZeroRow(rowWithText(model, QStringLiteral("first error"))),
              label + ": and is the zero again when the moment is back");
    }

    // Повтор снимает.
    const int errNow = rowWithText(model, QStringLiteral("first error"));
    CHECK(model.toggleTimeZero(errNow) && !model.hasTimeZero(), label + ": toggling again clears the zero");
    checkAgainstBruteForce(tab, label + ", cleared");

    // Слитая вкладка.
    const QString b = testdocs::writeFile(dir, QStringLiteral("b-%1.log").arg(label), fileB());
    tab.addLogFile(b);
    CHECK(settled(tab) && model.rowCount() == 17, QStringLiteral("%1: merged (%2)").arg(label).arg(model.rowCount()));
    checkAgainstBruteForce(tab, label + ", merged");
    checkSelection(model, label + ", selection, merged");
    model.setLogLevelFilter({LogLevel::Error, LogLevel::Warn});
    CHECK(settled(tab), label + ": merged, levels");
    checkAgainstBruteForce(tab, label + ", merged levels");
    checkSelection(model, label + ", selection, merged levels");
    model.setLogLevelFilter({});
    CHECK(settled(tab), label + ": merged, filter off");
    const int bFirst = rowWithText(model, QStringLiteral("b first"));
    CHECK(model.setTimeZero(bFirst), label + ": a zero in the second file");
    checkAgainstBruteForce(tab, label + ", merged zero");
    CHECK(view.timeDeltaText(rowWithText(model, QStringLiteral("first error"))) == QString(QChar(0x2212)) + QStringLiteral("100 ms"),
          label + ": a line before the zero has a negative delta");
    model.clearTimeZero();
    settings.setIndexedThresholdMB(512);
}

// Колонка: ширина постоянная, место выбранной строки, ini.
static void checkColumn(const QDir& dir, bool indexed)
{
    const QString label = indexed ? QStringLiteral("column, indexed") : QStringLiteral("column, resident");
    AppSettings& settings = AppSettings::instance();
    settings.setIndexedThresholdMB(indexed ? 0 : 512);
    settings.setTimeDelta(false);
    QByteArray bytes;
    for (int i = 0; i < 3000; ++i)
        bytes += QStringLiteral("2026-03-05 %1:%2:%3.%4 [w] INFO - line %5\n")
                     .arg(10 + i / 3600, 2, 10, QLatin1Char('0')).arg(i / 60 % 60, 2, 10, QLatin1Char('0'))
                     .arg(i % 60, 2, 10, QLatin1Char('0')).arg(i % 1000, 3, 10, QLatin1Char('0')).arg(i).toUtf8();
    const QString path = testdocs::writeFile(dir, QStringLiteral("column-%1.log").arg(indexed), bytes);
    LogViewWidget tab;
    tab.setParserPattern(testdocs::buildSchema());
    tab.resize(900, 500);
    tab.show();
    tab.addLogFile(path);
    CHECK(settled(tab), label + ": loads");
    LogListView& view = *tab.view();
    LogModel& model = *tab.model();
    CHECK(view.timeDeltaWidth() == 0 && view.timeDeltaText(5) == QStringLiteral("+1.001 s"),
          label + ": no column while off (the text is still there)");
    const int leftOff = view.textLeft();
    view.goToRow(1500);
    CHECK(testdocs::settleViews(model), label + ": go to");
    const int topBefore = view.visualRect(model.index(1500, 0)).top();

    settings.setTimeDelta(true);
    CHECK(testdocs::settleViews(model), label + ": on");
    const int width = view.timeDeltaWidth();
    const qreal cw = QFontMetricsF(view.font()).horizontalAdvance(QLatin1Char('M'));
    CHECK(width >= int(cw * TimeDelta::kMaxChars) && view.textLeft() == leftOff + width,
          QStringLiteral("%1: the column appears, the text moves by its width (%2)").arg(label).arg(width));
    CHECK(view.userSelectedRow() == 1500 && view.visualRect(model.index(1500, 0)).top() == topBefore,
          QStringLiteral("%1: the selected line keeps its place (%2 vs %3)").arg(label)
              .arg(view.visualRect(model.index(1500, 0)).top()).arg(topBefore));
    // Щелчок по колонке выбирает строку; подсказка — от предыдущей.
    const QRect cell = view.timeDeltaRect(1490);
    const LogListView::RowChromeHit hit = view.rowChromeAt(cell.center());
    CHECK(hit.kind == LogListView::RowChrome::TimeDelta && hit.row == 1490
              && hit.toolTip.contains(QStringLiteral("previous")),
          label + ": the delta cell is row chrome with a tooltip: " + hit.toolTip);
    // Ширина не зависит от строк: дозапись, длинные дельты.
    const int relayouts = view.leftColumnRelayouts();
    testdocs::appendToFile(path, "2030-01-01 00:00:00.000 [w] INFO - years later\n");
    tab.reloadChangedFiles(true);
    CHECK(settled(tab) && view.timeDeltaWidth() == width && view.leftColumnRelayouts() == relayouts,
          label + ": the width does not change with the rows");
    CHECK(view.timeDeltaText(model.rowCount() - 1) == QStringLiteral("+1397 d"),
          label + ": a long delta fits: " + view.timeDeltaText(model.rowCount() - 1));

    settings.setTimeDelta(false);
    CHECK(testdocs::settleViews(model), label + ": off");
    CHECK(view.timeDeltaWidth() == 0 && view.textLeft() == leftOff
              && view.visualRect(model.index(1500, 0)).top() == topBefore,
          label + ": off — the text and the selected line return");
    settings.setTimeDelta(true);
    settings.save();
    {
        QSettings ini(AppSettings::iniFilePath(), QSettings::IniFormat);
        CHECK(ini.value(QStringLiteral("View/timeDelta")).toBool(), label + ": stored in [View] timeDelta");
    }
    settings.setTimeDelta(false);
    settings.save();
    settings.setIndexedThresholdMB(512);
}

// Переход порога: резидентная вкладка становится индексной, «нулевая» та же.
static void checkThreshold(const QDir& dir)
{
    AppSettings& settings = AppSettings::instance();
    settings.setIndexedThresholdMB(1);
    QByteArray start;
    for (int i = 0; i < 2000; ++i)
        start += QStringLiteral("2026-03-05 10:%1:%2.000 [w] INFO - line %3\n")
                     .arg(i / 60 % 60, 2, 10, QLatin1Char('0')).arg(i % 60, 2, 10, QLatin1Char('0')).arg(i).toUtf8();
    const QString path = testdocs::writeFile(dir, QStringLiteral("grows.log"), start);
    LogViewWidget tab;
    tab.setParserPattern(testdocs::buildSchema());
    tab.addLogFile(path);
    CHECK(settled(tab) && !tab.model()->isIndexedBackend(), "threshold: resident load");
    CHECK(tab.model()->setTimeZero(100), "threshold: zero on line 101");
    const qint64 zeroMs = tab.model()->timeZero().ms;
    QByteArray more;
    for (int i = 2000; i < 40000; ++i)
        more += QStringLiteral("2026-03-05 %1:%2:%3.000 [w] INFO - line %4\n")
                    .arg(10 + i / 3600, 2, 10, QLatin1Char('0')).arg(i / 60 % 60, 2, 10, QLatin1Char('0'))
                    .arg(i % 60, 2, 10, QLatin1Char('0')).arg(i).toUtf8();
    CHECK(testdocs::appendToFile(path, more), "threshold: append past the threshold");
    tab.reloadChangedFiles(true);
    CHECK(settled(tab) && tab.model()->isIndexedBackend(), "threshold: indexed now");
    CHECK(tab.model()->hasTimeZero() && tab.model()->timeZero().ms == zeroMs && tab.model()->isTimeZeroRow(100),
          "threshold: the zero survives the conversion");
    const TimeDelta::RowDelta d = TimeDelta::forRow(*tab.model(), 160);
    CHECK(d.hasZero && d.fromZero == 60000, "threshold: deltas from the zero after the conversion");
    settings.setIndexedThresholdMB(512);
}

static qint64 bruteForceFindTimeGap(const LogModel& model, qint64 startRow, qint64 thresholdMs,
                                    bool forward, bool wrapAround)
{
    const int n = model.rowCount();
    if (n <= 1 || thresholdMs < 0)
        return -1;
    QSet<int> gapRows;
    for (const TimeDelta::TimeGap& g : TimeDelta::rowGaps(model, 0, n - 1)) {
        if (g.ms > thresholdMs)
            gapRows.insert(g.row);
    }
    return scanRowsFrom(n, startRow, forward, wrapAround, [&](qint64 row) {
        return gapRows.contains(int(row)) ? RowScanStep::Found : RowScanStep::Continue;
    });
}

static void checkTimeGapJump(const QDir& dir, bool indexed)
{
    const QString label = indexed ? QStringLiteral("gap jump, indexed") : QStringLiteral("gap jump, resident");
    AppSettings& settings = AppSettings::instance();
    settings.setIndexedThresholdMB(indexed ? 0 : 512);
    settings.setTimeGaps(true);
    settings.setTimeGapSeconds(0);
    const QString path = testdocs::writeFile(dir, QStringLiteral("gapjump-%1.log").arg(indexed), gapFile());
    LogViewWidget tab;
    tab.setParserPattern(testdocs::buildSchema());
    tab.resize(900, 700);
    tab.show();
    tab.addLogFile(path);
    CHECK(settled(tab), label + ": loads");
    LogModel& model = *tab.model();
    LogListView& view = *tab.view();
    CHECK(model.isIndexedBackend() == indexed, label + ": backend");

    // 1. Точное согласие TimeDelta::findTimeGap со сканом перебора (оба направления,
    // с заворачиванием и без, из каждой строки и за границами [0, rowCount)).
    const LogScanSnapshot snap = model.scanSnapshot(/*filteredOnly=*/true);
    for (const qint64 thresholdMs : { qint64(60000), qint64(600000) }) {
        for (int start = -1; start <= model.rowCount(); ++start) {
            for (const bool forward : { true, false }) {
                for (const bool wrap : { true, false }) {
                    const qint64 got = TimeDelta::findTimeGap(snap, start, thresholdMs, forward, wrap);
                    const qint64 want = bruteForceFindTimeGap(model, start, thresholdMs, forward, wrap);
                    CHECK(got == want, QStringLiteral("%1: findTimeGap(t=%2, s=%3, fwd=%4, wrap=%5) = %6 (want %7)")
                                           .arg(label).arg(thresholdMs).arg(start)
                                           .arg(forward).arg(wrap).arg(got).arg(want));
                }
            }
        }
    }

    // 2. Переходы вперед/назад, заворачивание, OnlyCurrent и NotFound в обоих режимах (sync и async).
    QVector<LogViewWidget::LevelJumpOutcome> outcomes;
    QObject::connect(&tab, &LogViewWidget::timeGapJumpFinished,
                     [&](bool, qint64, LogViewWidget::LevelJumpOutcome outcome) {
        outcomes.append(outcome);
    });

    for (const int syncRows : { 1000000, 0 }) {
        const QString mode = syncRows == 0 ? label + QStringLiteral(", async") : label + QStringLiteral(", sync");
        tab.setTimeGapJumpSyncRows(syncRows);
        outcomes.clear();
        model.navHistory().clear();
        view.goToRow(0, NavKind::Other);
        CHECK(testdocs::settleViews(model), mode + ": start at row 0");

        const int rG3 = gapRow(model, QStringLiteral("g3"));
        const int rSecond = indexed ? gapRow(model, QStringLiteral("g6")) : gapRow(model, QStringLiteral("g9"));
        const int rThird = indexed ? gapRow(model, QStringLiteral("g10")) : gapRow(model, QStringLiteral("g6"));

        tab.goToTimeGap(true);
        CHECK(testdocs::waitFor([&]() { return outcomes.size() == 1 && !tab.isTimeGapJumpRunning(); }, 5000),
              mode + ": first next settles");
        CHECK(outcomes.last() == LogViewWidget::LevelJumpOutcome::Moved && view.userSelectedRow() == rG3,
              mode + ": jumps to first gap g3");

        // Высота и место черты над g3 видны в окне.
        CHECK(testdocs::settleViews(model), mode + ": viewport settled");
        const QRect lblRect = view.timeGapLabelRect(rG3, 418000);
        CHECK(lblRect.top() >= 0 && view.visualRect(model.index(rG3, 0)).top() >= lblRect.height() / 2,
              mode + ": gap line and label visible above target row");

        tab.goToTimeGap(true);
        CHECK(testdocs::waitFor([&]() { return outcomes.size() == 2 && !tab.isTimeGapJumpRunning(); }, 5000),
              mode + ": second next settles");
        CHECK(outcomes.last() == LogViewWidget::LevelJumpOutcome::Moved && view.userSelectedRow() == rSecond,
              mode + ": jumps to second gap");

        tab.goToTimeGap(true);
        CHECK(testdocs::waitFor([&]() { return outcomes.size() == 3 && !tab.isTimeGapJumpRunning(); }, 5000),
              mode + ": third next settles");
        CHECK(outcomes.last() == LogViewWidget::LevelJumpOutcome::Moved && view.userSelectedRow() == rThird,
              mode + ": jumps to third gap");

        // Четвёртый шаг заворачивает через край к первому разрыву g3.
        tab.goToTimeGap(true);
        CHECK(testdocs::waitFor([&]() { return outcomes.size() == 4 && !tab.isTimeGapJumpRunning(); }, 5000),
              mode + ": wrapped next settles");
        CHECK(outcomes.last() == LogViewWidget::LevelJumpOutcome::Wrapped && view.userSelectedRow() == rG3,
              mode + ": wraps around forward to g3");

        // Назад с g3 заворачивает к последнему разрыву.
        tab.goToTimeGap(false);
        CHECK(testdocs::waitFor([&]() { return outcomes.size() == 5 && !tab.isTimeGapJumpRunning(); }, 5000),
              mode + ": wrapped prev settles");
        CHECK(outcomes.last() == LogViewWidget::LevelJumpOutcome::Wrapped && view.userSelectedRow() == rThird,
              mode + ": wraps around backward to last gap");

        // История переходов: NavKind::TimeGap записан, и Alt+← (navigateBack) возвращает.
        CHECK(!model.navHistory().entries().isEmpty()
                  && model.navHistory().entries().last().kind == NavKind::TimeGap,
              mode + ": NavKind::TimeGap recorded");
        CHECK(tab.navigateHistory(false), mode + ": navigateBack works after time gap jumps");

        // Порог 1 час / 1ч15м: остаётся единственный разрыв g6 (в резидентном g6=4022с, в индексном g6=7200с, g10=4025с).
        settings.setTimeGapSeconds(3600);
        tab.goToTimeGap(true);
        CHECK(testdocs::waitFor([&]() { return outcomes.size() == 6 && !tab.isTimeGapJumpRunning(); }, 5000)
                  && view.userSelectedRow() == gapRow(model, QStringLiteral("g6")),
              mode + ": 1h threshold stops at g6");
        settings.setTimeGapSeconds(indexed ? 4500 : 3900);
        tab.goToTimeGap(true);
        CHECK(testdocs::waitFor([&]() { return outcomes.size() == 7 && !tab.isTimeGapJumpRunning(); }, 5000)
                  && outcomes.last() == LogViewWidget::LevelJumpOutcome::OnlyCurrent
                  && view.userSelectedRow() == gapRow(model, QStringLiteral("g6")),
              mode + ": OnlyCurrent when standing on the sole gap above threshold");

        settings.setTimeGapSeconds(86400);
        tab.goToTimeGap(true);
        CHECK(testdocs::waitFor([&]() { return outcomes.size() == 8 && !tab.isTimeGapJumpRunning(); }, 5000)
                  && outcomes.last() == LogViewWidget::LevelJumpOutcome::NotFound,
              mode + ": NotFound when no gaps exceed threshold");
        settings.setTimeGapSeconds(0);
    }

    // 3. Высокая перенесённая строка за разрывом в резидентном виде: черта над ней видна!
    if (!indexed) {
        const QByteArray longBody(3000, 'x');
        const QByteArray tallLog =
            line("2026-03-05 10:00:00.000", "INFO", "before tall pause")
            + line("2026-03-05 10:10:00.000", "INFO", longBody);
        const QString tallPath = testdocs::writeFile(dir, QStringLiteral("tall-gap.log"), tallLog);
        LogViewWidget tallTab;
        tallTab.setParserPattern(testdocs::buildSchema());
        tallTab.resize(400, 140);
        tallTab.show();
        tallTab.view()->setWordWrap(true);
        tallTab.addLogFile(tallPath);
        CHECK(settled(tallTab), label + ": tall log loads");
        tallTab.view()->goToRow(0, NavKind::Other);
        CHECK(testdocs::settleViews(*tallTab.model()), label + ": tall at 0");
        tallTab.goToTimeGap(true);
        CHECK(testdocs::settleViews(*tallTab.model()) && tallTab.view()->userSelectedRow() == 1,
              label + ": tall row selected");
        const int y1 = tallTab.view()->visualRect(tallTab.model()->index(1, 0)).top();
        const int labelHalf = QFontMetrics(tallTab.view()->font()).height() / 2;
        CHECK(y1 >= labelHalf / 2 && y1 < tallTab.view()->viewport()->height(),
              QStringLiteral("%1: tall row top %2 keeps gap divider visible above").arg(label).arg(y1));
    }
    settings.setIndexedThresholdMB(512);
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    AppSettings::instance().load();
    CHECK(!AppSettings::instance().timeDelta(), "the column is off by default");
    QTemporaryDir tmp;
    CHECK(tmp.isValid(), "temporary directory");
    const QDir dir(tmp.path());

    checkFormat();
    checkGapThreshold();
    CHECK(AppSettings::instance().timeGaps() && AppSettings::instance().timeGapSeconds() == 0,
          "time gaps are on by default, the threshold is auto");
    checkGaps(dir, false);
    checkGaps(dir, true);
    checkTimeGapJump(dir, false);
    checkTimeGapJump(dir, true);
    checkTab(dir, false);
    checkTab(dir, true);
    checkColumn(dir, false);
    checkColumn(dir, true);
    checkThreshold(dir);

    if (failures) {
        std::fprintf(stderr, "time_delta: %d failure(s)\n", failures);
        return 1;
    }
    std::fprintf(stderr, "time_delta: OK\n");
    return 0;
}
