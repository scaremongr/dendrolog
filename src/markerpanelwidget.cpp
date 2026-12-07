#include "markerpanelwidget.h"
#include "apptheme.h"
#include "highlightpalette.h"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QEvent>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

// ===========================================================================
// MarkerCard
// ===========================================================================

MarkerCard::MarkerCard(const HighlightPattern& pattern, QWidget* parent)
    : CardFrame(parent)
    , m_color(pattern.color.isValid()
                  ? pattern.color
                  : HighlightPalette::colorAt(0, QApplication::palette().color(QPalette::Base)))
{
    QVBoxLayout* rows = rowsLayout();

    // ---- Строка 1: вкл/выкл, ключевое слово, действия ------------------ //
    auto* headerRow = new QHBoxLayout();
    headerRow->setContentsMargins(0, 0, 0, 0);
    headerRow->setSpacing(3);
    rows->addLayout(headerRow);

    m_enabledCheckBox = new QCheckBox(this);
    m_enabledCheckBox->setChecked(pattern.enabled);
    m_enabledCheckBox->setToolTip(tr("Enable/disable this marker without deleting it"));
    headerRow->addWidget(m_enabledCheckBox);

    m_textEdit = new QLineEdit(this);
    m_textEdit->setPlaceholderText(tr("Keyword to mark..."));
    m_textEdit->setText(pattern.text);
    m_textEdit->setClearButtonEnabled(true);
    headerRow->addWidget(m_textEdit, /*stretch=*/1);

    m_gearButton = makeToolButton(QString(),
        tr("Advanced: case sensitivity and regular-expression mode."));
    m_gearButton->setIcon(CardFrame::themedIcon(QStringLiteral(":/icons/settings.svg")));
    m_gearButton->setCheckable(true);
    headerRow->addWidget(m_gearButton);

    m_colorButton = makeToolButton(QString(), tr("Row colour (click to change)"));
    m_colorButton->setFixedSize(20, 20);
    m_colorButton->setAutoRaise(false);
    headerRow->addWidget(m_colorButton);

    m_removeButton = makeToolButton(QString(), tr("Remove this marker"));
    m_removeButton->setIcon(CardFrame::themedIcon(QStringLiteral(":/icons/close.svg")));
    headerRow->addWidget(m_removeButton);

    // ---- Строка 2 (⚙): опции поиска ------------------------------------ //
    m_advancedRow = new QWidget(this);
    auto* advLayout = new QHBoxLayout(m_advancedRow);
    advLayout->setContentsMargins(4, 0, 0, 0);
    advLayout->setSpacing(8);

    m_caseSensitiveCheckBox = new QCheckBox(tr("Case sensitive"), m_advancedRow);
    m_caseSensitiveCheckBox->setChecked(pattern.caseSensitivity == Qt::CaseSensitive);
    advLayout->addWidget(m_caseSensitiveCheckBox);

    m_regexCheckBox = new QCheckBox(tr("Regular expression"), m_advancedRow);
    m_regexCheckBox->setChecked(pattern.isRegex);
    m_regexCheckBox->setToolTip(tr("Treat the keyword as a regular expression.\n"
                                   "An invalid expression marks nothing."));
    advLayout->addWidget(m_regexCheckBox);
    advLayout->addStretch(1);

    m_advancedRow->setVisible(false);
    rows->addWidget(m_advancedRow);

    // ---- Сигналы -------------------------------------------------------- //
    // Применение явное (Apply/Reset на панели), поэтому правки контролов
    // меняют индикатор неприменённых правок, но сами модель не трогают.
    connect(m_enabledCheckBox, &QCheckBox::toggled, this, &MarkerCard::changed);
    connect(m_textEdit, &QLineEdit::textChanged, this, &MarkerCard::changed);
    connect(m_textEdit, &QLineEdit::returnPressed, this, &MarkerCard::applyShortcutPressed);
    connect(m_caseSensitiveCheckBox, &QCheckBox::toggled, this, [this]() {
        updateGearHighlight();
        emit changed();
    });
    connect(m_regexCheckBox, &QCheckBox::toggled, this, [this]() {
        updateGearHighlight();
        emit changed();
    });
    connect(m_gearButton, &QToolButton::toggled, this, [this](bool on) {
        m_advancedRow->setVisible(on);
    });
    connect(m_colorButton, &QToolButton::clicked, this, &MarkerCard::chooseColor);
    connect(m_removeButton, &QToolButton::clicked, this, &MarkerCard::removeRequested);

    setAccentColor(m_color);
    updateColorButton();
    updateGearHighlight();
}

void MarkerCard::focusText()
{
    m_textEdit->setFocus(Qt::OtherFocusReason);
    m_textEdit->selectAll();
}

