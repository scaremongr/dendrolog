#ifndef LOGLISTVIEW_H
#define LOGLISTVIEW_H

#include <QListView>
#include <QDateTime>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QStringView>
#include <QTimer>
#include <QVector>
#include <algorithm>
#include <functional>
#include <limits>
#include "syntaxhighlighter.h"
#include "textmatchhighlighter.h"
#include "textquery.h"
#include "tabexpander.h"
#include "linewrapper.h"
#include "navhistory.h"
#include "filelabels.h"
#include "logmodel.h"
#include "timedelta.h"

struct LogFile;
class QMenu;

// Структура для хранения информации о фрагменте текста (одной строке в режиме word wrap)
struct TextFragment {
    int startPos;       // Начальная позиция в оригинальной строке
    int length;         // Длина фрагмента
    QStringView text;   // "Вид" на фрагмент текста (не владеет данными)
    QRect rect;         // Геометрия фрагмента
};

// Типы плашек, которые рисуются справа от строки
enum class BadgeType {
    HiddenToggle, // "+N" или "-" для скрытых символов / разворота строки
    Info,         // Информационная плашка (например, имя файла)
    Warning       // Предупреждение о несовпадении со схемой
};

struct BadgeSpec {
    BadgeType type;
    QString text;
    QColor bg;
    QColor fg;
};

struct BadgeLayout {
    BadgeSpec spec;
    QRect rect;
};

// ============================================================================
// RowState — кэшированное состояние строки (вычисляется один раз при изменении)
// ============================================================================
struct RowState {
    // Идентификация
    int row = -1;
    
    // Данные из модели (для валидации кэша)
    QString text;
    int viewportWidth = 0;
    
    // Вычисленные значения
    bool multiLine = false;     // Текст реально переносится на несколько визуальных строк
    bool showCollapseBadge = false; // Нужно ли рисовать бейдж "-" для сворачивания строки
    int height = 0;             // Высота строки в пикселях
    int hiddenChars = 0;        // Количество скрытых символов (для однострочного)
    int visibleChars = 0;       // Количество видимых символов (для ограничения выделения)
    
    // Плашки. У BadgeLayout::rect только X и ширина зависят от строки; Y —
    // смещение внутри первой визуальной линии (слота высотой singleRowHeight):
    // на экране слот прилипает к верху вьюпорта (LogListView::stickyTop), и
    // экранный Y считается в момент отрисовки и hit-test — от прокрутки
    // кэшированное состояние не зависит.
    QList<BadgeLayout> badges;
    int badgesWidth = 0;        // Ширина, зарезервированная справа под плашки (столбец переключателя — целиком)
    int toggleIndex = -1;       // Индекс плашки-переключателя переноса в badges (-1 — нет)
    
    // Область для текста (относительно начала строки, y=0)
    QRect textRect;
    
    // Фрагменты для многострочного режима
    QList<TextFragment> fragments;
    
    void invalidate() {
        row = -1;
        text.clear();
        viewportWidth = 0;
    }
};

// Вспомогательная структура для информации о строке под курсором
struct RowHitInfo {
    int row = -1;
    int rowHeight = 0;
    QPoint localPos;  // позиция мыши относительно начала строки
    bool valid = false;
};

// ============================================================================
// TextSelection — всё состояние текстового выделения в одном месте.
// Инкапсулирует нормализацию, диапазоны и запросы так, чтобы вызывающий
// код никогда не занимался ручной арифметикой min/max над полями.
// ============================================================================
struct TextSelection {
    int  anchorRow  = -1;  // строка, где началось выделение (якорь — не меняется во время drag)
    int  anchorPos  = -1;  // символьная позиция начала в anchorRow
    int  activeRow  = -1;  // строка под курсором (меняется во время drag)
    int  activePos  = -1;  // символьная позиция курсора в activeRow
    bool isDragging = false;
    // Якорь — вся строка anchorRow (U-62: выделение строк с клавиатуры и
    // Shift+щелчком без прежнего выделения): anchorPos следует за стороной
    // активного края — 0, если он ниже или на той же строке, конец строки,
    // если выше (moveActiveWholeRow).
    bool anchorWholeRow = false;

    bool isValid()    const { return anchorRow >= 0 && activeRow >= 0 && anchorPos >= 0 && activePos >= 0; }
    bool isEmpty()    const { return !isValid() || (anchorRow == activeRow && anchorPos == activePos); }
    bool isMultiRow() const { return isValid() && anchorRow != activeRow; }
    bool containsRow(int row) const { return isValid() && row >= topRow() && row <= bottomRow(); }

    // Нормализованные границы диапазона строк
    int topRow()    const { return std::min(anchorRow, activeRow); }
    int bottomRow() const { return std::max(anchorRow, activeRow); }

    // Позиция начала выделения (в topRow)
    int firstPos() const {
        if (anchorRow == activeRow) return std::min(anchorPos, activePos);
        return (anchorRow < activeRow) ? anchorPos : activePos;
    }
    // Позиция конца выделения (в bottomRow)
    int lastPos() const {
        if (anchorRow == activeRow) return std::max(anchorPos, activePos);
        return (anchorRow > activeRow) ? anchorPos : activePos;
    }

    // Границы подсветки [selStart, selEnd] для указанной строки.
    // Вызывать только если containsRow(row) == true.
    void rangeForRow(int row, int textLen, int& selStart, int& selEnd) const {
        rangeForRowUnclamped(row, textLen, selStart, selEnd);
        // Позиция края могла остаться от прежнего текста строки (поля пришли
        // из фона, строка дописана) — в пределах нынешнего.
        selStart = std::clamp(selStart, 0, std::max(0, textLen));
        selEnd = std::clamp(selEnd, selStart, std::max(selStart, textLen));
    }
    void rangeForRowUnclamped(int row, int textLen, int& selStart, int& selEnd) const {
        if (anchorRow == activeRow) {
            selStart = std::min(anchorPos, activePos);
            selEnd   = std::max(anchorPos, activePos);
        } else if (row == topRow()) {
            selStart = firstPos();
            selEnd   = textLen;
        } else if (row == bottomRow()) {
            selStart = 0;
            selEnd   = lastPos();
        } else {
            selStart = 0;       // промежуточная строка — выделена целиком
            selEnd   = textLen;
        }
    }

    void clear() { *this = TextSelection{}; }

    // Начать новое выделение: якорь = курсор = (row, pos), drag активен
    void start(int row, int pos) {
        anchorRow = activeRow = row;
        anchorPos = activePos = pos;
        isDragging = true;
        anchorWholeRow = false;
    }
    void moveTo(int row, int pos) { activeRow = row; activePos = pos; }
    void finish() { isDragging = false; }
};

class NewLinesIndicator;
class RowCopyJob;
class ScrollbarMarks;
class ScrollbarMarksOverlay;

class LogListView : public QListView {
    Q_OBJECT
public:
    explicit LogListView(QWidget *parent = nullptr);
    ~LogListView() override;
    void setWordWrap(bool enabled);
    bool isWordWrap() const { return m_wordWrapEnabled; }
    void setModel(QAbstractItemModel *model) override;
    void scrollTo(const QModelIndex& index, ScrollHint hint = EnsureVisible) override;
    // Геометрия по собственным prefix-суммам (см. комментарий у doItemsLayout):
    // базовые реализации QListView читают его внутреннюю раскладку, которая
    // здесь намеренно не строится, и возвращают мусор/пустоту.
    QRect visualRect(const QModelIndex& index) const override;
    QModelIndex indexAt(const QPoint& point) const override;

    // ---- Inline-подсветка совпадений (универсальная) ----------------------
    // Источник паттернов внешний (фильтры, поиск, любой модуль) — view лишь
    // рисует фоновые заливки под текстом, не затрагивая раскраску
    // SyntaxHighlighter. Заливки попадают в кэш пиксмапов строк, поэтому
    // стоимость при скролле не растёт.
    void setTextHighlightPatterns(const QVector<HighlightPattern>& patterns);
    const TextMatchHighlighter& textHighlighter() const { return m_textHighlighter; }

