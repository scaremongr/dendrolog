#include "bookmarkpanelwidget.h"

#include <QDir>
#include <QMessageBox>
#include "apptheme.h"
#include "logviewwidget.h"
#include "shortcount.h"

#include <QClipboard>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMenu>
#include <QToolButton>
#include <QVBoxLayout>

// ===========================================================================
// BookmarkCard
// ===========================================================================

BookmarkCard::BookmarkCard(const Bookmark& bookmark, QWidget* parent)
    : CardFrame(parent)
    , m_id(bookmark.id)
{
    setProperty("bookmarkId", m_id);
    QVBoxLayout* rows = rowsLayout();

    // ---- Строка 1: где закладка (переход), статус, снять ---------------- //
    auto* headerRow = new QHBoxLayout();
    headerRow->setContentsMargins(0, 0, 0, 0);
    headerRow->setSpacing(3);
    rows->addLayout(headerRow);

    m_goButton = makeToolButton(QString(), tr("Go to this line"));
    m_goButton->setObjectName(QStringLiteral("bookmarkGo"));
    headerRow->addWidget(m_goButton);
    connect(m_goButton, &QToolButton::clicked, this, [this]() { emit goRequested(m_id); });

    m_statusLabel = new MutedLabel(QString(), this);
    m_statusLabel->setObjectName(QStringLiteral("bookmarkStatus"));
    headerRow->addWidget(m_statusLabel);
    headerRow->addStretch(1);

    m_removeButton = makeToolButton(QString(), tr("Remove this bookmark"));
    m_removeButton->setObjectName(QStringLiteral("bookmarkRemove"));
    m_removeButton->setIcon(CardFrame::themedIcon(QStringLiteral(":/icons/close.svg")));
    headerRow->addWidget(m_removeButton);
    connect(m_removeButton, &QToolButton::clicked, this, [this]() { emit removeRequested(m_id); });

    // ---- Строка 2: фрагмент строки --------------------------------------- //
    m_previewLabel = new MutedLabel(QString(), this);
    m_previewLabel->setObjectName(QStringLiteral("bookmarkPreview"));
    m_previewLabel->setTextFormat(Qt::PlainText);
    // Фрагмент длинный — без переноса, иначе карточка распухнет; ширину
    // не диктует (полный текст — в подсказке).
    m_previewLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    rows->addWidget(m_previewLabel);

    // ---- Строка 3: заметка ------------------------------------------------ //
    m_noteEdit = new QLineEdit(this);
    m_noteEdit->setObjectName(QStringLiteral("bookmarkNote"));
    m_noteEdit->setPlaceholderText(tr("Note…"));
    // Текст — до кнопки очистки: иначе она появляется с анимацией
    // прозрачности, и свежая карточка выглядит иначе, чем устоявшаяся.
    m_noteEdit->setText(bookmark.note);
    m_noteEdit->setClearButtonEnabled(true);
    rows->addWidget(m_noteEdit);
    connect(m_noteEdit, &QLineEdit::editingFinished, this,
            [this]() { emit noteEdited(m_id, m_noteEdit->text()); });

    setBookmark(bookmark);
    applyAccent();
}

void BookmarkCard::setBookmark(const Bookmark& bookmark)
{
    // Найденная закладка — по файлу вкладки (у сжатого — архив, F-2), ждущая
    // — по сохранённому пути источника.
    const QString shown = bookmark.key.file ? bookmark.key.file->nativeDisplayPath()
                                            : QDir::toNativeSeparators(bookmark.filePath);
    const QString name = bookmark.key.file ? bookmark.key.file->shortName()
                                           : QFileInfo(bookmark.filePath).fileName();
    m_goButton->setText(QStringLiteral("%1 : %2").arg(name).arg(bookmark.line));
    m_goButton->setToolTip(tr("Go to line %1 of %2").arg(bookmark.line)
                               .arg(shown));
    // Первая строка фрагмента, табы — пробелами: подпись однострочная.
    QString preview = bookmark.preview;
    preview.replace(QLatin1Char('\t'), QLatin1Char(' '));
    m_previewLabel->setText(preview);
    m_previewLabel->setToolTip(bookmark.preview);
    // Не затираем заметку, которую пользователь сейчас набирает.
    if (!m_noteEdit->hasFocus() && m_noteEdit->text() != bookmark.note)
        m_noteEdit->setText(bookmark.note);
}

