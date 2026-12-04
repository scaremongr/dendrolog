#include "filtersummary.h"

#include "logmodel.h"
#include "shortcount.h"

#include <algorithm>
#include <limits>

namespace {

QString plural(int n, const char* one, const char* many)
{
    return QStringLiteral("%1 %2").arg(n).arg(QLatin1String(n == 1 ? one : many));
}

// Уровни по порядку кнопок тулбара (Fatal … Trace).
QString levelList(const QSet<LogLevel>& levels)
{
    static const LogLevel order[] = { LogLevel::Fatal, LogLevel::Error, LogLevel::Warn,
                                      LogLevel::Info, LogLevel::Debug, LogLevel::Trace,
                                      LogLevel::Unknown };
    QStringList names;
    for (LogLevel l : order)
        if (levels.contains(l)) {
            QString n = LevelToStr(l).toLower();
            n[0] = n[0].toUpper();
            names << n;
        }
    return names.join(QStringLiteral(", "));
}

int hiddenFilesOfTab(const LogModel* model, const QSet<QString>& hidden)
{
    // Только файлы вкладки: путь пропавшего источника снимка не в счёт.
    if (!model || hidden.isEmpty())
        return 0;
    int n = 0;
    for (const LogModel::LabeledFile& f : model->labeledFiles())
        n += hidden.contains(f.file->filePath) ? 1 : 0;
    return n;
}

constexpr int kRulesInToolTip = 5;
constexpr int kChipLabelChars = 28;

// Правило в подсказке чипа: подпись шаблона или текст правила.
QString ruleText(const FilterRule& r)
{
    const bool exclude = r.action == FilterRule::Action::Exclude;
    QString text = r.hasLabel() ? QStringLiteral("Pattern: %1").arg(r.label())
                                : QStringLiteral("“%1”").arg(r.text.left(120));
    if (!r.hasLabel() && !r.fieldName.isEmpty())
        text = r.fieldName + QStringLiteral(": ") + text;
    return (exclude ? QStringLiteral("Not: ") : QString()) + text;
}

// Подпись шаблона на чипе — коротко, с «…».
QString patternChipText(const QString& label)
{
    const QString shown = label.size() > kChipLabelChars ? label.left(kChipLabelChars - 1) + QChar(0x2026) : label;
    return QStringLiteral("Pattern: %1").arg(shown);
}

int activeRuleCount(const FilterRuleSet& rules)
{
    return int(std::count_if(rules.rules.cbegin(), rules.rules.cend(),
                              [](const FilterRule& r) { return r.isActive(); }));
}

} // namespace

bool FilterSummary::hidesLines() const
{
    if (paused)
        return false;
    return std::any_of(chips.cbegin(), chips.cend(), [](const Chip& c) { return c.active && c.hidesLines; });
}

bool FilterSummary::anyActive() const
{
    return std::any_of(chips.cbegin(), chips.cend(), [](const Chip& c) { return c.active; });
}

QString FilterSummary::number(qint64 n)
{
    return ShortCount::format(n, std::numeric_limits<qint64>::max(), true);
}

QString FilterSummary::countText(bool compact) const
{
    if (filtering)
        return QStringLiteral("Filtering…");
    const auto shortNum = [](qint64 n) { return ShortCount::format(n, 10000, true); };
    if (paused)
        return compact ? QStringLiteral("Full log")
                       : QStringLiteral("Full log: %1 lines").arg(number(total));
    if (shown < total)
        return compact ? QStringLiteral("%1 / %2").arg(shortNum(shown), shortNum(total))
                       : QStringLiteral("Shown %1 of %2").arg(number(shown), number(total));
    return compact ? shortNum(total)
                   : (total == 1 ? QStringLiteral("1 line") : QStringLiteral("%1 lines").arg(number(total)));
}

QString FilterSummary::countToolTip() const
{
    if (filtering)
        return QStringLiteral("The filters of this tab are being applied");
    if (paused)
        return QStringLiteral("Showing the full log: the filters of this tab are paused\n"
                              "(Return to Filtered View above the log brings them back)");
    if (shown < total)
        return QStringLiteral("%1 of %2 lines of this tab are shown, %3 hidden by the filters")
            .arg(number(shown), number(total), number(total - shown));
    return QStringLiteral("All %1 lines of this tab are shown").arg(number(total));
}

QString FilterSummary::timeRangeText(const QDateTime& from, const QDateTime& to)
{
    const QString clock = QStringLiteral("HH:mm:ss");
    const QString full = QStringLiteral("yyyy-MM-dd HH:mm:ss");
    if (from.isValid() && to.isValid()) {
        if (from.date() == to.date())
            return QStringLiteral("%1 – %2").arg(from.toString(clock), to.toString(clock));
        return QStringLiteral("%1 – %2").arg(from.toString(full), to.toString(full));
    }
    if (from.isValid())
        return QStringLiteral("from %1").arg(from.toString(full));
    if (to.isValid())
        return QStringLiteral("until %1").arg(to.toString(full));
    return QString();
}

