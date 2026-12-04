#pragma once

#include <QColor>
#include <QPalette>
#include "logentry.h"

// Forward declaration — keeps this header free of heavy QSettings dependencies.
class QSettings;

// =============================================================================
// AppTheme — единственный источник правды для всех визуальных констант приложения.
//
// Паттерн: Meyers singleton (thread-safe с C++11).
// Все цвета — публичные поля QColor, инициализируемые один раз.
//
// В hot path:  AppTheme::instance() = загрузка указателя (одна инструкция).
//              .fieldName            = чтение поля по смещению.
//              Нулевые накладные расходы по сравнению с глобальными переменными.
//
// Для смены темы: присвойте новые значения полям и перерисуйте (viewport()->update()).
//
// Пример использования:
//   const AppTheme& t = AppTheme::instance();
//   painter.setPen(t.gutterMarker);
//   painter.setBrush(t.badgeBg);
// =============================================================================

class AppTheme {
public:
    static AppTheme& instance() {
        static AppTheme s;
        return s;
    }

    // ---- Уровни лога --------------------------------------------------------
    // Используются для раскраски строк в LogListView и иконок уровней.

    QColor logFatal    {153,   0,   0}; // Тёмно-красный
    QColor logError    {255, 102, 102}; // Светло-красный
    QColor logWarn     {255, 204,   0}; // Жёлтый
    QColor logInfo     {  0, 120, 215}; // Синий (основной акцентный цвет)
    QColor logDebug    {128, 128, 128}; // Серый
    QColor logTrace    {169, 169, 169}; // Светло-серый
    QColor logSeparator{180, 180, 180}; // Разделитель «/» между уровнями W/E/F

    // ---- Пастельные (dim) варианты уровней -----------------------------------
    // Приглушённые фоновые цвета уровней; сейчас используются для фона активных
    // кнопок фильтра уровней в тулбаре (MainWindow::updateLogLevelFilterButtons).

    QColor logDimFatal{230, 180, 180}; // Тёмно-розовый
    QColor logDimError{255, 200, 200}; // Бледно-красный
    QColor logDimWarn {255, 240, 180}; // Бледно-жёлтый
    QColor logDimInfo {200, 255, 200}; // Бледно-зелёный
    QColor logDimDebug{200, 200, 255}; // Бледно-голубой
    QColor logDimTrace{220, 220, 220}; // Светло-серый

    // ---- Бейджи в дереве файлов (насыщенность ниже — для маленьких плашек) --

    QColor treeBadgeFatal{110,   0,   0}; // Тёмно-багровый
    QColor treeBadgeError{175,  45,  45}; // Средний красный
    QColor treeBadgeWarn {175, 125,   0}; // Тёмный янтарь
    QColor treeBadgeSep  {130, 130, 130}; // Разделитель «/» между бейджами

    // ---- Желобок (gutter) ---------------------------------------------------

    QColor gutterMarker  {110, 110, 110, 160}; // Маркер «›» начала записи в LogListView
    QColor gutterNewEntry{ 36, 255, 83      }; // Маркер «›» для строк из последнего auto-reload
    QColor gutterBookmark{ 92, 110, 235     }; // Лента закладки в жёлобе и акцент панели Bookmarks

    // ---- Плашки (badges) в панели лога --------------------------------------

    QColor badgeBg{  0, 120, 215}; // Фон плашки (= logInfo)
    QColor badgeFg{Qt::white};     // Текст плашки

    // ---- Выделение текста ---------------------------------------------------

    QColor selectionFill {  0, 120, 215, 120}; // Заливка выделенного текстового фрагмента
    QColor selectionRowBg{  0, 120, 215,  60}; // Фон целой выделенной строки

    // ---- Синтаксическая подсветка -------------------------------------------

    QColor syntaxString{200, 180, 100};   // Строковые литералы ('...' и "...")
    QColor syntaxNumber{Qt::darkGreen};   // Числа, hex-значения (0x...)
    QColor syntaxUrl   { 30, 150, 220};   // Гиперссылки (http://, ftp:// и т.п.)
    QColor syntaxHex   {  0, 105,  65};   // Шестнадцатеричные литералы (0x...)
    QColor syntaxPath  { 90, 150, 145};   // Пути к файлам (/dir/file, C:\...)
    QColor syntaxGuid  {175, 130, 200};   // UUID / GUID (8-4-4-4-12)
    QColor syntaxTime  {200, 150, 100};   // Временные метки (2024-01-15T10:30:45)

    // ---- Подсветка парных скобок --------------------------------------------

    QColor bracketMatch{255, 200,   0, 190}; // Фон найденной парной скобки (янтарный)

    // ---- Подсветка результата поиска ----------------------------------------

    QColor searchMatch{255, 160,  70, 210};  // Фон вхождений искомого текста в найденной строке

    // ---- Вспомогательные методы ---------------------------------------------

