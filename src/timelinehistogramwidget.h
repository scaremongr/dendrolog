#ifndef TIMELINEHISTOGRAMWIDGET_H
#define TIMELINEHISTOGRAMWIDGET_H

#include <QDateTime>
#include <QElapsedTimer>
#include <QPixmap>
#include <QPoint>
#include <QVector>
#include <QWidget>

#include "logfile.h"
#include "timehistogram.h"

#include <atomic>
#include <memory>

class LogModel;
class LogScanSnapshot;
class QMenu;
class QTimer;
enum class LogLevel;

// ============================================================
// TimelineHistogramWidget — содержимое дока «Timeline».
//
// Плотная гистограмма распределения записей по времени в две дорожки:
//   • верхняя — общая плотность логических записей (нейтральный серый);
//     у слитой вкладки (U-45) столбик сложен из частей по файлам цветами
//     легенды (AppTheme::fileColor, порядок легенды снизу вверх), файлы
//     сверх maxFileParts() (число цветов файлов) — одной серой частью «прочие»; файл, скрытый
//     фильтром по файлу, не рисуется (его строк нет среди видимых) и в
//     части не входит. Режим меток файлов Hidden (легенды нет) — вид одного
//     файла: цвета без легенды ничего не говорят. Цвета — при отрисовке
//     (смена темы без пересчёта), расчёт — TimeHistogram по файлам;
//   • нижняя — только Warn/Error/Fatal, стопкой цветами уровней.
//     Отдельная дорожка, а не слой поверх общей: у ошибок пики обычно
//     на порядки ниже общего фона и на общей шкале были бы невидимы.
// Корзины (U-52) — «круглой» длительности (TimeBins::chooseGrid: 1, 2, 5,
// 10, 15, 30 с, мин…), выровнены по ней в местном времени; их столько, чтобы
// столбик был около kBarPx пикселей с зазором kGapPx (на узком доке — уже),
// обе дорожки — одними корзинами, столбики друг под другом. Смена ширины
// пересчитывает корзины, только если меняется длительность корзины
// (дебаунс таймером пересборки; до неё прежние корзины растягиваются).
// Общая ось времени снизу. Ховер — подсвеченный столбик (полоса через обе
// дорожки) и плашка с интервалом корзины и точными счётчиками; клик — сигнал timeClicked (клик по дорожке
// ошибок просит перейти к ближайшей ошибке). setCurrentTime() рисует
// маркер позиции текущей строки списка.
//
// Действия со столбиком (U-53): двойной щелчок по корзине (любая дорожка) и
// пункт меню «Show Only This Interval» шлют timeRangeSelected с границами
// корзины — тот же путь, что протяжка. Первый щелчок двойного, как и
// одиночный, — timeClicked (переход к строке). Фильтр времени включает обе
// границы (LogStore: отсекается ts > To), поэтому To корзины — начало
// следующей минус 1 мс: запись ровно на границе следующей корзины в фильтр
// не попадает (binFilterRange). Меню собирает createContextMenu без показа:
// «Show Only This Interval» и «Copy Interval» (текст интервала плашки) —
// только над корзиной графика с данными, «Reset Time Filter» — только при
// действующем фильтре времени модели. «Compare with Previous Interval»
// (F-24) — у корзины (её границы) и у фильтра времени модели с обеими
// границами: compareRequested — окно ставит фильтр этим интервалом и
// включает сравнение в доке Patterns. Протяжку отменяют Esc (фильтр событий
// приложения на время нажатой кнопки) и правая кнопка — фильтр не меняется.
//
// Закладки на шкале (U-55): закладки модели — флажки в полосе между
// подписью «All entries» и графиком, над корзиной метки закладки (середина
// столбика). Цвет — отметки закладки полосы прокрутки (AppTheme::
// gutterBookmark, при отрисовке); закладка, скрытая фильтром, — приглушённый
// флажок; без метки, не найденная и ещё не сверенная — без флажка; метка вне
// диапазона шкалы (фильтр времени) — без флажка. Закладки одной корзины —
// один флажок (приглушён, только если скрыты все), в подсказке — все по
// времени (до kMaxFlagTipLines, дальше «+N more»). Места флажков — O(K log N)
// на GUI-потоке лениво при отрисовке после BookmarkStore::changed, фильтра,
// reset и новой сетки; гистограмма от закладок не пересчитывается. Щелчок по
// флажку — bookmarkActivated(первая по времени), повторный по тому же —
// следующая той же корзины; протяжку флажок не начинает, двойной щелчок по
// нему фильтр корзины не ставит. Курсор над флажком — «рука», подсказка —
// QToolTip. Меню над флажком: Go to Bookmark, Remove Bookmark.
//
// Данные берутся из видимых строк модели активной вкладки (обход
// метаданных scanSnapshot(true), без текста), поэтому гистограмма всегда
// соответствует видимому списку. Список отсортирован по времени (строки
// без метки — в конце; одно-файловая индексная — порядок файла): шкала —
// настоящие минимум и максимум меток (TimeHistogram, S-13), получатель клика
// ищет строку через LogModel::firstVisibleRowAtOrAfter.
// Сборка: один проход по записям → корзины + префикс-суммы.
// Перестройка дебаунсится таймером (rowsInserted при слиянии батчей
// приходит сериями); статичная картинка кэшируется в QPixmap, при
// ховере/смене маркера перерисовываются только оверлеи.
//
// Большие логи: проход по метаданным миллионов строк стоит сотни мс,
// поэтому выше порога биннинг уезжает в QtConcurrent-воркер поверх
// LogScanSnapshot (поколение отсекает устаревшие результаты, cancel
// останавливает воркер); малые модели считаются синхронно, как раньше.
// ============================================================

