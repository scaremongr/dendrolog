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
// Общая ось времени снизу. Ховер — перекрестие и плашка с точными
// счётчиками колонки; клик — сигнал timeClicked (клик по дорожке
// ошибок просит перейти к ближайшей ошибке). setCurrentTime() рисует
// маркер позиции текущей строки списка.
//
// Данные берутся из видимых строк модели активной вкладки (обход
// метаданных scanSnapshot(true), без текста), поэтому гистограмма всегда
// соответствует видимому списку. Список отсортирован по времени (строки
// без метки — в конце; одно-файловая индексная — порядок файла): шкала —
// настоящие минимум и максимум меток (TimeHistogram, S-13), получатель клика
// ищет строку через LogModel::firstVisibleRowAtOrAfter.
// Сборка: один проход по записям → kBins корзин + префикс-суммы
// (O(1) на пиксельную колонку при отрисовке, независимо от ширины).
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
    // Строки плашки наведения для пиксельной колонки column графика (0 …
    // ширина графика − 1): левый столбец (время, записи, уровни), затем
    // правый — файлы колонки (U-45). Тот же текст, что рисует плашка.
    QStringList hoverText(int column) const;
    // Файлы — части столбика (U-45), в порядке частей; пусто — одна серия.
    QStringList filePartLabels() const;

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

    // Контекстное меню «Reset time filter»: снять фильтр по времени
    // (отменить зум), не открывая док Time Filter.
    void resetRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void leaveEvent(QEvent* event) override;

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
        QRect label2, plot2;   // подпись-легенда и график Warn/Error/Fatal
        QRect axis;            // полоса тиков и подписей оси времени
        int   plotX = 0, plotW = 1;
    };
    Layout layoutForSize(const QSize& size) const;

    void scheduleRebuild();
    void rebuildHistogram();

    // Результат биннинга: префикс-суммы корзин + границы шкалы, части по
    // файлам (расчёт — TimeHistogram::build, ядро; в воркере — по снапшоту,
    // обрезанный отменой результат отбрасывается проверкой поколения).
    using HistogramData = TimeHistogram;
    void applyHistogram(HistogramData&& h, QVector<FilePart> parts);
    void startRebuildJob(qint64 filterMinMs, qint64 filterMaxMs, bool filterValid);
    // Обесценить полётный джоб (поколение++, cancel-флаг воркеру).
    void cancelRebuildJob();

    // Диапазон корзин [b0, b1) пиксельной колонки x (0..plotW-1).
    void columnBins(int x, int plotW, int& b0, int& b1) const;
    static quint32 rangeCount(const QVector<quint32>& prefix, int b0, int b1)
    {
        return prefix[b1] - prefix[b0];
    }

    // Части для текущей модели: файлы легенды (≥ 2) без скрытых, не больше
    // maxFileParts(); пусто — одна серия (один файл, режим меток Hidden).
    QVector<FilePart> filePartsForModel() const;
    static QVector<const LogFile*> partFiles(const QVector<FilePart>& parts);

    struct InfoLine {
        QColor  chip; // invalid — строка без чипа
        QString text;
    };
    void hoverLines(int column, int plotW, QVector<InfoLine>* left, QVector<InfoLine>* right) const;

    // Цвет столбиков Warn/Error/Fatal с учётом светлой/тёмной палитры:
    // насыщенные logWarn/logError на светлом фоне не читаются в 1px-колонках,
    // а тёмные badge-варианты пропадают на тёмном.
    QColor levelBarColor(LogLevel level) const;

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

    static constexpr int kBins = 4096;
    // Предел различаемых файлов — число цветов файлов (AppTheme): дальше
    // цвета повторялись бы, и части соседних файлов не различить.
    static int maxFileParts();

    // Префикс-суммы счётчиков по корзинам (размер kBins + 1): количество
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

    // Ctrl+колесо: накопленный, ещё не применённый диапазон зума. Тики
    // мультипликативно сужают/расширяют pending-границы вокруг курсора,
    // m_zoomCommitTimer коммитит одним timeRangeSelected после паузы —
    // без перефильтровки модели на каждый щелчок колеса.
    QTimer* m_zoomCommitTimer = nullptr;
    bool    m_zoomPending = false;
    qint64  m_pendingMin = 0, m_pendingMax = 0;

    QPixmap m_cache;                 // отрисованная статичная часть
    bool    m_cacheDirty = true;
};

#endif // TIMELINEHISTOGRAMWIDGET_H
