#include "filelegend.h"

#include "LogListView.h"
#include "appsettings.h"
#include "apptheme.h"
#include "logmodel.h"
#include "quicksearch.h"
#include "shortcount.h"

#include <memory>
#include <utility>
#include <QAbstractListModel>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QStyledItemDelegate>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>

namespace {
constexpr int kMarginX = 6;
constexpr int kMarginY = 3;
constexpr int kChipGap = 6;
constexpr int kChipPadX = 6;
constexpr int kSwatch = 10;
constexpr int kSwatchGap = 5;
constexpr int kCountGap = 6;
constexpr qreal kHiddenOpacity = 0.45;   // скрытый файл — приглушён (чип и строка списка)
}

FileLegend::FileLegend(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("fileLegend"));
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setFocusPolicy(Qt::NoFocus);
    setCursor(Qt::PointingHandCursor);
    connect(&AppSettings::instance(), &AppSettings::settingsChanged, this, [this]() {
        const bool show = shouldShow();
        if (!show && m_popup)
            m_popup->close();
        emit visibilityWanted(show);
    });
    m_fileJump = new QuickSearch(this);
    connect(m_fileJump, &QuickSearch::finished, this,
            [this](int row) { finishFileJump(row, /*background=*/true); });
    connect(m_fileJump, &QuickSearch::progress, this, [this](int percent) {
        emit statusMessage(tr("Looking for a line of %1… %2%").arg(m_fileJumpName).arg(percent));
    });
    // Модель перестроилась посреди скана (фильтр, полная перезагрузка, порция
    // загрузки слитой индексной вкладки — reset на батч): номер из снапшота
    // ничего не значит. Пользователь ничего не делал — ищем заново от того же
    // выбора, как F3 (на загружающейся вкладке «нажмите ещё раз» упиралось бы
    // в следующий reset); сделал — он главнее, молча.
    connect(m_fileJump, &QuickSearch::invalidated, this, [this]() {
        if (!m_view || m_view->userActionCount() != m_fileJumpUserActions)
            return;
        for (const Chip& chip : std::as_const(m_chips)) {
            if (chip.file == m_fileJumpFile) {
                startFileJump(m_fileJumpFile, m_fileJumpForward);
                return;
            }
        }
        emit statusMessage(tr("%1 has no lines shown in this tab.").arg(m_fileJumpName));
    });
}

FileLegend::~FileLegend()
{
    // Список — дочернее окно и читает m_chips: удалить его, пока члены живы
    // (~QWidget удалял бы детей уже после них).
    delete m_popup.data();
}

void FileLegend::setModel(LogModel* model)
{
    m_fileJump->cancel();
    disconnect(m_setConnection);
    disconnect(m_linesConnection);
    disconnect(m_filterConnection);
    m_model = model;
    if (model) {
        m_setConnection = connect(model, &LogModel::fileSetChanged, this, &FileLegend::rebuild);
        m_linesConnection = connect(model, &LogModel::fileLinesChanged, this, &FileLegend::updateCounts);
        // Скрытый файл — другой вид чипа; число на чипе от фильтров не зависит.
        m_filterConnection = connect(model, &LogModel::filterSettingsChanged, this, &FileLegend::onFilterChanged);
    }
    rebuild();
}

bool FileLegend::shouldShow() const
{
    return m_model && m_chips.size() >= 2
        && AppSettings::instance().fileLabelMode() != FileLabelMode::Hidden;
}

void FileLegend::rebuild()
{
    m_chips.clear();
    if (m_model) {
        for (const LogModel::LabeledFile& f : m_model->labeledFiles()) {
            Chip chip;
            chip.file = f.file.get();
            chip.name = f.file->shortName();
            chip.path = f.file->nativeDisplayPath();
            chip.filePath = f.file->filePath;
            chip.colorOrdinal = f.colorOrdinal;
            chip.lines = f.lines;
            m_chips.append(chip);
            m_chips.last().count = countText(m_chips.last());
        }
    }
    measureNames();
    relayout();
    updateGeometry();
    const bool show = shouldShow();
    if (m_popup) {
        if (show)
            m_popup->refresh();
        else
            m_popup->close();
    }
    emit visibilityWanted(show);
}

