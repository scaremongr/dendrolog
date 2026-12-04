#ifndef PATTERNSPANEL_H
#define PATTERNSPANEL_H

#include "messagetemplates.h"

#include <QFutureWatcher>
#include <QWidget>

#include <atomic>
#include <memory>

class LogModel;
class QComboBox;
class QEvent;
class QLabel;
class QLineEdit;
class QShowEvent;
class QTimer;
class QToolButton;
class QTreeView;
class PatternsTableModel;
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
//   • двойной щелчок или Enter — к следующей строке шаблона в логе
//     (goToNextRequested: окно ищет регексом шаблона, как F3);
//   • контекстное меню — «только этот шаблон», «скрыть шаблон» (правило
//     Text Filters с регексом MessageTemplates::regexFor), «подсветить»
//     (Row Highlighters), копировать шаблон и пример.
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
    /// Прямоугольник корзины bin строки row в координатах вьюпорта таблицы
    /// (пусто — нет такой строки, корзины или места).
    QRect binRect(int row, int bin) const;
    /// Подсказка в точке вьюпорта таблицы — то, что покажет наведение.
    QString toolTipAt(const QPoint& viewportPos) const;
    /// Столбик под курсором: {строка, корзина}; {-1, -1} — нет.
    QPair<int, int> hoveredBar() const;

signals:
    /// Правило Text Filters: регекс шаблона, с учётом регистра.
    void filterRequested(const QString& regex, bool exclude);
    void highlightRequested(const QString& regex);
    void goToNextRequested(const QString& regex);
    void statusMessage(const QString& text);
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
    void updateTimeColumnWidth();
    void onHeaderClicked(int section);
    void setHoveredBar(int row, int bin);

    struct Outcome {
        int generation = 0;
        MessageTemplates::Result result;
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
    QString m_search;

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
};

#endif // PATTERNSPANEL_H
