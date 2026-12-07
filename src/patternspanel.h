#ifndef PATTERNSPANEL_H
#define PATTERNSPANEL_H

#include "messagetemplates.h"

#include <QFutureWatcher>
#include <QWidget>

#include <atomic>
#include <memory>

class LogModel;
class QCheckBox;
class QComboBox;
class QEvent;
class QLabel;
class QLineEdit;
class QShowEvent;
class QTimer;
class QToolButton;
class QTreeView;
class PatternsTableModel;
class PatternsCompareModel;
class PatternsHeader;
class SparklineDelegate;

// ============================================================================
// PatternsPanel — содержимое дока «Patterns» (F-15): шаблоны сообщений
// ПОКАЗАННЫХ строк активной вкладки. Лог сворачивается в короткую таблицу:
//
//   Count   Over time     Pattern
//   41 203  ▂▃▅▇▆▃▂▁      Heartbeat OK, lag=#ms, peers=#
//    1 842  ▁▁▁▁▇▁▁▁      Connection to #.#.#.# lost
//        1  ▁▁▁▁▁▁▇▁      Failed to reserve stock: item # is gone
//
//   • сортировка — частые первыми, редкие первыми (то, что случилось один
//     раз, обычно и есть событие), по первой встрече, по алфавиту — и
//     выпадающим списком, и щелчком по заголовку колонки (Count — частые ↔
//     редкие, Over time — по первой встрече, Pattern — по алфавиту); список и
//     индикатор сортировки в заголовке — одно состояние (F-19). Сортировка —
//     на готовом итоге, без пересбора; строка поиска по тексту шаблонов;
//   • «Over time» (F-19): корзины «круглые» и одни на все строки
//     (MessageTemplates::Result::grid); под заголовком колонки — начало и
//     конец сетки (время; дата — у сетки длиннее суток), ширина колонки —
//     под самую широкую подпись шрифта, а не под данные: вид не скачет при
//     пересборе. Наведение на столбик — подсказка «интервал корзины · N
//     entries» (формат таймлайна, TimeBins::intervalText) и подсветка
//     столбика;
//   • узкий док (U-67): колонка Pattern — всё оставшееся место, текст
//     обрезается «…» (целиком — в подсказке), горизонтальной прокрутки нет;
//     «Over time» — функция НЫНЕШНЕЙ ширины вьюпорта таблицы: полная, пока
//     шаблону остаётся kPatternFullChars знаков, иначе половина, а если и
//     так шаблону меньше kPatternMinChars — скрыта вместе с подписями
//     диапазона и возвращается при расширении (пересчёт — на resize
//     вьюпорта, смену шрифта и ширины Count, без таймеров);
//   • двойной щелчок или Enter — к следующей строке шаблона в логе
//     (goToNextRequested: окно ищет регексом шаблона, как F3);
//   • контекстное меню — «только этот шаблон», «скрыть шаблон» (правило
//     Text Filters с регексом MessageTemplates::regexFor), «подсветить»
//     (Row Highlighters), копировать шаблон и пример.
//
// Режим сравнения (F-24) — «что изменилось»: при фильтре времени вкладки с
// обеими границами кнопка «Compare with Previous Interval» (или тот же пункт
// меню таймлайна) показывает вместо таблицы шаблонов таблицу изменений —
//
//   09:00–09:10 vs 08:50–09:00
//   Change      Before  After  Pattern
//   + New            0     12  Cache rebuilt for #
//   ▲ Up ×5         4     20  Timeout on node #
//   ▼ Down ×3      30     10  Slow query #
//   − Gone           7      0  Queue drained
//
// (MessageTemplates::compare в пуле по ВСЕМ строкам вкладки и её прочим
// фильтрам — фильтр времени скрыл бы «было»). Same — по переключателю «Show
// unchanged». Действия строк — прежние; у Gone переход к следующей строке
// недоступен: её записи скрыты фильтром времени. Выход — «Back to
// Patterns», снятие фильтра времени (одной из границ) или другая вкладка.
//
// Расчёт — MessageTemplates::collect в пуле по снапшоту ВИДИМЫХ строк
// (QtConcurrent::run + QFutureWatcher, поколение и флаг отмены — как у
// StatisticsPanel): пока док скрыт или документ грузится, сбор не идёт,
// данные помечаются устаревшими и считаются при показе. Таблица — модель на
// готовом результате; цвета — из палитры при отрисовке.
// ============================================================================
class PatternsPanel : public QWidget {
    Q_OBJECT
public:
    enum class Sort { MostFrequent, Rarest, FirstSeen, Alphabetical };
    enum class Action { GoToNext, ShowOnly, Hide, Highlight, CopyPattern, CopyExample };
    Q_ENUM(Action)
    /// Ширина колонки «Over time» по ширине таблицы (U-67).
    enum class TimeWidth { Full, Half, Hidden };
    /// Шаблону — не меньше стольких знаков шрифта при полной «Over time»…
    static constexpr int kPatternFullChars = 28;
    /// …и при половинной; меньше — «Over time» скрыта.
    static constexpr int kPatternMinChars = 20;

