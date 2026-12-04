#ifndef MESSAGETEMPLATES_H
#define MESSAGETEMPLATES_H

#include "logentry.h"
#include "logfile.h"
#include "timehistogram.h"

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

} // namespace MessageTemplates

#endif // MESSAGETEMPLATES_H