void FileLegend::measureNames()
{
    const QFontMetrics fm(font());
    for (Chip& chip : m_chips)
        chip.nameWidth = fm.horizontalAdvance(chip.name);
}

void FileLegend::relayout()
{
    const Layout l = layoutChips(width(), &m_chips);
    m_shown = l.shown;
    m_moreRect = l.more;
    if (l.height != height())
        updateGeometry();
    update();
}

void FileLegend::updateCounts()
{
    if (!m_model)
        return;
    const QVector<LogModel::LabeledFile>& files = m_model->labeledFiles();
    if (files.size() != m_chips.size()) {
        rebuild();
        return;
    }
    for (int i = 0; i < files.size(); ++i) {
        m_chips[i].lines = files[i].lines;
        m_chips[i].count = countText(m_chips[i]);
    }
    // Ширина чипа от числа не зависит (под число — постоянное место), так
    // что раскладка не меняется: легенда не «скачет» на дозаписи.
    update();
    if (m_popup)
        m_popup->updateRows();
}

void FileLegend::onFilterChanged()
{
    update();
    if (m_popup)
        m_popup->updateRows();
}

QString FileLegend::countText(const Chip& chip) const
{
    // Всегда — сколько строк файла во вкладке, при любых фильтрах: скрытый
    // файл показывал бы «0 / N», а это ничего не сообщает.
    return ShortCount::format(chip.lines, 100000, true);
}

bool FileLegend::isChipHidden(int chip) const
{
    return m_model && chip >= 0 && chip < m_chips.size()
        && m_model->hiddenFiles().contains(m_chips[chip].filePath);
}

bool FileLegend::toggleFile(int chip, bool only)
{
    if (!m_model || chip < 0 || chip >= m_chips.size())
        return false;
    const QString path = m_chips[chip].filePath;
    QSet<QString> all;
    for (const Chip& c : std::as_const(m_chips))
        all.insert(c.filePath);
    // Скрытые пути без чипа (файл ещё не прислал строк — восстановленный
    // снимок посреди загрузки) щелчок по другому чипу не трогает.
    const QSet<QString> unchipped = m_model->hiddenFiles() - all;
    QSet<QString> hidden = m_model->hiddenFiles() & all;
    if (only) {
        QSet<QString> others = all;
        others.remove(path);
        // Уже «только этот» — повторный Ctrl+щелчок возвращает все.
        hidden = (hidden == others) ? QSet<QString>() : others;
    } else if (hidden.contains(path)) {
        hidden.remove(path);
    } else {
        // Последний файл, у которого есть строки, не скрывается: файл без
        // строк (удалён, усечён — чип остаётся) вид не держит.
        if (m_chips[chip].lines > 0) {
            bool otherVisible = false;
            for (const Chip& c : std::as_const(m_chips))
                if (c.filePath != path && c.lines > 0 && !hidden.contains(c.filePath))
                    otherVisible = true;
            if (!otherVisible)
                return false;
        }
        hidden.insert(path);
    }
    hidden |= unchipped;
    if (hidden == m_model->hiddenFiles())
        return false;
    m_model->setHiddenFiles(hidden);
    update();
    return true;
}

bool FileLegend::showAllFiles()
{
    if (!m_model || m_model->hiddenFiles().isEmpty())
        return false;
    m_model->setHiddenFiles({});
    update();
    return true;
}

void FileLegend::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        const int i = chipAt(event->pos());
        m_pressedFile = i >= 0 ? m_chips[i].filePath : QString();
        m_morePressed = i < 0 && m_moreRect.contains(event->pos());
        return;
    }
    QWidget::mousePressEvent(event);
}

void FileLegend::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        // Щелчок — нажатие и отпускание на одном чипе.
        const int i = chipAt(event->pos());
        const QString pressed = std::exchange(m_pressedFile, QString());
        const bool morePressed = std::exchange(m_morePressed, false);
        if (i >= 0 && m_chips[i].filePath == pressed
            && toggleFile(i, event->modifiers() & Qt::ControlModifier))
            event->accept();
        else if (i < 0 && morePressed && m_moreRect.contains(event->pos()))
            openFileList();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

int FileLegend::chipWidth(const Chip& chip) const
{
    // Под число — место самого широкого («99,999»; сокращённые короче).
    return kChipPadX + kSwatch + kSwatchGap + chip.nameWidth + kCountGap + countFieldWidth() + kChipPadX;
}

