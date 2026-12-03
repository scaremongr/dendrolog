#pragma once

#include "logentry.h"

#include <QColor>
#include <QIcon>
#include <QString>

class QAction;
class QPalette;
class QToolButton;

// ============================================================================
// LevelButtons — вид кнопок тулбара Log Levels (U-48), без окна.
//
// Кнопка уровня показывает, сколько записей этого уровня во ВСЕЙ активной
// вкладке («Error 127», LogModel::levelCounts — правило Statistics, до
// фильтров); уровня, которого в логе нет, кнопка приглушена: текст цветом
// CardFrame::mutedTextColor, точка уровня бледная. Без вкладки — только
// имя уровня, цвет обычный.
//
// Подпись — action->iconText() (её показывает кнопка тулбара; пункт меню
// Filters берёт text() и числа не получает). Число — ShortCount (точно до
// kExactBelow, дальше «12K», «3.4M»), точное — в подсказке (toolTipNote).
//
// Ширина — ровно по содержимому (U-57): поля стиля, точка, промежуток и
// подпись, без двух пробелов запаса штатного QToolButton::sizeHint; поля
// подобраны так, что от края кнопки до точки и до конца подписи поровну.
// Ширина не прыгает на каждой порции растущего лога: она — по подписи, где
// каждая цифра заменена самой широкой цифрой шрифта, и меняется только со
// сменой длины сокращённого числа (разрядности или единицы), а не с цифрами.
//
// Цвета — только из AppTheme и палитры при вызове: dress() зовут заново на
// смену палитры (MainWindow::changeEvent → updateLogLevelFilterButtons), и
// кнопка выглядит как созданная в новой теме (tests/theme_mode).
// ============================================================================
namespace LevelButtons {

inline constexpr qint64 kExactBelow = 10000;

// Число на кнопке: «127», «9999», «12K».
QString countText(qint64 count);
// Подпись кнопки: имя или «имя число».
QString label(const QString& name, bool hasCount, qint64 count);
// Строка подсказки с точным числом.
QString toolTipNote(const QString& name, qint64 count);
// Точка уровня перед подписью; muted — бледная (уровня в логе нет).
QIcon dotIcon(const QColor& color, bool muted = false);
// Одна кнопка целиком: подпись и точка у действия, стиль (активный — «чип»
// цвета уровня, неактивный — плоский; muted — приглушённый текст) и
// постоянная ширина у кнопки. button может быть nullptr (действие не на
// тулбаре) — тогда только действие.
void dress(QAction* action, QToolButton* button, LogLevel level, const QString& name,
           bool active, bool hasCount, qint64 count, const QPalette& palette);
// Ширина кнопки под подпись text (цифры — самой широкой цифрой), по
// содержимому, без запаса штатного sizeHint.
int stableWidth(const QToolButton* button, const QString& text);

} // namespace LevelButtons