    // Цвет для произвольного уровня лога.
    QColor forLevel(LogLevel level) const {
        switch (level) {
            case LogLevel::Fatal: return logFatal;
            case LogLevel::Error: return logError;
            case LogLevel::Warn:  return logWarn;
            case LogLevel::Info:  return logInfo;
            case LogLevel::Debug: return logDebug;
            case LogLevel::Trace: return logTrace;
            default:              return QColor(Qt::black);
        }
    }

    // Пастельный (dim) цвет для произвольного уровня лога.
    QColor dimForLevel(LogLevel level) const {
        switch (level) {
            case LogLevel::Fatal: return logDimFatal;
            case LogLevel::Error: return logDimError;
            case LogLevel::Warn:  return logDimWarn;
            case LogLevel::Info:  return logDimInfo;
            case LogLevel::Debug: return logDimDebug;
            case LogLevel::Trace: return logDimTrace;
            default:              return QColor(Qt::white);
        }
    }

    // Фон поля быстрого поиска, когда текст не найден: цвет ошибки,
    // разбавленный фоном поля. Зависит от палитры — считать в момент
    // применения и заново на PaletteChange, а не один раз.
    static QColor searchNotFoundBackground(const QPalette& palette);

    // Переключатель переноса строки в LogListView (U-23): «+N» у свёрнутой
    // строки, «−» и рейка у развёрнутой. Приглушённо — текст между цветом
    // текста и фоном палитры, подложка чуть темнее (светлее) фона, рейка —
    // тонкая линия между ними: служебный элемент не спорит с цветами уровней.
    // Из палитры — светлая и тёмная темы получаются сами.
    static QColor wrapToggleFg(const QPalette& palette);
    static QColor wrapToggleBg(const QPalette& palette);
    static QColor wrapRail(const QPalette& palette);
    // Номер строки в колонке номеров (U-23, часть 3) — приглушённый.
    static QColor lineNumberFg(const QPalette& palette);
    // Вхождения выделенного слова в видимых строках (U-49): нейтральная
    // полупрозрачная подложка цвета текста и рамка в 1 px — не спорит ни с
    // найденным поиском (оранжевый), ни с выделением (синий), ни с парной
    // скобкой (янтарный), ни с маркерами (цветные пастели): серый «короб», как
    // в редакторах кода. Полупрозрачна — читается на фоне любого уровня и на
    // выбранной строке. Из палитры — светлая и тёмная темы получаются сами.
    static QColor occurrenceFill(const QPalette& palette);
    static QColor occurrenceBorder(const QPalette& palette);
    // Разрыв во времени между строками (U-25): тонкая черта по границе строк
    // и мелкая подпись «+5 m 12 s» на фоне лога — приглушённо, между
    // текстом и фоном, отдельно от рейки переноса и рамок вхождений.
    static QColor timeGapLine(const QPalette& palette);
    static QColor timeGapText(const QPalette& palette);

    // Цвета файлов слитой вкладки (U-23): по кругу в порядке добавления
    // файлов (ordinal — LogModel::LabeledFile::colorOrdinal). Цвет читается
    // как полоса на фоне лога, точка чипа легенды и часть столбика
    // таймлайна; на тёмной теме палитра светлее. Тема — по яркости Base палитры.
    static QColor fileColor(int ordinal, const QPalette& palette);
    // Метка файла в строке LogListView (U-54) — спокойная: полоса у края
    // остаётся насыщенной (fileColor), а метка — фон строки с примесью цвета
    // файла (около пятой части) и текст цвета файла, сдвинутый к цвету
    // текста палитры ровно до читаемого контраста (kFileLabelContrast, WCAG).
    // rowBackground — фон строки под меткой: Base или, у выбранной строки,
    // selectionRowBg поверх Base. Чистые функции, считаются при отрисовке.
    static constexpr double kFileLabelContrast = 4.5;
    static QColor rowBackground(const QPalette& palette, bool selected);
    static QColor fileLabelBg(const QColor& fileColor, const QColor& rowBg);
    static QColor fileLabelFg(const QColor& fileColor, const QColor& labelBg, const QPalette& palette);
    // Контраст двух непрозрачных цветов по WCAG 2: 1 … 21.
    static double contrastRatio(const QColor& a, const QColor& b);

    // Палитра ANSI (F-3): index 0–255. 0–15 — свои для светлой и тёмной темы
    // (белый в светлой и чёрный в тёмной — читаемые серые), 16–231 — кубик
    // 6×6×6 xterm, 232–255 — серые xterm.
    static QColor ansiColor(int index, const QPalette& palette);
    // Цвет текста ANSI, читаемый на фоне bg: почти неотличимый от фона
    // (контраст ниже 1,6) или невалидный (цвет по умолчанию) заменяется цветом
    // текста палитры, а если и он не читается на bg — чёрным или белым.
    static QColor ansiReadableText(const QColor& fg, const QColor& bg, const QPalette& palette);
    static int fileColorCount();

    // Persistence — called from AppSettings::load() / save().
    // The [Theme] group in the INI file is owned by these methods.
    void load(QSettings& s);
    void save(QSettings& s) const;

private:
    AppTheme() = default;
    AppTheme(const AppTheme&)            = delete;
    AppTheme& operator=(const AppTheme&) = delete;
};
