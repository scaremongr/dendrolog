#ifndef FILTERCHIPSTRIP_H
#define FILTERCHIPSTRIP_H

#include "filtersummary.h"

#include <QWidget>

// ============================================================================
// FilterChipStrip — чипы фильтров вкладки (U-46): «Shown 5,000 of 116,384»
// и по чипу на вид фильтра (FilterSummary). Только вид: что активно и какие
// числа, решает FilterSummary; что делать по щелчку — владелец
// (MainWindow — тулбар Filters, LogViewWidget — надпись «все строки скрыты»).
//
// Рисуется сам, без style sheet: цвета — роли текущей палитры на каждый кадр
// (акцент — Highlight, смешанный с Base), поэтому смена темы перекрашивает
// его как созданный сразу в новой.
//
// Режимы:
//   • Toolbar — подпись строк первой, затем все шесть чипов. Неактивные —
//     приглушённым текстом без рамки («спокойный» тулбар), активные, которые
//     скрывают строки или текст, — с акцентной заливкой и рамкой и крестиком
//     сброса; маркеры строк ничего не скрывают — рамка нейтральная. Узкое
//     место: ступени сжатия — без неактивных чипов, короткая подпись строк,
//     чипы без значения; что не влезло совсем, не рисуется (полный список —
//     в подсказке подписи). Одна строка.
//   • Notice — только активные чипы, скрывающие строки, без подписи строк;
//     переносятся по ширине (heightForWidth).
//
// Щелчок по чипу — chipClicked(вид), по крестику — closeClicked(вид); только
// по отпусканию над тем же местом. Показ полного лога (summary.paused) —
// чипы приостановленных фильтров пунктиром, без крестиков.
// ============================================================================
class FilterChipStrip : public QWidget {
    Q_OBJECT
public:
    enum class Mode { Toolbar, Notice };
    using Kind = FilterSummary::Kind;

    explicit FilterChipStrip(Mode mode, QWidget* parent = nullptr);

    void setSummary(const FilterSummary& summary);
    const FilterSummary& summary() const { return m_summary; }

    // Геометрия для тестов и владельца (в координатах виджета): пустой —
    // чип не показан / у чипа нет крестика.
    QRect chipRect(Kind kind) const;
    QRect closeRect(Kind kind) const;
    QRect countRect() const;
    bool isChipShown(Kind kind) const { return !chipRect(kind).isEmpty(); }
    // Ступень сжатия Toolbar (0 — всё целиком).
    int compactLevel() const { return m_level; }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    bool hasHeightForWidth() const override { return m_mode == Mode::Notice; }
    int heightForWidth(int width) const override;

signals:
    void chipClicked(FilterSummary::Kind kind);
    void closeClicked(FilterSummary::Kind kind);

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    enum class Style { Muted, Accent, Neutral, Paused };
    struct Item {
        int kind = -1;          // -1 — подпись строк
        QRect rect;
        QRect close;            // пусто — без крестика
        QString label;
        QString value;          // жирным после label
        Style style = Style::Muted;
    };
    struct Metrics;
    Metrics metrics() const;
    QVector<Item> itemsFor(int level) const;
    int rowWidth(const QVector<Item>& items) const;
    // Раскладка: Toolbar — первая ступень, при которой всё влезает в width;
    // Notice — перенос по строкам. Возвращает высоту.
    int layoutItems(QVector<Item>& items, int width) const;
    void relayout();
    int hitItem(const QPoint& pos, bool* onClose) const;
    Style styleOf(const FilterSummary::Chip& chip) const;

    Mode m_mode;
    FilterSummary m_summary;
    QVector<Item> m_items;
    int m_level = 0;
    int m_hover = -1;           // индекс в m_items
    bool m_hoverClose = false;
    int m_pressed = -1;
    bool m_pressedClose = false;
};

#endif // FILTERCHIPSTRIP_H
