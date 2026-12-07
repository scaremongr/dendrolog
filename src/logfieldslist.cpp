#include "logfieldslist.h"

#include "cardframe.h"
#include "schemafieldstrip.h"

#include <QAction>
#include <QCheckBox>
#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

constexpr int kMenuValueChars = 28;     // значение в подписи пункта меню
constexpr int kToolTipValueChars = 2000;

// Значение одной строкой: переводы строк и табуляции — пробелами.
QString singleLine(QString value)
{
    for (QChar& c : value) {
        if (c == QLatin1Char('\n') || c == QLatin1Char('\r') || c == QLatin1Char('\t'))
            c = QLatin1Char(' ');
    }
    return value;
}

QString shortened(const QString& value, int limit)
{
    const QString one = singleLine(value).trimmed();
    return one.size() > limit ? one.left(limit - 1) + QChar(0x2026) : one;
}

// Цветная отметка поля: тот же цвет, что у блока в редакторе схем.
class Swatch : public QWidget {
public:
    Swatch(int column, QWidget* parent)
        : QWidget(parent)
        , m_column(column)
    {
        setFixedSize(8, 16);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor fill = SchemaFieldStrip::fieldColor(m_column, palette());
        p.setPen(CardFrame::mixedColor(fill, palette().color(QPalette::Text), 0.35));
        p.setBrush(fill);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 1.5, -0.5, -1.5), 2.0, 2.0);
    }

private:
    int m_column;
};

// Значение поля: одна строка, длинное обрезается справа. Рисует само —
// цвет из палитры при отрисовке.
class ValueLabel : public QWidget {
public:
    explicit ValueLabel(QWidget* parent)
        : QWidget(parent)
    {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setMinimumWidth(24);
    }

    void setValue(const QString& text, bool muted)
    {
        if (m_text == text && m_muted == muted)
            return;
        m_text = text;
        m_muted = muted;
        update();
    }
    QString value() const { return m_text; }

    QSize sizeHint() const override
    {
        return QSize(fontMetrics().horizontalAdvance(m_text) + 4, fontMetrics().height() + 2);
    }
    QSize minimumSizeHint() const override { return QSize(24, fontMetrics().height() + 2); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const QPalette pal = palette();
        p.setPen(m_muted ? CardFrame::mutedTextColor(pal) : pal.color(QPalette::WindowText));
        const QString shown = fontMetrics().elidedText(m_text, Qt::ElideRight, width() - 2);
        p.drawText(rect().adjusted(1, 0, -1, 0), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, shown);
    }

private:
    QString m_text;
    bool m_muted = false;
};

} // namespace

// ---------------------------------------------------------------------------
// Строка поля
// ---------------------------------------------------------------------------

class LogFieldsList::Row : public QWidget {
public:
    Row(LogFieldsList* list, int column, const QString& name)
        : QWidget(list)
        , m_list(list)
        , m_column(column)
    {
        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(4);
        row->addWidget(new Swatch(column, this));
        check = new QCheckBox(name, this);
        check->setObjectName(QStringLiteral("logFieldCheck%1").arg(column));
        check->setToolTip(LogFieldsList::tr("Show this field in the log (Selected fields)"));
        row->addWidget(check);
        value = new ValueLabel(this);
        value->setObjectName(QStringLiteral("logFieldValue%1").arg(column));
        row->addWidget(value, 1);
        more = new QToolButton(this);
        more->setObjectName(QStringLiteral("logFieldMore%1").arg(column));
        more->setIcon(CardFrame::themedIcon(QStringLiteral(":/icons/more.svg")));
        more->setIconSize(QSize(16, 16));
        more->setAutoRaise(true);
        more->setFocusPolicy(Qt::TabFocus);
        more->setToolTip(LogFieldsList::tr("Filter, highlight or copy the value of this field; see all its values"));
        row->addWidget(more);
        QObject::connect(more, &QToolButton::clicked, this, [this]() {
            showMenu(more->mapToGlobal(QPoint(0, more->height())));
        });
    }

