#include "timehistogram.h"

#include <QDateTime>
#include <QTimeZone>

#include <limits>

namespace TimeBins {

qint64 supportedMinMs()
{
    static const qint64 v =
        QDateTime(QDate(1, 1, 1), QTime(0, 0), QTimeZone::UTC).addDays(-2).toMSecsSinceEpoch();
    return v;
}

qint64 supportedMaxMs()
{
    static const qint64 v =
        QDateTime(QDate(9999, 12, 31), QTime(0, 0), QTimeZone::UTC).addDays(2).toMSecsSinceEpoch();
    return v;
}

const QVector<qint64>& niceSteps()
{
    static const QVector<qint64> steps = [] {
        constexpr qint64 s = 1000, m = 60 * s, h = 60 * m, d = 24 * h;
        QVector<qint64> v = {
            1, 2, 5, 10, 20, 50, 100, 200, 500,          // мс
            s, 2 * s, 5 * s, 10 * s, 15 * s, 30 * s,     // секунды
            m, 2 * m, 5 * m, 10 * m, 15 * m, 30 * m,     // минуты
            h, 2 * h, 3 * h, 6 * h, 12 * h,              // часы
            d, 2 * d, 5 * d, 10 * d, 15 * d, 30 * d, 60 * d, 90 * d, 180 * d,
        };
        // Годы: 365 сут × 1, 2, 5, 10, … до 100 000 лет.
        for (qint64 years = 1; years <= 100000; years *= 10)
            for (const qint64 k : { 1, 2, 5 })
                if (years * k <= 100000)
                    v.append(years * k * 365 * d);
        return v;
    }();
    return steps;
}

qint64 localOffsetMs(qint64 ms)
{
    return qint64(QDateTime::fromMSecsSinceEpoch(clampMs(ms)).offsetFromUtc()) * 1000;
}

QString intervalText(const Grid& grid, int b, qint64 scaleMinMs, qint64 scaleMaxMs)
{
    constexpr qint64 kDay = 86400000LL;
    const qint64 step = grid.stepMs;
    const qint64 t0 = grid.binStartMs(b);
    const qint64 t1 = t0 + step;
    const QDateTime from = QDateTime::fromMSecsSinceEpoch(t0);
    const QString dateFmt = QStringLiteral("dd.MM.yyyy");
    if (step >= kDay) {
        // Сутки и больше: дни корзины включительно.
        const QDateTime last = QDateTime::fromMSecsSinceEpoch(t1 - 1);
        if (last.date() == from.date())
            return from.toString(dateFmt);
        return from.toString(dateFmt) + QStringLiteral(" – ") + last.toString(dateFmt);
    }
    const QDateTime to = QDateTime::fromMSecsSinceEpoch(t1);
    const QString timeFmt = step < 1000  ? QStringLiteral("HH:mm:ss.zzz")
                          : step < 60000 ? QStringLiteral("HH:mm:ss")
                                         : QStringLiteral("HH:mm");
    // Дата — только если шкала тянется на несколько дней; у конца — если
    // день другой (корзина до полуночи).
    const bool severalDays = QDateTime::fromMSecsSinceEpoch(scaleMinMs).date()
                          != QDateTime::fromMSecsSinceEpoch(scaleMaxMs - 1).date();
    const QString fromFmt = severalDays ? dateFmt + QLatin1Char(' ') + timeFmt : timeFmt;
    const QString toFmt = to.date() != from.date() ? dateFmt + QLatin1Char(' ') + timeFmt : timeFmt;
    return from.toString(fromFmt) + QStringLiteral(" – ") + to.toString(toFmt);
}

Grid chooseGrid(qint64 minMs, qint64 maxMs, int maxBins, qint64 utcOffsetMs)
{
    minMs = clampMs(minMs);
    maxMs = qMax(minMs, clampMs(maxMs));
    // Корзины выровнены, поэтому одной корзиной диапазон, пересекающий
    // границу любой длительности (эпоху — всегда), не накрыть: не меньше двух.
    maxBins = qMax(2, maxBins);
    const QVector<qint64>& steps = niceSteps();
    Grid g;
    for (const qint64 step : steps) {
        const qint64 first = floorDiv(minMs + utcOffsetMs, step);
        const qint64 last = floorDiv(maxMs + utcOffsetMs, step);
        g.stepMs = step;
        g.startMs = first * step - utcOffsetMs;
        g.count = int(qMin<qint64>(last - first + 1, std::numeric_limits<int>::max()));
        if (last - first + 1 <= maxBins)
            break;
    }
    return g;
}

} // namespace TimeBins

