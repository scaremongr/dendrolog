#include "messagetemplates.h"

#include "logscan.h"

#include <QHash>
#include <QRegularExpression>

#include <algorithm>
#include <memory>

namespace MessageTemplates {

namespace {

constexpr int kCancelMask = 0x0FFF;   // проверка отмены раз в 4096 строк

inline bool isTokenChar(QChar c)
{
    return c.isLetterOrNumber() || c == QLatin1Char('_');
}

// Обход строки по токенам: visit(начало, конец, токен ли, есть ли в нём цифра).
template <typename Visit>
void forEachPiece(QStringView text, Visit&& visit)
{
    const qsizetype n = text.size();
    qsizetype i = 0;
    while (i < n) {
        qsizetype j = i;
        if (isTokenChar(text[i])) {
            bool digit = false;
            while (j < n && isTokenChar(text[j])) {
                digit = digit || text[j].isDigit();
                ++j;
            }
            visit(i, j, true, digit);
        } else {
            while (j < n && !isTokenChar(text[j]))
                ++j;
            visit(i, j, false, false);
        }
        i = j;
    }
}

struct Aggregate {
    qint64 count = 0;
    LogLevel level = LogLevel::Unknown;
    qint64 firstMs = kNoTimestampMs;
    qint64 lastMs = kNoTimestampMs;
    qint64 firstRow = 0;
    int firstEntryId = 0;
    QString example;
    QVector<quint32> bins;
};

} // namespace

QString normalize(QStringView line)
{
    const QStringView head = line.left(kInputCap);
    QString out;
    out.reserve(head.size());
    forEachPiece(head, [&](qsizetype from, qsizetype to, bool token, bool digit) {
        if (token && digit)
            out += QLatin1Char('#');
        else
            out += head.mid(from, to - from);
    });
    if (line.size() > kInputCap)
        out += QStringLiteral(" …");
    return out;
}

QString ruleLabel(const QString& pattern)
{
    const QString shown = pattern.mid(displayStart(pattern)).trimmed();
    return shown.size() > kLabelCap ? shown.left(kLabelCap - 1) + QChar(0x2026) : shown;
}

int displayStart(const QString& pattern)
{
    // Первое слово — первые две буквы подряд.
    int word = -1;
    for (int i = 0; i + 1 < pattern.size(); ++i) {
        if (pattern.at(i).isLetter() && pattern.at(i + 1).isLetter()) {
            word = i;
            break;
        }
    }
    if (word <= 0)
        return 0;
    // Открывающие знаки вплотную перед словом — часть сообщения
    // («[main] DEBUG», «(worker)», «"GET»), U-63.
    static const QString kOpening = QStringLiteral("[({<\"'\u00AB");
    int start = word;
    while (start > 0 && kOpening.contains(pattern.at(start - 1)))
        --start;
    // Отрезается только нормализованная метка: впереди есть «#». Шаблон без
    // метки («/api/# called», «-- separator --») — с начала.
    for (int i = 0; i < start; ++i) {
        if (pattern.at(i) == QLatin1Char('#'))
            return start;
    }
    return 0;
}

QString regexFor(QStringView line)
{
    const QStringView head = line.left(kInputCap);
    QString out = QStringLiteral("^");
    out.reserve(head.size() * 2 + 8);
    forEachPiece(head, [&](qsizetype from, qsizetype to, bool token, bool digit) {
        if (token && digit) {
            // Токен с цифрой: соседи — не буквы и не цифры (литералы или края
            // строки), так что совпадение — токен целиком.
            out += QStringLiteral("\\w*\\d\\w*");
        } else {
            out += QRegularExpression::escape(head.mid(from, to - from).toString());
        }
    });
    // Строка длиннее предела: шаблон — её начало, дальше — что угодно.
    if (line.size() <= kInputCap)
        out += QLatin1Char('$');
    return out;
}

Result collect(const LogScanSnapshot& snapshot, const std::atomic_bool* cancel)
{
    Result result;
    const auto cancelled = [cancel]() { return cancel && cancel->load(std::memory_order_relaxed); };
    const bool hasTime = snapshot.timeRange(&result.tMinMs, &result.tMaxMs, nullptr, cancel);
    if (cancelled()) {
        result.cancelled = true;
        return result;
    }
    // Корзины «круглые», как у таймлайна (F-19): подсказка столбика —
    // интервал с круглыми границами.
    if (hasTime && result.tMaxMs > result.tMinMs) {
        result.grid = TimeBins::chooseGrid(result.tMinMs, result.tMaxMs, kBins,
                                           TimeBins::localOffsetMs(result.tMinMs));
        result.hasGrid = true;
    }
    const TimeBins::Grid grid = result.grid;
    const bool binned = result.hasGrid;

    QHash<QString, Aggregate> patterns;
    patterns.reserve(4096);
    int prevId = 0;
    const LogFile* prevFile = nullptr;
    bool firstRow = true;
    bool stopped = false;
    snapshot.forEachLine(0, [&](qint64 row, const LogEntryMeta& meta, QStringView text) -> bool {
        if ((row & kCancelMask) == 0 && cancelled()) {
            stopped = true;
            return false;
        }
        // Запись — её первая строка; свободный текст — каждая строка.
        const bool newRecord = meta.isPlainText || firstRow || meta.logicalEntryId != prevId
                               || meta.sourceFile != prevFile;
        firstRow = false;
        prevId = meta.logicalEntryId;
        prevFile = meta.sourceFile;
        if (!newRecord)
            return true;
        ++result.records;
        const QString key = normalize(text);
        auto it = patterns.find(key);
        if (it == patterns.end()) {
            if (patterns.size() >= kMaxPatterns) {
                result.capped = true;
                return true;
            }
            it = patterns.insert(key, Aggregate());
            it->level = meta.level;
            it->firstRow = row;
            it->firstEntryId = meta.logicalEntryId;
            it->example = text.left(kInputCap + 1).toString();
            it->firstMs = it->lastMs = meta.timestampMs;
        }
        ++it->count;
        const qint64 ms = meta.timestampMs;
        if (!hasTimestampMs(ms))
            return true;
        // Самая ранняя по времени, а не по порядку строк: одно-файловая
        // индексная вкладка идёт в порядке файла.
        if (!hasTimestampMs(it->firstMs) || ms < it->firstMs) {
            it->firstMs = ms;
            it->level = meta.level;
            it->firstRow = row;
            it->firstEntryId = meta.logicalEntryId;
            it->example = text.left(kInputCap + 1).toString();
        }
        it->lastMs = hasTimestampMs(it->lastMs) ? qMax(it->lastMs, ms) : ms;
        if (binned) {
            if (it->bins.isEmpty())
                it->bins.fill(0, grid.count);
            ++it->bins[grid.binOf(ms)];
        }
        return true;
    });
    if (stopped || cancelled()) {
        result.cancelled = true;
        return result;
    }

    result.patterns.reserve(patterns.size());
    for (auto it = patterns.begin(); it != patterns.end(); ++it) {
        Pattern p;
        p.text = it.key();
        p.example = std::move(it->example);
        p.count = it->count;
        p.level = it->level;
        p.firstMs = it->firstMs;
        p.lastMs = it->lastMs;
        p.firstRow = it->firstRow;
        p.firstEntryId = it->firstEntryId;
        p.firstFile = snapshot.sourceFilePtrAt(it->firstRow);
        p.bins = std::move(it->bins);
        result.patterns.append(std::move(p));
    }
    std::sort(result.patterns.begin(), result.patterns.end(), [](const Pattern& a, const Pattern& b) {
        if (a.count != b.count)
            return a.count > b.count;
        const bool ta = hasTimestampMs(a.firstMs);
        const bool tb = hasTimestampMs(b.firstMs);
        if (ta != tb)
            return ta;
        if (ta && a.firstMs != b.firstMs)
            return a.firstMs < b.firstMs;
        return a.firstRow < b.firstRow;
    });
    return result;
}

// ---- F-24 ---------------------------------------------------------------------

Change classify(qint64 before, qint64 after)
{
    if (before == 0)
        return after > 0 ? Change::New : Change::Same;
    if (after == 0)
        return Change::Gone;
    if (after - before >= kMinChangeRecords && double(after) >= kChangeRatio * double(before))
        return Change::Up;
    if (before - after >= kMinChangeRecords && double(before) >= kChangeRatio * double(after))
        return Change::Down;
    return Change::Same;
}

Interval intervalOfTimeFilter(qint64 fromMs, qint64 toInclusiveMs)
{
    Interval after;
    after.fromMs = fromMs;
    after.toMs = toInclusiveMs + 1;
    // Смещения зон — целые секунды: «…:59.999» местного времени = остаток 999 от эпохи.
    const qint64 msec = ((toInclusiveMs % 1000) + 1000) % 1000;
    after.shownToMs = msec == 999 ? toInclusiveMs + 1 : toInclusiveMs;
    return after;
}

Interval previousInterval(const Interval& after)
{
    Interval before;
    before.toMs = after.fromMs;
    before.fromMs = after.fromMs - (after.shownEndMs() - after.fromMs);
    return before;
}

int Comparison::count(Change change) const
{
    int n = 0;
    for (const ChangeRow& row : rows)
        n += row.change == change ? 1 : 0;
    return n;
}

namespace {

struct Side {
    qint64 count = 0;
    qint64 firstMs = kNoTimestampMs;
    qint64 lastMs = kNoTimestampMs;
    QString example;
    LogLevel level = LogLevel::Unknown;
};

struct Pair {
    Side before;
    Side after;
};

int changeRank(Change c)
{
    switch (c) {
    case Change::New: return 0;
    case Change::Up: return 1;
    case Change::Down: return 2;
    case Change::Gone: return 3;
    case Change::Same: return 4;
    }
    return 4;
}

} // namespace

Comparison compare(const LogScanSnapshot& snapshot, const Interval& before, const Interval& after,
                   const RecordFilter* filter, const std::atomic_bool* cancel)
{
    Comparison result;
    result.before = before;
    result.after = after;
    const auto cancelled = [cancel]() { return cancel && cancel->load(std::memory_order_relaxed); };

    // Прочие фильтры вкладки — по первой строке записи.
    const bool byLevel = filter && !filter->levels.isEmpty();
    const bool byFile = filter && !filter->hiddenFiles.isEmpty();
    const bool byRules = filter && filter->rules.isActive();
    std::unique_ptr<FieldRecordCursor> cursor;
    if (byRules && filter->rules.needsRecord())
        cursor = std::make_unique<FieldRecordCursor>(&filter->scanner);
    quint64 token = 0;
    QHash<const LogFile*, bool> hiddenOf;
    QString head;

    QHash<QString, Pair> patterns;
    patterns.reserve(1024);
    int prevId = 0;
    const LogFile* prevFile = nullptr;
    bool firstRow = true;
    bool stopped = false;
    snapshot.forEachLine(0, [&](qint64 row, const LogEntryMeta& meta, QStringView text) -> bool {
        if ((row & kCancelMask) == 0 && cancelled()) {
            stopped = true;
            return false;
        }
        const bool newRecord = meta.isPlainText || firstRow || meta.logicalEntryId != prevId
                               || meta.sourceFile != prevFile;
        firstRow = false;
        prevId = meta.logicalEntryId;
        prevFile = meta.sourceFile;
        if (!newRecord)
            return true;
        const qint64 ms = meta.timestampMs;
        if (!hasTimestampMs(ms))
            return true;
        if (byLevel && !filter->levels.contains(meta.level))
            return true;
        if (byFile && meta.sourceFile) {
            auto it = hiddenOf.constFind(meta.sourceFile);
            if (it == hiddenOf.constEnd())
                it = hiddenOf.insert(meta.sourceFile, filter->hiddenFiles.contains(meta.sourceFile->filePath));
            if (*it)
                return true;
        }
        if (byRules) {
            if (cursor) {
                head = text.toString();
                cursor->setLine(++token, meta.sourceFile, 0, &head, meta.isPlainText);
            }
            if (!filter->rules.matchesLine(text, cursor.get()))
                return true;
        }
        result.hasTimestamps = true;
        const bool inBefore = before.contains(ms);
        const bool inAfter = after.contains(ms);
        if (!inBefore && !inAfter)
            return true;
        const QString key = normalize(text);
        auto it = patterns.find(key);
        if (it == patterns.end()) {
            if (patterns.size() >= kMaxPatterns) {
                result.capped = true;
                return true;
            }
            it = patterns.insert(key, Pair());
        }
        Side& side = inAfter ? it->after : it->before;
        ++(inAfter ? result.afterRecords : result.beforeRecords);
        ++side.count;
        // Пример — самая ранняя запись интервала (порядок снапшота бывает не
        // по времени: одно-файловая индексная вкладка).
        if (!hasTimestampMs(side.firstMs) || ms < side.firstMs) {
            side.firstMs = ms;
            side.example = text.left(kInputCap + 1).toString();
            side.level = meta.level;
        }
        side.lastMs = hasTimestampMs(side.lastMs) ? qMax(side.lastMs, ms) : ms;
        return true;
    });
    if (stopped || cancelled()) {
        result.cancelled = true;
        return result;
    }

    result.rows.reserve(patterns.size());
    for (auto it = patterns.begin(); it != patterns.end(); ++it) {
        ChangeRow row;
        row.text = it.key();
        row.before = it->before.count;
        row.after = it->after.count;
        row.change = classify(row.before, row.after);
        const Side& shown = row.after > 0 ? it->after : it->before;
        row.example = shown.example;
        row.level = shown.level;
        row.lastBeforeMs = it->before.lastMs;
        result.rows.append(std::move(row));
    }
    std::sort(result.rows.begin(), result.rows.end(), [](const ChangeRow& a, const ChangeRow& b) {
        if (a.change != b.change)
            return changeRank(a.change) < changeRank(b.change);
        switch (a.change) {
        case Change::New:
        case Change::Same:
            if (a.after != b.after)
                return a.after > b.after;
            break;
        case Change::Gone:
            if (a.before != b.before)
                return a.before > b.before;
            break;
        case Change::Up:
            // a.after / a.before > b.after / b.before — без деления.
            if (a.after * b.before != b.after * a.before)
                return a.after * b.before > b.after * a.before;
            if (a.after != b.after)
                return a.after > b.after;
            break;
        case Change::Down:
            if (a.before * b.after != b.before * a.after)
                return a.before * b.after > b.before * a.after;
            if (a.before != b.before)
                return a.before > b.before;
            break;
        }
        return a.text < b.text;
    });
    return result;
}

} // namespace MessageTemplates
