#include "logtabbar.h"

#include "apptheme.h"

#include <QApplication>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QContextMenuEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>
#include <QStyleOptionTab>

LogTabBar::LogTabBar(QWidget* parent)
    : QTabBar(parent)
{
    // Сами разбираем drag заголовков (merge vs reorder), поэтому встроенное
    // перемещение выключено. Курсор-«рука» — привычный намёк, что вкладку
    // можно тянуть.
    setMovable(false);
    setCursor(Qt::ArrowCursor);
}

void LogTabBar::setTabActivity(int index, Activity activity)
{
    if (index < 0 || index >= count() || tabActivity(index) == activity)
        return;
    setTabData(index, activity == Activity::None ? QVariant() : QVariant(int(activity)));
    update(tabRect(index));
}

LogTabBar::Activity LogTabBar::tabActivity(int index) const
{
    if (index < 0 || index >= count())
        return Activity::None;
    const QVariant data = tabData(index);
    return data.isValid() ? Activity(data.toInt()) : Activity::None;
}

QStyleOptionTab LogTabBar::tabOption(int index) const
{
    QStyleOptionTab opt;
    initStyleOption(&opt, index);
    return opt;
}

QRect LogTabBar::tabTextRect(int index) const
{
    if (index < 0 || index >= count())
        return {};
    const QStyleOptionTab opt = tabOption(index);
    return style()->subElementRect(QStyle::SE_TabBarTabText, &opt, this);
}

QRect LogTabBar::tabIconRect(int index) const
{
    if (index < 0 || index >= count())
        return {};
    const QStyleOptionTab opt = tabOption(index);
    if (opt.icon.isNull())
        return {};
    // Значок стоит слева от текста: стиль отдаёт прямоугольник текста уже
    // за значком и промежутком в 4 px (QCommonStyle, tabLayout).
    const QRect text = style()->subElementRect(QStyle::SE_TabBarTabText, &opt, this);
    QSize size = opt.iconSize;
    if (!size.isValid()) {
        const int extent = style()->pixelMetric(QStyle::PM_SmallIconSize, &opt, this);
        size = QSize(extent, extent);
    }
    return QRect(text.left() - 4 - size.width(), text.center().y() - size.height() / 2,
                 size.width(), size.height());
}

QRect LogTabBar::activityMarkRect(int index) const
{
    if (tabActivity(index) == Activity::None)
        return {};
    const QRect tab = tabRect(index);
    const QStyleOptionTab opt = tabOption(index);
    const QRect text = style()->subElementRect(QStyle::SE_TabBarTabText, &opt, this);
    // Левое поле ярлыка — от края вкладки до кнопки слева, значка или текста.
    int contentLeft = text.left();
    const QRect icon = tabIconRect(index);
    if (!icon.isEmpty())
        contentLeft = qMin(contentLeft, icon.left());
    const QRect button = style()->subElementRect(QStyle::SE_TabBarTabLeftButton, &opt, this);
    if (button.isValid() && !button.isEmpty())
        contentLeft = qMin(contentLeft, button.left());
    const int margin = contentLeft - tab.left();
    // Диаметр — от шрифта (Windows и Linux, HiDPI), не меньше 7 px; в узком
    // поле — по полю (по 1 px с каждой стороны), но не меньше 6.
    int d = qMax(7, fontMetrics().height() * 2 / 5);
    d = qMax(6, qMin(d, margin - 2));
    const int cx = tab.left() + margin / 2;
    const int cy = text.center().y();
    return QRect(cx - d / 2, cy - d / 2, d, d);
}

QColor LogTabBar::activityColor(Activity activity) const
{
    return activity == Activity::Errors ? AppTheme::instance().forLevel(LogLevel::Error)
                                        : palette().color(QPalette::Highlight);
}

void LogTabBar::resetDragState()
{
    m_dragging    = false;
    m_pressIndex  = -1;
    m_mergeTarget = -1;
    m_insertIndex = -1;
}