class TimelineHistogramWidget : public QWidget
{
    Q_OBJECT
public:
    explicit TimelineHistogramWidget(QWidget* parent = nullptr);
    ~TimelineHistogramWidget() override;

    // Модель активной вкладки; nullptr — вкладок нет. Виджет подписывается
    // на изменения данных/фильтра и перестраивает гистограмму сам.
    void setModel(LogModel* model);

    // Позиция текущей строки списка на шкале (вертикальный маркер).
    // Невалидное время скрывает маркер.
    void setCurrentTime(const QDateTime& time);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

    // Для тестов: пересборка ждёт таймера или идёт в воркере.
    bool isRebuildPending() const;
    // Сетка корзин последнего расчёта (U-52).
    TimeBins::Grid grid() const { return m_grid; }
    // Корзина пиксельной колонки column графика и её полоса в координатах
    // виджета (по x — от начала корзины до начала следующей).
    int binAtColumn(int column) const;
    QRect binRect(int bin) const;
    // Строки плашки наведения для пиксельной колонки column графика (0 …
    // ширина графика − 1) — о её корзине: левый столбец («интервал · N
    // entries», уровни), затем правый — файлы корзины (U-45). Тот же текст,
    // что рисует плашка.
    QStringList hoverText(int column) const;
    // Файлы — части столбика (U-45), в порядке частей; пусто — одна серия.
    QStringList filePartLabels() const;
    // Границы фильтра времени для корзины bin (U-53): начало корзины и
    // начало следующей минус 1 мс (фильтр включает обе границы).
    QPair<QDateTime, QDateTime> binFilterRange(int bin) const;
    // Контекстное меню для точки pos виджета (U-53), без показа; владелец —
    // вызывающий. Пункты: timelineShowInterval, timelineCopyInterval,
    // timelineResetTimeFilter (objectName).
    QMenu* createContextMenu(const QPoint& pos);
    // Идёт протяжка выделения (кнопка зажата и сдвинута за порог).
    bool isDragging() const { return m_dragging; }

    // Закладки на шкале (U-55), швы теста. Корзины с флажками по
    // возрастанию; прямоугольник флажка корзины (пусто — флажка нет);
    // закладки корзины по времени; флажок приглушён (все скрыты фильтром);
    // строки подсказки; цвет флажка в текущей палитре.
    QVector<int> bookmarkFlagBins() const;
    QRect bookmarkFlagRect(int bin) const;
    QVector<int> bookmarkFlagIds(int bin) const;
    bool bookmarkFlagMuted(int bin) const;
    QStringList bookmarkFlagText(int bin) const;
    QColor bookmarkFlagColor(bool muted) const;
    // Сколько раз гистограмма посчитана (синхронно или применён итог
    // воркера) — тест проверяет, что закладки её не пересчитывают.
    int histogramBuildCount() const { return m_buildCount; }

signals:
    // Клик по гистограмме. preferErrors — клик пришёлся в дорожку ошибок:
    // получатель должен перейти к ближайшей записи Warn/Error/Fatal,
    // а не просто к ближайшей по времени строке.
    void timeClicked(const QDateTime& time, bool preferErrors);

    // Протяжка левой кнопкой — выделен временной интервал (from < to,
    // границы — края крайних колонок). Получатель применяет его к фильтру
    // по времени. Короткое движение (< kDragThresholdPx) остаётся кликом.
    // Ctrl+колесо шлёт тот же сигнал: новые границы вокруг курсора-якоря
    // (тики накапливаются и коммитятся одним сигналом после паузы).
    void timeRangeSelected(const QDateTime& from, const QDateTime& to);

    // Контекстное меню «Reset Time Filter»: снять фильтр по времени
    // (отменить зум), не открывая док Time Filter.
    void resetRequested();