QString BookmarkCard::noteText() const
{
    return m_noteEdit->text();
}

void BookmarkCard::setStatus(BookmarkStore::Status status)
{
    m_status = status;
    switch (status) {
    case BookmarkStore::Status::Visible:
        m_statusLabel->setText(QString());
        break;
    case BookmarkStore::Status::Hidden:
        m_statusLabel->setText(tr("hidden by filter"));
        break;
    case BookmarkStore::Status::Pending:
        m_statusLabel->setText(tr("line not loaded"));
        break;
    case BookmarkStore::Status::Missing:
        m_statusLabel->setText(tr("line not found"));
        break;
    }
    m_goButton->setEnabled(status == BookmarkStore::Status::Visible
                           || status == BookmarkStore::Status::Hidden);
    applyAccent();
}

void BookmarkCard::applyAccent()
{
    // Живая закладка — цвет ленты в жёлобе; не показанная — приглушённая.
    setAccentColor(m_status == BookmarkStore::Status::Visible
                       ? AppTheme::instance().gutterBookmark
                       : mutedBorderColor(palette()));
}

void BookmarkCard::changeEvent(QEvent* event)
{
    CardFrame::changeEvent(event);
    if (event->type() == QEvent::PaletteChange)
        applyAccent();
}

// ===========================================================================
// BookmarkPanelWidget
// ===========================================================================

BookmarkPanelWidget::BookmarkPanelWidget(QWidget* parent)
    : QWidget(parent)
{
    // Поля и промежутки — от CompactStyle, как у остальных панелей.
    auto* rootLayout = new QVBoxLayout(this);

    auto* headerCard = new CardFrame(this);
    headerCard->setAccentColor(palette().color(QPalette::Mid)); // нейтральный акцент
    auto* controls = new QHBoxLayout();
    m_countLabel = new MutedLabel(QString(), headerCard);
    m_countLabel->setObjectName(QStringLiteral("bookmarkCount"));
    controls->addWidget(m_countLabel);
    controls->addStretch(1);
    m_clearButton = headerCard->makeToolButton(tr("Clear All"),
        tr("Remove every bookmark of the CURRENT tab"));
    m_clearButton->setObjectName(QStringLiteral("bookmarkClearAll"));
    m_clearButton->setIcon(CardFrame::themedIcon(QStringLiteral(":/icons/close.svg")));
    m_clearButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(m_clearButton, &QToolButton::clicked, this, [this]() {
        if (!m_logView || m_logView->bookmarks().isEmpty())
            return;
        // Закладки постоянные (память файла, R-4): снятие всех — с вопросом.
        const int count = m_logView->bookmarks().count();
        const QString prompt = count == 1
            ? tr("Remove the bookmark of this tab, with its note?\n"
                 "It is also removed from the saved state of the file.")
            : tr("Remove all %1 of this tab, with their notes?\n"
                 "They are also removed from the saved state of the file.")
                  .arg(ShortCount::plural(count, u"bookmark", u"bookmarks", true));
        const auto answer = QMessageBox::question(this, tr("Clear Bookmarks"),
            prompt, QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer == QMessageBox::Yes && m_logView)
            m_logView->bookmarks().clear();
    });
    controls->addWidget(m_clearButton);
    headerCard->rowsLayout()->addLayout(controls);
    initReportControls(headerCard);
    rootLayout->addWidget(headerCard);

    m_cardsArea = new CardListArea(this);
    m_cardsArea->setEmptyText(tr("No bookmarks in this tab. A bookmark marks a line so you "
                                 "can come back to it and leave a note.\n\n"
                                 "Press Ctrl+F2 on a selected line or choose “Add Bookmark” "
                                 "in its context menu; F2 and Shift+F2 jump between "
                                 "bookmarks."));
    m_cardsLayout = m_cardsArea->cardsLayout();
    rootLayout->addWidget(m_cardsArea, /*stretch=*/1);

    m_statusTimer.setSingleShot(true);
    m_statusTimer.setInterval(50);
    connect(&m_statusTimer, &QTimer::timeout, this, &BookmarkPanelWidget::refreshStatuses);

    rebuild();
}

