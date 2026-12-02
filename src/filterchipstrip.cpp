#include "filterchipstrip.h"

#include "cardframe.h"

#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>

struct FilterChipStrip::Metrics {
    QFont font;
    QFont bold;
    int height = 0;       // высота чипа
    int pad = 0;          // поле слева и справа внутри чипа
    int gap = 0;          // между чипами
    int closeSize = 0;    // квадрат крестика
    int innerGap = 0;     // между подписью и значением, значением и крестиком
};

namespace {
constexpr int kLevelCount = 4;   // ступени сжатия Toolbar: 0..3
}

FilterChipStrip::FilterChipStrip(Mode mode, QWidget* parent)
    : QWidget(parent)
    , m_mode(mode)
{
    setObjectName(mode == Mode::Toolbar ? QStringLiteral("filterChipStrip")
                                        : QStringLiteral("filterNoticeChips"));
    setMouseTracking(true);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::NoFocus);
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    if (mode == Mode::Notice) {
        policy = QSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        policy.setHeightForWidth(true);
    }
    setSizePolicy(policy);
    m_summary = FilterSummary::of(nullptr);
    relayout();
}

void FilterChipStrip::setSummary(const FilterSummary& summary)
{
    // На каждый батч загрузки: раскладку тулбара трогаем, только если
    // сменился нужный размер.
    const QSize before = sizeHint();
    m_summary = summary;
    m_hover = m_pressed = -1;
    if (sizeHint() != before)
        updateGeometry();
    relayout();
    update();
}

FilterChipStrip::Metrics FilterChipStrip::metrics() const
{
    Metrics m;
    m.font = font();
    m.bold = font();
    m.bold.setBold(true);
    const QFontMetrics fm(m.font);
    m.height = fm.height() + qMax(4, fm.height() / 3);
    m.pad = qMax(5, fm.height() / 2);
    m.gap = qMax(4, fm.height() / 3);
    m.closeSize = qMax(10, fm.height() - 2);
    m.innerGap = qMax(3, fm.height() / 4);
    return m;
}

FilterChipStrip::Style FilterChipStrip::styleOf(const FilterSummary::Chip& chip) const
{
    if (!chip.active)
        return Style::Muted;
    if (m_summary.paused && chip.hidesLines)
        return Style::Paused;
    if (chip.hidesLines || chip.hidesText)
        return Style::Accent;
    return Style::Neutral;   // маркеры строк ничего не скрывают
}

// Ступени Toolbar: 0 — подпись и все чипы целиком; 1 — без неактивных;
// 2 — короткая подпись строк; 3 — активные чипы без значения.
QVector<FilterChipStrip::Item> FilterChipStrip::itemsFor(int level) const
{
    QVector<Item> items;
    if (m_mode == Mode::Toolbar) {
        Item count;
        count.kind = -1;
        count.label = m_summary.countText(level >= 2);
        const bool loud = !m_summary.filtering && !m_summary.paused && m_summary.shown < m_summary.total;
        count.style = loud ? Style::Accent : Style::Muted;
        items << count;
    }
    for (const FilterSummary::Chip& chip : m_summary.chips) {
        if (m_mode == Mode::Notice && !(chip.active && chip.hidesLines))
            continue;
        if (m_mode == Mode::Toolbar && level >= 1 && !chip.active)
            continue;
        Item it;
        it.kind = int(chip.kind);
        it.label = chip.label;
        if (chip.active && level < 3)
            it.value = chip.value;
        it.style = styleOf(chip);
        items << it;
    }
    return items;
}

int FilterChipStrip::rowWidth(const QVector<Item>& items) const
{
    const Metrics m = metrics();
    const QFontMetrics fm(m.font), fb(m.bold);
    int w = 0;
    for (const Item& it : items) {
        if (w > 0)
            w += m.gap;
        if (it.kind < 0) {
            w += (it.style == Style::Accent ? fb : fm).horizontalAdvance(it.label) + m.pad;
            continue;
        }
        int chip = m.pad + fm.horizontalAdvance(it.label);
        if (!it.value.isEmpty())
            chip += m.innerGap + fb.horizontalAdvance(it.value);
        const bool closable = it.style == Style::Accent || it.style == Style::Neutral;
        chip += closable ? m.innerGap + m.closeSize + m.pad / 2 : m.pad;
        w += chip;
    }
    return w;
}

