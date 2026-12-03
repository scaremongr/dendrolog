#include "filteremptynotice.h"

#include "cardframe.h"
#include "filterchipstrip.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

FilterEmptyNotice::FilterEmptyNotice(QAbstractScrollArea* view)
    : QFrame(view)
    , m_view(view)
{
    setObjectName(QStringLiteral("filterEmptyNotice"));
    setAttribute(Qt::WA_NoSystemBackground);
    applyInterfaceFont();

    auto* layout = new QVBoxLayout(this);
    m_title = new QLabel(tr("No lines match the filters of this tab"), this);
    m_title->setObjectName(QStringLiteral("filterEmptyTitle"));
    QFont bold = m_title->font();
    bold.setBold(true);
    m_title->setFont(bold);
    m_title->setWordWrap(true);
    layout->addWidget(m_title);

    m_text = new MutedLabel(QString(), this);
    m_text->setObjectName(QStringLiteral("filterEmptyText"));
    m_text->setWordWrap(true);
    layout->addWidget(m_text);

    m_chips = new FilterChipStrip(FilterChipStrip::Mode::Notice, this);
    layout->addWidget(m_chips);

    auto* row = new QHBoxLayout;
    row->addStretch(1);
    m_reset = new QPushButton(tr("Reset Filters"), this);
    m_reset->setObjectName(QStringLiteral("filterEmptyReset"));
    m_reset->setToolTip(tr("Turn off the level, time, text and file filters of this tab"));
    row->addWidget(m_reset);
    layout->addLayout(row);

    connect(m_chips, &FilterChipStrip::chipClicked, this, &FilterEmptyNotice::chipClicked);
    connect(m_chips, &FilterChipStrip::closeClicked, this, &FilterEmptyNotice::closeClicked);
    connect(m_reset, &QPushButton::clicked, this, &FilterEmptyNotice::resetRequested);

    view->installEventFilter(this);
    hide();
}

void FilterEmptyNotice::setSummary(const FilterSummary& summary)
{
    const qint64 hidden = summary.hiddenLines();
    m_text->setText(hidden == 1
        ? tr("The only line is hidden by:")
        : tr("All %1 lines are hidden by:").arg(FilterSummary::number(hidden)));
    m_chips->setSummary(summary);
    place();
}

void FilterEmptyNotice::applyInterfaceFont()
{
    // Надпись — дочерний виджет view и унаследовала бы его МОНОШИРИННЫЙ шрифт
    // лога (и его смену в Settings). Шрифт интерфейса ставится явно со всеми
    // свойствами: QWidget::setFont дополняет неразрешённые свойства шрифтом
    // родителя, а у QApplication::font() маска разрешения пустая.
    QFont f = QApplication::font();
    f.setResolveMask(QFont::AllPropertiesResolved);
    setFont(f);
}

void FilterEmptyNotice::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::ApplicationFontChange)
        applyInterfaceFont();
    QFrame::changeEvent(event);
}

bool FilterEmptyNotice::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_view && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest))
        place();
    return QFrame::eventFilter(watched, event);
}

void FilterEmptyNotice::place()
{
    if (!m_view)
        return;
    const QRect area = m_view->viewport()->geometry();
    const int margin = 16;
    const int width = qMax(minimumSizeHint().width(), qMin(area.width() - 2 * margin, 480));
    const int height = layout()->hasHeightForWidth() ? layout()->totalHeightForWidth(width)
                                                      : sizeHint().height();
    const int x = area.left() + qMax(0, (area.width() - width) / 2);
    const int y = area.top() + qMax(0, qMin(area.height() / 4, area.height() - height));
    setGeometry(x, y, width, height);
    raise();
}

void FilterEmptyNotice::paintEvent(QPaintEvent* event)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette& pal = palette();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath path;
    path.addRoundedRect(r, 6, 6);
    p.fillPath(path, pal.color(QPalette::Window));
    p.setPen(QPen(CardFrame::mutedBorderColor(pal), 1));
    p.drawPath(path);
    QFrame::paintEvent(event);
}
