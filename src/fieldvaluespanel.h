#ifndef FIELDVALUESPANEL_H
#define FIELDVALUESPANEL_H

#include "fieldvalues.h"

#include <QFutureWatcher>
#include <QWidget>

#include <atomic>
#include <memory>

class LogModel;
class QLabel;
class QPalette;
class QColor;
class QLineEdit;
class QMenu;
class QShowEvent;
class QTimer;
class QToolButton;
class QTreeView;
class FieldValuesTableModel;

// ============================================================================
// FieldValuesPanel — секция «Values» дока Log Fields (F-20): самые частые
// значения ОДНОГО поля среди показанных строк активной вкладки.
//
//   ▇ Values of Thread                    ×
//   4 values · 3 000 entries
//   [Find a value…                         ]
//   Value        Count   Share
//   worker-1       812   ██████▌
//   io-pool        771   ██████
//   (no value)      12   ▏
//
//   • открывается пунктом «Values…» меню поля (LogFieldsList::valuesRequested),
//     крестик скрывает; одно поле за раз — по имени колонки вкладки (у файла
//     JSON / logfmt — ключ; у слитой вкладки — объединение схем, строки файлов
//     без этой колонки — «(no value)»);
//   • строки: значение (обрезается, целиком — в подсказке), число записей,
//     полоска доли от записей (рисуется сама, цвета палитры при отрисовке);
//     служебные строки — «(empty)», «(no value)», «(other values)» —
//     приглушённо, в конце, без действий (правило фильтра в пустом поле не
//     ищет);
//   • контекстное меню и двойной щелчок — действия значения выбранной строки
//     (U-31): Show Only / Hide — правило ПО ПОЛЮ с регексом ровно этого
//     значения (FieldValues::exactRegex; окно — addQuickFilter), Highlight,
//     Copy Value.
//
// Расчёт — FieldValues::collect в пуле по снапшоту ПОКАЗАННЫХ строк и
// снимку схем модели (FieldScanner): поколение и флаг отмены, как у
// PatternsPanel; пока секция скрыта или документ грузится — «устарело»,
// счёт при показе; идущий расчёт не перезапускается — следующий по его концу.
// Background-извлекатель зовётся тем же воркером (инвариант 12). Таблица —
// модель со СВОЕЙ копией значений (view спрашивает её и при разрушении
// панели).
// ============================================================================
class FieldValuesPanel : public QWidget {
    Q_OBJECT
public:
    enum class Action { ShowOnly, Hide, Highlight, Copy };
    Q_ENUM(Action)
    /// Вид строки таблицы.
    enum class RowKind { Value, Empty, NoValue, Other };

    explicit FieldValuesPanel(QWidget* parent = nullptr);
    ~FieldValuesPanel() override;

    /// Модель активной вкладки; nullptr — вкладок нет.
    void setModel(LogModel* model);
    /// Поле: колонка списка полей (цвет отметки) и имя колонки вкладки.
    /// Пустое имя — поля нет.
    void setField(int colorIndex, const QString& name);
    QString field() const { return m_field; }
    /// Пересбор с дебаунсом (изменились данные, фильтр или схема).
    void scheduleRefresh();
    /// Документ грузится: автоматический расчёт ждёт конца загрузки.
    void setLoading(bool loading);

    // ---- Тесты и окно ---------------------------------------------------------
    bool isComputing() const;
    const FieldValues::Result& result() const { return m_result; }
    bool hasResult() const { return m_hasResult; }
    /// Строк в таблице (после поиска; со служебными).
    int rowCount() const;
    RowKind rowKind(int row) const;
    /// Значение строки (у служебных — пусто) и её число записей.
    QString valueAt(int row) const;
    qint64 countAt(int row) const;
    void setSearchText(const QString& text);
    /// Меню действий над строкой row; владеет вызывающий.
    QMenu* createMenu(int row);
    /// Действие над строкой row (то же, что пункт меню).
    void requestAction(int row, Action action);
    /// Подпись «N values · M entries».
    QString statusText() const;
    /// Высота по содержимому: заголовок, подпись, поиск и строки таблицы
    /// (сколько есть) с одной строкой запаса. Окно делит док по ней.
    int preferredHeight() const;
    /// Цвет полоски доли: Highlight палитры, контраст к Base не меньше
    /// kShareContrast (иначе — ближе к тексту).
    static QColor shareBarColor(const QPalette& palette);
    static constexpr double kShareContrast = 3.0;

signals:
    /// Правило Text Filters по полю field: регекс ровно этого значения.
    void filterRequested(const QString& field, const QString& regex, bool exclude);
    /// Подсветить строки с этим текстом (как у значения выбранной строки).
    void highlightRequested(const QString& value);
    void statusMessage(const QString& text);
    /// Крестик: секцию скрыть.
    void closeRequested();
    /// Расчёт закончен (итог применён) — тест ждёт по нему.
    void collected();
    /// Изменилась высота по содержимому (preferredHeight).
    void contentHeightChanged();

protected:
    void showEvent(QShowEvent* event) override;

private:
    void startCollection();
    void cancelCollection();
    void onFinished();
    void resetResult();
    void rebuildRows();
    void updateStatus();
    void showPlaceholder(const QString& text);

    struct Outcome {
        int generation = 0;
        FieldValues::Result result;
    };

    LogModel* m_model = nullptr;
    QString m_field;
    int m_colorIndex = 0;
    QFutureWatcher<Outcome> m_watcher;
    std::shared_ptr<std::atomic_bool> m_cancel;
    int m_generation = 0;
    bool m_inFlight = false;
    bool m_dirty = false;
    bool m_loading = false;
    bool m_pendingRefresh = false;
    bool m_hasResult = false;
    FieldValues::Result m_result;
    QString m_search;

    QTimer* m_refreshTimer = nullptr;
    QWidget* m_swatch = nullptr;
    QLabel* m_title = nullptr;
    QToolButton* m_closeButton = nullptr;
    QLabel* m_status = nullptr;
    QLineEdit* m_searchEdit = nullptr;
    QLabel* m_placeholder = nullptr;
    QTreeView* m_view = nullptr;
    FieldValuesTableModel* m_table = nullptr;
};

#endif // FIELDVALUESPANEL_H
