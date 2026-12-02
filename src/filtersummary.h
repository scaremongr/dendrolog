#ifndef FILTERSUMMARY_H
#define FILTERSUMMARY_H

#include "filterruleset.h"
#include "logentry.h"

#include <QDateTime>
#include <QSet>
#include <QString>
#include <QVector>

class LogModel;

// ============================================================================
// FilterSummary — что сейчас скрывает строки и текст вкладки (U-46).
//
// Чистые данные без виджетов: тулбар Filters окна (FilterChipStrip) и
// надпись «все строки скрыты» поверх лога вкладки (FilterEmptyNotice)
// рисуют одно и то же — сколько строк показано из скольких и какие фильтры
// виноваты. Чип на каждый вид фильтра, порядок постоянный (Kind):
//
//   Levels  — кнопки уровней: показаны только N уровней;   строки скрывает
//   Time    — граница времени: интервал;                    строки скрывает
//   Text    — правила Text Filters: число действующих;      строки скрывает
//   Files   — файлы, скрытые легендой слитой вкладки;       строки скрывает
//   Fields  — «Show in the log: Selected fields»: k/n полей; скрывает ТЕКСТ
//   Markers — Row Highlighters: число маркеров;             ничего не скрывает
//
// Числа — O(1) по модели (rowCount — видимые строки, totalLineCount — все,
// счётчики стора), правила и файлы — O(их числа): строить можно на каждый
// батч. Пока идёт фоновый фильтр (LogModel::isFiltering), rowCount ещё не
// итоговый — summary это говорит (filtering), числа показу не годятся.
//
// Показ полного лога (R-3): модель честно без фильтров, а приостановленные
// держит FullLogController — их передают в of() как paused; чипы тогда
// активны, но summary помечен paused (строк фильтры сейчас не скрывают).
// ============================================================================
struct FilterSummary {
    enum class Kind { Levels, Time, Text, Files, Fields, Markers };
    static constexpr int kKindCount = 6;

    struct Chip {
        Kind kind = Kind::Levels;
        bool active = false;      // фильтр задан (или приостановлен)
        bool hidesLines = false;  // вид скрывает строки (Levels, Time, Text, Files)
        bool hidesText = false;   // скрывает часть текста строк (Fields)
        int count = 0;            // уровней, правил, файлов, полей, маркеров
        QString label;            // «Levels», «Time», …
        QString value;            // «2», «09:10 – 09:20», «3/7»; пусто — неактивен
        QString toolTip;
    };

    // Приостановленные фильтры показа полного лога (FullLogController::Filters).
    struct Paused {
        QSet<LogLevel> levels;
        QDateTime from, to;
        FilterRuleSet rules;
        QSet<QString> hiddenFiles;
    };

    qint64 shown = 0;       // видимые строки (LogModel::rowCount)
    qint64 total = 0;       // все строки вкладки (LogModel::totalLineCount)
    bool filtering = false; // фоновый фильтр в полёте: shown не итоговый
    bool paused = false;    // показ полного лога: фильтры приостановлены
    QVector<Chip> chips;    // все kKindCount видов по порядку Kind

    const Chip& chip(Kind kind) const { return chips[int(kind)]; }
    // Есть активный фильтр, скрывающий строки (не приостановленный).
    bool hidesLines() const;
    // Хоть один чип активен (в том числе Fields, Markers, приостановленные).
    bool anyActive() const;
    // Строк в вкладке есть, а фильтры скрыли все (фильтр закончен).
    bool allHidden() const { return !filtering && !paused && total > 0 && shown == 0 && hidesLines(); }
    qint64 hiddenLines() const { return total > shown ? total - shown : 0; }

    // Подпись строк: «Shown 5,000 of 116,384» / «116,384 lines» /
    // «Filtering…» / «Full log: 116,384 lines, filters paused». compact —
    // короткая форма для узкого места («5,000 / 116K»).
    QString countText(bool compact = false) const;
    QString countToolTip() const;

    // Чипы активной вкладки; model == nullptr — вкладки нет (все неактивны,
    // числа нулевые).
    static FilterSummary of(const LogModel* model, const Paused* paused = nullptr);

    // Интервал времени фильтра коротко: «09:10:00 – 09:20:00» (одни сутки),
    // «2026-07-10 09:10 – 2026-07-11 08:00», «from 09:10:00», «until …».
    static QString timeRangeText(const QDateTime& from, const QDateTime& to);
    // Число строк, как в остальном интерфейсе: «116,384».
    static QString number(qint64 n);
};

#endif // FILTERSUMMARY_H