int FileLegend::countFieldWidth() const
{
    return QFontMetrics(font()).horizontalAdvance(QStringLiteral("99,999"));
}

int FileLegend::overflowWidth() const
{
    // Под самые длинные числа этого набора: «+N more · K hidden ▾» не меняет
    // ширину ни со скрытием файла, ни с дозаписью — раскладка не «скачет».
    const QString widest = QString(QString::number(m_chips.size()).size(), QLatin1Char('9'));
    const QString text = tr("+%1 more").arg(widest) + tr(" · %1 hidden").arg(widest) + QStringLiteral(" ▾");
    return kChipPadX + QFontMetrics(font()).horizontalAdvance(text) + kChipPadX;
}

int FileLegend::hiddenAmongOverflow() const
{
    if (!m_model || m_model->hiddenFiles().isEmpty())
        return 0;
    int n = 0;
    for (int i = m_shown; i < m_chips.size(); ++i)
        n += m_model->hiddenFiles().contains(m_chips[i].filePath);
    return n;
}

QString FileLegend::overflowText() const
{
    if (overflowCount() <= 0)
        return QString();
    QString text = tr("+%1 more").arg(overflowCount());
    if (const int hidden = hiddenAmongOverflow())
        text += tr(" · %1 hidden").arg(hidden);
    return text + QStringLiteral(" ▾");
}

FileLegend::Layout FileLegend::layoutChips(int width, QVector<Chip>* chips) const
{
    Layout out;
    const int n = int(m_chips.size());
    if (n == 0)
        return out;
    const int chipHeight = QFontMetrics(font()).height() + 4;
    const int right = qMax(width - kMarginX, kMarginX + 1);
    const int avail = right - kMarginX;
    // Чип шире ряда — по ширине ряда, имя сокращается при отрисовке.
    const auto widthOf = [&](int i) { return qMin(chipWidth(m_chips[i]), avail); };
    const auto rowTop = [&](int row) { return kMarginY + row * (chipHeight + kMarginY); };

    // Помещаются все в kMaxRows рядов — вид прежний.
    int x = kMarginX;
    int row = 0;
    bool fits = true;
    for (int i = 0; i < n && fits; ++i) {
        const int w = widthOf(i);
        if (x > kMarginX && x + w > right) {
            ++row;
            x = kMarginX;
            fits = row < kMaxRows;
        }
        if (fits && chips)
            (*chips)[i].rect = QRect(x, rowTop(row), w, chipHeight);
        x += w + kChipGap;
    }
    if (fits) {
        out.shown = n;
        out.height = rowTop(row) + chipHeight + kMarginY;
        return out;
    }

    // Нет — первые по порядку, сколько влезает, и в последнем ряду после них
    // место под «+N more».
    const int moreWidth = qMin(overflowWidth(), avail);
    x = kMarginX;
    row = 0;
    int shown = 0;
    for (; shown < n; ++shown) {
        const int w = widthOf(shown);
        if (x > kMarginX && x + w > right) {
            if (row == kMaxRows - 1)
                break;
            ++row;
            x = kMarginX;
        }
        if (row == kMaxRows - 1 && x + w + kChipGap + moreWidth > right)
            break;
        if (chips)
            (*chips)[shown].rect = QRect(x, rowTop(row), w, chipHeight);
        x += w + kChipGap;
    }
    if (chips)
        for (int i = shown; i < n; ++i)
            (*chips)[i].rect = QRect();
    out.shown = shown;
    out.more = QRect(x, rowTop(row), moreWidth, chipHeight);
    out.height = rowTop(row) + chipHeight + kMarginY;
    return out;
}

int FileLegend::heightForWidth(int width) const
{
    return layoutChips(width, nullptr).height;
}

QSize FileLegend::sizeHint() const
{
    const int w = width() > 0 ? width() : 400;
    return QSize(w, heightForWidth(w));
}

QSize FileLegend::minimumSizeHint() const
{
    return QSize(0, heightForWidth(width() > 0 ? width() : 400));
}

void FileLegend::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    relayout();
}

