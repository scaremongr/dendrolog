#ifndef MESSAGETEMPLATES_H
#define MESSAGETEMPLATES_H

#include "fieldsource.h"
#include "filterruleset.h"
#include "logentry.h"
#include "logfile.h"
#include "timehistogram.h"

#include <QSet>
#include <QString>
#include <QStringView>
#include <QVector>

#include <atomic>

class LogScanSnapshot;

// ============================================================================
// MessageTemplates — шаблоны сообщений лога (F-15): строки, которые
// различаются только переменными частями, сворачиваются в один шаблон —
// «Connection to 10.0.0.7 lost» и «Connection to 10.0.0.9 lost» это одно
// «Connection to #.#.#.# lost». Лог из миллиона строк оказывается сотней
// шаблонов: видно, из чего он состоит, что шумит и что встретилось один раз.
//
//   • normalize — ОДНА нормализация на приложение (док Patterns, топ
//     сообщений Statistics): токен из букв, цифр и «_», в котором есть цифра,
//     заменяется на «#»; остальное — как есть. Шаблон строится по первым
//     kInputCap знакам строки.
//   • regexFor — регулярное выражение (диалект UserRegex: \w и \d по
//     Юникоду), которое находит ровно строки того же шаблона, что у данной;
//     им работают «только этот шаблон», «скрыть шаблон» и переход к
//     следующей строке шаблона. Строится по самой строке, а не по тексту
//     шаблона: в шаблоне буквальный «#» строки неотличим от заменённого.
//   • collect — шаблоны записей снапшота (первая строка записи; у
//     свободного текста — каждая строка) с числом записей, уровнем и
//     временем первой, временем последней и распределением по времени:
//     «круглые» корзины по диапазону меток (TimeBins::chooseGrid, не больше
//     kBins; границы кратны длительности корзины в местном времени — как у
//     таймлайна, U-52; F-19), сетка одна на все шаблоны — Result::grid.
//     Один проход, без виджетов — зовётся
//     из воркера; индексный бэкенд читает текст сам (forEachLine).
//
// Потоки: функции чистые; collect проверяет флаг отмены раз в 4096 строк.
// ============================================================================
namespace MessageTemplates {

constexpr int kInputCap = 400;       ///< шаблон строится по префиксу строки
constexpr int kExampleCap = 240;     ///< сохраняемый пример строки
constexpr int kMaxPatterns = 100000; ///< предел словаря шаблонов
constexpr int kBins = 24;            ///< корзин времени у шаблона — не больше

/// Строка → шаблон.
QString normalize(QStringView line);
/// Начало «словесной» части шаблона для показа: первое слово (две буквы
/// подряд) вместе с открывающими знаками вплотную перед ним («[main] DEBUG»,
/// «(worker)», «"GET», U-63); отрезается нормализованная метка «#-#-# #:#:#,# »
/// (в том числе в скобках). Впереди нет «#» — шаблон показывается с начала.
/// Только отображение: док Patterns, топ сообщений Statistics, «Lines Like This».
int displayStart(const QString& pattern);
constexpr int kLabelCap = 200;       ///< подпись правила шаблона — не длиннее
/// Подпись правила фильтра шаблона (U-68, FilterRule::label): шаблон на виду
/// (с displayStart), не длиннее kLabelCap знаков («…» в конце).
QString ruleLabel(const QString& pattern);
/// Регекс, находящий ровно строки с шаблоном normalize(line).
QString regexFor(QStringView line);

struct Pattern {
    QString text;                    ///< шаблон
    QString example;                 ///< самая ранняя строка (не длиннее kInputCap: по ней regexFor)
    qint64 count = 0;                ///< записей
    LogLevel level = LogLevel::Unknown;   ///< уровень самой ранней
    qint64 firstMs = kNoTimestampMs;
    qint64 lastMs = kNoTimestampMs;
    qint64 firstRow = 0;             ///< ряд снапшота самой ранней записи
    int firstEntryId = 0;
    LogFilePtr firstFile;
    QVector<quint32> bins;           ///< записей по корзинам Result::grid (пусто — меток нет)
};

struct Result {
    QVector<Pattern> patterns;       ///< по убыванию числа записей, равные — по первой встрече
    qint64 records = 0;              ///< записей всего
    qint64 tMinMs = kNoTimestampMs;
    qint64 tMaxMs = kNoTimestampMs;
    /// Сетка корзин Pattern::bins (hasGrid — у меток есть разброс): начало
    /// не позже tMinMs, конец позже tMaxMs.
    TimeBins::Grid grid;
    bool hasGrid = false;
    bool capped = false;             ///< словарь упёрся в kMaxPatterns: счёт приблизителен
    bool cancelled = false;
};

/// Шаблоны записей снапшота. cancel может быть nullptr.
Result collect(const LogScanSnapshot& snapshot, const std::atomic_bool* cancel = nullptr);

// ---- Что изменилось между двумя интервалами (F-24) ----------------------------
//
// compare — шаблоны записей двух интервалов времени: «было» и «стало». Один
// проход по снапшоту; запись — её первая строка (свободный текст — каждая
// строка, как у collect), считается один раз по своей метке; записи без
// метки не участвуют. Интервалы полуоткрытые [from, to): запись ровно на
// границе «было | стало» — в «стало».
//
// Снапшот — ВСЕ строки вкладки (фильтр времени скрыл бы «было»); прочие
// фильтры вкладки передаются RecordFilter и решаются по первой строке
// записи: уровни, скрытые файлы, правила Text Filters (правила по полю и «на
// запись целиком» и так решаются по ней; построчное правило — тоже по ней,
// у многострочной записи это расходится с видом, где продолжение может
// пройти без первой строки).
//
// Вид изменения: New — «было» 0, Gone — «стало» 0; Up / Down — в
// kChangeRatio раз и больше И на kMinChangeRecords записей и больше; иначе
// Same. Порядок строк: New (по убыванию «стало»), Up (по убыванию
// отношения), Down (по убыванию обратного отношения), Gone (по убыванию
// «было»), Same (по убыванию «стало»); равные — по тексту шаблона.

constexpr double kChangeRatio = 2.0;      ///< «в разы» — не меньше чем вдвое
constexpr qint64 kMinChangeRecords = 5;   ///< …и не меньше чем на 5 записей

enum class Change { New, Up, Down, Gone, Same };

/// Вид изменения по числам записей «было» → «стало» (оба 0 — Same).
Change classify(qint64 before, qint64 after);

/// Интервал [fromMs, toMs). shownToMs — конец, каким его видит пользователь
/// (подпись и длина для «было»); нет — toMs.
struct Interval {
    qint64 fromMs = 0;
    qint64 toMs = 0;
    qint64 shownToMs = kNoTimestampMs;
    bool contains(qint64 ms) const { return ms >= fromMs && ms < toMs; }
    qint64 lengthMs() const { return toMs - fromMs; }
    qint64 shownEndMs() const { return hasTimestampMs(shownToMs) ? shownToMs : toMs; }
};

/// «Стало» по фильтру времени [fromMs, toInclusiveMs] (обе границы
/// включительно, как у фильтра): внутри — [fromMs, toInclusiveMs + 1 мс).
/// Показанный конец — сам toInclusiveMs; у конца «…:59.999» (фильтр корзины
/// таймлайна, To = начало следующей − 1 мс) — начало следующей, как у плашки
/// корзины. От показанного конца считается длина «было»: круглый фильтр
/// 09:10–09:20 даёт «было» 09:00–09:10, корзина 09:10–09:20 — ровно
/// предыдущую корзину.
Interval intervalOfTimeFilter(qint64 fromMs, qint64 toInclusiveMs);

/// Интервал прямо перед after той же показанной длины
/// (shownEndMs − fromMs): [after.fromMs − длина, after.fromMs).
Interval previousInterval(const Interval& after);

/// Прочие фильтры вкладки (кроме времени) — копией, для воркера.
struct RecordFilter {
    QSet<LogLevel> levels;            ///< пусто — все уровни
    QSet<QString> hiddenFiles;        ///< LogFile::filePath скрытых файлов
    FilterRuleSet rules;              ///< привязанные (bindFields)
    FieldScanner scanner;             ///< поля для правил по полю
};

struct ChangeRow {
    QString text;                     ///< шаблон
    QString example;                  ///< самая ранняя запись «стало», у Gone — «было» (по ней regexFor)
    LogLevel level = LogLevel::Unknown;   ///< уровень примера
    qint64 before = 0;
    qint64 after = 0;
    Change change = Change::Same;
    qint64 lastBeforeMs = kNoTimestampMs; ///< самая поздняя запись «было»
};

struct Comparison {
    Interval before;
    Interval after;
    QVector<ChangeRow> rows;          ///< все шаблоны обоих интервалов, порядок — выше
    qint64 beforeRecords = 0;
    qint64 afterRecords = 0;
    bool hasTimestamps = false;       ///< у прошедших фильтры записей есть метки
    bool capped = false;              ///< словарь упёрся в kMaxPatterns
    bool cancelled = false;
    int count(Change change) const;
};

/// Сравнение шаблонов двух интервалов. filter и cancel могут быть nullptr.
Comparison compare(const LogScanSnapshot& snapshot, const Interval& before, const Interval& after,
                   const RecordFilter* filter = nullptr, const std::atomic_bool* cancel = nullptr);

} // namespace MessageTemplates

#endif // MESSAGETEMPLATES_H