void BookmarkPanelWidget::disconnectSource()
{
    for (const auto& c : m_sourceConnections)
        disconnect(c);
    m_sourceConnections.clear();
}

void BookmarkPanelWidget::initReportControls(CardFrame* headerCard)
{
    auto* reportControls = new QHBoxLayout();
    m_copyReportButton = headerCard->makeToolButton(
        tr("Copy as Report"),
        tr("Copy all bookmarks of the current tab as a formatted report"));
    m_copyReportButton->setObjectName(QStringLiteral("bookmarkCopyReportButton"));
    m_copyReportButton->setPopupMode(QToolButton::MenuButtonPopup);
    m_copyReportButton->setEnabled(false);

    auto* copyMenu = new QMenu(m_copyReportButton);
    QAction* copyMarkdown = copyMenu->addAction(tr("Copy as Markdown"));
    copyMarkdown->setObjectName(QStringLiteral("bookmarkCopyMarkdownAction"));
    QAction* copyPlainText = copyMenu->addAction(tr("Copy as Plain Text"));
    copyPlainText->setObjectName(QStringLiteral("bookmarkCopyPlainTextAction"));
    m_copyReportButton->setMenu(copyMenu);

    connect(m_copyReportButton, &QToolButton::clicked, this, [this]() { copyReport(true); });
    connect(copyMarkdown, &QAction::triggered, this, [this]() { copyReport(true); });
    connect(copyPlainText, &QAction::triggered, this, [this]() { copyReport(false); });

    m_saveReportButton = headerCard->makeToolButton(
        tr("Save Report…"),
        tr("Save the bookmark report of the current tab to a file"));
    m_saveReportButton->setObjectName(QStringLiteral("bookmarkSaveReportButton"));
    m_saveReportButton->setEnabled(false);
    connect(m_saveReportButton, &QToolButton::clicked, this, &BookmarkPanelWidget::saveReport);

    reportControls->addWidget(m_copyReportButton);
    reportControls->addWidget(m_saveReportButton);
    reportControls->addStretch(1);
    headerCard->rowsLayout()->addLayout(reportControls);
}

void BookmarkPanelWidget::flushCardNotes()
{
    if (m_flushingNotes)
        return;
    BookmarkStore* store = m_logView ? &m_logView->bookmarks() : nullptr;
    if (!store)
        return;
    QVector<QPair<int, QString>> pending;
    for (BookmarkCard* card : std::as_const(m_cards)) {
        // Заметка, которую набирали без Enter, должна попасть в хранилище
        // до формирования отчёта или смены вкладки.
        if (const Bookmark* b = store->find(card->bookmarkId()); b && b->note != card->noteText())
            pending.append({ card->bookmarkId(), card->noteText() });
    }
    if (pending.isEmpty())
        return;
    m_flushingNotes = true;
    QPointer<LogViewWidget> view = m_logView;
    for (const auto& [id, note] : std::as_const(pending)) {
        if (!view)
            break;
        view->bookmarks().setNote(id, note);
    }
    m_flushingNotes = false;
}