    void showMenu(const QPoint& globalPos)
    {
        QMenu* menu = m_list->createMenu(m_column);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(globalPos);
    }

    QCheckBox* check = nullptr;
    ValueLabel* value = nullptr;
    QToolButton* more = nullptr;

protected:
    void contextMenuEvent(QContextMenuEvent* event) override { showMenu(event->globalPos()); }
    void mouseDoubleClickEvent(QMouseEvent*) override { emit m_list->editRequested(m_column); }

private:
    LogFieldsList* m_list;
    int m_column;
};

// ---------------------------------------------------------------------------
// LogFieldsList
// ---------------------------------------------------------------------------

LogFieldsList::LogFieldsList(QWidget* parent)
    : QWidget(parent)
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(2);
    m_rowsLayout = new QVBoxLayout();
    m_rowsLayout->setContentsMargins(0, 0, 0, 0);
    m_rowsLayout->setSpacing(1);
    root->addLayout(m_rowsLayout);
    m_placeholder = new QLabel(this);
    m_placeholder->setObjectName(QStringLiteral("logFieldsPlaceholder"));
    m_placeholder->setWordWrap(true);
    m_placeholder->hide();
    root->addWidget(m_placeholder);
    m_hint = new MutedLabel(QString(), this);
    m_hint->setObjectName(QStringLiteral("logFieldsHint"));
    m_hint->setWordWrap(true);
    m_hint->hide();
    root->addWidget(m_hint);
}

void LogFieldsList::setFields(const QStringList& names)
{
    if (names == m_names && m_rows.size() == names.size())
        return;
    // Прежние отметки переживают перестройку по имени (снять их — до смены
    // имён: строк пока столько, сколько прежних имён).
    const QStringList wasChecked = checked();
    m_names = names;
    rebuild(wasChecked);
}

void LogFieldsList::rebuild(const QStringList& wasChecked)
{
    for (Row* row : std::as_const(m_rows)) {
        m_rowsLayout->removeWidget(row);
        row->hide();
        row->deleteLater();
    }
    m_rows.clear();
    for (int c = 0; c < m_names.size(); ++c) {
        auto* row = new Row(this, c, m_names[c]);
        row->check->setChecked(wasChecked.contains(m_names[c]));
        row->check->setEnabled(m_checkable);
        connect(row->check, &QCheckBox::toggled, this, &LogFieldsList::checkedChanged);
        m_rowsLayout->addWidget(row);
        m_rows.append(row);
    }
    // Значения — в одну колонку: имена одной ширины (длинное имя не отнимает
    // у значений больше трети обычной панели).
    int nameWidth = 0;
    for (const Row* row : std::as_const(m_rows))
        nameWidth = qMax(nameWidth, row->check->sizeHint().width());
    nameWidth = qMin(nameWidth, 170);
    for (Row* row : std::as_const(m_rows))
        row->check->setMinimumWidth(qMin(nameWidth, row->check->sizeHint().width() < nameWidth
                                                         ? nameWidth
                                                         : row->check->sizeHint().width()));
    m_placeholder->setVisible(m_names.isEmpty() && !m_placeholderText.isEmpty());
    setValues(m_values, m_hasLine, m_pending);
}

void LogFieldsList::setChecked(const QStringList& names)
{
    for (int c = 0; c < m_rows.size(); ++c) {
        const QSignalBlocker block(m_rows[c]->check);
        m_rows[c]->check->setChecked(names.contains(m_names[c]));
    }
}

QStringList LogFieldsList::checked() const
{
    QStringList out;
    for (int c = 0; c < m_rows.size(); ++c) {
        if (m_rows[c]->check->isChecked())
            out.append(m_names[c]);
    }
    return out;
}

void LogFieldsList::setCheckable(bool on)
{
    m_checkable = on;
    for (Row* row : std::as_const(m_rows))
        row->check->setEnabled(on);
}