    // ---- Подсветка результата поиска (одна строка) -------------------------
    // Раскрывает строку row (если она свёрнута в однострочный режим) и
    // подсвечивает в ней — и только в ней — все совпадения запроса
    // (TextQuery::highlightPattern). Предыдущая поисковая подсветка
    // снимается автоматически.
    void showSearchMatch(int row, const TextQuery& query);

    // ---- Служебные элементы строки (U-23, docs/design/U-23.md) --------------
    // Всё, что привязано к строке и должно быть видно, стоит на её первой
    // визуальной линии и прилипает к верху вьюпорта, пока строка его
    // пересекает: Y слота = stickyTop(верх строки во вьюпорте, высота строки,
    // высота слота). Одна функция для отрисовки и hit-test.
    static int stickyTop(qint64 rowTop, int rowHeight, int itemHeight);
    enum class RowChrome {
        None,
        WrapToggle,   // «+N» у свёрнутой строки, «−» у развёрнутой
        WrapRail,     // рейка развёрнутой строки: столбец «−» на всю её высоту
        FileLabel,    // метка файла строки
        LineNumber,   // номер строки (U-23, часть 3)
        TimeDelta,    // дельта времени (F-8)
    };
    struct RowChromeHit {
        RowChrome kind = RowChrome::None;
        int row = -1;
        QRect rect;       // экранный прямоугольник элемента (у рейки — столбец в пределах вьюпорта)
        QString toolTip;
    };
    // Служебный элемент под точкой вьюпорта (подсказки, щелчок, тесты).
    RowChromeHit rowChromeAt(const QPoint& viewportPos) const;
    // Переключатель переноса строки: что показано и где (тестам и подсказке).
    struct RowWrapInfo {
        bool hasToggle = false;
        bool expanded = false;   // строка развёрнута: «−» и рейка
        QString toggleText;      // «+N» (N сокращённое) или «−»
        QRect toggleRect;        // экранный, с прилипанием
        int toggleReserve = 0;   // ширина столбца переключателя (плашка + отступы)
        int length = 0;          // длина текста строки
        int visibleChars = 0;
        int hiddenChars = 0;
        QRect textRect;          // экранная текстовая область строки
    };
    RowWrapInfo rowWrapInfo(int row) const;
    // Команда «Wrap / Unwrap Current Line» (Пробел в фокусе лога): текущая
    // строка разворачивается или сворачивается; в hugeRowMode переноса нет —
    // строка выбирается и запрашивается полный текст (fullTextRequested).
    // false — у текущей строки нет переключателя (короткая или её нет).
    bool toggleCurrentLineWrap();

    // ---- Метка файла слитой вкладки (U-23, часть 2) --------------------------
    // Колонка между жёлобом и текстом: полоса цвета файла на всю высоту
    // строки и (Name) метка FileLabels на первой линии, прилипающая к верху
    // экрана. Ширина одна на вид — по самой длинной метке; меньше двух
    // файлов или Hidden — колонки нет. Цвет — AppTheme::fileColor.
    void setFileLabelMode(FileLabelMode mode);
    FileLabelMode fileLabelMode() const { return m_fileLabelMode; }
    // Ширина колонки (0 — нет) и левый край текста — тестам.
    int fileColumnWidth() const { return m_fileColumnWidth; }
    // Ширина колонки в символах: её задаёт пользователь — протяжкой границы
    // колонки мышью (двойной щелчок по границе — авто) — и хранит
    // [View] fileColumnChars; 0 — авто (самое длинное имя, не больше
    // FileLabels::kDefaultMaxChars). effective — действующая, с пределом в
    // половину вьюпорта.
    void setFileColumnChars(int chars);
    int fileColumnChars() const { return m_fileColumnChars; }
    int effectiveFileColumnChars() const;
    // Граница колонки, за которую её тянут (пусто — колонки с именем нет).
    QRect fileColumnHandleRect() const;
    // Что написано в колонке у строки: имя целиком, если помещается; у
    // строки в несколько линий — имя целиком на нескольких линиях (сколько
    // у строки есть); иначе короткая метка FileLabels::build по ширине
    // колонки. И экранный прямоугольник метки (с прилипанием).
    QStringList fileLabelLines(int row) const;
    QRect fileLabelRect(int row) const;
    int textLeft() const { return textAreaLeft(); }

    // ---- Номера строк (U-23, часть 3) ------------------------------------------
    // Колонка сразу за жёлобом: физический номер строки в файле
    // (RecordKey::line), на первой линии с прилипанием; по умолчанию
    // выключена ([View] lineNumbers). Номера не выделяются и не копируются.
    void setLineNumbersVisible(bool visible);
    bool lineNumbersVisible() const { return m_lineNumbersVisible; }

    // ---- Дельта времени (F-8, docs/design/F-8.md) ------------------------------
    // Колонка за номерами строк: время от предыдущей показанной строки с
    // меткой, а при заданной «нулевой» (LogModel::timeZero) — от неё
    // (TimeDelta::columnText). Ширина постоянная (TimeDelta::kMaxChars);
    // по умолчанию выключена ([View] timeDelta). Считается только для
    // видимых строк при отрисовке, по метаданным.
    void setTimeDeltaVisible(bool visible);
    bool timeDeltaVisible() const { return m_timeDeltaVisible; }
    int timeDeltaWidth() const { return m_timeDeltaWidth; }
    QString timeDeltaText(int row) const;
    QRect timeDeltaRect(int row) const;   // экранный, с прилипанием; пусто — колонки нет
    // Пункты «нулевой» в контекстном меню строки (только view вкладки).
    void setTimeZeroActionsEnabled(bool enabled) { m_timeZeroActions = enabled; }
    // Разрывы во времени между строками (U-25): черта по границе строк и
    // подпись «+5 m 12 s» у правого края, поверх растров строк (кэш и
    // высоты не трогаются). Только у view вкладки (выдача Search — нет:
    // соседние строки там не соседи по времени); показ — [View] timeGaps,
    // порог — [View] timeGapSeconds (0 — авто, TimeDelta::gapThreshold).
    void setTimeGapsAllowed(bool allowed);
    bool timeGapsShown() const;
    // Разрывы строк экрана больше порога (то, что рисуется); *threshold —
    // порог. Шов теста; отрисовка зовёт его же.
    QVector<TimeDelta::TimeGap> timeGapsOnScreen(qint64* threshold = nullptr) const;
    // Действующий порог разрыва во времени (авто по строкам экрана либо ручной).
    qint64 currentTimeGapThresholdMs() const;
    // Плашка подписи разрыва над строкой row (координаты вьюпорта).
    QRect timeGapLabelRect(int row, qint64 ms) const;

    // ---- Меню служебных колонок (U-44) -----------------------------------------
    // Правый щелчок по жёлобу, колонке номеров, дельты или метки файла
    // открывает меню КОЛОНОК, а не меню текста строки. Пункты — общие
    // настройки [View] (AppSettings — единственная правда: view, легенды и
    // пункты меню View следуют за ней сами), поэтому скрытую колонку
    // возвращает меню любой оставшейся и жёлоба, который есть всегда.
    enum class ColumnZone { Text, Gutter, LineNumbers, TimeDelta, FileLabels };
    ColumnZone columnZoneAt(const QPoint& viewportPos) const;
    // Меню правого щелчка в точке вьюпорта (без показа — тестам; владелец —
    // вызывающий). Меню колонок — objectName «columnsMenu», строки — «rowMenu».
    // keyboard — вызвано клавишей меню: всегда меню строки.
    QMenu* createContextMenu(const QPoint& viewportPos, bool keyboard = false);
    // Текст, по которому строится шаблон строки row (U-24) — как у дока
    // Patterns (MessageTemplates::collect): первая строка её записи, у
    // свободного текста — сама строка. Пусто — строки нет. Одна строка с
    // диска на индексном бэкенде, без сканирования.
    QString patternSourceText(int row) const;
    // Метка времени строки row или её логической записи (U-66); невалидна, если
    // ни у строки, ни у начала записи нет метки.
    QDateTime recordTimestampAt(int row) const;
    // Пункты колонок: File Labels ▸ Name / Color Only / Hidden, Line Numbers,
    // Time Delta — с отметками по AppSettings; выбор пишет AppSettings и ini.
    // Общие у view и легенды файлов (FileLegend).
    static void addColumnActions(QMenu* menu);