void BookmarkPanelWidget::copyReport(bool markdown)
{
    if (!m_logView)
        return;
    flushCardNotes();
    const BookmarkStore& store = m_logView->bookmarks();
    if (store.isEmpty())
        return;
    const QString text = store.formatReport(markdown ? BookmarkStore::ReportFormat::Markdown
                                                     : BookmarkStore::ReportFormat::PlainText);
    if (text.isEmpty())
        return;
    if (QClipboard* clipboard = QGuiApplication::clipboard())
        clipboard->setText(text);
    emit statusMessage(markdown ? tr("Bookmark report copied as Markdown")
                                : tr("Bookmark report copied as plain text"));
}

void BookmarkPanelWidget::saveReport()
{
    if (!m_logView)
        return;
    flushCardNotes();
    const BookmarkStore& store = m_logView->bookmarks();
    if (store.isEmpty())
        return;

    QFileDialog dlg(this, tr("Save Bookmark Report"));
    dlg.setAcceptMode(QFileDialog::AcceptSave);
    const QString mdFilter = tr("Markdown (*.md)");
    const QString txtFilter = tr("Text files (*.txt)");
    dlg.setNameFilters({ mdFilter, txtFilter, tr("All files (*)") });
    dlg.selectNameFilter(mdFilter);
    dlg.setDefaultSuffix(QStringLiteral("md"));
    connect(&dlg, &QFileDialog::filterSelected, &dlg, [&](const QString& filter) {
        dlg.setDefaultSuffix(filter == txtFilter ? QStringLiteral("txt") : QStringLiteral("md"));
    });
    if (dlg.exec() != QDialog::Accepted || !m_logView || dlg.selectedFiles().isEmpty())
        return;

    const BookmarkStore& liveStore = m_logView->bookmarks();
    const QString filePath = dlg.selectedFiles().constFirst();
    const bool plainText = filePath.endsWith(QStringLiteral(".txt"), Qt::CaseInsensitive)
        || (!filePath.endsWith(QStringLiteral(".md"), Qt::CaseInsensitive)
            && !filePath.endsWith(QStringLiteral(".markdown"), Qt::CaseInsensitive)
            && dlg.selectedNameFilter() == txtFilter);
    const QString content = liveStore.formatReport(plainText ? BookmarkStore::ReportFormat::PlainText
                                                             : BookmarkStore::ReportFormat::Markdown);
    QString error;
    if (!BookmarkStore::saveReport(filePath, content, &error)) {
        QMessageBox::warning(this, tr("Save Bookmark Report"),
                             tr("Could not save report: %1").arg(error));
        return;
    }
    emit statusMessage(tr("Bookmark report saved to %1").arg(QFileInfo(filePath).fileName()));
}

void BookmarkPanelWidget::dropCards()
{
    flushCardNotes();
    for (BookmarkCard* card : std::as_const(m_cards)) {
        card->disconnect(this);
        card->blockSignals(true);
        m_cardsLayout->removeWidget(card);
        card->hide();
        card->deleteLater();
    }
    m_cards.clear();
}

void BookmarkPanelWidget::setLogView(LogViewWidget* logView)
{
    if (m_logView == logView)
        return;
    disconnectSource();
    dropCards();
    m_logView = logView;
    if (logView) {
        BookmarkStore* store = &logView->bookmarks();
        LogModel* model = logView->model();
        m_sourceConnections << connect(store, &BookmarkStore::changed,
                                       this, &BookmarkPanelWidget::rebuild);
        // Видна / скрыта меняется с фильтром и данными: пересчёт с дебаунсом.
        m_sourceConnections << connect(model, &QAbstractItemModel::modelReset, this,
                                       &BookmarkPanelWidget::scheduleStatusRefresh);
        m_sourceConnections << connect(model, &QAbstractItemModel::layoutChanged, this,
                                       &BookmarkPanelWidget::scheduleStatusRefresh);
        m_sourceConnections << connect(model, &QAbstractItemModel::rowsInserted, this,
                                       &BookmarkPanelWidget::scheduleStatusRefresh);
        m_sourceConnections << connect(model, &QAbstractItemModel::rowsRemoved, this,
                                       &BookmarkPanelWidget::scheduleStatusRefresh);
        m_sourceConnections << connect(model, &LogModel::modelFiltered, this,
                                       &BookmarkPanelWidget::scheduleStatusRefresh);
        // Вкладку закрыли — её закладок больше нет. К моменту destroyed
        // QPointer уже обнулён, поэтому не через setLogView (его проверка
        // «та же вкладка» вернула бы управление сразу), а напрямую.
        m_sourceConnections << connect(logView, &QObject::destroyed, this, [this]() {
            disconnectSource();
            m_logView = nullptr;
            dropCards();
            rebuild();
        });
    }
    rebuild();
}

