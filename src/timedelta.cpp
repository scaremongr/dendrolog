#include "timedelta.h"

#include "logmodel.h"
#include "logscan.h"

#include <QDateTime>
#include <QLocale>

#include <algorithm>

namespace TimeDelta {

namespace {

constexpr qint64 kSecond = 1000;
constexpr qint64 kMinute = 60 * kSecond;
constexpr qint64 kHour = 60 * kMinute;
constexpr qint64 kDay = 24 * kHour;

QString two(qint64 v)
{
    return QString::number(v).rightJustified(2, QLatin1Char('0'));
}

bool sameRecord(const LogEntryMeta& a, const LogEntryMeta& b)
{
    return a.sourceFile == b.sourceFile && a.logicalEntryId == b.logicalEntryId;
}

} // namespace

QString format(qint64 deltaMs)
{
    // Модуль без переполнения: разность моментов 0001–9999 далека от
    // минимума qint64, но и он не должен ломать строку.
    const bool negative = deltaMs < 0;
    const quint64 a = negative ? quint64(0) - quint64(deltaMs) : quint64(deltaMs);
    const QString sign = negative ? QString(QChar(0x2212)) : QStringLiteral("+");
    QString body;
    if (a < quint64(kSecond)) {
        body = QStringLiteral("%1 ms").arg(a);
    } else if (a < quint64(kMinute)) {
        body = QStringLiteral("%1.%2 s").arg(a / kSecond)
                   .arg(QString::number(a % kSecond).rightJustified(3, QLatin1Char('0')));
    } else if (a < quint64(kHour)) {
        body = QStringLiteral("%1 m %2 s").arg(a / kMinute).arg(two((a % kMinute) / kSecond));
    } else if (a < quint64(kDay)) {
        body = QStringLiteral("%1 h %2 m").arg(a / kHour).arg(two((a % kHour) / kMinute));
    } else if (a < quint64(1000 * kDay)) {
        body = QStringLiteral("%1 d %2 h").arg(a / kDay).arg(two((a % kDay) / kHour));
    } else {
        body = QStringLiteral("%1 d").arg(a / kDay);
    }
    return sign + body;
}

QString formatDetailed(qint64 deltaMs)
{
    QString text = format(deltaMs);
    if (deltaMs >= kMinute || deltaMs <= -kMinute)
        text += QStringLiteral(" (%1 ms)").arg(deltaMs);
    return text;
}

int previousTimedRow(const LogModel& model, int row, int limit, bool* exhausted)
{
    if (exhausted)
        *exhausted = false;
    if (row <= 0 || row >= model.rowCount())
        return -1;
    const LogEntryMeta self = model.visibleMetaAt(row);
    const int stop = limit > 0 && row > limit ? row - limit : 0;
    for (int r = row - 1; r >= stop; --r) {
        const LogEntryMeta m = model.visibleMetaAt(r);
        if (hasTimestampMs(m.timestampMs) && !sameRecord(m, self))
            return r;
    }
    if (exhausted && stop > 0)
        *exhausted = true;
    return -1;
}

bool needsPrevious(const LogModel& model, int row, bool ignoreZero)
{
    if (row < 0 || row >= model.rowCount() || (!ignoreZero && model.hasTimeZero()))
        return false;
    const LogEntryMeta self = model.visibleMetaAt(row);
    return hasTimestampMs(self.timestampMs)
        && (row == 0 || !sameRecord(model.visibleMetaAt(row - 1), self));
}

RowDelta forRow(const LogModel& model, int row, int previousRow)
{
    RowDelta d;
    if (row < 0 || row >= model.rowCount())
        return d;
    d.valid = true;
    const LogEntryMeta self = model.visibleMetaAt(row);
    d.ms = self.timestampMs;
    d.hasTimestamp = hasTimestampMs(self.timestampMs);
    d.firstOfRecord = row == 0 || !sameRecord(model.visibleMetaAt(row - 1), self);
    d.isZero = model.isTimeZeroRow(row);
    if (!d.hasTimestamp)
        return d;
    if (previousRow == -2)
        previousRow = previousTimedRow(model, row);
    if (previousRow >= 0) {
        const qint64 prev = model.visibleMetaAt(previousRow).timestampMs;
        if (hasTimestampMs(prev)) {
            d.hasPrevious = true;
            d.previousRow = previousRow;
            d.fromPrevious = d.ms - prev;
        }
    }
    if (model.hasTimeZero()) {
        d.hasZero = true;
        d.fromZero = d.ms - model.timeZero().ms;
    }
    return d;
}

QString columnText(const RowDelta& delta)
{
    if (delta.isZero)
        return QStringLiteral("= 0");
    if (!delta.hasTimestamp || !delta.firstOfRecord)
        return QString();
    if (delta.hasZero)
        return format(delta.fromZero);
    return delta.hasPrevious ? format(delta.fromPrevious) : QString();
}

SelectionSummary summarizeSelection(const LogModel& model, QVector<RowRange> ranges, int limit)
{
    SelectionSummary s;
    const int rows = model.rowCount();
    // Диапазоны — в пределах модели, по порядку, слитые: строка считается
    // один раз. O(R log R), строки не просматриваются.
    QVector<RowRange> merged;
    merged.reserve(ranges.size());
    for (RowRange& r : ranges) {
        r.first = qMax(r.first, 0);
        r.last = qMin(r.last, rows - 1);
    }
    std::sort(ranges.begin(), ranges.end(),
              [](const RowRange& a, const RowRange& b) { return a.first < b.first; });
    for (const RowRange& r : std::as_const(ranges)) {
        if (r.last < r.first)
            continue;
        if (!merged.isEmpty() && r.first <= merged.constLast().last + 1)
            merged.last().last = qMax(merged.constLast().last, r.last);
        else
            merged.push_back(r);
    }
    for (const RowRange& r : std::as_const(merged))
        s.lines += qint64(r.last) - r.first + 1;
    if (merged.isEmpty())
        return s;

    const auto timedAt = [&](int row, qint64& ms) {
        ms = model.visibleMetaAt(row).timestampMs;
        return hasTimestampMs(ms);
    };
    // Края: сверху вниз и снизу вверх по строкам выделения, не дальше limit.
    qint64 firstMs = kNoTimestampMs;
    qint64 lastMs = kNoTimestampMs;
    int budget = limit;
    for (int i = 0; i < merged.size() && budget > 0 && s.firstTimedRow < 0; ++i)
        for (int row = merged[i].first; row <= merged[i].last && budget > 0; ++row, --budget)
            if (timedAt(row, firstMs)) {
                s.firstTimedRow = row;
                break;
            }
    budget = limit;
    for (int i = merged.size() - 1; i >= 0 && budget > 0 && s.lastTimedRow < 0; --i)
        for (int row = merged[i].last; row >= merged[i].first && budget > 0; --row, --budget)
            if (timedAt(row, lastMs)) {
                s.lastTimedRow = row;
                break;
            }
    if (s.firstTimedRow >= 0 && s.lastTimedRow >= 0 && s.firstTimedRow != s.lastTimedRow) {
        s.hasTime = true;
        s.fromMs = qMin(firstMs, lastMs);
        s.toMs = qMax(firstMs, lastMs);
        s.durationMs = s.toMs - s.fromMs;
    }
    return s;
}

QString selectionText(const SelectionSummary& summary)
{
    if (!summary.shown())
        return QString();
    QString text = QStringLiteral("%1 lines selected").arg(QLocale().toString(summary.lines));
    if (summary.hasTime)
        text += QStringLiteral(" · ") + format(summary.durationMs).mid(1); // длительность: без «+»
    return text;
}

QString selectionToolTip(const SelectionSummary& summary)
{
    if (!summary.hasTime)
        return QString();
    const auto moment = [](qint64 ms) {
        return QDateTime::fromMSecsSinceEpoch(ms).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    };
    return QStringLiteral("From %1 to %2 (%3)")
        .arg(moment(summary.fromMs), moment(summary.toMs), formatDetailed(summary.durationMs).mid(1));
}

qint64 roundGapThreshold(qint64 ms)
{
    static constexpr qint64 kSteps[] = {
        kMinute, 2 * kMinute, 5 * kMinute, 10 * kMinute, 15 * kMinute, 30 * kMinute,
        kHour, 2 * kHour, 6 * kHour, 12 * kHour, kDay,
    };
    if (ms <= kMinGapMs)
        return kMinGapMs;
    for (const qint64 step : kSteps)
        if (ms <= step)
            return step;
    // Дальше — целые сутки; годы 0001–9999 не переполняют.
    return (ms + kDay - 1) / kDay * kDay;
}

qint64 gapThreshold(QVector<qint64> positiveGapsMs, int settingSeconds)
{
    if (settingSeconds > 0)
        return qint64(settingSeconds) * kSecond;
    if (positiveGapsMs.size() < kMinAutoGaps)
        return kMinGapMs;
    const auto mid = positiveGapsMs.begin() + positiveGapsMs.size() / 2;
    std::nth_element(positiveGapsMs.begin(), mid, positiveGapsMs.end());
    const qint64 median = *mid;
    // 10 × медиана: медиана — до 10^17 мс (годы 0001–9999 < 3,2·10^14).
    return roundGapThreshold(median * kAutoGapFactor);
}

QVector<TimeGap> rowGaps(const LogModel& model, int first, int last,
                         const std::function<int(int)>& previous)
{
    QVector<TimeGap> out;
    first = qMax(0, first);
    last = qMin(last, model.rowCount() - 1);
    for (int row = first; row <= last; ++row) {
        // Метка, первая показанная строка записи; «нулевая» не мешает.
        if (!needsPrevious(model, row, /*ignoreZero=*/true))
            continue;
        const int prev = previous ? previous(row) : previousTimedRow(model, row);
        if (prev < 0)
            continue;
        const qint64 prevMs = model.visibleMetaAt(prev).timestampMs;
        const qint64 ms = model.visibleMetaAt(row).timestampMs;
        if (!hasTimestampMs(prevMs) || !hasTimestampMs(ms) || ms <= prevMs)
            continue;
        out.push_back({row, prev, ms - prevMs});
    }
    return out;
}

QVector<TimeGap> timeGaps(const LogModel& model, int first, int last, int settingSeconds,
                          qint64* threshold, const std::function<int(int)>& previous)
{
    const QVector<TimeGap> all = rowGaps(model, first, last, previous);
    QVector<qint64> values;
    values.reserve(all.size());
    for (const TimeGap& g : all)
        values.push_back(g.ms);
    const qint64 limit = gapThreshold(values, settingSeconds);
    if (threshold)
        *threshold = limit;
    QVector<TimeGap> out;
    for (const TimeGap& g : all)
        if (g.ms > limit)
            out.push_back(g);
    return out;
}

qint64 findTimeGap(const LogScanSnapshot& snapshot, qint64 startRow, qint64 thresholdMs,
                   bool forward, bool wrapAround,
                   const std::atomic_bool* cancel, std::atomic<int>* progress)
{
    const auto finishProgress = [progress]() {
        if (progress)
            progress->store(100, std::memory_order_relaxed);
    };
    const qint64 n = snapshot.rowCount();
    if (n <= 1 || thresholdMs < 0) {
        finishProgress();
        return -1;
    }

    qint64 scanned = 0;
    bool cancelled = false;
    const auto tick = [&]() -> bool {
        if ((++scanned & 0xFFFF) != 0)
            return true;
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            cancelled = true;
            return false;
        }
        if (progress)
            progress->store(int(qMin<qint64>(99, scanned * 100 / n)),
                            std::memory_order_relaxed);
        return true;
    };