    explicit PatternsPanel(QWidget* parent = nullptr);
    ~PatternsPanel() override;

    /// Модель активной вкладки; nullptr — вкладок нет.
    void setModel(LogModel* model);
    /// Пересбор с дебаунсом (изменились данные или фильтр).
    void scheduleRefresh();
    /// Документ грузится: автоматический сбор ждёт конца загрузки.
    void setLoading(bool loading);

    // ---- Тесты и окно ---------------------------------------------------------
    bool isComputing() const;
    /// Итог последнего законченного сбора.
    const MessageTemplates::Result& result() const { return m_result; }
    bool hasResult() const { return m_hasResult; }
    /// Строк в таблице (после сортировки и поиска).
    int rowCount() const;
    /// Шаблон строки таблицы.
    const MessageTemplates::Pattern* patternAt(int row) const;
    void setSort(Sort sort);
    Sort sort() const { return m_sort; }
    void setSearchText(const QString& text);
    /// Действие над шаблоном строки row (то же, что пункт меню).
    void requestAction(int row, Action action);
    /// Подписи диапазона под заголовком «Over time»: {начало, конец}; пусто —
    /// сетки нет (нет меток или у всех одна).
    QStringList rangeLabels() const;
    /// Подпись края сетки: время, дата — у сетки длиннее суток (F-19).
    static QString rangeEdgeText(qint64 ms, const TimeBins::Grid& grid);
    /// Колонка «Over time» сейчас (U-67).
    TimeWidth timeWidth() const { return m_timeWidth; }
    /// Ширина n знаков шрифта таблицы — мера порогов kPattern*Chars.
    int charsWidth(int n) const;
    // ---- Сравнение интервалов (F-24) -------------------------------------------
    /// Можно ли сравнивать: у вкладки фильтр времени с обеими границами.
    bool canCompare() const;
    /// Включить (если можно) или выключить режим сравнения.
    void setCompareMode(bool on);
    bool isCompareMode() const { return m_compareMode; }
    /// Итог последнего законченного сравнения (hasComparison).
    const MessageTemplates::Comparison& comparison() const { return m_comparison; }
    bool hasComparison() const { return m_hasComparison; }
    /// Строки таблицы изменений (после «Show unchanged» и поиска).
    int changeRowCount() const;
    const MessageTemplates::ChangeRow* changeAt(int row) const;
    void setShowUnchanged(bool show);
    bool showUnchanged() const { return m_showUnchanged; }
    /// Заголовок режима: «09:00–09:10 vs 08:50–09:00».
    QString compareTitle() const;
    static QString intervalsTitle(const MessageTemplates::Interval& after, const MessageTemplates::Interval& before);
    /// Надпись вместо таблицы (пусто — таблица на виду).
    QString placeholderText() const;
    /// Можно ли перейти к следующей строке шаблона строки row; нет — причина.
    bool canGoToNext(int row, QString* why = nullptr) const;
    /// Подпись изменения: «+ New», «▲ Up ×5», …
    static QString changeText(const MessageTemplates::ChangeRow& row);