TimeHistogram TimeHistogram::build(const LogScanSnapshot& snap, int maxBins,
                                   qint64 filterMinMs, qint64 filterMaxMs, bool filterValid,
                                   const std::atomic_bool* cancel,
                                   const QVector<const LogFile*>& files)
{
    TimeHistogram h;
    const bool byFile = !files.isEmpty();
    const auto allocate = [&h, &files, byFile](int bins) {
        h.totalPrefix = QVector<quint32>(bins + 1, 0);
        h.warnPrefix  = QVector<quint32>(bins + 1, 0);
        h.errorPrefix = QVector<quint32>(bins + 1, 0);
        h.fatalPrefix = QVector<quint32>(bins + 1, 0);
        if (byFile) {
            h.files = files;
            h.filePrefix = QVector<QVector<quint32>>(files.size(), QVector<quint32>(bins + 1, 0));
            h.otherPrefix = QVector<quint32>(bins + 1, 0);
        }
    };
    allocate(h.grid.count);

    // Настоящие минимум и максимум меток (в порядке файла — тоже, S-13);
    // метка до 1970 года — отрицательный момент, а не «метки нет».
    qint64 validEnd = 0;
    qint64 dataMin = 0, dataMax = 0;
    const bool haveEntries = snap.timeRange(&dataMin, &dataMax, &validEnd, cancel);
    if (cancel && cancel->load(std::memory_order_relaxed))
        return h;

    // Диапазон шкалы: границы данных, РАСШИРЕННЫЕ до границ активного
    // фильтра по времени. Так zoom-out за пределы загруженных данных виден
    // как пустые поля по краям (иначе шкала прижимается к данным и отдаление
    // «не применяется» визуально), а зум в пустой промежуток не блокирует
    // дальнейшую работу колеса.
    qint64 viewMin = 0, viewMax = 0;
    if (haveEntries) {
        viewMin = dataMin;
        viewMax = dataMax;
    }
    if (filterValid) {
        if (haveEntries) {
            viewMin = qMin(viewMin, filterMinMs);
            viewMax = qMax(viewMax, filterMaxMs);
        } else {
            viewMin = filterMinMs;
            viewMax = filterMaxMs;
        }
        h.hasData = true; // пустое окно фильтра — шкала и зум живут
    }

    if (!haveEntries && !h.hasData)
        return h;

    h.rangeMin = TimeBins::clampMs(viewMin);
    h.rangeMax = qMax(h.rangeMin, TimeBins::clampMs(viewMax));
    h.utcOffsetMs = TimeBins::localOffsetMs(h.rangeMin);
    h.grid = TimeBins::chooseGrid(h.rangeMin, h.rangeMax, maxBins, h.utcOffsetMs);
    h.tMin = h.grid.startMs;
    h.tMax = h.grid.endMs();
    h.hasData = true;
    const int bins = h.grid.count;
    allocate(bins);

    // Считаем логические записи, а не строки: у многострочного сообщения
    // все строки несут время/уровень первой строки и идут в списке подряд,
    // иначе одно длинное исключение выглядело бы как всплеск плотности.
    int prevId = 0;
    const LogFile* prevFile = nullptr;
    bool firstRow = true;
    // Часть файла строки (U-45): ищется заново только при смене файла.
    const LogFile* partFile = nullptr;
    quint32* partBins = byFile ? h.otherPrefix.data() : nullptr;
    snap.forEachMeta(0, [&](qint64 i, const LogEntryMeta& m) -> bool {
        if (i >= validEnd)
            return false;
        if (cancel && (i & 0x3FFF) == 0
            && cancel->load(std::memory_order_relaxed))
            return false;
        if (!firstRow && m.logicalEntryId == prevId && m.sourceFile == prevFile)
            return true;
        firstRow = false;
        prevId = m.logicalEntryId;
        prevFile = m.sourceFile;
        // Строка без метки посреди порядка файла (преамбула одно-файловой
        // индексной вкладки) — не точка на шкале времени.
        if (!hasTimestampMs(m.timestampMs))
            return true;

        const int bin = h.grid.binOf(m.timestampMs);
        ++h.totalPrefix[bin + 1];
        switch (m.level) {
            case LogLevel::Warn:  ++h.warnPrefix[bin + 1];  break;
            case LogLevel::Error: ++h.errorPrefix[bin + 1]; break;
            case LogLevel::Fatal: ++h.fatalPrefix[bin + 1]; break;
            default: break;
        }
        if (byFile) {
            if (m.sourceFile != partFile) {
                partFile = m.sourceFile;
                const int k = h.files.indexOf(partFile);
                partBins = k >= 0 ? h.filePrefix[k].data() : h.otherPrefix.data();
            }
            ++partBins[bin + 1];
        }
        return true;
    });

    // Счётчики корзин → префикс-суммы (in place).
    for (int b = 1; b <= bins; ++b) {
        h.totalPrefix[b] += h.totalPrefix[b - 1];
        h.warnPrefix[b]  += h.warnPrefix[b - 1];
        h.errorPrefix[b] += h.errorPrefix[b - 1];
        h.fatalPrefix[b] += h.fatalPrefix[b - 1];
    }
    if (byFile) {
        for (QVector<quint32>& part : h.filePrefix)
            for (int b = 1; b <= bins; ++b)
                part[b] += part[b - 1];
        for (int b = 1; b <= bins; ++b)
            h.otherPrefix[b] += h.otherPrefix[b - 1];
    }
    return h;
}
