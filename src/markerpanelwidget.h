#ifndef MARKERPANELWIDGET_H
#define MARKERPANELWIDGET_H

#include "cardframe.h"
#include "textmatchhighlighter.h"

#include <QWidget>

class QCheckBox;
class QLineEdit;
class QPushButton;
class QToolButton;
class QVBoxLayout;

// ============================================================================
// MarkerCard — один маркер в виде карточки (CardFrame).
//
// Полоска-акцент слева показывает цвет, в который красятся строки.
//
//   ▌ ☑ [ключевое слово...................]  ⚙  ▦  ✕
//   ▌   ☐ Case sensitive  ☐ Regular expression   (⚙ строка)
// ============================================================================

class MarkerCard : public CardFrame {
    Q_OBJECT
public:
    explicit MarkerCard(const HighlightPattern& pattern, QWidget* parent = nullptr);

    HighlightPattern pattern() const;
    // Фокус в поле ключевого слова (новая карточка по «+ Add marker»).
    void focusText();

signals:
    void removeRequested();
    void applyShortcutPressed(); // Enter в поле ключевого слова
    void changed();

private:
    void chooseColor();
    void updateColorButton();
    void updateGearHighlight();

    QCheckBox*   m_enabledCheckBox;
    QLineEdit*   m_textEdit;
    QToolButton* m_gearButton;
    QToolButton* m_colorButton;
    QToolButton* m_removeButton;

    QWidget*     m_advancedRow;
    QCheckBox*   m_caseSensitiveCheckBox;
    QCheckBox*   m_regexCheckBox;

    QColor       m_color;
};

// ============================================================================
// MarkerPanelWidget — недеструктивные маркеры строк (содержимое дока).
//
// Пользователь задаёт ключевое слово и цвет; совпавшие строки лога
// окрашиваются, но НЕ фильтруются — остальной лог остаётся видимым.
//
// Применение явное, как в конструкторе фильтров: Apply красит строки
// АКТИВНОГО документа, Reset снимает окраску с него (маркеры в панели
// остаются). Enter в поле ключевого слова работает как Apply.
// ============================================================================

class MarkerPanelWidget : public QWidget {
    Q_OBJECT
public:
    explicit MarkerPanelWidget(QWidget* parent = nullptr);

    QVector<HighlightPattern> markers() const;
    void setMarkers(const QVector<HighlightPattern>& markers);

    // Снимок маркеров, применённых к активной вкладке (U-74): при расхождении
    // кнопка Apply подсвечивается акцентным цветом. Без активной вкладки
    // всегда false.
    void setAppliedMarkers(const QVector<HighlightPattern>& applied, bool hasActiveTab = true);
    bool hasUnappliedChanges() const;

    // Маркер из контекстного меню лога («подсветить строки с текстом»):
    // включённый, следующего свободного цвета. Применяет его окно.
    // regex — text это регулярное выражение (с учётом регистра).
    void addQuickMarker(const QString& text, bool regex = false);

signals:
    // Пользователь нажал Apply (или Enter в поле маркера).
    void applyRequested();
    // Пользователь нажал Reset — снять окраску с активного документа.
    void resetRequested();
    // Маркеры в панели изменены (добавлены, удалены, отредактированы).
    void markersEdited();

protected:
    void changeEvent(QEvent* event) override;

private:
    struct ActiveMarkerSnapshot {
        QString             text;
        QColor              color;
        Qt::CaseSensitivity caseSensitivity = Qt::CaseInsensitive;
        bool                isRegex = false;

        bool operator==(const ActiveMarkerSnapshot& other) const;
    };

    static QVector<ActiveMarkerSnapshot> normalizeActive(const QVector<HighlightPattern>& list);
    void onCardsEdited();
    void updateApplyAppearance();

    void addMarker(const HighlightPattern& pattern);
    void onAddMarkerClicked();
    void removeCard(MarkerCard* card);
    QColor nextFreeColor() const;

    CardListArea* m_cardsArea = nullptr;
    QVBoxLayout* m_rowsLayout;
    QVector<MarkerCard*> m_cards;
    QToolButton* m_addButton;
    AccentToolButton* m_applyButton;
    QToolButton* m_resetButton;

    QVector<ActiveMarkerSnapshot> m_tabAppliedMarkers;
    bool m_hasActiveTab = true;
    bool m_rebuildingCards = false;
};

#endif // MARKERPANELWIDGET_H