HighlightPattern MarkerCard::pattern() const
{
    HighlightPattern p;
    p.text            = m_textEdit->text();
    p.color           = m_color;
    p.enabled         = m_enabledCheckBox->isChecked();
    p.isRegex         = m_regexCheckBox->isChecked();
    p.caseSensitivity = m_caseSensitiveCheckBox->isChecked() ? Qt::CaseSensitive
                                                             : Qt::CaseInsensitive;
    return p;
}

void MarkerCard::chooseColor()
{
    const QColor chosen = QColorDialog::getColor(m_color, this, tr("Row colour"));
    if (chosen.isValid()) {
        m_color = chosen;
        setAccentColor(m_color);
        updateColorButton();
        emit changed();
    }
}

void MarkerCard::updateColorButton()
{
    m_colorButton->setStyleSheet(
        QStringLiteral("QToolButton { background-color: %1; border: 1px solid palette(mid); border-radius: 3px; }")
            .arg(m_color.name()));
}

void MarkerCard::updateGearHighlight()
{
    const bool hasContent = m_caseSensitiveCheckBox->isChecked() || m_regexCheckBox->isChecked();
    tintToolButton(m_gearButton, hasContent);
    m_gearButton->setToolTip(hasContent
        ? tr("Advanced settings contain values — click to view.")
        : tr("Advanced: case sensitivity and regular-expression mode."));
}

// ===========================================================================
// MarkerPanelWidget
// ===========================================================================

MarkerPanelWidget::MarkerPanelWidget(QWidget* parent)
    : QWidget(parent)
{
    // Поля и промежутки — от CompactStyle, как у остальных панелей.
    auto* rootLayout = new QVBoxLayout(this);

    // Шапка — та же карточка с плоскими кнопками, что и у Text Filters:
    // добавить слева, Reset/Apply справа.
    auto* headerCard = new CardFrame(this);
    headerCard->setAccentColor(palette().color(QPalette::Mid)); // нейтральный акцент
    auto* controlsLayout = new QHBoxLayout();
    m_addButton = headerCard->makeToolButton(tr("Add marker"),
        tr("Mark rows containing a keyword with a colour.\n"
           "Rows are NOT filtered out — the rest of the log stays visible."));
    m_addButton->setIcon(CardFrame::themedIcon(QStringLiteral(":/icons/plus.svg")));
    m_addButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(m_addButton, &QToolButton::clicked, this, &MarkerPanelWidget::onAddMarkerClicked);
    controlsLayout->addWidget(m_addButton);
    controlsLayout->addStretch(1);

    m_resetButton = headerCard->makeToolButton(tr("Reset"),
        tr("Remove all row markers from the CURRENT document.\n"
           "The markers stay in the panel for re-applying."));
    m_resetButton->setIcon(CardFrame::themedIcon(QStringLiteral(":/icons/reset.svg")));
    m_resetButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(m_resetButton, &QToolButton::clicked, this, &MarkerPanelWidget::resetRequested);
    controlsLayout->addWidget(m_resetButton);

    m_applyButton = headerCard->makeToolButton(tr("Apply"),
        tr("Apply the markers to the CURRENT document"));
    m_applyButton->setIcon(CardFrame::themedIcon(QStringLiteral(":/icons/play.svg")));
    m_applyButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(m_applyButton, &QToolButton::clicked, this, &MarkerPanelWidget::applyRequested);
    controlsLayout->addWidget(m_applyButton);
    headerCard->rowsLayout()->addLayout(controlsLayout);
    rootLayout->addWidget(headerCard);

    // Список маркеров прокручивается; пустой — объясняет, что это и как
    // его наполнить.
    m_cardsArea = new CardListArea(this);
    m_cardsArea->setEmptyText(tr("No markers yet. A marker colours every row that contains "
                                 "its keyword; rows are never hidden.\n\n"
                                 "Add one with “+ Add marker”, or select text in the "
                                 "log and choose “Highlight Lines with…” in its "
                                 "context menu."));
    m_rowsLayout = m_cardsArea->cardsLayout();
    rootLayout->addWidget(m_cardsArea, /*stretch=*/1);
    updateApplyAppearance();
}

bool MarkerPanelWidget::ActiveMarkerSnapshot::operator==(const ActiveMarkerSnapshot& other) const
{
    return text == other.text
        && color == other.color
        && caseSensitivity == other.caseSensitivity
        && isRegex == other.isRegex;
}

QVector<MarkerPanelWidget::ActiveMarkerSnapshot>
MarkerPanelWidget::normalizeActive(const QVector<HighlightPattern>& list)
{
    QVector<ActiveMarkerSnapshot> out;
    out.reserve(list.size());
    for (const auto& p : list) {
        if (!p.isActive())
            continue;
        out.append(ActiveMarkerSnapshot{p.text, p.color, p.caseSensitivity, p.isRegex});
    }
    return out;
}

void MarkerPanelWidget::setAppliedMarkers(const QVector<HighlightPattern>& applied, bool resetBaseline)
{
    m_tabAppliedMarkers = normalizeActive(applied);
    if (resetBaseline)
        m_baselineMarkers = normalizeActive(markers());
    updateApplyAppearance();
}