QRect FileLegend::chipRect(int i) const
{
    return i >= 0 && i < m_chips.size() ? m_chips[i].rect : QRect();
}

QString FileLegend::chipText(int i) const
{
    return i >= 0 && i < m_chips.size() ? m_chips[i].name + QLatin1Char(' ') + m_chips[i].count : QString();
}

const LogFile* FileLegend::chipFile(int i) const
{
    return i >= 0 && i < m_chips.size() ? m_chips[i].file : nullptr;
}

int FileLegend::chipAt(const QPoint& pos) const
{
    for (int i = 0; i < m_shown && i < m_chips.size(); ++i)
        if (m_chips[i].rect.contains(pos))
            return i;
    return -1;
}

void FileLegend::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QPalette& pal = palette();
    const QFontMetrics fm(font());
    const QColor border = AppTheme::wrapRail(pal);
    const int fixed = kChipPadX + kSwatch + kSwatchGap + kCountGap + countFieldWidth() + kChipPadX;
    for (int i = 0; i < m_shown && i < m_chips.size(); ++i) {
        const Chip& chip = m_chips[i];
        const QRectF r = QRectF(chip.rect).adjusted(0.5, 0.5, -0.5, -0.5);
        const bool hidden = m_model && m_model->hiddenFiles().contains(chip.filePath);
        p.setOpacity(hidden ? kHiddenOpacity : 1.0);   // скрытый файл — приглушён
        p.setPen(border);
        p.setBrush(pal.color(QPalette::Base));
        p.drawRoundedRect(r, 3, 3);
        const QColor color = AppTheme::fileColor(chip.colorOrdinal, pal);
        const QRect swatch(chip.rect.left() + kChipPadX, chip.rect.center().y() - kSwatch / 2 + 1,
                           kSwatch, kSwatch);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRoundedRect(swatch, 2, 2);
        int x = swatch.right() + 1 + kSwatchGap;
        const int nameWidth = qMax(0, qMin(chip.nameWidth, chip.rect.width() - fixed));
        const QString name = nameWidth < chip.nameWidth ? fm.elidedText(chip.name, Qt::ElideMiddle, nameWidth)
                                                        : chip.name;
        p.setPen(pal.color(QPalette::Text));
        QFont nameFont = font();
        nameFont.setStrikeOut(hidden);       // и зачёркнут
        p.setFont(nameFont);
        p.drawText(QRect(x, chip.rect.top(), nameWidth + 1, chip.rect.height()),
                   Qt::AlignVCenter | Qt::AlignLeft, name);
        p.setFont(font());
        x += nameWidth + kCountGap;
        p.setPen(AppTheme::wrapToggleFg(pal));
        p.drawText(QRect(x, chip.rect.top(), countFieldWidth(), chip.rect.height()),
                   Qt::AlignVCenter | Qt::AlignRight, chip.count);
        p.setOpacity(1.0);
    }
    if (!m_moreRect.isEmpty()) {
        // «+N more ▾»: рамка чипа, текст — цветом текста.
        p.setPen(border);
        p.setBrush(pal.color(QPalette::Button));
        p.drawRoundedRect(QRectF(m_moreRect).adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
        p.setPen(pal.color(QPalette::ButtonText));
        const QRect textRect = m_moreRect.adjusted(kChipPadX, 0, -kChipPadX, 0);
        p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                   fm.elidedText(overflowText(), Qt::ElideRight, textRect.width()));
    }
}

bool FileLegend::event(QEvent* event)
{
    if (event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        const int i = chipAt(help->pos());
        if (i >= 0) {
            QLocale c = QLocale::c();
            c.setNumberOptions(QLocale::DefaultNumberOptions);
            const Chip& chip = m_chips[i];
            const QString lines = tr("%1 in this tab").arg(ShortCount::plural(chip.lines, u"line", u"lines", c));
            QToolTip::showText(help->globalPos(),
                               tr("%1\n%2\nClick to hide or show this file; "
                                  "Ctrl+click to show only this file")
                                   .arg(chip.path, lines),
                               this, chip.rect);
        } else if (m_moreRect.contains(help->pos())) {
            QString text = tr("%1 in this tab").arg(ShortCount::plural(overflowCount(), u"more file", u"more files", true));
            if (const int hidden = hiddenAmongOverflow())
                text += QLatin1Char('\n') + tr("%1 of them hidden by the file filter").arg(hidden);
            QToolTip::showText(help->globalPos(), text + QLatin1Char('\n') + tr("Click to list all files"),
                               this, m_moreRect);
        } else {
            QToolTip::hideText();
        }
        return true;
    }
    return QWidget::event(event);
}