FilterSummary FilterSummary::of(const LogModel* model, const Paused* paused)
{
    FilterSummary s;
    s.chips.resize(kKindCount);
    for (int i = 0; i < kKindCount; ++i)
        s.chips[i].kind = Kind(i);

    if (model) {
        s.shown = model->rowCount();
        s.total = model->totalLineCount();
        s.filtering = model->isFiltering();
    }
    s.paused = paused != nullptr;

    // Источник настроек, скрывающих строки: приостановленные или модели.
    QSet<LogLevel> levels;
    QDateTime from, to;
    const FilterRuleSet* rules = nullptr;
    QSet<QString> hiddenFiles;
    if (paused) {
        levels = paused->levels;
        from = paused->from;
        to = paused->to;
        rules = &paused->rules;
        hiddenFiles = paused->hiddenFiles;
    } else if (model) {
        levels = model->logLevelFilter();
        from = model->startTimeFilter();
        to = model->endTimeFilter();
        rules = &model->filterRules();
        hiddenFiles = model->hiddenFiles();
    }
    const QString pausedNote = paused ? QStringLiteral(" (paused: the full log is shown)") : QString();

    {
        Chip& c = s.chips[int(Kind::Levels)];
        c.label = QStringLiteral("Levels");
        c.hidesLines = true;
        c.count = int(levels.size());
        c.active = c.count > 0;
        if (c.active) {
            c.value = QString::number(c.count);
            c.toolTip = QStringLiteral("Only %1 lines are shown%2\nClick to show the level buttons; × shows every level")
                            .arg(levelList(levels), pausedNote);
        } else {
            c.toolTip = QStringLiteral("Every level is shown\nClick to show the level buttons");
        }
    }
    {
        Chip& c = s.chips[int(Kind::Time)];
        c.label = QStringLiteral("Time");
        c.hidesLines = true;
        c.active = from.isValid() || to.isValid();
        c.count = c.active ? 1 : 0;
        if (c.active) {
            c.value = timeRangeText(from, to);
            c.toolTip = QStringLiteral("Time filter: %1%2\nClick to open the Time Filter panel; × resets it")
                            .arg(c.value, pausedNote);
        } else {
            c.toolTip = QStringLiteral("No time filter\nClick to open the Time Filter panel");
        }
    }
    {
        Chip& c = s.chips[int(Kind::Text)];
        c.label = QStringLiteral("Text");
        c.hidesLines = true;
        const int active = rules ? activeRuleCount(*rules) : 0;
        const int usable = rules ? rules->usableRuleCount() : 0;
        c.count = active;
        c.active = active > 0;
        if (c.active) {
            // Правило с подписью (U-68, шаблон) — подписью, а не регексом:
            // одно такое правило — сама подпись на чипе, в подсказке — каждое.
            QStringList described;
            const FilterRule* labelled = nullptr;
            for (const FilterRule& r : rules->rules) {
                if (!r.isActive())
                    continue;
                if (r.hasLabel())
                    labelled = &r;
                if (described.size() < kRulesInToolTip)
                    described << ruleText(r);
            }
            if (active > kRulesInToolTip)
                described << QStringLiteral("+%1 more").arg(active - kRulesInToolTip);
            c.value = active == 1 && labelled ? patternChipText(labelled->label()) : QString::number(active);
            QString tip = QStringLiteral("Text filters: %1%2").arg(plural(active, "rule", "rules"), pausedNote);
            tip += QStringLiteral("\n") + described.join(QLatin1Char('\n'));
            if (usable < active)
                tip += QStringLiteral("\n%1 not in effect (invalid pattern or no such field)")
                           .arg(plural(active - usable, "rule is", "rules are"));
            c.toolTip = tip + QStringLiteral("\nClick to open the Text Filters panel; × resets them");
        } else {
            c.toolTip = QStringLiteral("No text filters\nClick to open the Text Filters panel");
        }
    }
    {
        Chip& c = s.chips[int(Kind::Files)];
        c.label = QStringLiteral("Files");
        c.hidesLines = true;
        c.count = hiddenFilesOfTab(model, hiddenFiles);
        c.active = c.count > 0;
        if (c.active) {
            c.value = QString::number(c.count);
            c.toolTip = QStringLiteral("%1 of this tab hidden%2\nClick to show the file legend; × shows every file")
                            .arg(plural(c.count, "file", "files"), pausedNote);
        } else {
            c.toolTip = QStringLiteral("No file is hidden\nClick a file in the legend above a merged tab to hide it");
        }
    }
    {
        Chip& c = s.chips[int(Kind::Fields)];
        c.label = QStringLiteral("Fields");
        c.hidesText = true;
        const int all = model ? int(model->availableFields().size()) : 0;
        c.active = model && model->fieldDisplayFilterEnabled() && all > 0;
        if (c.active) {
            c.count = int(model->visibleFieldIndexes().size());
            c.value = QStringLiteral("%1/%2").arg(c.count).arg(all);
            c.toolTip = QStringLiteral("Only the selected fields are shown: %1 of %2\n"
                                       "The rest of each line is hidden, no line is\n"
                                       "Click to open the Log Fields panel; × shows whole lines")
                            .arg(c.count).arg(all);
        } else {
            c.toolTip = QStringLiteral("Whole lines are shown\nClick to open the Log Fields panel");
        }
    }
    {
        Chip& c = s.chips[int(Kind::Markers)];
        c.label = QStringLiteral("Markers");
        c.count = model ? int(model->rowMarkers().size()) : 0;
        c.active = c.count > 0;
        if (c.active) {
            c.value = QString::number(c.count);
            c.toolTip = QStringLiteral("Row highlighters: %1 (they colour lines, hide nothing)\n"
                                       "Click to open the Row Highlighters panel; × clears them")
                            .arg(plural(c.count, "marker", "markers"));
        } else {
            c.toolTip = QStringLiteral("No row highlighters\nClick to open the Row Highlighters panel");
        }
    }
    return s;
}