    // ---- Цвета ANSI (F-3) ---------------------------------------------------
    // Раскраска по стилю ANSI строки (LogModel::AnsiStyleRole) поверх
    // токенов; общая настройка [View] ansiColors. Коды сняты в любом случае.
    void setAnsiColorsEnabled(bool enabled);
    bool ansiColorsEnabled() const { return m_ansiColors; }

    // ---- Выделенное слово во всех видимых строках (U-49) ----------------------
    // Законченное выделение внутри одной строки (двойной щелчок по слову,
    // выделение мышью) мягко подсвечивает те же вхождения в видимых строках:
    // с учётом регистра, по показанному тексту строки. Только отрисовка
    // видимых строк поверх растров (O(видимых), модель и кэши строк не
    // трогаются); выделение короче kOccurrenceMinChars, длиннее
    // kOccurrenceMaxChars, из одних пробелов или через строки — не
    // подсвечивает. Снятие выделения (в том числе S-28: пришли поля строки
    // края) гасит подсветку. Общая настройка [View] highlightOccurrences —
    // view следуют за AppSettings сами. Цвета — AppTheme::occurrenceFill /
    // occurrenceBorder из палитры.
    static constexpr int kOccurrenceMinChars = 2;
    static constexpr int kOccurrenceMaxChars = 200;
    void setOccurrenceHighlightEnabled(bool enabled);
    bool occurrenceHighlightEnabled() const { return m_occurrenceHighlight; }
    // Текст, вхождения которого подсвечиваются; пусто — подсветки нет.
    QString highlightedOccurrence() const;
    // Вхождения в строке row — (начало, длина) в показанном тексте, слева
    // направо без перекрытий, кроме самого выделенного участка. Отрисовка
    // рисует их же (в видимой части строки); тестам.
    QVector<QPair<int, int>> occurrenceSpans(int row) const;
    int lineNumberWidth() const { return m_lineNumberWidth; }
    QString lineNumberText(int row) const;
    QRect lineNumberRect(int row) const;   // экранный, с прилипанием; пусто — колонки нет
    // Пересчётов раскладки левых колонок (смена ширины номеров или меток) —
    // тестам: поток батчей без смены разрядности их не даёт.
    int leftColumnRelayouts() const { return m_leftColumnRelayouts; }
    // Переход к строке как выбор пользователя (Go to Line / Time, таймлайн,
    // статистика, Search, быстрый поиск, F8 — общий путь всех переходов): строка
    // становится текущей и выделенной — значит, и якорем восстановления
    // позиции (инвариант 10) — и ставится в середину вьюпорта; follow-tail
    // снимается, иначе дозапись увела бы вид обратно к хвосту. Номер вне
    // диапазона игнорируется.
    // Здесь же — единственная точка записи истории переходов (R-7,
    // NavHistory модели): место, откуда ушли (выбранная строка, без неё —
    // первая на экране), и цель. kind — вид перехода для склейки серий;
    // NavKind::History (возврат по истории) не пишется.
    void goToRow(int row, NavKind kind = NavKind::Other);
    // То же, но строка встаёт верхом на offset от верха экрана (как
    // setViewAnchor, место держится при следующих reset), а место, откуда
    // ушли, задано явно: fromRow — видимая строка или -1 (как у goToRow).
    // Возврат из полного лога к исходной строке (R-3, FullLogController):
    // строка контекста, с которой уходят, к этому моменту скрыта фильтром,
    // и «откуда» — ближайшая к ней видимая.
    void goToRowAt(int row, int offset, NavKind kind, int fromRow = -1);
    void clearSearchMatch();

    // Пункты закладок в контекстном меню строки. Включает вкладка
    // (LogViewWidget), которая их исполняет; у view результатов Search их нет.
    void setBookmarkActionsEnabled(bool enabled) { m_bookmarkActions = enabled; }
    // Пункт «Show in Full Log» / «Return to Filtered View» в контекстном меню
    // строки (R-3). Включает вкладка; показ — по fullLogShown, иначе пункт
    // есть, только пока фильтры модели скрывают строки. Исполняет вкладка
    // (fullLogToggleRequested).
    void setFullLogActionEnabled(bool enabled) { m_fullLogAction = enabled; }
    void setFullLogShown(bool shown) { m_fullLogShown = shown; }

    // Переход к тому же времени в другой вкладке (U-26).
    struct SameTimeTabTarget {
        QWidget* tab = nullptr;
        QString title;
    };
    void setSameTimeTargetsProvider(std::function<QVector<SameTimeTabTarget>()> provider)
    {
        m_sameTimeTargetsProvider = std::move(provider);
    }

    // ---- Отметки на полосе прокрутки (R-6, docs/design/R-6.md) -------------
    // Расчёт отметок по модели view; поиск подключает окно (setSearch).
    ScrollbarMarks* scrollbarMarks() const { return m_scrollbarMarks; }
    ScrollbarMarksOverlay* scrollbarMarksOverlay() const { return m_scrollbarMarksOverlay; }
    // Значение скроллбара (дробное, не обрезанное по максимуму), при котором
    // строка row стоит наверху вида. Без O(N): uniform — row · h, с переносом —
    // префикс-сумма, пока высоты не построены — пропорциональная оценка.
    qreal markScrollValue(int row) const;
    // Меняется, когда может смениться markScrollValue при тех же строках
    // (высоты, их уточнение): ключ кэша пикселей отметок.
    qint64 markGeometryStamp() const;

    // ---- Выбор пользователя (инвариант 10) ----------------------------------
    // Строка, выбранная пользователем: текущая И выделенная. Текущую без
    // выделения мог назначить Qt при возврате фокуса — она выбором не
    // считается (-1). От этой строки стартуют поиск и переходы.
    int userSelectedRow() const;
    // Запись, которую пользователь выбрал последней (якорь восстановления
    // позиции): переживает reset и остаётся, когда запись скрыта фильтром.
    // Нет выбора — id == -1.
    int selectedRecordId() const { return m_persistentSelection.logicalEntryId; }
    const LogFile* selectedRecordFile() const { return m_persistentSelection.sourceFile; }

    // ---- Якорь вида (R-4: состояние вкладки вне вкладки) --------------------
    // Текущая строка и место её верха на экране: смещение в пикселях от верха
    // вьюпорта. selected — строку выбрал пользователь (userSelectedRow); без
    // выбора якорь — верхняя строка экрана. Выбранная строка за пределами
    // экрана снимается со смещением «по центру», как её поставил бы goToRow.
    struct ViewAnchor {
        int row = -1;
        int offset = 0;
        bool selected = false;
        bool isValid() const { return row >= 0; }
    };
    ViewAnchor viewAnchor() const;
    // Поставить якорь обратно — тем же механизмом, что восстанавливает
    // позицию после reset (m_persistentSelection): выбранная строка становится
    // выбором пользователя (выделена, якорь инварианта 10), вид — так, чтобы
    // её верх стоял на offset от верха экрана; follow-tail снимается, если
    // строка не последняя. Следующие reset модели (фильтр, конверсия) держат
    // строку на том же месте экрана, а не по центру, — пока пользователь сам
    // не тронет вид. Историю переходов не пишет: это не переход. Номер вне
    // диапазона игнорируется.
    void setViewAnchor(const ViewAnchor& anchor);
    // Ожидающий якорь (reset оставил модель пустой, строка якоря ещё не
    // пришла) — загрузка кончилась: строка так и не показана (скрыта
    // фильтром, ключ сменился) — вид к ближайшей видимой, без выделения;
    // ожидание снимается. Зовёт вкладка в конце загрузки и фильтра.
    void settleAwaitedAnchor();
    // Счётчик действий пользователя с видом: колесо, клавиши навигации,
    // щелчок, ползунок, goToRow (модификаторы и Ctrl+C не считаются). Вкладка сравнивает его, чтобы не ставить отложенную
    // позицию поверх того, что пользователь уже выбрал или прокрутил сам.
    quint64 userActionCount() const { return m_userActions; }

