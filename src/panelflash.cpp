#include "panelflash.h"

#include <QEvent>
#include <QPainter>
#include <QPointer>
#include <QTimer>
#include <QVariant>
#include <QWidget>

namespace {

class FlashOverlay : public QWidget {
public:
    explicit FlashOverlay(QWidget* target)
        : QWidget(target)
    {
        setObjectName(QStringLiteral("panelFlashOverlay"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        target->installEventFilter(this);
        m_timer.setSingleShot(true);
        QObject::connect(&m_timer, &QTimer::timeout, this, [this]() { finish(); });
        follow();
    }

    void restart()
    {
        follow();
        raise();
        show();
        update();
        m_timer.start(PanelFlash::kDurationMs);
    }

    void finish()
    {
        if (QWidget* target = parentWidget())
            target->setProperty(PanelFlash::kProperty, false);
        // Следующая подсветка до удаления этого слоя создаёт новый.
        setObjectName(QString());
        hide();
        deleteLater();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == parentWidget() && (event->type() == QEvent::Resize || event->type() == QEvent::ChildAdded))
            follow();
        return false;
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor c = palette().color(QPalette::Highlight);
        p.setPen(QPen(c, 2));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 3, 3);
        c.setAlpha(28);
        p.fillRect(rect().adjusted(2, 2, -2, -2), c);
    }

private:
    void follow()
    {
        if (QWidget* target = parentWidget()) {
            setGeometry(target->rect());
            raise();
        }
    }

    QTimer m_timer;
};

FlashOverlay* overlayOf(const QWidget* target)
{
    if (!target)
        return nullptr;
    for (QObject* child : target->children())
        if (child->objectName() == QLatin1String("panelFlashOverlay"))
            if (auto* overlay = dynamic_cast<FlashOverlay*>(child))
                return overlay;
    return nullptr;
}

} // namespace

namespace PanelFlash {

void flash(QWidget* target)
{
    if (!target)
        return;
    FlashOverlay* overlay = overlayOf(target);
    if (!overlay)
        overlay = new FlashOverlay(target);
    target->setProperty(kProperty, true);
    overlay->restart();
}

bool isFlashing(const QWidget* target)
{
    return target && target->property(kProperty).toBool();
}

} // namespace PanelFlash