void FileLegend::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange) {
        measureNames();
        relayout();
        updateGeometry();
    }
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::FontChange)
        update();
}

bool FileLegend::goToFileLine(int chip, bool forward)
{
    if (!m_model || !m_view || chip < 0 || chip >= m_chips.size())
        return false;
    m_fileJumpName = m_chips[chip].name;
    m_fileJumpUserActions = m_view->userActionCount();
    return startFileJump(m_chips[chip].file, forward);
}

bool FileLegend::startFileJump(const LogFile* file, bool forward)
{
    m_fileJump->cancel();
    m_fileJumpFile = file;
    m_fileJumpForward = forward;
    int from = m_view->userSelectedRow();
    if (from < 0)
        from = m_view->viewAnchor().row;
    const int rows = m_model->rowCount();
    if (rows <= m_fileJumpSyncRows) {
        const int row = m_model->findRowOfFile(file, from, forward);
        finishFileJump(row, /*background=*/false);
        return row >= 0;
    }
    // Большая вкладка — в пуле. Опорная строка вне диапазона — с края, как у
    // LogModel::findRowOfFile.
    if (from < 0 || from >= rows)
        from = forward ? -1 : rows;
    m_fileJump->startFile(m_model, file, forward, from);
    return true;
}

bool FileLegend::isFileJumpRunning() const
{
    return m_fileJump->isRunning();
}

void FileLegend::cancelFileJump()
{
    m_fileJump->cancel();
}

void FileLegend::finishFileJump(int row, bool background)
{
    if (!m_view)
        return;
    // Фоновый поиск: пользователь успел сделать что-то во view — он главнее.
    if (background && m_view->userActionCount() != m_fileJumpUserActions)
        return;
    if (row < 0) {
        emit statusMessage(tr("%1 has no lines shown in this tab.").arg(m_fileJumpName));
        return;
    }
    m_view->goToRow(row, NavKind::Other);
    m_view->setFocus(Qt::OtherFocusReason);
}

void FileLegend::contextMenuEvent(QContextMenuEvent* event)
{
    std::unique_ptr<QMenu> menu(createContextMenu(event->pos()));
    menu->exec(event->globalPos());
}

QMenu* FileLegend::createChipMenu(int chip, QWidget* parent)
{
    auto* menu = new QMenu(parent);
    menu->setObjectName(QStringLiteral("fileLegendMenu"));
    if (chip < 0 || chip >= m_chips.size())
        return menu;
    const QString path = m_chips[chip].path;
    // Пока меню открыто, чипы могли перестроиться (догрузка файла) — чип
    // ищется заново по файлу.
    const LogFile* file = m_chips[chip].file;
    const auto go = [this, file](bool forward) {
        for (int c = 0; c < m_chips.size(); ++c)
            if (m_chips[c].file == file)
                goToFileLine(c, forward);
    };
    menu->addAction(tr("Go to Next Line of This File"), this, [go]() { go(true); });
    menu->addAction(tr("Go to Previous Line of This File"), this, [go]() { go(false); });
    menu->addSeparator();
    menu->addAction(tr("Copy Path"), this, [path]() { QApplication::clipboard()->setText(path); });
    QAction* folder = menu->addAction(tr("Show in Folder"), this, [path]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
    });
    folder->setEnabled(QFileInfo::exists(path));
    return menu;
}

QMenu* FileLegend::createContextMenu(const QPoint& pos)
{
    const int i = chipAt(pos);
    QMenu* menu = createChipMenu(i, this);
    if (i >= 0)
        menu->addSeparator();
    // Служебные колонки лога (U-44): те же пункты, что у меню колонок view.
    LogListView::addColumnActions(menu);
    return menu;
}

FileListPopup* FileLegend::fileList() const
{
    return m_popup && m_popup->isVisible() ? m_popup.data() : nullptr;
}