    const auto previousTimedMsInSnapshot = [&](qint64 row, const LogEntryMeta& self) -> qint64 {
        const qint64 stop = row > kMaxBackScan ? row - kMaxBackScan : 0;
        for (qint64 r = row - 1; r >= stop; --r) {
            if (!tick())
                return kNoTimestampMs;
            const LogEntryMeta m = snapshot.metaAt(r);
            if (hasTimestampMs(m.timestampMs) && !sameRecord(m, self))
                return m.timestampMs;
        }
        return kNoTimestampMs;
    };

    const auto scanForward = [&](qint64 from, qint64 end) -> qint64 {
        LogEntryMeta prevRowMeta;
        qint64 lastTimedRow = -1;
        LogEntryMeta lastTimedMeta;
        if (from > 0) {
            prevRowMeta = snapshot.metaAt(from - 1);
            const qint64 stop = from > kMaxBackScan ? from - kMaxBackScan : 0;
            for (qint64 r = from - 1; r >= stop; --r) {
                if (!tick())
                    return -1;
                const LogEntryMeta m = snapshot.metaAt(r);
                if (hasTimestampMs(m.timestampMs)) {
                    lastTimedRow = r;
                    lastTimedMeta = m;
                    break;
                }
            }
        }
        for (qint64 r = from; r < end; ++r) {
            if (!tick())
                return -1;
            const LogEntryMeta cur = snapshot.metaAt(r);
            if (r > 0 && hasTimestampMs(cur.timestampMs) && !sameRecord(prevRowMeta, cur)) {
                qint64 prevMs = kNoTimestampMs;
                if (lastTimedRow >= 0 && r - lastTimedRow <= kMaxBackScan) {
                    if (!sameRecord(lastTimedMeta, cur))
                        prevMs = lastTimedMeta.timestampMs;
                    else
                        prevMs = previousTimedMsInSnapshot(r, cur);
                }
                if (cancelled)
                    return -1;
                if (hasTimestampMs(prevMs) && cur.timestampMs > prevMs
                    && cur.timestampMs - prevMs > thresholdMs)
                    return r;
            }
            if (hasTimestampMs(cur.timestampMs)) {
                lastTimedRow = r;
                lastTimedMeta = cur;
            }
            prevRowMeta = cur;
        }
        return -1;
    };

