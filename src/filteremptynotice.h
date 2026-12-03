#ifndef FILTEREMPTYNOTICE_H
#define FILTEREMPTYNOTICE_H

#include "filtersummary.h"

#include <QFrame>

class FilterChipStrip;
class QAbstractScrollArea;
class QLabel;
class QPushButton;

// ============================================================================
// FilterEmptyNotice — надпись поверх лога вкладки, когда фильтры скрыли ВСЕ
// строки (U-46): «No lines match the filters of this tab», сколько строк
// скрыто, чипы виновников (FilterChipStrip, режим Notice — щелчок открывает
// панель, крестик снимает свой фильтр) и Reset Filters.
//
// Только вид: показывать ли, решает владелец (LogViewWidget —
// FilterSummary::allHidden); что делать по щелчку — окно. Дочерний виджет
// view, сам держится по центру его вьюпорта (фильтр событий на view).
// Шрифт — интерфейса (QApplication::font), а не моноширинный шрифт лога view.
// Цвета — роли палитры (Base / ToolTip-роли не нужны: рамка — CardFrame-
// цвета при отрисовке), без style sheet.
// ============================================================================
class FilterEmptyNotice : public QFrame {
    Q_OBJECT
public:
    explicit FilterEmptyNotice(QAbstractScrollArea* view);

    void setSummary(const FilterSummary& summary);
    FilterChipStrip* chips() const { return m_chips; }
    QPushButton* resetButton() const { return m_reset; }

signals:
    void chipClicked(FilterSummary::Kind kind);
    void closeClicked(FilterSummary::Kind kind);
    void resetRequested();

protected:
    void changeEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void place();
    void applyInterfaceFont();

    QAbstractScrollArea* m_view;
    QLabel* m_title = nullptr;
    QLabel* m_text = nullptr;
    FilterChipStrip* m_chips = nullptr;
    QPushButton* m_reset = nullptr;
};

#endif // FILTEREMPTYNOTICE_H
