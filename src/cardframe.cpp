#include "cardframe.h"

#include <QApplication>

#include <QEvent>
#include <QFile>
#include <QHBoxLayout>
#include <QIconEngine>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QPixmapCache>
#include <QPointer>
#include <QScrollBar>
#include <QSvgRenderer>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

static void initIconResources()
{
    Q_INIT_RESOURCE(icons);
}

namespace {

class SvgTintedIconEngine final : public QIconEngine
{
public:
    SvgTintedIconEngine(QString resourcePath, QByteArray svgBytes, QSize defaultSize,
                        const QColor& fixedColor, bool useThemePalette)
        : m_resourcePath(std::move(resourcePath))
        , m_svgBytes(std::move(svgBytes))
        , m_defaultSize(defaultSize)
        , m_fixedColor(fixedColor)
        , m_useThemePalette(useThemePalette)
    {
    }

    QIconEngine* clone() const override
    {
        return new SvgTintedIconEngine(m_resourcePath, m_svgBytes, m_defaultSize,
                                       m_fixedColor, m_useThemePalette);
    }

    QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override
    {
        if (!size.isValid() || size.isEmpty())
            return QSize();
        const QSize base = (m_defaultSize.isValid() && !m_defaultSize.isEmpty())
            ? m_defaultSize : QSize(24, 24);
        return base.scaled(size, Qt::KeepAspectRatio);
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state,
                         qreal scale) override
    {
        const QSize logical = actualSize(size, mode, state);
        if (logical.isEmpty())
            return QPixmap();

        const qreal effectiveScale = scale > 0.0 ? scale : 1.0;
        const QSize pxSize(qMax(1, qRound(logical.width() * effectiveScale)),
                           qMax(1, qRound(logical.height() * effectiveScale)));
        const QColor color = resolveColor(mode);
        const QString key = QStringLiteral("dendrolog_svg:%1:%2x%3:%4:%5")
                                .arg(m_resourcePath)
                                .arg(pxSize.width())
                                .arg(pxSize.height())
                                .arg(color.isValid() ? QString::number(color.rgba(), 16)
                                                     : QStringLiteral("orig"))
                                .arg(effectiveScale, 0, 'f', 3);
        QPixmap pm;
        if (QPixmapCache::find(key, &pm)) {
            pm.setDevicePixelRatio(effectiveScale);
            return pm;
        }

        pm = QPixmap(pxSize);
        pm.fill(Qt::transparent);
        {
            QPainter p(&pm);
            QSvgRenderer renderer(m_svgBytes);
            renderer.render(&p, QRectF(0, 0, pxSize.width(), pxSize.height()));
            if (color.isValid()) {
                p.setCompositionMode(QPainter::CompositionMode_SourceIn);
                p.fillRect(pm.rect(), color);
            }
        }
        pm.setDevicePixelRatio(effectiveScale);
        QPixmapCache::insert(key, pm);
        return pm;
    }

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override
    {
        if (!painter || rect.isEmpty())
            return;
        const qreal dpr = painter->device()
            ? qMax<qreal>(1.0, painter->device()->devicePixelRatioF()) : 1.0;
        const QPixmap pm = scaledPixmap(rect.size(), mode, state, dpr);
        if (pm.isNull())
            return;
        const QSize logical = actualSize(rect.size(), mode, state);
        const QPoint topLeft(rect.x() + (rect.width() - logical.width()) / 2,
                             rect.y() + (rect.height() - logical.height()) / 2);
        painter->drawPixmap(QRect(topLeft, logical), pm);
    }

private:
    QColor resolveColor(QIcon::Mode mode) const
    {
        if (m_useThemePalette) {
            const QPalette pal = QApplication::palette();
            return pal.color(mode == QIcon::Disabled ? QPalette::Disabled : QPalette::Active,
                             QPalette::ButtonText);
        }
        QColor c = m_fixedColor;
        if (mode == QIcon::Disabled && c.isValid())
            c.setAlphaF(c.alphaF() * 0.45);
        return c;
    }