    // ---- Follow-tail --------------------------------------------------------
    // Автопрокрутка к концу при догрузке строк (живые логи, stdin). Уход
    // пользователя от низа (колесо вверх, drag скроллбара, Up/PgUp/Home)
    // выключает режим; программные вставки строк — нет.
    //
    // Помимо этого явного режима работает «прилипание»: если вьюпорт УЖЕ стоит
    // на последней строке, дозагрузка в конец прокручивает его к новому концу
    // (см. isScrolledToBottom и handleRowsInserted). Разница в том, что явный
    // режим возвращает к хвосту, откуда бы ни смотрел пользователь, а
    // прилипание просто не даёт хвосту уехать, пока читают именно его.
    // Вид, поставленный у низа переходом к строке (goToRow), хвост не
    // читает и не прилипает — см. m_holdAfterGoTo.
    void setFollowTail(bool enabled);
    bool followTail() const { return m_followTail; }

    // Вьюпорт стоит у последней строки. Допуск — один шаг прокрутки (строка):
    // высоты строк уточняются лениво и двигают maximum между батчами, из-за
    // чего точное равенство value == maximum терялось бы на ровном месте.
    // Пока контент влезает целиком (maximum == 0), прокрутки не было — это НЕ
    // «пользователь у хвоста», иначе первый же батч начальной загрузки
    // утаскивал бы свежеоткрытый файл в конец.
    bool isScrolledToBottom() const;

    // ---- Новые строки ниже экрана («↓ N new lines») --------------------------
    // Пока вид не у хвоста и follow-tail выключен, строки дозаписи (батчи,
    // помеченные моделью IsNewRole, — те же, что получают зелёный маркер в
    // жёлобе), вставленные НИЖЕ экрана, считаются «непросмотренными»: плашка
    // поверх нижнего края показывает их число. Строки модели — это видимые
    // строки вкладки, так что фильтр учтён сам собой. Счёт — O(1) на батч:
    // диапазон вставки и одна проверка IsNewRole.
    //   • прокрутка вниз «досматривает»: строки, попавшие на экран, из счёта
    //     уходят; дошли до низа — счёт и плашка исчезают;
    //   • follow-tail, reset модели (смена фильтра, перезагрузка файла,
    //     конверсия бэкенда), смена модели — счёт обнуляется;
    //   • счёт живёт во view, т.е. у каждой вкладки свой.
    // Непросмотренные строки считаются одним блоком от первой из них до конца:
    // на слитой вкладке это приближение — дозапись, вставшая по времени выше
    // экрана, не считается, а старые строки, оказавшиеся среди новых, при
    // прокрутке уменьшают счёт вместе с ними (счёт не уходит ниже нуля).
    qint64 newLinesBelow() const { return m_newLinesCount; }
    // Первая ещё не просмотренная новая строка или -1.
    int firstNewLineRow() const { return m_newLinesCount > 0 ? m_firstNewLineRow : -1; }
    // Переход к первой непросмотренной новой строке (щелчок по плашке, команда
    // «Go to New Lines») — через goToRow: выбор пользователя, follow-tail НЕ
    // включается. Повторный вызов листает дальше, пока новое не кончится.
    void goToNewLines();
    // Ждёт ли view отложенный пересчёт геометрии (дебаунс resize, уточнение
    // высот, поля строк, которые ещё считаются в фоне — F-17, шаг 6).
    // Тестам: позицию прокрутки проверять, когда его нет, а не по таймеру.
    bool hasPendingLayout() const;
    // Только своя отложенная геометрия (без фоновых полей модели): тесту,
    // который держит извлекатель заблокированным.
    bool hasPendingGeometry() const;

    // Копирование строк (S-28). Ctrl+C без выделения текста — текущая
    // строка, «Copy Whole Line» — строка под курсором, выделение мышью —
    // его строки. Целые строки копируются текстом показа с полями: у схемы с
    // Background-извлекателем при показе выбранных полей он считается в
    // воркере (RowCopyJob), буфер обмена заполняется по доставке итога;
    // иначе — сразу, по DisplayRole. Фрагмент строки у края выделения —
    // как показан сейчас (без запроса полей).
    void copyRowsToClipboard(int firstRow, int lastRow);
    // Идёт фоновое копирование (до доставки итога).
    bool isCopying() const;
    // Текстовое выделение внутри строк (выделение мышью): есть ли и задать
    // программно (тестам; строки и позиции — в показанном тексте).
    bool hasTextSelection() const { return !m_selection.isEmpty(); }
    void setTextSelection(int anchorRow, int anchorPos, int activeRow, int activePos);
    void clearTextSelection();
    // Выделенные строки для сводки в строке статуса (U-51): выделение текста
    // через несколько строк — одним диапазоном его строк, иначе — диапазоны
    // выделения модели (сейчас одна строка). Без прохода по строкам.
    QVector<TimeDelta::RowRange> selectedRowRanges() const;
    // Выделение изменилось, сигнал selectedRowsChanged ещё не отправлен
    // (откладывается до цикла событий: протяжка мышью — одна сводка на цикл).
    bool hasPendingSelectionSummary() const { return m_selectionNotePending; }

    // Действия контекстного меню над выделенным (однострочным) текстом.
    // Сам view их не исполняет: правила фильтров, маркеры и быстрый поиск
    // живут в окне.
    enum class TextAction {
        Find,           // быстрый поиск этого текста
        FindAll,        // все строки с текстом — списком в панели Search
        FilterInclude,  // оставить только строки с текстом
        FilterExclude,  // скрыть строки с текстом
        Highlight,      // окрасить строки с текстом (Row Highlighters)
        // «Lines Like This ▸» (U-24): text — регекс шаблона записи строки
        // (MessageTemplates::regexFor), тот же, что у дока Patterns.
        PatternShowOnly,  // оставить только строки шаблона
        PatternHide,      // скрыть строки шаблона
        PatternHighlight, // окрасить строки шаблона
        PatternGoToNext   // следующая строка шаблона (быстрый поиск регексом)
    };
    Q_ENUM(TextAction)

    // Пункты контекстного меню строки про закладку (R-2). Исполняет вкладка.
    enum class BookmarkAction {
        Toggle,    // поставить / снять закладку на строке
        EditNote,  // поставить при необходимости и спросить заметку
    };
    Q_ENUM(BookmarkAction)

signals:
    // Полный текст строки (U-23): «+N» и Пробел в hugeRowMode, где перенос
    // недоступен, — строка выбрана, окно показывает док Entry Details.
    void fullTextRequested(int row);
    // Боковые кнопки мыши «назад» / «вперёд» над видом (R-7): вкладка ведёт
    // по истории переходов.
    void historyNavigationRequested(bool forward);

    // Режим follow-tail включён/выключен (в т.ч. автоматически при уходе
    // пользователя от низа) — для синхронизации тогла в тулбаре.
    void followTailChanged(bool enabled);

    // Пользователь выбрал «использовать таймстамп как границу фильтра по времени»
    // из контекстного меню. isStart == true → нижняя граница (From), иначе верхняя (To).
    // Таймстамп — выделенный в тексте либо, без такого выделения, метка строки.
    void timeFilterBoundRequested(const QDateTime& dt, bool isStart);
    // Быстрый интервал времени вокруг строки (U-66): «Time Around This Line ▸».
    void timeRangeFilterRequested(const QDateTime& from, const QDateTime& to);
    // Переход к тому же времени в другой вкладке (U-26).
    void sameTimeInTabRequested(QWidget* targetTab, const QDateTime& time, int sourceRow);

    // Пункт контекстного меню над выделенным текстом (см. TextAction).
    // label — подпись правила шаблона (Pattern*, U-68): шаблон на виду.
    void textActionRequested(LogListView::TextAction action, const QString& text,
                             const QString& label = QString());

    // Пункт контекстного меню про закладку на строке row (см. BookmarkAction).
    // Только если включено setBookmarkActionsEnabled (view вкладки).
    void bookmarkActionRequested(int row, LogListView::BookmarkAction action);

    // Пункт контекстного меню «Show in Full Log» (row — строка под курсором)
    // либо «Return to Filtered View» (row == -1). Только если включено
    // setFullLogActionEnabled.
    void fullLogToggleRequested(int row);

