#include "levelbuttons.h"

#include "apptheme.h"
#include "cardframe.h"
#include "shortcount.h"

#include <QAction>
#include <QFontMetrics>
#include <QLocale>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QToolButton>

namespace LevelButtons {

namespace {
// Рамка и поля стиля кнопки (px); ширину кнопки stableWidth считает по ним же.
constexpr int kBorder = 1;
constexpr int kPadLeft = 0;
constexpr int kPadRight = 3;
}

QSet<LogLevel> applyGesture(const QSet<LogLevel>& shown, LogLevel level, Gesture gesture)
{
    switch (gesture) {
    case Gesture::Toggle: {
        QSet<LogLevel> out = shown;
        if (!out.remove(level))
            out.insert(level);
        return out;
    }
    case Gesture::Only:
        if (shown.size() == 1 && shown.contains(level))
            return {};
        return {level};
    case Gesture::AndAbove: {
        QSet<LogLevel> out;
        for (int l = int(level); l <= int(LogLevel::Fatal); ++l)
            out.insert(LogLevel(l));
        return out;
    }
    }
    return shown;
}

Gesture gestureFor(Qt::KeyboardModifiers modifiers)
{
    if (modifiers & Qt::ControlModifier)
        return Gesture::Only;
    if (modifiers & Qt::ShiftModifier)
        return Gesture::AndAbove;
    return Gesture::Toggle;
}

QString gestureHint()
{
    return QObject::tr("Ctrl+click: only this level (again: all) · Shift+click: this level and more severe");
}

QString countText(qint64 count)
{
    return ShortCount::format(count, kExactBelow, /*groupDigits=*/false);
}

QString label(const QString& name, bool hasCount, qint64 count)
{
    return hasCount ? name + QLatin1Char(' ') + countText(count) : name;
}

QString toolTipNote(const QString& name, qint64 count)
{
    QLocale c = QLocale::c();
    c.setNumberOptions(QLocale::DefaultNumberOptions);
    if (count <= 0)
        return QObject::tr("No %1 records in this tab").arg(name);
    return QObject::tr("%1 %2 record(s) in this tab, filters aside")
        .arg(c.toString(count), name);
}

QIcon dotIcon(const QColor& color, bool muted)
{
    QPixmap pm(20, 20);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    if (muted)
        p.setOpacity(0.35);
    p.setPen(QPen(color.darker(135), 1.5));
    p.setBrush(color);
    p.drawEllipse(QRectF(2.5, 2.5, 15.0, 15.0));
    return QIcon(pm);
}

int stableWidth(const QToolButton* button, const QString& text)
{
    if (!button)
        return 0;
    const QFontMetrics fm = button->fontMetrics();
    QChar widest = QLatin1Char('0');
    int widestAdvance = 0;
    for (char d = '0'; d <= '9'; ++d) {
        const int w = fm.horizontalAdvance(QLatin1Char(d));
        if (w > widestAdvance) {
            widestAdvance = w;
            widest = QLatin1Char(d);
        }
    }
    QString probe = text;
    for (QChar& ch : probe)
        if (ch.isDigit())
            ch = widest;
    // Ширина — ровно по содержимому (U-57): рамка и поля стиля (dress ставит
    // их сам), место точки с промежутком 4 px (так рисует подпись
    // QCommonStyle: иконка посередине «иконка + 4», подпись прижата к нему
    // влево) и подпись. Штатный sizeHint шире: к подписи он добавляет два
    // пробела, а стиль-лист — ещё 3 px, и весь запас ложился справа от
    // подписи. Запаса под цифры нет — подпись из самых широких цифр.
    const int icon = button->toolButtonStyle() == Qt::ToolButtonTextOnly
                         ? 0 : button->iconSize().width() + 4;
    return kBorder + kPadLeft + icon + fm.horizontalAdvance(probe) + kPadRight + kBorder;
}

void dress(QAction* action, QToolButton* button, LogLevel level, const QString& name,
           bool active, bool hasCount, qint64 count, const QPalette& palette)
{
    const bool muted = hasCount && count <= 0;
    const AppTheme& theme = AppTheme::instance();
    const QColor levelColor = theme.forLevel(level);
    const QString text = label(name, hasCount, count);
    if (action) {
        if (action->iconText() != text)
            action->setIconText(text);
        action->setIcon(dotIcon(levelColor, muted));
    }
    if (!button)
        return;

    // Неактивная — плоская, с рамкой при наведении; активная — «чип»:
    // фон с оттенком уровня (светлая тема — пастельный dim-цвет уровня,
    // тёмная — цвет уровня, смешанный с фоном) и рамка цвета уровня.
    // Тёмная палитра — по фону (Base), а не по тексту.
    const QColor base = palette.color(QPalette::Base);
    const bool isDarkTheme = base.lightness() < 128;
    const QColor textColor = muted ? CardFrame::mutedTextColor(palette)
                                   : palette.color(QPalette::Text);
    // Поля несимметричны в стиле, а на вид симметричны (U-57): слева от
    // точки отрисовка оставляет 2 px (и прозрачный край самой точки), справа
    // от подписи — поле kPadRight.
    const QString padding = QStringLiteral("padding: 0px %1px 0px %2px; border-radius: 3px;")
                                .arg(kPadRight).arg(kPadLeft);
    QString styleSheet;
    if (active) {
        const QColor bg = isDarkTheme ? CardFrame::mixedColor(levelColor, base, 0.6)
                                      : theme.dimForLevel(level);
        styleSheet = QStringLiteral(
            "QToolButton { background-color: %1; color: %2; border: 1px solid %3; %4 }")
                .arg(bg.name(), textColor.name(),
                     levelColor.darker(isDarkTheme ? 100 : 125).name(), padding);
    } else {
        // Цвет текста — только у приглушённой: обычная берёт цвет кнопки.
        const QString color = muted ? QStringLiteral("color: %1; ").arg(textColor.name()) : QString();
        styleSheet = QStringLiteral(
            "QToolButton { background-color: transparent; %1border: 1px solid transparent; %2 }"
            "QToolButton:hover { border-color: %3; }")
                .arg(color, padding, CardFrame::mutedBorderColor(palette).name());
    }
    if (button->styleSheet() != styleSheet)
        button->setStyleSheet(styleSheet);
    // Ширина — ровно по содержимому (U-57), а не штатный sizeHint с запасом.
    button->setFixedWidth(stableWidth(button, button->text()));
}

} // namespace LevelButtons