    /// Прямоугольник корзины bin строки row в координатах вьюпорта таблицы
    /// (пусто — нет такой строки, корзины или места).
    QRect binRect(int row, int bin) const;
    /// Подсказка в точке вьюпорта таблицы — то, что покажет наведение.
    QString toolTipAt(const QPoint& viewportPos) const;
    /// Столбик под курсором: {строка, корзина}; {-1, -1} — нет.
    QPair<int, int> hoveredBar() const;
    class QMenu* createMenu(int row);
    QTreeView* tableView() const { return m_view; }
    QTreeView* compareTableView() const { return m_compareView; }

signals:
    /// Правило Text Filters: регекс шаблона, с учётом регистра; label —
    /// подпись правила, шаблон на виду (U-68, MessageTemplates::ruleLabel).
    void filterRequested(const QString& regex, bool exclude, const QString& label);
    void highlightRequested(const QString& regex);
    void goToNextRequested(const QString& regex);
    void statusMessage(const QString& text);
    /// Режим сравнения включён или выключен (F-24).
    void compareModeChanged(bool on);
    /// Сбор закончен (итог применён) — тест ждёт по нему.
    void collected();

protected:
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void startCollection(bool manual = false);
    void cancelCollection();
    void onFinished();
    void rebuildRows();
    void updateStatus();
    void showPlaceholder(const QString& text);
    void updateSortIndicator();
    int fullTimeColumnWidth() const;
    void updateColumnWidths();
    void onHeaderClicked(int section);
    void setHoveredBar(int row, int bin);
    void rebuildChangeRows();
    MessageTemplates::Interval filterInterval() const;
    static QString intervalText(const MessageTemplates::Interval& interval, bool dated, bool minutes, bool seconds);
    void updateCompareControls();
    QMenu* createMenuForView(QTreeView* view, int row);
    void showContextMenu(QTreeView* view, const QPoint& pos);

    struct Outcome {
        int generation = 0;
        bool compare = false;
        MessageTemplates::Result result;
        MessageTemplates::Comparison comparison;
        qint64 ms = 0;
    };

    LogModel* m_model = nullptr;
    QFutureWatcher<Outcome> m_watcher;
    std::shared_ptr<std::atomic_bool> m_cancel;
    int m_generation = 0;
    bool m_inFlight = false;
    bool m_dirty = false;
    bool m_loading = false;
    bool m_pendingRefresh = false;
    bool m_hasResult = false;
    MessageTemplates::Result m_result;
    qint64 m_collectMs = 0;
    Sort m_sort = Sort::MostFrequent;
    TimeWidth m_timeWidth = TimeWidth::Full;
    QString m_search;
    bool m_compareMode = false;
    bool m_hasComparison = false;
    bool m_showUnchanged = false;
    MessageTemplates::Comparison m_comparison;

    QTimer* m_refreshTimer = nullptr;
    QLineEdit* m_searchEdit = nullptr;
    QComboBox* m_sortCombo = nullptr;
    QToolButton* m_refreshButton = nullptr;
    QLabel* m_status = nullptr;
    QLabel* m_placeholder = nullptr;
    QTreeView* m_view = nullptr;
    PatternsHeader* m_header = nullptr;
    SparklineDelegate* m_sparkline = nullptr;
    PatternsTableModel* m_table = nullptr;
    // Режим сравнения: своя строка заголовка и своя таблица.
    QToolButton* m_compareButton = nullptr;
    QWidget* m_compareBar = nullptr;
    QLabel* m_compareTitle = nullptr;
    QCheckBox* m_unchangedCheck = nullptr;
    QToolButton* m_backButton = nullptr;
    QTreeView* m_compareView = nullptr;
    PatternsCompareModel* m_changes = nullptr;
};

#endif // PATTERNSPANEL_H