    // Ctrl+колесо: крупнее (steps > 0) или мельче шрифт. Размер шрифта —
    // общая настройка, поэтому меняет его окно, а не сам view.
    void fontZoomRequested(int steps);

    // Сообщение для строки статуса (фоновое копирование строк, S-28).
    void statusMessage(const QString& text);

    // Выделенные строки (selectedRowRanges) могли измениться (U-51):
    // отложенно, не чаще раза за цикл событий.
    void selectedRowsChanged();

protected:
    // Кастомная отрисовка элементов
    void paintEvent(QPaintEvent *event) override;
    // Для поддержки выделения текста мышью
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    int sizeHintForRow(int row) const override;  // фиксированная высота — предотвращает O(N) в базовом QListView
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    void currentChanged(const QModelIndex &current, const QModelIndex &previous) override;
    // Qt при получении фокуса сам назначает текущую строку, если её нет
    // (QAbstractItemView::focusInEvent → moveCursor(MoveNext), NoUpdate —
    // строка при этом НЕ выделяется). Это не выбор пользователя, и якорь
    // выделения такой «текущей» строкой затирать нельзя: см. m_inFocusIn.
    void focusInEvent(QFocusEvent* event) override;
    void updateGeometries() override;
    void changeEvent(QEvent* event) override;
    // Нейтрализация внутренней раскладки QListView (flowPositions): она O(N)
    // по строкам на каждый rowsInserted/reset — сотни мс на десятках миллионов
    // строк при каждом батче загрузки. Вся геометрия строк у view своя
    // (rowAtY/rowYOffset/prefix-суммы), поэтому ВСЕ базовые виртуалки, читающие
    // внутреннюю раскладку, замещены собственными: moveCursor, visualRect,
    // indexAt и setSelection. Последний критичен для клавиатурной навигации:
    // QAbstractItemView::keyPressEvent после setCurrentIndex зовёт
    // setSelection(rect 1×1, ClearAndSelect), и базовая реализация, не найдя
    // строку в пустой раскладке, СТИРАЛА только что сделанное выделение.
    void doItemsLayout() override;
    QModelIndex moveCursor(CursorAction cursorAction,
                           Qt::KeyboardModifiers modifiers) override;
    void setSelection(const QRect& rect,
                      QItemSelectionModel::SelectionFlags command) override;

private:
    // ========== Подсветка парных скобок ======================================
    struct BracketMatch {
        int row = -1;  // строка, где найдена парная скобка (-1 = нет совпадения)
        int pos = -1;  // позиция закрывающей скобки в строке
        bool isValid() const { return row >= 0 && pos >= 0; }
        void clear()         { row = -1; pos = -1; }
    };
    BracketMatch m_bracketMatch;          // текущее совпадение парной скобки
    void updateBracketMatch();            // пересчитать совпадение по текущему выделению

    QSet<int> m_toggledRows; // строки, состояние которых инвертировано относительно m_wordWrapEnabled
    TextSelection m_selection;  // всё состояние текстового выделения
    // Сводка выделения (U-51): сигнал отложен; последний отправленный — с
    // несколькими строками (события модели будят сводку, только пока она есть).
    bool m_selectionNotePending = false;
    bool m_selectionNoteShown = false;
    void noteSelectionChanged();
    // Нажатие на служебный элемент строки (переключатель, рейка): действие —
    // по отпусканию над тем же элементом без протяжки, чтобы щелчок не мешал
    // выделению текста, дотянутому до края.
    struct PendingChromeClick {
        int row = -1;
        RowChrome kind = RowChrome::None;
        QPoint pressPos;
    };
    PendingChromeClick m_pendingChromeClick;
    void activateRowChrome(int row, RowChrome kind);
    void addTimeZeroActions(QMenu* menu, int row);
    // Экранный прямоугольник плашки строки rowTop/rowHeight (с прилипанием).
    QRect badgeScreenRect(const BadgeLayout& badge, qint64 rowTop, int rowHeight) const;
    QString wrapToggleToolTip(const RowState& state) const;

    // Соединения с текущей моделью. connect(model, ..., this, ...) живёт, пока
    // живы ОБА объекта — при замене модели соединения нужно рвать явно, иначе
    // старая модель продолжит дёргать кэши view.
    QList<QMetaObject::Connection> m_modelConnections;
    bool m_wordWrapEnabled = false; // состояние по умолчанию для всех строк
    bool m_inUpdateGeometries = false; // предотвращение рекурсии
    // Внутри QAbstractItemView::focusInEvent: текущую строку назначает Qt,
    // а не пользователь (см. focusInEvent).
    bool m_inFocusIn = false;
    // Текущую строку ставит расширение выделения (U-62): currentChanged не
    // сбрасывает текстовое выделение.
    bool m_extendingSelection = false;
    bool m_bookmarkActions = false; // см. setBookmarkActionsEnabled
    bool m_fullLogAction = false;   // см. setFullLogActionEnabled
    bool m_fullLogShown = false;
    ScrollbarMarks* m_scrollbarMarks = nullptr;               // child, R-6
    ScrollbarMarksOverlay* m_scrollbarMarksOverlay = nullptr; // child скроллбара

    // ========== Левый отступ для маркера начала элемента ==========
    static constexpr int kLeftMarginWidth = 12; // Ширина полоски слева, где рисуется "›"
    // Колонка метки файла (U-23): полоса, зазор до метки, зазор до текста.
    static constexpr int kFileStripeWidth = 3;
    static constexpr int kFileLabelGap = 3;
    static constexpr int kFileStripeGap = 5;
    FileLabelMode m_fileLabelMode = FileLabelMode::Name;
    int m_fileColumnWidth = 0;
    int m_fileColumnChars = 0;                          // 0 — авто
    QHash<const LogFile*, QString> m_fileShortLabels;   // метки по ширине колонки
    bool m_columnDrag = false;
    bool m_columnCursor = false;
    static constexpr int kMinFileColumnChars = 3;
    void rebuildFileLabels();
    QStringList fileLabelLinesFor(const LogModel::LabeledFile& file, int rowHeight) const;
    int fileLabelTextWidth(int chars) const;
    static constexpr int kLineNumberPadX = 4;
    bool m_lineNumbersVisible = false;
    bool m_ansiColors = true;
    bool m_occurrenceHighlight = true;
    // U-25
    bool m_timeGapsAllowed = false;
    bool m_timeGaps = true;
    int m_timeGapSeconds = 0;
    QFont timeGapFont() const;
    void paintTimeGaps(QPainter& painter);
    // Текст подсветки, с которым рисовалась последняя отрисовка: сменился —
    // перерисовать весь вьюпорт (выделение могло обновить только свои строки).
    QString m_paintedOccurrence;
    QVector<QPair<int, int>> occurrencesIn(int row, const QString& text, const QString& word,
                                           int from, int to) const;
    void drawOccurrences(QPainter& painter, const QRect& textRect, const RowState& state,
                         const QString& word, const QRect& clip) const;
    int m_lineNumberWidth = 0;
    int m_leftColumnRelayouts = 0;
    int fileColumnLeft() const { return timeDeltaLeft() + m_timeDeltaWidth; }
    int timeDeltaLeft() const { return kLeftMarginWidth + m_lineNumberWidth; }
    bool m_timeDeltaVisible = false;
    bool m_timeZeroActions = false;
    int m_timeDeltaWidth = 0;
    int computeTimeDeltaWidth() const;
    // Предыдущая строка с меткой, найденная долгим проходом (TimeDelta::
    // previousTimedRow), — до любого изменения модели: прокрутка его не
    // повторяет.
    mutable QHash<int, int> m_deltaPrevMemo;
    int deltaPreviousRow(int row) const;
    void paintTimeDelta(QPainter& painter, int row, int rowTop, int rowHeight, bool selected);
    int lineNumberDigits() const;
    int computeLineNumberWidth() const;
    void onFileLinesChanged();
    QRect lineNumberScreenRect(qint64 rowTop, int rowHeight) const;
    void paintLineNumber(QPainter& painter, int row, int rowTop, int rowHeight, bool selected);
    int computeFileColumnWidth() const;
    void updateFileColumn();
    void applyLeftColumns();
    void scheduleLeftColumns();
    mutable qint64 m_lineNumberHighWater = 0;
    QTimer* m_leftColumnsTimer = nullptr;
    const LogModel::LabeledFile* rowFile(int row) const;
    QRect fileLabelScreenRect(const QStringList& lines, qint64 rowTop, int rowHeight) const;
    void paintFileColumn(QPainter& painter, int row, int rowTop, int rowHeight, bool selected);