FileListPopup* FileLegend::openFileList()
{
    if (m_chips.isEmpty())
        return nullptr;
    if (!m_popup)
        m_popup = new FileListPopup(this, this);
    m_popup->refresh();
    // Не выше ~60 % вкладки (родителя легенды), не шире легенды.
    const QWidget* host = parentWidget() ? parentWidget() : window();
    m_popup->fitSize(qMax(width(), 320), qMax(160, host->height() * 6 / 10));
    const QRect anchor = m_moreRect.isEmpty() ? rect() : m_moreRect;
    QPoint at = mapToGlobal(QPoint(anchor.left(), anchor.bottom() + 2));
    // Правым краем — не дальше правого края легенды и экрана.
    const int rightEdge = mapToGlobal(QPoint(width(), 0)).x();
    if (at.x() + m_popup->width() > rightEdge)
        at.setX(qMax(mapToGlobal(QPoint(0, 0)).x(), rightEdge - m_popup->width()));
    if (const QScreen* screen = this->screen()) {
        const QRect avail = screen->availableGeometry();
        at.setX(qBound(avail.left(), at.x(), qMax(avail.left(), avail.right() - m_popup->width())));
        if (at.y() + m_popup->height() > avail.bottom())
            at.setY(qMax(avail.top(), mapToGlobal(anchor.topLeft()).y() - m_popup->height() - 2));
    }
    m_popup->move(at);
    m_popup->show();
    m_popup->raise();
    m_popup->filterEdit()->setFocus(Qt::PopupFocusReason);
    return m_popup;
}

// ============================================================================
// FileListPopup
// ============================================================================

class FileListPopup::Model : public QAbstractListModel {
public:
    explicit Model(FileListPopup* owner) : QAbstractListModel(owner), m_owner(owner) {}

    const FileLegend::Chip* chip(int row) const
    {
        const FileLegend* legend = m_owner->m_legend;
        return legend && row >= 0 && row < legend->m_chips.size() ? &legend->m_chips[row] : nullptr;
    }
    bool hidden(int row) const
    {
        const FileLegend* legend = m_owner->m_legend;
        return legend && legend->isChipHidden(row);
    }
    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        const FileLegend* legend = m_owner->m_legend;
        return parent.isValid() || !legend ? 0 : int(legend->m_chips.size());
    }
    QVariant data(const QModelIndex& index, int role) const override
    {
        const FileLegend::Chip* c = chip(index.row());
        if (!c)
            return {};
        if (role == Qt::DisplayRole)
            return c->name;
        if (role == Qt::ToolTipRole) {
            QLocale loc = QLocale::c();
            loc.setNumberOptions(QLocale::DefaultNumberOptions);
            return FileLegend::tr("%1\n%2\nClick to hide or show this file; "
                                  "Ctrl+click to show only this file")
                .arg(c->path, FileLegend::tr("%1 in this tab").arg(ShortCount::plural(c->lines, u"line", u"lines", loc)));
        }
        return {};
    }
    void reset()
    {
        beginResetModel();
        endResetModel();
    }
    void changed()
    {
        if (const int n = rowCount())
            emit dataChanged(index(0), index(n - 1));
    }

private:
    FileListPopup* m_owner;
};