void LogFieldsList::setValues(const QStringList& values, bool hasLine, bool pending)
{
    m_values = values;
    m_hasLine = hasLine;
    m_pending = pending;
    for (int c = 0; c < m_rows.size(); ++c) {
        const QString value = hasLine ? values.value(c) : QString();
        Row* row = m_rows[c];
        if (pending && hasLine) {
            row->value->setValue(tr("…"), true);
            row->value->setToolTip(tr("The fields of this line are being computed"));
        } else {
            row->value->setValue(singleLine(value), false);
            row->value->setToolTip(value.isEmpty()
                                       ? QString()
                                       : tr("%1: %2").arg(m_names[c], value.left(kToolTipValueChars)));
        }
        row->more->setEnabled(true);
    }
    updateHint();
}

void LogFieldsList::setPlaceholder(const QString& text)
{
    m_placeholderText = text;
    m_placeholder->setText(text);
    m_placeholder->setVisible(m_names.isEmpty() && !text.isEmpty());
}

void LogFieldsList::updateHint()
{
    if (m_names.isEmpty()) {
        m_hint->hide();
        return;
    }
    bool any = false;
    for (int c = 0; c < m_names.size(); ++c)
        any = any || !m_values.value(c).isEmpty();
    if (!m_hasLine)
        m_hint->setText(tr("Select a line in the log to see the values of its fields here."));
    else if (m_pending)
        m_hint->setText(tr("Computing the fields of the line…"));
    else if (!any)
        m_hint->setText(tr("The schema does not read this line — it has no fields."));
    m_hint->setVisible(!m_hasLine || m_pending || !any);
}

QCheckBox* LogFieldsList::checkBox(int column) const
{
    return column >= 0 && column < m_rows.size() ? m_rows[column]->check : nullptr;
}

QMenu* LogFieldsList::createMenu(int column)
{
    auto* menu = new QMenu(this);
    if (column < 0 || column >= m_names.size())
        return menu;
    const QString name = m_names[column];
    const QString value = m_hasLine && !m_pending ? m_values.value(column) : QString();
    const QString shown = shortened(value, kMenuValueChars);
    const bool has = !value.trimmed().isEmpty();
    const auto add = [&](const QString& text, const QString& objectName, ValueAction action) {
        QAction* a = menu->addAction(text);
        a->setObjectName(objectName);
        a->setEnabled(has);
        connect(a, &QAction::triggered, this, [this, column, action]() { requestValueAction(column, action); });
        return a;
    };
    if (has) {
        add(tr("Show Only Lines with %1 “%2”").arg(name, shown), QStringLiteral("fieldShowOnly"), ValueAction::ShowOnly);
        add(tr("Hide Lines with %1 “%2”").arg(name, shown), QStringLiteral("fieldHide"), ValueAction::Hide);
        add(tr("Highlight Lines with “%1”").arg(shown), QStringLiteral("fieldHighlight"), ValueAction::Highlight);
        menu->addSeparator();
        add(tr("Copy Value"), QStringLiteral("fieldCopy"), ValueAction::Copy);
    } else {
        QAction* none = menu->addAction(m_hasLine ? tr("This line has no value of %1").arg(name)
                                                  : tr("Select a line in the log first"));
        none->setObjectName(QStringLiteral("fieldNoValue"));
        none->setEnabled(false);
    }
    menu->addSeparator();
    // Что встречается в этом поле и сколько (F-20) — от выбранной строки не
    // зависит.
    QAction* values = menu->addAction(tr("Values…"));
    values->setObjectName(QStringLiteral("fieldValues"));
    values->setToolTip(tr("The most frequent values of %1 among the shown lines").arg(name));
    connect(values, &QAction::triggered, this, [this, column]() { emit valuesRequested(column); });
    QAction* edit = menu->addAction(tr("Edit This Field in the Schema…"));
    edit->setObjectName(QStringLiteral("fieldEdit"));
    connect(edit, &QAction::triggered, this, [this, column]() { emit editRequested(column); });
    return menu;
}

void LogFieldsList::requestValueAction(int column, ValueAction action)
{
    if (column < 0 || column >= m_names.size() || !m_hasLine || m_pending)
        return;
    const QString value = m_values.value(column);
    if (value.trimmed().isEmpty())
        return;
    emit valueActionRequested(m_names[column], value, action);
}