    // ========== Константы геометрии и отрисовки ==========
    // Именование устраняет magic numbers и делает связи между функциями явными.
    static constexpr int kLineVerticalPadding = 2; // вертикальный зазор строки сверху+снизу (добавляется к m_lineHeight)
    static constexpr int kTextPaddingX        = 4; // отступ текстового контента от левого (и правого) края text rect
    static constexpr int kTextBadgeGap        = 8; // зазор между правым краем текста и ближайшей плашкой
    static constexpr int kBadgeHPadding       = 10; // суммарный горизонтальный внутренний отступ плашки (5px слева + 5px справа)
    static constexpr int kTimeGapLabelMargin  = 6;  // подпись разрыва во времени (U-25) — от правого края вьюпорта
    static constexpr int kBadgeGap            = 4;  // зазор между соседними плашками (и от края viewport до последней)

    // ========== Geometry helpers — единственная точка правды о геометрии столбцов viewport ==========
    // Все, кто хочет знать «где начинается текст» или «как мышь→символ», идут сюда.
    // Добавить второй желобок = изменить textAreaLeft() и paintGutter(). Ничего больше.
    int textAreaLeft() const;                                          // X начала текстовой области
    int viewportToTextX(int viewportX) const;                          // viewport-X → text-local-X
    QRect textAreaScreenRect(int y, int height, int badgesWidth) const; // экранный rect текстовой области
    void paintGutter(QPainter& painter, int row, QRect gutterRect);    // отрисовка всего содержимого желобка
    int singleRowHeight() const;                                       // m_lineHeight + kLineVerticalPadding

    // ========== Кэш метрик моноширинного шрифта ==========
    qreal m_charWidth = 8.0; // Ширина одного символа (дробная для точного позиционирования)
    int m_lineHeight = 16;   // Высота строки
    int m_collapseBadgeWidth = 0;     // ширина бейджа "-" (+ паддинг и зазор) — не мерить шрифтом на каждую строку
    int m_hiddenToggleBadgeWidth = 0; // резерв под бейдж "+9999" (+ паддинг и зазор)
    void updateFontMetricsCache();  // Обновить кэш при смене шрифта

    // ========== Раскрытие табуляции ==========
    // Ширина табстопа в колонках (моноширинных ячейках). Вся tab-aware геометрия
    // инкапсулирована в TabExpander — единственном источнике правила табстопа.
    static constexpr int kTabWidth = 4;
    TabExpander m_tabExpander{kTabWidth};

    // Перенос по словам. Зависит от m_tabExpander (хранит ссылку) — поэтому
    // объявлен СТРОГО после него, чтобы порядок инициализации членов был верным.
    LineWrapper m_lineWrapper{m_tabExpander};

    // ========== Кэш состояний строк ==========
    // Ограничен по размеру: RowState хранит копию текста строки, безлимитный
    // кэш при скролле накапливал бы копию всего файла. Лимит с запасом
    // покрывает видимые строки + окно точечных обновлений (dataChanged ≤ 500).
    static constexpr int kMaxCachedRowStates = 2048;
    mutable QHash<int, RowState> m_rowStateCache;
    mutable int m_cachedViewportWidth = -1;

    // ========== Кэш высот строк (O(log N) поиск) ==========
    // Пиксельные координаты КОНТЕНТА 64-битные: суммарная высота большого лога
    // (особенно в wrap-режиме) переполняет int (~2.1 млрд px). Высота одной
    // строки остаётся int. Скроллбар Qt 32-битный — при превышении диапазона
    // его значения масштабируются через m_scrollScale (см. updateScrollbar).
    QVector<int> m_rowHeights;       // m_rowHeights[i] = высота строки i
    QVector<qint64> m_rowPrefixY;    // m_rowPrefixY[i] = Y-смещение строки i; размер rowCount+1
    qint64 m_totalHeight = 0;
    bool m_heightsDirty = true;
    bool m_uniformHeights = false;   // все строки однострочные → O(1) вместо prefix-sum
    // row → длина display-текста; -1 = неизвестно. Плотный вектор вместо хэша:
    // на миллионах строк QHash<int,int> занимал бы в разы больше памяти.
    // Переживает resize, сбрасывается при изменении данных модели.
    mutable QVector<int> m_rowTextLengths;
    QTimer* m_heightUpdateTimer = nullptr;    // отложенный пересчёт prefix-sum после ленивого уточнения высот
    // Первая строка, начиная с которой prefix-суммы устарели (INT_MAX = актуальны).
    // Все изменения m_rowHeights[i] без немедленного пересчёта сумм обязаны
    // отметиться здесь — rebuildPrefixSums() пересчитывает только суффикс от
    // этой строки (при уточнении высот видимых строк это O(N−row), а не O(N)).
    int m_prefixDirtyFrom = std::numeric_limits<int>::max();
    void markPrefixDirtyFrom(int row) { m_prefixDirtyFrom = qMin(m_prefixDirtyFrom, row); }
    void rebuildHeightCache();       // пересчитать кэш высот без обращения к модели (только GUI-поток)
    void rebuildPrefixSums();        // достроить prefix-суммы из m_rowHeights (частично, от m_prefixDirtyFrom)
    void cacheTextLength(int row, int length) const; // записать длину в m_rowTextLengths (с ростом вектора)
    int wrapCharsPerLine() const;    // сколько моноширинных колонок помещается в строку wrap-режима
    int estimateWrappedRowHeight(int length, int charsPerLine) const; // оценка высоты по длине; length < 0 → заглушка
    void handleRowsInserted(int first, int last); // инкрементальный append / полная инвалидация для вставки в середину
    qint64 rowYOffset(int row) const;    // O(1) Y-позиция начала строки (координаты контента)
    int rowAtY(qint64 contentY) const;   // O(log N) индекс строки по Y-позиции
    int targetScrollValueForRow(int row, ScrollHint hint) const;      // → значение скроллбара
    int targetScrollValueForRowOffset(int row, int viewportOffset) const; // → значение скроллбара
    bool captureVisibleRowOffset(int row, int& viewportOffset) const;
    // Поля строк пришли из фона (F-17, шаг 6): вид держит якорь.
    void onFieldsArrived(int first, int last);

    // ========== Отображение скроллбар ↔ координаты контента ==========
    // Пока контент помещается в int, масштаб равен 1 и значение скроллбара —
    // это пиксель контента (прежнее поведение бит-в-бит). За пределами int
    // скроллбар работает в сжатой шкале [0, kMaxScrollRange].
    static constexpr int kMaxScrollRange = std::numeric_limits<int>::max() / 2;
    qreal m_scrollScale = 1.0;               // contentY ≈ scrollValue * m_scrollScale
    qint64 scrollContentY() const;           // текущая позиция скролла в координатах контента
    int contentYToScrollValue(qint64 contentY) const; // обратное преобразование (с клампом)
    // Заменяет ОЦЕНКИ высот точными значениями для строк над row (на глубину
    // вьюпорта). Нужно перед якорением скролла на row: rebuildHeightCache даёт
    // приближённые высоты, и накопленная ошибка строк выше якоря сместила бы
    // его при реальной отрисовке. true — какая-то высота изменилась (диапазон
    // скроллбара пора обновить).
    bool refineHeightsAbove(int row);

    // ========== Debounce для resize ==========
    QTimer* m_resizeDebounceTimer = nullptr;
    int m_anchorRow = -1;           // Строка-якорь для сохранения позиции при resize
    int m_anchorOffsetInViewport = 0; // Смещение якорной строки относительно viewport
    // Пока идёт дебаунс resize, якорь следует за каждой сменой позиции
    // (valueChanged, восстановление после reset): последнее слово — за тем,
    // кто прокрутил позже, а не за resizeEvent.
    void captureResizeAnchor();