// Строка файла: цвет, имя, число строк — как чип; скрытый — приглушён и
// зачёркнут. Цвета — палитра при отрисовке.
class FileListPopup::Delegate : public QStyledItemDelegate {
public:
    Delegate(Model* model, QObject* parent) : QStyledItemDelegate(parent), m_model(model) {}

    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        opt.text.clear();
        const QWidget* widget = opt.widget;
        QStyle* style = widget ? widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &opt, p, widget);
        const FileLegend::Chip* chip = m_model->chip(index.row());
        if (!chip)
            return;
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);
        const bool hidden = m_model->hidden(index.row());
        p->setOpacity(hidden ? kHiddenOpacity : 1.0);
        const QPalette& pal = opt.palette;
        const bool selected = opt.state & QStyle::State_Selected;
        const QRect r = opt.rect.adjusted(kChipPadX, 0, -kChipPadX, 0);
        const QRect swatch(r.left(), r.center().y() - kSwatch / 2 + 1, kSwatch, kSwatch);
        p->setPen(Qt::NoPen);
        p->setBrush(AppTheme::fileColor(chip->colorOrdinal, pal));
        p->drawRoundedRect(swatch, 2, 2);
        const QFontMetrics fm(opt.font);
        const int countWidth = fm.horizontalAdvance(chip->count);
        const QRect countRect(r.right() - countWidth, r.top(), countWidth + 1, r.height());
        const QRect nameRect(swatch.right() + 1 + kSwatchGap, r.top(),
                             qMax(0, countRect.left() - kCountGap - swatch.right() - 1 - kSwatchGap), r.height());
        QFont nameFont = opt.font;
        nameFont.setStrikeOut(hidden);
        p->setFont(nameFont);
        p->setPen(pal.color(selected ? QPalette::HighlightedText : QPalette::Text));
        p->drawText(nameRect, Qt::AlignVCenter | Qt::AlignLeft,
                    fm.elidedText(chip->name, Qt::ElideMiddle, nameRect.width()));
        p->setFont(opt.font);
        p->setPen(selected ? pal.color(QPalette::HighlightedText) : AppTheme::wrapToggleFg(pal));
        p->drawText(countRect, Qt::AlignVCenter | Qt::AlignRight, chip->count);
        p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const QFontMetrics fm(option.font);
        const FileLegend::Chip* chip = m_model->chip(index.row());
        const int w = 2 * kChipPadX + kSwatch + kSwatchGap + (chip ? fm.horizontalAdvance(chip->name) : 0)
                    + kCountGap + fm.horizontalAdvance(QStringLiteral("99,999"));
        return QSize(w, fm.height() + 6);
    }

private:
    Model* m_model;
};

FileListPopup::FileListPopup(FileLegend* legend, QWidget* parent)
    : QFrame(parent, Qt::Popup)
    , m_legend(legend)
{
    setObjectName(QStringLiteral("fileListPopup"));
    setFrameShape(QFrame::StyledPanel);
    // Щелчок вне списка его закрывает и дальше не идёт: по «+N more» — не
    // открыть снова, по чипу — не скрыть файл заодно.
    setAttribute(Qt::WA_NoMouseReplay);
    auto* layout = new QVBoxLayout(this);

    m_filter = new QLineEdit(this);
    m_filter->setObjectName(QStringLiteral("fileListFilter"));
    m_filter->setPlaceholderText(tr("Filter files…"));
    m_filter->setClearButtonEnabled(true);
    m_filter->installEventFilter(this);
    layout->addWidget(m_filter);

    m_model = new Model(this);
    m_list = new QListView(this);
    m_list->setObjectName(QStringLiteral("fileListView"));
    m_list->setModel(m_model);
    m_list->setItemDelegate(new Delegate(m_model, m_list));
    m_list->setUniformItemSizes(true);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->viewport()->installEventFilter(this);
    m_list->installEventFilter(this);
    layout->addWidget(m_list, 1);
    connect(m_list, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const QModelIndex index = m_list->indexAt(pos);
        if (!index.isValid() || !m_legend)
            return;
        std::unique_ptr<QMenu> menu(m_legend->createChipMenu(index.row(), this));
        menu->exec(m_list->viewport()->mapToGlobal(pos));
    });

    auto* footer = new QHBoxLayout();
    m_summary = new QLabel(this);
    m_summary->setObjectName(QStringLiteral("fileListSummary"));
    footer->addWidget(m_summary, 1);
    m_showAll = new QPushButton(tr("Show All Files"), this);
    m_showAll->setObjectName(QStringLiteral("fileListShowAll"));
    m_showAll->setAutoDefault(false);
    footer->addWidget(m_showAll);
    layout->addLayout(footer);
    connect(m_showAll, &QPushButton::clicked, this, [this]() {
        if (m_legend)
            m_legend->showAllFiles();
    });
    connect(m_filter, &QLineEdit::textChanged, this, &FileListPopup::applyNameFilter);
    refresh();
}

FileListPopup::~FileListPopup()
{
    // Дети ещё живут, пока ~QWidget их удаляет: потеря фокуса поля и смена
    // текста не должны звать уже разрушенного владельца.
    m_filter->removeEventFilter(this);
    m_list->removeEventFilter(this);
    m_list->viewport()->removeEventFilter(this);
    disconnect(m_filter, nullptr, this, nullptr);
}