    // «Compare with Previous Interval» (F-24): интервал [from, to] (обе
    // границы включены, как у фильтра) сравнить с интервалом той же длины
    // перед ним — окно ставит фильтр времени и включает сравнение дока Patterns.
    void compareRequested(const QDateTime& from, const QDateTime& to);

    // Щелчок по флажку закладки или «Go to Bookmark» (U-55): перейти к
    // закладке id вкладки (LogViewWidget::goToBookmarkId).
    void bookmarkActivated(int id);

    // Быстрый интервал времени из меню таймлайна (U-66): применяется как есть
    // без авто-сброса, даже если лог короче выбранной длительности.
    void quickRangeRequested(const QDateTime& from, const QDateTime& to);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void leaveEvent(QEvent* event) override;
    bool event(QEvent* event) override;

private:
    // Файл — часть столбика (U-45): держит файл живым (сравнение указателей
    // в воркере), метка и номер цвета — как у легенды на момент расчёта.
    struct FilePart {
        LogFilePtr file;
        QString label;
        int colorOrdinal = 0;
    };

    // Геометрия дорожек для текущего размера виджета.
    struct Layout {
        QRect label1, plot1;   // подпись и график «все записи»
        QRect flags;           // полоса флажков закладок между ними (U-55)
        QRect label2, plot2;   // подпись-легенда и график Warn/Error/Fatal
        QRect axis;            // полоса тиков и подписей оси времени
        int   plotX = 0, plotW = 1;
    };
    Layout layoutForSize(const QSize& size) const;
    // Корзина под точкой pos графика (любая дорожка); −1 — вне графика или
    // данных нет.
    int binAtPoint(const QPoint& pos) const;
    // Снять нажатие и протяжку, отпустить клавиатуру.
    void endPress();

    void scheduleRebuild();
    void rebuildHistogram();

    // Результат биннинга: префикс-суммы корзин + границы шкалы, части по
    // файлам (расчёт — TimeHistogram::build, ядро; в воркере — по снапшоту,
    // обрезанный отменой результат отбрасывается проверкой поколения).
    using HistogramData = TimeHistogram;
    void applyHistogram(HistogramData&& h, QVector<FilePart> parts);
    void startRebuildJob(qint64 filterMinMs, qint64 filterMaxMs, bool filterValid, int maxBins);
    // Обесценить полётный джоб (поколение++, cancel-флаг воркеру).
    void cancelRebuildJob();

    // Корзина колонки x (0..plotW-1) и левый край корзины b (0..count)
    // в колонках графика.
    int binAtX(int x, int plotW) const;
    int binLeft(int b, int plotW) const;
    // Сколько корзин помещается в ширину графика (столбик + зазор).
    int maxBinsForWidth(int plotW) const;
    static quint32 binCount(const QVector<quint32>& prefix, int b)
    {
        return prefix[b + 1] - prefix[b];
    }
    // «09:08:00 – 09:08:10» — интервал корзины b.
    QString binIntervalText(int b) const;

    // Части для текущей модели: файлы легенды (≥ 2) без скрытых, не больше
    // maxFileParts(); пусто — одна серия (один файл, режим меток Hidden).
    QVector<FilePart> filePartsForModel() const;
    static QVector<const LogFile*> partFiles(const QVector<FilePart>& parts);

    struct InfoLine {
        QColor  chip; // invalid — строка без чипа
        QString text;
    };
    void hoverLines(int bin, QVector<InfoLine>* left, QVector<InfoLine>* right) const;

    // Цвет столбиков Warn/Error/Fatal с учётом светлой/тёмной палитры:
    // насыщенные logWarn/logError на светлом фоне не читаются в 1px-колонках,
    // а тёмные badge-варианты пропадают на тёмном.
    QColor levelBarColor(LogLevel level) const;

    // Флажки закладок (U-55): корзина, закладки по времени, все скрыты.
    struct BookmarkFlag {
        int bin = 0;
        QVector<int> ids;
        QVector<qint64> times;
        bool muted = false;
    };
    // Пересчитать флажки, если помечены устаревшими. O(K log N).
    void ensureFlags() const;
    void markFlagsDirty();
    const BookmarkFlag* flagAt(int bin) const;
    // Флажок под точкой pos (с запасом по краям); nullptr — нет.
    const BookmarkFlag* flagAtPoint(const QPoint& pos) const;
    QRect flagRectFor(int bin, const Layout& l) const;
    void paintBookmarkFlags(QPainter& p, const Layout& l) const;
    void activateFlag(const BookmarkFlag& flag);

    void renderCache();     // статичная часть: фон, дорожки, подписи, ось
    void paintAxis(QPainter& p, const Layout& l) const;
    void paintHoverOverlay(QPainter& p, const Layout& l) const;
    void paintDragOverlay(QPainter& p, const Layout& l) const;
    void paintZoomOverlay(QPainter& p, const Layout& l) const;
    // Плашка-подсказка «от – до (длительность)» по центру centerX.
    void drawInfoBox(QPainter& p, const Layout& l, const QString& text, int centerX) const;
    qint64 timeAtX(int x, const Layout& l) const; // центр колонки, мс epoch