    // ========== Сохранение выделения и позиции при фильтрации ==========
    struct SelectionId {
        int logicalEntryId = -1;
        // Идентичность записи = пара (logicalEntryId, sourceFile):
        // id уникален только внутри одного файла.
        const LogFile* sourceFile = nullptr;
        // Сама строка (S-24): у продолжения многострочной записи пара (id
        // записи, файл) указала бы на первую строку записи. Пусто — у якоря
        // вьюпорта, которому строка не нужна.
        RecordKey line;
        bool isValid() const { return logicalEntryId >= 0; }
        void clear() { logicalEntryId = -1; sourceFile = nullptr; line = {}; }
    };
    // Долгоживущий якорь: СТРОКА (ключ RecordKey, не номер ряда) и её запись,
    // которые пользователь выбрал последними. Обновляется в currentChanged() и
    // переживает любые reset модели. Благодаря этому выделение и позиция
    // восстанавливаются даже если строка была временно скрыта фильтром, а
    // затем фильтр сняли. После reset строка ищется по ключу (rowForKey);
    // ключ не найден (строка скрыта или перечитана с другим id записи) —
    // по записи, как прежде, а ключ строки остаётся якорем.
    SelectionId m_persistentSelection;
    void rememberUserChoice(int row);
    // Место выбранной строки на экране перед reset (верх строки от верха
    // вьюпорта): после reset строка встаёт туда же, а не по центру (S-24).
    // Снимается в modelAboutToBeReset, если выбранная строка на экране; пока
    // отложенное восстановление предыдущего reset не сработало (reset на
    // батч), берётся его цель — прокрутка в этот момент ещё прежняя.
    struct ResetPlace {
        bool valid = false;
        int offset = 0;
    };
    ResetPlace m_resetSelectedPlace;
    ResetPlace m_pendingResetPlace;   // цель отложенного восстановления
    // То же для вида без выбора: верхняя строка и её смещение, которые
    // отложенное восстановление ещё не поставило.
    struct PendingViewport {
        SelectionId anchor;
        int offset = 0;
    };
    PendingViewport m_pendingViewport;
    quint64 m_pendingEpoch = 0;       // m_positionEpoch, при котором они взведены
    // Транзиентный якорь вьюпорта: первая видимая строка на момент
    // modelAboutToBeReset. Используется, когда выделения нет (или выделенная
    // запись исчезла из данных), чтобы прокрутка не сбрасывалась на начало.
    SelectionId m_resetViewportAnchor;
    int m_resetViewportOffset = 0; // scrollY - rowTop якорной строки

    // Получить кэшированное состояние строки (вычисляет если нужно)
    // Возвращает по значению, чтобы избежать dangling reference при инвалидации кэша
    RowState getRowState(int row) const;

    // Инвалидировать кэш строки (или всех строк если row == -1)
    // preserveTextLengths=true: данные модели не изменились (resize/wrap-toggle) — длины текстов оставить
    void invalidateRowState(int row = -1, bool preserveTextLengths = false);

    // Сдвинуть состояние, привязанное к номерам строк (toggled-строки, текстовое
    // выделение, подсветка поиска и скобок), после вставки count строк начиная
    // с first. Вставка в конец (обычный случай) ничего не сдвигает.
    void shiftRowKeyedState(int first, int count);
    // Симметрично для удаления count строк начиная с first: сдвиг вверх,
    // состояние из удалённого диапазона сбрасывается.
    void removeRowKeyedState(int first, int count);
    
    // Вычислить состояние строки (внутренний метод)
    RowState computeRowState(int row) const;
    
    // Удобный хелпер для получения высоты строки (использует только height, копия RowState не нужна)
    int getRowHeight(int row) const;

    // ========== Кэш растров для отрисовки ==========
    // Кэш ограничен бюджетом в байтах и адаптивным лимитом записей; вытеснение —
    // строки, далёкие от позиции скролла, а не полный сброс (иначе каждый новый
    // рендер выбрасывал бы и видимые строки). Все операции над кэшем — только
    // через removeRowPixmap()/clearRowPixmaps()/getRowPixmap(), чтобы счётчик
    // байт не разошёлся с содержимым.
    mutable QHash<int, QPixmap> m_rowPixmapCache;
    mutable qint64 m_rowPixmapCacheBytes = 0;
    static constexpr qint64 kMaxPixmapCacheBytes = 64ll * 1024 * 1024;
    // Растры крупнее порога не кэшируем (гигантские wrapped-строки): один такой
    // растр съел бы весь бюджет, а за пределами ~32K пикселей вообще не создастся.
    // Такие строки рисуются напрямую с отсечением невидимых фрагментов.
    static constexpr qint64 kMaxSingleRowPixmapBytes = 8ll * 1024 * 1024;
    int maxCachedPixmaps() const;       // адаптивный лимит записей (≥ 3 экранов строк)
    bool isRowPixmapCacheable(const RowState& state) const; // false — строка рисуется напрямую каждый кадр
    void removeRowPixmap(int row) const;   // также сбрасывает кэш разбора строки
    void clearRowPixmaps() const;          // также сбрасывает кэш разбора
    void evictDistantPixmaps() const;   // вытеснить строки, далёкие от вьюпорта

    // ========== Кэш разбора строк для прямой отрисовки ==========
    // Строки, не влезающие в пиксмап-кэш (isRowPixmapCacheable() == false),
    // рисуются напрямую на каждый кадр — токенизация и заливки совпадений для
    // них кэшируются, иначе каждый кадр стоил бы O(длина строки).
    // Жизненный цикл строго совпадает с пиксмап-кэшем: инвалидация только
    // через removeRowPixmap()/clearRowPixmaps().
    struct RowParseCache {
        QList<HighlightToken> tokens;      // синтаксическая подсветка
        QVector<HighlightSpan> matchSpans; // заливки m_textHighlighter
    };
    mutable QHash<int, RowParseCache> m_rowParseCache;
    static constexpr int kMaxParseCacheRows = 16; // гигантских строк на экране единицы

    // Универсальная функция для определения позиции текста по координатам мыши
    int getTextPositionFromMouse(const QPoint& mousePos, const RowState& state) const;

    // Хелпер для корректного определения строки под Y-координатой контента
    bool getRowAtContentY(qint64 contentY, int& row, qint64& rowTop) const;

private:
    // Helper-функции для эффективной работы с QStringView
    int getCharIndexAt(const QStringView& text, int x) const;
    int calculateWidth(const QStringView& text) const;
    int textWidthUntil(const QStringView& text, int count) const;
    // overrideColor (если валиден) заменяет цвета токенов на один пен —
    // используется для перерисовки текста поверх заливки совпадения.
    void drawTextWithHighlights(QPainter& painter, int x, int y, const QStringView& text, int fragmentStartPos, const QList<HighlightToken>& tokens, const QColor& overrideColor = QColor()) const;

    // Вспомогательные методы для вычисления состояния строки
    QList<TextFragment> splitTextIntoLines(const QString& text, const QRect& rect) const;
    int computeRowHeight(const QString& text, bool multiLine, int availableWidth = 0) const;
    QList<BadgeSpec> collectBadgeSpecs(int row, const QString& text, int availableWidth, bool multiLine, bool showCollapseBadge, int& hiddenCount) const;
    QList<BadgeLayout> layoutBadges(const QList<BadgeSpec>& specs) const;
    
    // ========== Inline-подсветка совпадений ==========
    TextMatchHighlighter m_textHighlighter;

    // ========== Подсветка результата поиска ==========
    // Действует ровно на одну строку (m_searchMatchRow); сбрасывается при
    // reset модели, т.к. индексы строк меняются.
    TextMatchHighlighter m_searchHighlighter;
    int m_searchMatchRow = -1;