QRect LogTabBar::renameEditorRect(int index) const
{
    const QRect tab = tabRect(index);
    if (!tab.isValid())
        return {};
    QRect text = tabTextRect(index);
    if (!text.isValid() || text.isEmpty())
        text = tab.adjusted(6, 2, -6, -2);
    const int hintH = m_renameEdit ? m_renameEdit->sizeHint().height() : tab.height() - 2;
    const int h = qBound(18, hintH, qMax(18, tab.height() - 2));
    const int y = tab.top() + (tab.height() - h) / 2;
    const int left = qBound(2, text.left() - 2, qMax(2, width() - 40));
    int right = qMin(width() - 2, qMax(text.right() + 8, left + 120));
    if (QWidget* closeBtn = tabButton(index, QTabBar::RightSide); closeBtn && closeBtn->isVisible()) {
        const int btnLeft = closeBtn->geometry().left() - 2;
        if (btnLeft >= left + 80)
            right = qMin(right, btnLeft);
    }
    if (right <= left + 20)
        right = qMin(width() - 2, left + 80);
    return QRect(left, y, qMax(20, right - left), h);
}

void LogTabBar::beginRenameTab(int index, const QString& initialText)
{
    if (m_renameEdit)
        finishRename(false);
    if (index < 0 || index >= count())
        return;

    auto* edit = new QLineEdit(this);
    edit->setObjectName(QStringLiteral("tabRenameEdit"));
    edit->setFrame(true);
    edit->setPlaceholderText(tr("Auto name"));
    edit->setText(initialText);
    edit->selectAll();
    m_renameEdit = edit;
    m_renameIndex = index;
    edit->setGeometry(renameEditorRect(index));
    edit->installEventFilter(this);
    edit->show();
    edit->raise();
    edit->setFocus(Qt::OtherFocusReason);
}

void LogTabBar::cancelRenameTab()
{
    finishRename(false);
}

void LogTabBar::finishRename(bool commit)
{
    if (m_finishingRename || !m_renameEdit)
        return;
    m_finishingRename = true;
    QPointer<QLineEdit> edit = m_renameEdit;
    const int idx = m_renameIndex;
    const QString text = edit ? edit->text() : QString();
    m_renameEdit.clear();
    m_renameIndex = -1;
    if (edit) {
        edit->removeEventFilter(this);
        edit->setObjectName(QString());
        edit->hide();
        edit->deleteLater();
    }
    m_finishingRename = false;
    if (commit && idx >= 0 && idx < count())
        emit tabRenamed(idx, text);
}

bool LogTabBar::eventFilter(QObject* obj, QEvent* event)
{
    if (obj && obj == m_renameEdit) {
        if (event->type() == QEvent::KeyPress) {
            auto* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Escape) {
                finishRename(false);
                return true;
            }
            if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
                finishRename(true);
                return true;
            }
        } else if (event->type() == QEvent::FocusOut) {
            auto* focus = static_cast<QFocusEvent*>(event);
            if (focus->reason() != Qt::PopupFocusReason)
                finishRename(true);
        }
    }
    return QTabBar::eventFilter(obj, event);
}

void LogTabBar::tabRemoved(int index)
{
    QTabBar::tabRemoved(index);
    if (m_renameEdit)
        finishRename(false);
}

void LogTabBar::tabLayoutChange()
{
    QTabBar::tabLayoutChange();
    if (m_renameEdit) {
        if (m_renameIndex >= 0 && m_renameIndex < count())
            m_renameEdit->setGeometry(renameEditorRect(m_renameIndex));
        else
            finishRename(false);
    }
}

void LogTabBar::mousePressEvent(QMouseEvent* event)
{
    if (m_renameEdit)
        finishRename(true);
    if (event->button() == Qt::LeftButton) {
        m_pressIndex  = tabAt(event->pos());
        m_pressPos    = event->pos();
        m_dragging    = false;
        m_mergeTarget = -1;
        m_insertIndex = -1;
        // Выбор вкладки делаем сами (базовый обработчик не вызываем, чтобы не
        // тянуть его внутреннее состояние перетаскивания).
        if (m_pressIndex >= 0)
            setCurrentIndex(m_pressIndex);
        event->accept();
        return;
    }
    if (event->button() == Qt::MiddleButton) {
        m_middleIndex = tabAt(event->pos());
        event->accept();
        return;
    }
    QTabBar::mousePressEvent(event);
}

void LogTabBar::mouseMoveEvent(QMouseEvent* event)
{
    if (!(event->buttons() & Qt::LeftButton) || m_pressIndex < 0) {
        QTabBar::mouseMoveEvent(event);
        return;
    }

    if (!m_dragging) {
        if ((event->pos() - m_pressPos).manhattanLength()
                < QApplication::startDragDistance())
            return;
        m_dragging = true;
    }

    updateDropTarget(event->pos());
    update();
    event->accept();
}