    const auto scanBackward = [&](qint64 from, qint64 last) -> qint64 {
        qint64 candRow = -1;
        LogEntryMeta candMeta;
        for (qint64 r = from; r >= last; --r) {
            if (!tick())
                return -1;
            const LogEntryMeta cur = snapshot.metaAt(r);
            if (candRow >= 0) {
                if (candRow - r > kMaxBackScan) {
                    candRow = -1;
                } else if (hasTimestampMs(cur.timestampMs) && !sameRecord(cur, candMeta)) {
                    if (candMeta.timestampMs > cur.timestampMs
                        && candMeta.timestampMs - cur.timestampMs > thresholdMs)
                        return candRow;
                    candRow = -1;
                }
            }
            if (candRow < 0 && r > 0 && hasTimestampMs(cur.timestampMs)) {
                const LogEntryMeta above = snapshot.metaAt(r - 1);
                if (!sameRecord(above, cur)) {
                    candRow = r;
                    candMeta = cur;
                }
            }
        }
        if (candRow >= 0) {
            const qint64 minReachable = candRow > kMaxBackScan ? candRow - kMaxBackScan : 0;
            for (qint64 r = last - 1; r >= minReachable; --r) {
                if (!tick())
                    return -1;
                const LogEntryMeta cur = snapshot.metaAt(r);
                if (hasTimestampMs(cur.timestampMs) && !sameRecord(cur, candMeta)) {
                    if (candMeta.timestampMs > cur.timestampMs
                        && candMeta.timestampMs - cur.timestampMs > thresholdMs)
                        return candRow;
                    break;
                }
            }
        }
        return -1;
    };

    if (forward) {
        const qint64 first = qBound<qint64>(0, startRow + 1, n);
        if (first < n) {
            const qint64 hit = scanForward(first, n);
            if (cancelled || hit >= 0) {
                finishProgress();
                return cancelled ? -1 : hit;
            }
        }
        if (wrapAround && first > 0) {
            const qint64 hit = scanForward(0, first);
            if (cancelled || hit >= 0) {
                finishProgress();
                return cancelled ? -1 : hit;
            }
        }
    } else {
        const bool inside = startRow >= 0 && startRow < n;
        const qint64 from = inside ? startRow - 1 : n - 1;
        if (from >= 0) {
            const qint64 hit = scanBackward(from, 0);
            if (cancelled || hit >= 0) {
                finishProgress();
                return cancelled ? -1 : hit;
            }
        }
        if (wrapAround && inside) {
            const qint64 hit = scanBackward(n - 1, startRow);
            if (cancelled || hit >= 0) {
                finishProgress();
                return cancelled ? -1 : hit;
            }
        }
    }

    finishProgress();
    return -1;
}

} // namespace TimeDelta