    // Отрисовка
    void drawLogLine(QPainter& painter, const QRect& rect, const QString& text, const RowState& state);
    // Заливки совпадений + перерисовка попавшего в них текста контрастным
    // к заливке цветом. Идёт ПОСЛЕ текста, поэтому подсветка читается при
    // любой теме и любом выбранном пользователем цвете.
    void drawMatchTextOverlay(QPainter& painter, const QRect& rect, const QString& text,
                              const RowState& state, const QVector<HighlightSpan>& spans,
                              const QList<HighlightToken>& tokens) const;
    void drawSelectionHighlight(QPainter& painter, const QRect& rect, const QString& text, int selStart, int selEnd, const RowState& state,
                                const QColor& fill = QColor(), const QColor& border = QColor()) const;
    void drawBracketHighlight(QPainter& painter, const QRect& textRect, const RowState& state) const;
    qint64 estimateTotalHeightForDirtyCache(int rows) const;
    void updateScrollbar();
    void invalidateSelectionRange(int topRow, int bottomRow);  // точечная инвалидация диапазона строк
    
    // Кэширование растров строк
    QPixmap getRowPixmap(int row, const RowState& state);
    
    
    // ---- Follow-tail ---------------------------------------------------------
    bool m_followTail = false;

    // ---- Новые строки ниже экрана (см. newLinesBelow) -----------------------
    qint64 m_newLinesCount = 0;
    int m_firstNewLineRow = -1;
    NewLinesIndicator* m_newLinesIndicator = nullptr;
    int lastVisibleRow() const;          // последняя строка, видимая хотя бы частично
    void countNewRows(int first, int last, bool viewFollowed);
    void markNewLinesSeen();             // строки на экране просмотрены; у низа — сброс
    void clearNewLines();
    void setNewLines(qint64 count, int firstRow);
    void placeNewLinesIndicator();
    // Вид поставлен переходом к строке (goToRow), не последней: если он при
    // этом оказался у самого низа, «прилипание» к хвосту на дозаписи не
    // действует. Снимают: колесо, ползунок, Down/PgDn/End, включение Follow
    // Tail, переход к последней строке.
    bool m_holdAfterGoTo = false;
    // Действия пользователя (userActionCount) и удержание места строки,
    // поставленной setViewAnchor, при следующих reset — до первого действия.
    quint64 m_userActions = 0;
    bool m_holdRestoredOffset = false;
    int m_restoredOffset = 0;
    // Reset оставил модель пустой (конверсия вкладки в индексный бэкенд,
    // полная перезагрузка), а якорь был — выбранная запись или верх экрана:
    // он ставится, когда его строка придёт вставкой, если пользователь до
    // того вид не трогал. Ключ строки (RecordKey) снят перед reset; на
    // вставку, пока ждём, — один rowForKey, O(log N) на обоих бэкендах.
    struct AwaitedAnchor {
        RecordKey key;
        bool selected = false;
        bool centered = false;   // выбор без удерживаемого места — по центру
        int offset = 0;          // верх строки от верха экрана
        quint64 userActions = 0;
        bool armed = false;      // reset оставил модель пустой — ждём строку
        bool isValid() const { return key.isValid(); }
    };
    AwaitedAnchor m_awaitedAnchor;
    // true — строка пришла и поставлена (или ждать больше нечего).
    bool placeAwaitedAnchor();
    // Растёт при каждой постановке позиции после reset-а: действии
    // пользователя, setViewAnchor, ожидающем якоре. Отложенное восстановление
    // reset-а (singleShot) сравнивает его и уступает более позднему.
    quint64 m_positionEpoch = 0;
    // Номер reset модели: отложенное восстановление reset-а, за которым
    // пришёл следующий, не срабатывает (его номера строк устарели).
    quint64 m_resetGeneration = 0;
    // Цель отложенного восстановления reset-а, пока оно не сработало:
    // вставки и удаления строк сдвигают её номера (S-30).
    struct ResetRestore {
        bool active = false;
        int centerRow = -1;
        int viewportRow = -1;
    };
    ResetRestore m_resetRestore;
    // Вставка строк выше экрана (слитая вкладка: строки перечитанного
    // соседнего файла, S-30) не сдвигает вид: выбранная строка на экране —
    // иначе верхняя строка — остаётся на своём месте. Снимается в
    // rowsAboutToBeInserted, ставится после вставки.
    struct InsertAnchor {
        int row = -1;
        int offset = 0;   // верх строки от верха экрана
    };
    InsertAnchor m_insertAnchor;
    void captureInsertAnchor();
    void keepInsertAnchor(int first, int count);
    // Поля пришли из фона при неготовых высотах (F-17, шаг 6): куда вернуть
    // вид после отложенного пересчёта (m_heightUpdateTimer).
    struct FieldsAnchor {
        bool active = false;
        bool keepBottom = false;
        RecordKey key;
        int offset = 0;
        quint64 epoch = 0;
    };
    FieldsAnchor m_fieldsAnchor;
    void noteUserAction();
    // Строка становится выбором пользователя: текущая, выделенная и якорь
    // восстановления (goToRow, setViewAnchor).
    void selectAsUserChoice(int row);
    // Запись перехода в историю (NavHistory модели): fromRow < 0 — выбор
    // пользователя, без него — первая строка экрана.
    void recordNavJump(int fromRow, int row, NavKind kind);
    // Недобранная до целого шага дельта Ctrl+колеса (у тачпадов тики мелкие).
    int m_zoomWheelAccum = 0;
    void scrollToBottomFollow();

    // «Огромный режим»: выше порога строк плотные пер-строчные кэши
    // (m_rowHeights/m_rowPrefixY/m_rowTextLengths — гигабайты на сотнях
    // миллионов строк) не ведутся: высоты принудительно uniform (wrap и
    // точечные развороты отключены), длины запрашиваются у модели напрямую.
    // Индексная вкладка — huge С ПЕРВОЙ СТРОКИ: иначе, пока загрузка не
    // пересекла порог, view на каждый батч строит плотные кэши (O(батч) на
    // GUI-потоке — сотни мс при быстрой индексации), а на пороге выбрасывает
    // их целиком. Флаг кэшируется в setModel/modelReset — смена бэкенда
    // всегда сопровождается reset модели.
    static constexpr int kHugeRowCountThreshold = 2000000;
    bool m_indexedBackendModel = false;
    bool hugeRowMode() const {
        return model() && (m_indexedBackendModel
                           || model()->rowCount() > kHugeRowCountThreshold);
    }

    // Определяет, развернута ли строка относительно глобального WordWrap
    // (effective wrap XOR toggled); в огромном режиме всегда однострочно.
    bool isRowMultiLine(int row) const {
        if (hugeRowMode())
            return false;
        return m_wordWrapEnabled != m_toggledRows.contains(row);
    }
    void toggleRowMultiLine(int row);

    // True if the row currently shows a HiddenToggle badge, i.e. it can be
    // expanded/collapsed (longer than the visible width, or already multi-line).
    bool rowHasWrapToggle(int row) const;

    // Copies the current text selection to the clipboard (multi-row aware).
    // No-op when the selection is empty.
    void copySelectionToClipboard();
    void startRowCopy(int firstRow, int lastRow, const QHash<int, QString>& fixed);
    RowCopyJob* m_copyJob = nullptr;

    // Returns the currently selected text (rows joined with '\n'), or empty.
    QString selectedText() const;

    // Расширяет (двигает активный конец) текстового выделения с клавиатуры.
    // direction: +1 вправо, −1 влево. byToken: true — на токен/блок, false — на символ.
    void extendSelectionByKeyboard(int direction, bool byToken);
    // U-62: Shift+щелчок и Shift+↑/↓/PgUp/PgDn/Home/End. Якорь — начало
    // прежнего выделения (нет выделения — вся текущая строка), активный край
    // — (row, pos); pos < 0 — край строки: конец, если row не выше якоря,
    // иначе начало. Текущая строка — row (выбор пользователя), вид следует
    // за ней, follow-tail снимается, история переходов не пишется. Ни
    // прохода по строкам выделения: два края.
    void extendSelectionTo(int row, int pos, bool dragging);
    // Активный край → (row, pos) с поправкой якоря-строки.
    void moveSelectionActive(int row, int pos);
    // Длина показанного текста строки.
    int rowTextLength(int row) const;
    // Строка после движения курсора от fromRow (как moveCursor).
    int rowAfterMove(int fromRow, CursorAction action) const;

    std::function<QVector<SameTimeTabTarget>()> m_sameTimeTargetsProvider;
};

#endif // LOGLISTVIEW_H