int FileListPopup::rowCount() const
{
    return m_model->rowCount();
}

int FileListPopup::shownRowCount() const
{
    int n = 0;
    for (int r = 0; r < m_model->rowCount(); ++r)
        n += !m_list->isRowHidden(r);
    return n;
}

void FileListPopup::refresh()
{
    m_model->reset();
    applyNameFilter();
    updateFooter();
}

void FileListPopup::updateRows()
{
    m_model->changed();
    updateFooter();
}

void FileListPopup::applyNameFilter()
{
    const QString text = m_filter->text().trimmed();
    for (int r = 0; r < m_model->rowCount(); ++r) {
        const FileLegend::Chip* chip = m_model->chip(r);
        m_list->setRowHidden(r, !text.isEmpty() && (!chip || !chip->name.contains(text, Qt::CaseInsensitive)));
    }
}

void FileListPopup::updateFooter()
{
    const int files = m_model->rowCount();
    int hidden = 0;
    for (int r = 0; r < files; ++r)
        hidden += m_model->hidden(r);
    m_summary->setText(hidden ? tr("%1 files · %2 hidden").arg(files).arg(hidden) : tr("%1 files").arg(files));
    m_showAll->setEnabled(hidden > 0);
}

void FileListPopup::fitSize(int maxWidth, int maxHeight)
{
    ensurePolished();
    const QFontMetrics fm(m_list->font());
    const int rowsWidth = m_model->rowCount() > 0 ? m_list->sizeHintForColumn(0) : 0;
    const int rowHeight = fm.height() + 6;
    const int frame = 2 * m_list->frameWidth();
    const int scroll = m_list->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, m_list);
    const QMargins m = layout()->contentsMargins();
    const int spacing = layout()->spacing();
    const int chrome = m.top() + m.bottom() + 2 * frameWidth() + m_filter->sizeHint().height()
                     + qMax(m_showAll->sizeHint().height(), m_summary->sizeHint().height()) + 2 * spacing + frame;
    const int w = qBound(qMin(320, maxWidth), rowsWidth + frame + scroll + m.left() + m.right() + 2 * frameWidth(),
                         maxWidth);
    const int h = qMin(maxHeight, chrome + qMax(1, m_model->rowCount()) * rowHeight);
    resize(w, h);
}

void FileListPopup::toggleRow(int row, bool only)
{
    if (m_legend)
        m_legend->toggleFile(row, only);
}

bool FileListPopup::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_list->viewport()) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* me = static_cast<QMouseEvent*>(event);
            m_pressedRow = me->button() == Qt::LeftButton ? m_list->indexAt(me->pos()).row() : -1;
        } else if (event->type() == QEvent::MouseButtonRelease) {
            // Щелчок по строке — то же, что по чипу; список остаётся открытым.
            auto* me = static_cast<QMouseEvent*>(event);
            const int row = m_list->indexAt(me->pos()).row();
            if (me->button() == Qt::LeftButton && row >= 0 && row == std::exchange(m_pressedRow, -1))
                toggleRow(row, me->modifiers() & Qt::ControlModifier);
        }
    } else if (event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (watched == m_filter && (ke->key() == Qt::Key_Down || ke->key() == Qt::Key_PageDown)) {
            // Из поля — в список, на первую показанную строку.
            for (int r = 0; r < m_model->rowCount(); ++r) {
                if (!m_list->isRowHidden(r)) {
                    m_list->setCurrentIndex(m_model->index(r));
                    break;
                }
            }
            m_list->setFocus(Qt::TabFocusReason);
            return true;
        }
        if (watched == m_list && (ke->key() == Qt::Key_Space || ke->key() == Qt::Key_Return
                                  || ke->key() == Qt::Key_Enter)) {
            const QModelIndex current = m_list->currentIndex();
            if (current.isValid())
                toggleRow(current.row(), ke->modifiers() & Qt::ControlModifier);
            return true;
        }
    }
    return QFrame::eventFilter(watched, event);
}

void FileListPopup::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) {
        close();
        return;
    }
    QFrame::keyPressEvent(event);
}

void FileListPopup::showEvent(QShowEvent* event)
{
    QFrame::showEvent(event);
    m_filter->setFocus(Qt::PopupFocusReason);
}