    LogModel* m_model = nullptr;
    QTimer*   m_rebuildTimer = nullptr;
    // Самотроттлинг асинхронных пересборок: пока данные растут (загрузка),
    // джобы стартуют не чаще раза в полторы секунды — иначе воркер сканирует
    // метаданные непрерывно.
    QElapsedTimer m_lastRebuild;

    // Асинхронный биннинг: поколение отсекает устаревшие результаты (смена
    // вкладки/новый джоб), again — запрос пришёл во время полёта
    // (пересборка перезапустится по завершении текущей).
    int  m_rebuildGeneration = 0;
    bool m_rebuildJobActive = false;
    bool m_rebuildAgain = false;
    std::shared_ptr<std::atomic_bool> m_rebuildCancel;

    // Столбик и зазор между столбиками (U-52), пиксели.
    static constexpr int kBarPx = 4;
    static constexpr int kGapPx = 1;
    // Предел различаемых файлов — число цветов файлов (AppTheme): дальше
    // цвета повторялись бы, и части соседних файлов не различить.
    static int maxFileParts();

    // Префикс-суммы счётчиков по корзинам (размер m_grid.count + 1): количество
    // в диапазоне корзин — разность двух элементов, последний элемент —
    // итог по всему диапазону (для подписей дорожек).
    QVector<quint32> m_totalPrefix, m_warnPrefix, m_errorPrefix, m_fatalPrefix;
    // Части по файлам (U-45): m_filePrefix[k] — файл m_fileParts[k],
    // m_otherPrefix — прочие; пусто — одна серия.
    QVector<FilePart> m_fileParts;
    QVector<QVector<quint32>> m_filePrefix;
    QVector<quint32> m_otherPrefix;
    // Режим меток файлов, по которому посчитаны части: смена Hidden ↔
    // не Hidden — пересборка.
    bool m_fileLabelsHidden = false;
    // В плашке — не больше стольких файлов, остальные одной строкой.
    static constexpr int kMaxTooltipFiles = 5;
    qint64 m_tMin = 0, m_tMax = 0;   // мс epoch; валидно при m_hasData
    TimeBins::Grid m_grid;           // корзины; m_tMin/m_tMax — её края
    // Диапазон и смещение зоны, по которым выбрана сетка: смена ширины
    // пересчитывает корзины, только если chooseGrid даёт другую.
    qint64 m_rangeMin = 0, m_rangeMax = 0, m_utcOffsetMs = 0;
    bool   m_hasData = false;

    QDateTime m_currentTime;         // маркер текущей строки списка
    QPoint    m_hoverPos{-1, -1};    // позиция мыши; (-1,-1) — вне виджета

    // Протяжка выделения интервала. m_pressPos.x() < 0 — кнопка не зажата;
    // выделением протяжка становится после сдвига на kDragThresholdPx.
    static constexpr int kDragThresholdPx = 4;
    QPoint m_pressPos{-1, -1};
    int    m_dragCurX = -1;
    bool   m_dragging = false;
    bool   m_suppressContextMenu = false; // ПКМ отменила протяжку — меню не показывать
    bool   m_escFilterInstalled = false;  // фильтр Esc на приложении, пока кнопка зажата

    // Ctrl+колесо: накопленный, ещё не применённый диапазон зума. Тики
    // мультипликативно сужают/расширяют pending-границы вокруг курсора,
    // m_zoomCommitTimer коммитит одним timeRangeSelected после паузы —
    // без перефильтровки модели на каждый щелчок колеса.
    QTimer* m_zoomCommitTimer = nullptr;
    bool    m_zoomPending = false;
    qint64  m_pendingMin = 0, m_pendingMax = 0;

    QPixmap m_cache;                 // отрисованная статичная часть
    bool    m_cacheDirty = true;

    int m_buildCount = 0;            // посчитанных гистограмм (шов теста)

    // Флажки закладок (U-55): считаются лениво (ensureFlags), пометка —
    // на изменение закладок, фильтр, reset, новую сетку.
    mutable QVector<BookmarkFlag> m_flags;
    mutable bool m_flagsDirty = true;
    QMetaObject::Connection m_bookmarksConnection;
    // Нажатие на флажок (корзина; −1 — нет): переход — по отпусканию над ним.
    int m_flagPressBin = -1;
    // Последний активированный флажок: повторный щелчок — следующая закладка.
    int m_lastFlagBin = -1;
    int m_lastFlagIndex = -1;
    QVector<int> m_lastFlagIds;
    static constexpr int kMaxFlagTipLines = 8;
};

#endif // TIMELINEHISTOGRAMWIDGET_H
