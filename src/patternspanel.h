#ifndef PATTERNSPANEL_H
#define PATTERNSPANEL_H

#include "messagetemplates.h"

#include <QFutureWatcher>
#include <QWidget>

#include <atomic>
#include <memory>

class LogModel;
class QComboBox;
class QLabel;
class QLineEdit;
class QShowEvent;
class QTimer;
class QToolButton;
class QTreeView;
class PatternsTableModel;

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
//     раз, обычно и есть событие), по первой встрече; строка поиска по
//     тексту шаблонов;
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
    enum class Sort { MostFrequent, Rarest, FirstSeen };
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

private:
    void startCollection(bool manual = false);
    void cancelCollection();
    void onFinished();
    void rebuildRows();
    void updateStatus();
    void showPlaceholder(const QString& text);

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
    PatternsTableModel* m_table = nullptr;
};

#endif // PATTERNSPANEL_H