    QString m_resourcePath;
    QByteArray m_svgBytes;
    QSize m_defaultSize;
    QColor m_fixedColor;
    bool m_useThemePalette = false;
};

QIcon makeVectorIcon(const QString& resourcePath, const QColor& fixedColor, bool useThemePalette)
{
    CardFrame::ensureIconResources();
    QFile file(resourcePath);
    if (!file.open(QIODevice::ReadOnly))
        return QIcon(resourcePath);
    const QByteArray bytes = file.readAll();
    QSvgRenderer probe(bytes);
    if (!probe.isValid())
        return QIcon(resourcePath);
    return QIcon(new SvgTintedIconEngine(resourcePath, bytes, probe.defaultSize(),
                                         fixedColor, useThemePalette));
}

} // namespace

void CardFrame::ensureIconResources()
{
    static const bool initialized = []() {
        initIconResources();
        return true;
    }();
    Q_UNUSED(initialized);
}

// Рендерит SVG напрямую в size * devicePixelRatio через QIconEngine и
// заливает цветом `color` (или цветом палитры при paint). Через QSvgRenderer
// (Qt Svg слинкован), а не QPixmap — чтобы не зависеть от плагина SVG.
QIcon CardFrame::tintedIcon(const QString& resourcePath, const QColor& color)
{
    return makeVectorIcon(resourcePath, color, /*useThemePalette=*/false);
}

QIcon CardFrame::themedIcon(const QString& resourcePath)
{
    return makeVectorIcon(resourcePath, QColor(), /*useThemePalette=*/true);
}

CardFrame::CardFrame(QWidget* parent)
    : QFrame(parent)
{
    ensureIconResources();
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 2, 4, 2);
    outer->setSpacing(4);

    m_stripe = new QFrame(this);
    m_stripe->setFixedWidth(4);
    outer->addWidget(m_stripe);

    m_rows = new QVBoxLayout();
    m_rows->setContentsMargins(0, 0, 0, 0);
    m_rows->setSpacing(2);
    outer->addLayout(m_rows, 1);

    applyFrameStyle();
}

void CardFrame::setAccentColor(const QColor& color)
{
    m_accent = color;
    applyFrameStyle();
}

void CardFrame::setAccentBorder(bool on)
{
    if (m_accentBorder == on)
        return;
    m_accentBorder = on;
    applyFrameStyle();
}

QToolButton* CardFrame::makeToolButton(const QString& text, const QString& toolTip)
{
    auto* btn = new QToolButton(this);
    btn->setText(text);
    btn->setToolTip(toolTip);
    btn->setAutoRaise(true);
    btn->setIconSize(QSize(16, 16));
    return btn;
}

void CardFrame::tintToolButton(QToolButton* button, bool hasContent) const
{
    if (!button)
        return;
    if (hasContent && m_accent.isValid()) {
        QColor tint = m_accent;
        tint.setAlpha(70);
        button->setStyleSheet(QStringLiteral(
            "QToolButton { background-color: rgba(%1,%2,%3,%4); border-radius: 3px; }")
                .arg(tint.red()).arg(tint.green()).arg(tint.blue()).arg(tint.alpha()));
    } else {
        button->setStyleSheet(QString());
    }
}

QColor CardFrame::mixedColor(const QColor& a, const QColor& b, qreal t)
{
    t = qBound<qreal>(0.0, t, 1.0);
    return QColor(int(a.red()   * (1.0 - t) + b.red()   * t),
                  int(a.green() * (1.0 - t) + b.green() * t),
                  int(a.blue()  * (1.0 - t) + b.blue()  * t));
}

QColor CardFrame::mutedBorderColor(const QPalette& palette)
{
    return mixedColor(palette.color(QPalette::WindowText),
                      palette.color(QPalette::Window), 0.65);
}

QColor CardFrame::mutedTextColor(const QPalette& palette)
{
    return mixedColor(palette.color(QPalette::WindowText),
                      palette.color(QPalette::Window), 0.35);
}