int FilterChipStrip::layoutItems(QVector<Item>& items, int width) const
{
    const Metrics m = metrics();
    const QFontMetrics fm(m.font), fb(m.bold);
    int x = 0, y = 0;
    const int rowHeight = m.height;
    for (Item& it : items) {
        int w;
        if (it.kind < 0) {
            w = (it.style == Style::Accent ? fb : fm).horizontalAdvance(it.label) + m.pad;
        } else {
            w = m.pad + fm.horizontalAdvance(it.label);
            if (!it.value.isEmpty())
                w += m.innerGap + fb.horizontalAdvance(it.value);
            const bool closable = it.style == Style::Accent || it.style == Style::Neutral;
            w += closable ? m.innerGap + m.closeSize + m.pad / 2 : m.pad;
        }
        if (x > 0 && x + m.gap + w > width && m_mode == Mode::Notice) {
            x = 0;
            y += rowHeight + m.gap;
        }
        const int left = x > 0 ? x + m.gap : x;
        it.rect = QRect(left, y, w, rowHeight);
        const bool closable = it.kind >= 0 && (it.style == Style::Accent || it.style == Style::Neutral);
        if (closable)
            it.close = QRect(it.rect.right() - m.pad / 2 - m.closeSize + 1,
                             y + (rowHeight - m.closeSize) / 2, m.closeSize, m.closeSize);
        else
            it.close = QRect();
        x = left + w;
    }
    return items.isEmpty() ? 0 : y + rowHeight;
}

void FilterChipStrip::relayout()
{
    const int width = this->width();
    if (m_mode == Mode::Notice) {
        m_level = 0;
        m_items = itemsFor(0);
        layoutItems(m_items, qMax(1, width));
        return;
    }
    int level = 0;
    for (; level < kLevelCount - 1; ++level)
        if (rowWidth(itemsFor(level)) <= width)
            break;
    m_level = level;
    m_items = itemsFor(level);
    layoutItems(m_items, width);
    // Не влезло и на последней ступени: чипы, вылезающие за край, не рисуются.
    QVector<Item> fitting;
    for (const Item& it : std::as_const(m_items))
        if (it.rect.right() < width || it.kind < 0)
            fitting << it;
    m_items = fitting;
    const int top = (height() - metrics().height) / 2;
    for (Item& it : m_items) {
        it.rect.translate(0, top);
        if (!it.close.isEmpty())
            it.close.translate(0, top);
    }
}

QSize FilterChipStrip::sizeHint() const
{
    const Metrics m = metrics();
    if (m_mode == Mode::Notice) {
        QVector<Item> items = itemsFor(0);
        const int w = rowWidth(items);
        return QSize(w, layoutItems(items, w));
    }
    return QSize(rowWidth(itemsFor(0)) + 2, m.height + 2);
}

QSize FilterChipStrip::minimumSizeHint() const
{
    const Metrics m = metrics();
    if (m_mode == Mode::Notice) {
        // Самый широкий чип.
        int w = 0;
        for (const Item& it : itemsFor(0))
            w = qMax(w, rowWidth({it}));
        return QSize(w, m.height);
    }
    // Короткая подпись строк и первый активный чип без значения.
    QVector<Item> items = itemsFor(kLevelCount - 1);
    if (items.size() > 2)
        items.resize(2);
    return QSize(rowWidth(items) + 2, m.height + 2);
}

int FilterChipStrip::heightForWidth(int width) const
{
    if (m_mode != Mode::Notice)
        return QWidget::heightForWidth(width);
    QVector<Item> items = itemsFor(0);
    return layoutItems(items, qMax(1, width));
}

QRect FilterChipStrip::chipRect(Kind kind) const
{
    for (const Item& it : m_items)
        if (it.kind == int(kind))
            return it.rect;
    return QRect();
}

QRect FilterChipStrip::closeRect(Kind kind) const
{
    for (const Item& it : m_items)
        if (it.kind == int(kind))
            return it.close;
    return QRect();
}

QRect FilterChipStrip::countRect() const
{
    for (const Item& it : m_items)
        if (it.kind < 0)
            return it.rect;
    return QRect();
}

int FilterChipStrip::hitItem(const QPoint& pos, bool* onClose) const
{
    *onClose = false;
    for (int i = 0; i < m_items.size(); ++i) {
        const Item& it = m_items[i];
        if (it.kind < 0 || !it.rect.contains(pos))
            continue;
        *onClose = !it.close.isEmpty() && it.close.adjusted(-2, -2, 2, 2).contains(pos);
        return i;
    }
    return -1;
}

bool FilterChipStrip::event(QEvent* event)
{
    if (event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        for (const Item& it : std::as_const(m_items)) {
            if (!it.rect.contains(help->pos()))
                continue;
            QString tip;
            if (it.kind < 0) {
                tip = m_summary.countToolTip();
                QStringList active;
                for (const FilterSummary::Chip& c : m_summary.chips)
                    if (c.active)
                        active << (c.value.isEmpty() ? c.label : c.label + QLatin1Char(' ') + c.value);
                if (!active.isEmpty())
                    tip += QStringLiteral("\nActive: ") + active.join(QStringLiteral(", "));
            } else {
                tip = m_summary.chip(Kind(it.kind)).toolTip;
            }
            QToolTip::showText(help->globalPos(), tip, this, it.rect);
            return true;
        }
        QToolTip::hideText();
        event->ignore();
        return true;
    }
    return QWidget::event(event);
}

