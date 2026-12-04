#include "fieldvalues.h"

#include "fieldsource.h"
#include "logscan.h"

#include <QHash>
#include <QRegularExpression>

#include <algorithm>

namespace FieldValues {

namespace {

constexpr qint64 kCancelMask = 1023;

struct Aggregate {
    qint64 count = 0;
    qint64 firstRow = 0;
};

} // namespace

Result collect(const LogScanSnapshot& snapshot, const FieldScanner& scanner, int column,
               const std::atomic_bool* cancel)
{
    Result result;
    result.column = column;
    const auto cancelled = [cancel]() { return cancel && cancel->load(std::memory_order_relaxed); };

    QHash<QString, Aggregate> values;
    values.reserve(1024);
    int prevId = 0;
    const LogFile* prevFile = nullptr;
    bool firstRow = true;
    bool stopped = false;
    // Схема по файлу: файлов во вкладке единицы, строк — миллионы.
    const LogFile* schemaFile = nullptr;
    const FileSchema* schema = nullptr;
    bool schemaHas = false;
    LogEntryFields fields;
    snapshot.forEachLine(0, [&](qint64 row, const LogEntryMeta& meta, QStringView text) -> bool {
        if ((row & kCancelMask) == 0 && cancelled()) {
            stopped = true;
            return false;
        }
        // Запись — её первая показанная строка; свободный текст — каждая строка.
        const bool newRecord = meta.isPlainText || firstRow || meta.logicalEntryId != prevId
                               || meta.sourceFile != prevFile;
        firstRow = false;
        prevId = meta.logicalEntryId;
        prevFile = meta.sourceFile;
        if (!newRecord)
            return true;
        ++result.records;
        if (meta.sourceFile != schemaFile || !schemaFile) {
            schemaFile = meta.sourceFile;
            schema = scanner.schemaFor(meta.sourceFile);
            schemaHas = schema && column >= 0 && schema->has(column);
        }
        if (!schemaHas) {
            ++result.noValue;
            return true;
        }
        fields.spans.clear();
        const FieldExtractor::Outcome outcome = scanner.extract(schema, text, &fields, column);
        if (!FieldExtractor::accepted(outcome) || !fields.has(column)) {
            ++result.noValue;
            return true;
        }
        const QString value = fields.value(column, text);
        if (value.isEmpty()) {
            ++result.empty;
            return true;
        }
        auto it = values.find(value);
        if (it == values.end()) {
            if (values.size() >= kMaxValues) {
                result.capped = true;
                ++result.other;
                return true;
            }
            it = values.insert(value, Aggregate{0, row});
        }
        ++it->count;
        return true;
    });
    if (stopped || cancelled()) {
        result.cancelled = true;
        return result;
    }
    result.values.reserve(values.size());
    for (auto it = values.begin(); it != values.end(); ++it)
        result.values.append(Value{it.key(), it->count, it->firstRow});
    std::sort(result.values.begin(), result.values.end(), [](const Value& a, const Value& b) {
        if (a.count != b.count)
            return a.count > b.count;
        return a.firstRow < b.firstRow;
    });
    return result;
}

QString exactRegex(const QString& value)
{
    // \A и \z, а не ^ и $: значение JSON может нести перевод строки.
    return QStringLiteral("\\A") + QRegularExpression::escape(value) + QStringLiteral("\\z");
}

} // namespace FieldValues