void CardFrame::changeEvent(QEvent* event)
{
    QFrame::changeEvent(event);
    if (event->type() == QEvent::PaletteChange)
        applyFrameStyle();
}

void CardFrame::applyFrameStyle()
{
    // Селектор по имени типа действует и на наследников (FilterRuleCard и
    // т.п.), при этом не задевает дочерние виджеты карточки.
    const QString neutral = mutedBorderColor(palette()).name();
    const QString border = m_accentBorder && m_accent.isValid()
        ? QStringLiteral("2px solid %1").arg(m_accent.name())
        : QStringLiteral("1px solid %1").arg(neutral);
    // Тот же стиль — не ставить заново: setStyleSheet переполировывает всё
    // поддерево карточки (карточка поля редактора схем зовёт это на каждую
    // правку, S-36).
    const QString frame = QStringLiteral("CardFrame { border: %1; border-radius: 4px; }").arg(border);
    if (styleSheet() != frame)
        setStyleSheet(frame);

    if (m_stripe) {
        const QString stripe = QStringLiteral("background-color: %1; border: none; border-radius: 2px;")
                                   .arg(m_accent.isValid() ? m_accent.name() : neutral);
        if (m_stripe->styleSheet() != stripe)
            m_stripe->setStyleSheet(stripe);
    }
}

// ============================================================
// MutedLabel
// ============================================================

MutedLabel::MutedLabel(const QString& text, QWidget* parent)
    : QLabel(text, parent)
{
    applyColor();
}

void MutedLabel::changeEvent(QEvent* event)
{
    QLabel::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ParentChange)
        applyColor();
}

void MutedLabel::applyColor()
{
    const QPalette source = parentWidget() ? parentWidget()->palette() : QApplication::palette();
    const QString style = QStringLiteral("color: %1;").arg(CardFrame::mutedTextColor(source).name());
    // Смена таблицы стилей сама шлёт PaletteChange — без сравнения был бы цикл.
    if (style != styleSheet())
        setStyleSheet(style);
}

// ============================================================
// CardListArea
// ============================================================

CardListArea::CardListArea(QWidget* parent)
    : QScrollArea(parent)
{
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto* host = new QWidget(this);
    auto* hostLayout = new QVBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(4);

    m_cards = new QVBoxLayout();
    m_cards->setContentsMargins(0, 0, 0, 0);
    m_cards->setSpacing(4);
    hostLayout->addLayout(m_cards);

    m_emptyLabel = new QLabel(host);
    m_emptyLabel->setWordWrap(true);
    m_emptyLabel->setContentsMargins(2, 4, 2, 4);
    m_emptyLabel->setVisible(false);
    hostLayout->addWidget(m_emptyLabel);
    hostLayout->addStretch(1);

    setWidget(host);
    changeEvent(nullptr);
}

void CardListArea::setEmptyText(const QString& text)
{
    m_emptyLabel->setText(text);
    cardsChanged();
}

void CardListArea::cardsChanged()
{
    m_emptyLabel->setVisible(m_cards->count() == 0 && !m_emptyLabel->text().isEmpty());
    updateGeometry();
}

void CardListArea::revealLater(QWidget* card)
{
    QPointer<QWidget> guard(card);
    QTimer::singleShot(0, this, [this, guard]() {
        if (guard)
            ensureWidgetVisible(guard, 0, 4);
    });
}

QSize CardListArea::minimumSizeHint() const
{
    QSize hint = QScrollArea::minimumSizeHint();
    if (const QWidget* content = widget()) {
        const int scrollBar = verticalScrollBar() ? verticalScrollBar()->sizeHint().width() : 0;
        hint.setWidth(qMax(hint.width(),
                           content->minimumSizeHint().width() + scrollBar + 2 * frameWidth()));
    }
    return hint;
}

void CardListArea::changeEvent(QEvent* event)
{
    if (event)
        QScrollArea::changeEvent(event);
    if (!event || event->type() == QEvent::PaletteChange)
        m_emptyLabel->setStyleSheet(QStringLiteral("color: %1;")
            .arg(CardFrame::mutedTextColor(palette()).name()));
}