bool MarkerPanelWidget::hasUnappliedChanges() const
{
    const QVector<ActiveMarkerSnapshot> current = normalizeActive(markers());
    return current != m_baselineMarkers && current != m_tabAppliedMarkers;
}

void MarkerPanelWidget::onCardsEdited()
{
    const QVector<ActiveMarkerSnapshot> current = normalizeActive(markers());
    if (current == m_tabAppliedMarkers)
        m_baselineMarkers = m_tabAppliedMarkers;
    updateApplyAppearance();
    emit markersEdited();
}

void MarkerPanelWidget::updateApplyAppearance()
{
    const QString baseTip = tr("Apply the markers to the CURRENT document");
    if (hasUnappliedChanges()) {
        const QColor accent = AppTheme::instance().logInfo;
        m_applyButton->setIcon(CardFrame::tintedIcon(QStringLiteral(":/icons/play.svg"), accent));
        m_applyButton->setStyleSheet(QStringLiteral(
            "QToolButton { background-color: rgba(%1,%2,%3,70); border-radius: 3px; }")
                .arg(accent.red()).arg(accent.green()).arg(accent.blue()));
        m_applyButton->setToolTip(
            tr("Unapplied changes — click Apply to update the current tab.\n\n") + baseTip);
    } else {
        m_applyButton->setIcon(CardFrame::themedIcon(QStringLiteral(":/icons/play.svg")));
        m_applyButton->setStyleSheet(
            QStringLiteral("QToolButton { background-color: transparent; border-radius: 3px; }"));
        m_applyButton->setToolTip(baseTip);
    }
}

void MarkerPanelWidget::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && m_applyButton)
        updateApplyAppearance();
}

QVector<HighlightPattern> MarkerPanelWidget::markers() const
{
    QVector<HighlightPattern> result;
    result.reserve(m_cards.size());
    for (const auto* card : m_cards)
        result.append(card->pattern());
    return result;
}

void MarkerPanelWidget::setMarkers(const QVector<HighlightPattern>& markers)
{
    const bool wasRebuilding = m_rebuildingCards;
    m_rebuildingCards = true;
    while (!m_cards.isEmpty())
        removeCard(m_cards.last());
    for (const auto& marker : markers)
        addMarker(marker);
    m_rebuildingCards = wasRebuilding;
    if (!m_rebuildingCards)
        onCardsEdited();
}

void MarkerPanelWidget::onAddMarkerClicked()
{
    HighlightPattern pattern;
    pattern.color = nextFreeColor();
    addMarker(pattern);
    MarkerCard* card = m_cards.last();
    m_cardsArea->revealLater(card);
    card->focusText();
}

void MarkerPanelWidget::addQuickMarker(const QString& text, bool regex)
{
    HighlightPattern pattern;
    pattern.text = text;
    pattern.isRegex = regex;
    if (regex)
        pattern.caseSensitivity = Qt::CaseSensitive;
    pattern.color = nextFreeColor();
    addMarker(pattern);
    m_cardsArea->revealLater(m_cards.last());
}

void MarkerPanelWidget::addMarker(const HighlightPattern& pattern)
{
    auto* card = new MarkerCard(pattern, this);

    connect(card, &MarkerCard::changed, this, [this]() {
        if (!m_rebuildingCards)
            onCardsEdited();
    });
    connect(card, &MarkerCard::removeRequested, this, [this, card]() {
        removeCard(card);
    });
    connect(card, &MarkerCard::applyShortcutPressed,
            this, &MarkerPanelWidget::applyRequested);

    m_rowsLayout->addWidget(card);
    m_cards.append(card);
    m_cardsArea->cardsChanged();
    if (!m_rebuildingCards)
        onCardsEdited();
}

void MarkerPanelWidget::removeCard(MarkerCard* card)
{
    m_cards.removeOne(card);
    m_rowsLayout->removeWidget(card);
    // Вне раскладки карточка осталась бы видна на старом месте до удаления.
    card->hide();
    card->deleteLater();
    m_cardsArea->cardsChanged();
    if (!m_rebuildingCards)
        onCardsEdited();
}

QColor MarkerPanelWidget::nextFreeColor() const
{
    // Ряд палитры — по фону лога: маркер красит строку целиком, и в тёмной
    // теме пастельная заливка съела бы светлый текст.
    const QColor background = palette().color(QPalette::Base);
    for (int i = 0; i < 10; ++i) {
        const QColor candidate = HighlightPalette::colorAt(i, background);
        bool used = false;
        for (const auto* card : m_cards) {
            if (card->pattern().color == candidate) {
                used = true;
                break;
            }
        }
        if (!used)
            return candidate;
    }
    return HighlightPalette::colorAt(m_cards.size(), background);
}