void FilterChipStrip::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette& pal = palette();
    const Metrics m = metrics();
    const QColor text = pal.color(QPalette::WindowText);
    const QColor muted = CardFrame::mutedTextColor(pal);
    const QColor mutedBorder = CardFrame::mutedBorderColor(pal);
    const QColor accent = pal.color(QPalette::Highlight);
    const QColor base = pal.color(QPalette::Base);

    for (int i = 0; i < m_items.size(); ++i) {
        const Item& it = m_items[i];
        const bool hover = i == m_hover;
        if (it.kind < 0) {
            p.setFont(it.style == Style::Accent ? m.bold : m.font);
            p.setPen(it.style == Style::Accent ? text : muted);
            p.drawText(it.rect.adjusted(0, 0, -m.pad, 0), Qt::AlignLeft | Qt::AlignVCenter, it.label);
            continue;
        }
        const QRectF r = QRectF(it.rect).adjusted(0.5, 0.5, -0.5, -0.5);
        const qreal radius = r.height() / 2;
        QColor fill = Qt::transparent;
        QPen border(Qt::NoPen);
        QColor fg = text;
        switch (it.style) {
        case Style::Accent:
            fill = CardFrame::mixedColor(accent, base, hover && !m_hoverClose ? 0.68 : 0.8);
            border = QPen(accent, 1);
            break;
        case Style::Neutral:
            if (hover && !m_hoverClose)
                fill = CardFrame::mixedColor(mutedBorder, base, 0.7);
            border = QPen(mutedBorder, 1);
            break;
        case Style::Paused:
            border = QPen(mutedBorder, 1, Qt::DashLine);
            fg = muted;
            break;
        case Style::Muted:
            fg = muted;
            if (hover)
                border = QPen(mutedBorder, 1);
            break;
        }
        QPainterPath path;
        path.addRoundedRect(r, radius, radius);
        if (fill.alpha() > 0)
            p.fillPath(path, fill);
        if (border.style() != Qt::NoPen) {
            p.setPen(border);
            p.drawPath(path);
        }
        int x = it.rect.left() + m.pad;
        const QFontMetrics fm(m.font), fb(m.bold);
        p.setPen(fg);
        p.setFont(m.font);
        const int labelW = fm.horizontalAdvance(it.label);
        p.drawText(QRect(x, it.rect.top(), labelW + 1, it.rect.height()), Qt::AlignLeft | Qt::AlignVCenter, it.label);
        x += labelW;
        if (!it.value.isEmpty()) {
            x += m.innerGap;
            p.setFont(m.bold);
            const int valueW = fb.horizontalAdvance(it.value);
            p.drawText(QRect(x, it.rect.top(), valueW + 1, it.rect.height()), Qt::AlignLeft | Qt::AlignVCenter, it.value);
        }
        if (!it.close.isEmpty()) {
            const QRectF c = QRectF(it.close);
            if (hover && m_hoverClose) {
                p.setPen(Qt::NoPen);
                p.setBrush(it.style == Style::Accent ? CardFrame::mixedColor(accent, base, 0.5)
                                                     : CardFrame::mixedColor(mutedBorder, base, 0.4));
                p.drawEllipse(c);
                p.setBrush(Qt::NoBrush);
            }
            const qreal inset = c.width() * 0.3;
            p.setPen(QPen(fg, 1.4, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(c.left() + inset, c.top() + inset), QPointF(c.right() - inset, c.bottom() - inset));
            p.drawLine(QPointF(c.right() - inset, c.top() + inset), QPointF(c.left() + inset, c.bottom() - inset));
        }
    }
}

void FilterChipStrip::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    relayout();
}

void FilterChipStrip::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
        updateGeometry();
        relayout();
    }
    if (event->type() == QEvent::PaletteChange)
        update();
}

void FilterChipStrip::mouseMoveEvent(QMouseEvent* event)
{
    bool onClose = false;
    const int hit = hitItem(event->position().toPoint(), &onClose);
    if (hit != m_hover || onClose != m_hoverClose) {
        m_hover = hit;
        m_hoverClose = onClose;
        setCursor(hit >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void FilterChipStrip::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    m_pressed = hitItem(event->position().toPoint(), &m_pressedClose);
    event->accept();
}

void FilterChipStrip::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || m_pressed < 0) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    bool onClose = false;
    const int hit = hitItem(event->position().toPoint(), &onClose);
    const int pressed = m_pressed;
    const bool pressedClose = m_pressedClose;
    m_pressed = -1;
    if (hit != pressed || onClose != pressedClose || hit >= m_items.size())
        return;
    const Kind kind = Kind(m_items[hit].kind);
    if (onClose)
        emit closeClicked(kind);
    else
        emit chipClicked(kind);
}

void FilterChipStrip::leaveEvent(QEvent* event)
{
    if (m_hover >= 0) {
        m_hover = -1;
        update();
    }
    QWidget::leaveEvent(event);
}