void LogTabBar::updateDropTarget(const QPoint& pos)
{
    m_mergeTarget = -1;
    m_insertIndex = -1;

    const int n = count();
    if (n == 0)
        return;

    // Курсор над центральной зоной другой вкладки — это объединение.
    const int over = tabAt(pos);
    if (over >= 0 && over != m_pressIndex) {
        const QRect r = tabRect(over);
        const int margin = r.width() * 3 / 10;   // «центральная» зона = средние 40%
        if (pos.x() >= r.left() + margin && pos.x() <= r.right() - margin) {
            m_mergeTarget = over;
            return;
        }
    }

    // Иначе — переупорядочивание: слот вставки = число вкладок, чей центр
    // левее курсора.
    int slot = 0;
    for (int i = 0; i < n; ++i) {
        if (pos.x() > tabRect(i).center().x())
            slot = i + 1;
    }
    m_insertIndex = slot;
}

void LogTabBar::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::MiddleButton) {
        const int idx = tabAt(event->pos());
        if (idx >= 0 && idx == m_middleIndex)
            emit tabCloseRequested(idx);
        m_middleIndex = -1;
        event->accept();
        return;
    }

    if (event->button() == Qt::LeftButton) {
        const bool wasDragging  = m_dragging;
        const int  from         = m_pressIndex;
        const int  mergeTarget  = m_mergeTarget;
        const int  insertIndex  = m_insertIndex;
        resetDragState();
        update();

        if (wasDragging && from >= 0) {
            if (mergeTarget >= 0 && mergeTarget != from) {
                emit mergeTabsRequested(from, mergeTarget);
            } else if (insertIndex >= 0) {
                // insertIndex — позиция в исходной нумерации; после «изъятия»
                // перетаскиваемой вкладки цель слева сдвигается на единицу.
                const int to = (from < insertIndex) ? insertIndex - 1 : insertIndex;
                if (to != from && to >= 0 && to < count())
                    moveTab(from, to);   // QTabWidget синхронизирует страницы
            }
        }
        event->accept();
        return;
    }

    QTabBar::mouseReleaseEvent(event);
}

void LogTabBar::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        const int idx = tabAt(event->pos());
        if (idx >= 0) {
            for (QTabBar::ButtonPosition side : { QTabBar::LeftSide, QTabBar::RightSide }) {
                if (QWidget* btn = tabButton(idx, side); btn && btn->isVisible()) {
                    if (btn->geometry().contains(event->pos())) {
                        QTabBar::mouseDoubleClickEvent(event);
                        return;
                    }
                }
            }
            resetDragState();
            emit tabRenameRequested(idx);
            event->accept();
            return;
        }
    }
    QTabBar::mouseDoubleClickEvent(event);
}

void LogTabBar::contextMenuEvent(QContextMenuEvent* event)
{
    if (m_renameEdit)
        finishRename(true);
    const int idx = tabAt(event->pos());
    if (idx >= 0) {
        emit tabContextMenuRequested(idx, event->globalPos());
        event->accept();
        return;
    }
    QTabBar::contextMenuEvent(event);
}

void LogTabBar::paintEvent(QPaintEvent* event)
{
    QTabBar::paintEvent(event);

    QPainter p(this);
    // Отметки активности (U-50) — в левом поле ярлыка, без обводки: точка
    // не заходит ни на значок, ни на текст, и рамка её не уменьшает.
    for (int i = 0; i < count(); ++i) {
        const QRect r = activityMarkRect(i);
        if (r.isEmpty() || !r.intersects(event->rect()))
            continue;
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(activityColor(tabActivity(i)));
        p.drawEllipse(QRectF(r));
        p.restore();
    }

    if (!m_dragging)
        return;

    const QColor accent = palette().color(QPalette::Highlight);

    if (m_mergeTarget >= 0) {
        // Объединение — подсветить целевую вкладку рамкой + лёгкой заливкой.
        const QRect r = tabRect(m_mergeTarget).adjusted(1, 1, -2, -1);
        QColor fill = accent;
        fill.setAlpha(60);
        p.fillRect(r, fill);
        p.setPen(QPen(accent, 2));
        p.drawRect(r);
    } else if (m_insertIndex >= 0) {
        // Переупорядочивание — вертикальная линия-вставка в слоте.
        const int n = count();
        int x;
        if (m_insertIndex >= n)
            x = tabRect(n - 1).right();
        else
            x = tabRect(m_insertIndex).left();
        p.setPen(QPen(accent, 2));
        p.drawLine(x, 0, x, height());
    }
}
