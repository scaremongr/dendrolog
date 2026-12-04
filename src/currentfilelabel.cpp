#include "currentfilelabel.h"

#include "logmodel.h"
#include "logviewwidget.h"

#include <QDir>
#include <QEvent>
#include <QFontMetrics>

CurrentFileLabel::CurrentFileLabel(QWidget* parent)
    : QLabel(parent)
{
    setObjectName(QStringLiteral("currentFileLabel"));
    setTextFormat(Qt::PlainText);
    setFocusPolicy(Qt::NoFocus);
    hide();
}

void CurrentFileLabel::setTab(LogViewWidget* tab)
{
    if (tab == m_tab && (tab || isHidden()))
        return;
    for (const QMetaObject::Connection& c : std::as_const(m_connections))
        disconnect(c);
    m_connections.clear();
    m_tab = tab;
    if (tab) {
        const auto refreshNow = [this]() { refresh(); };
        m_connections
            << connect(tab, &LogViewWidget::currentRowChanged, this, refreshNow)
            << connect(tab, &LogViewWidget::fileParsingStarted, this, refreshNow)
            << connect(tab, &LogViewWidget::fileParsingFinished, this, refreshNow)
            << connect(tab, &LogViewWidget::fileParsingFailed, this, refreshNow)
            << connect(tab->model(), &LogModel::fileSetChanged, this, refreshNow)
            << connect(tab->model(), &QAbstractItemModel::modelReset, this, refreshNow)
            << connect(tab->model(), &QAbstractItemModel::rowsInserted, this, refreshNow)
            << connect(tab->model(), &QAbstractItemModel::rowsRemoved, this, refreshNow)
            << connect(tab, &QObject::destroyed, this, [this]() {
                   // Как у EncodingIndicator: объект уже не LogViewWidget —
                   // не сравнивать его с QPointer<LogViewWidget>.
                   for (const QMetaObject::Connection& c : std::as_const(m_connections))
                       disconnect(c);
                   m_connections.clear();
                   m_tab.clear();
                   refresh();
               });
    }
    refresh();
}

void CurrentFileLabel::refresh()
{
    LogViewWidget* tab = m_tab;
    const LogFilePtr file = tab && tab->fileCount() > 1 ? tab->currentRowFile() : nullptr;
    m_file = file;
    if (!file) {
        m_name.clear();
        hide();
        return;
    }
    const QString name = file->shortName();   // у сжатого — имя архива (F-2)
    const QString tip = file->nativeDisplayPath();
    if (m_name != name) {
        m_name = name;
        applyText();
    }
    if (toolTip() != tip)
        setToolTip(tip);
    show();
}

void CurrentFileLabel::applyText()
{
    const QFontMetrics fm(font());
    const QString shown = fm.elidedText(m_name, Qt::ElideMiddle, fm.averageCharWidth() * kMaxChars);
    if (text() != shown)
        setText(shown);
}

void CurrentFileLabel::changeEvent(QEvent* event)
{
    QLabel::changeEvent(event);
    if (event->type() == QEvent::FontChange && !m_name.isEmpty())
        applyText();
}