void BookmarkPanelWidget::rebuild()
{
    const QVector<Bookmark> list = m_logView ? m_logView->bookmarks().bookmarks()
                                             : QVector<Bookmark>();
    // Карточки переиспользуются: правка заметки сама присылает changed(), и
    // пересоздание уничтожило бы поле, из которого пришло editingFinished.
    QHash<int, BookmarkCard*> keep;
    for (const Bookmark& b : list) {
        BookmarkCard* card = m_cards.take(b.id);
        if (!card) {
            card = new BookmarkCard(b, this);
            connect(card, &BookmarkCard::goRequested, this, &BookmarkPanelWidget::goTo);
            connect(card, &BookmarkCard::removeRequested, this, [this](int id) {
                if (m_logView)
                    m_logView->bookmarks().remove(id);
            });
            connect(card, &BookmarkCard::noteEdited, this, [this](int id, const QString& note) {
                if (m_logView)
                    m_logView->bookmarks().setNote(id, note);
            });
        } else {
            card->setBookmark(b);
        }
        keep.insert(b.id, card);
    }
    for (BookmarkCard* gone : std::as_const(m_cards)) {
        m_cardsLayout->removeWidget(gone);
        gone->hide();
        gone->deleteLater();
    }
    m_cards = keep;
    // Порядок раскладки — порядок закладок (файл, строка).
    for (int i = 0; i < list.size(); ++i) {
        BookmarkCard* card = m_cards.value(list[i].id);
        if (m_cardsLayout->indexOf(card) != i) {
            m_cardsLayout->removeWidget(card);
            m_cardsLayout->insertWidget(i, card);
        }
        card->show();
    }
    m_cardsArea->cardsChanged();

    m_countLabel->setText(list.isEmpty() ? tr("No bookmarks")
                                         : ShortCount::plural(list.size(), u"bookmark", u"bookmarks", true));
    const bool hasBookmarks = !list.isEmpty();
    m_clearButton->setEnabled(hasBookmarks);
    m_copyReportButton->setEnabled(hasBookmarks);
    m_saveReportButton->setEnabled(hasBookmarks);
    refreshStatuses();
}

void BookmarkPanelWidget::scheduleStatusRefresh()
{
    if (!m_cards.isEmpty() && !m_statusTimer.isActive())
        m_statusTimer.start();
}

void BookmarkPanelWidget::refreshStatuses()
{
    m_statusTimer.stop();
    if (!m_logView)
        return;
    const BookmarkStore& store = m_logView->bookmarks();
    for (auto it = m_cards.constBegin(); it != m_cards.constEnd(); ++it)
        it.value()->setStatus(store.status(it.key()));
}

void BookmarkPanelWidget::goTo(int id)
{
    if (!m_logView)
        return;
    if (m_logView->goToBookmarkId(id))
        return;
    emit statusMessage(m_logView->bookmarks().status(id) == BookmarkStore::Status::Missing
                           ? tr("The bookmarked line was not found in the file.")
                           : tr("The bookmarked line is not shown."));
}
