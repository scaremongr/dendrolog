#include "mainwindow.h"
#include "debughooks.h"
#include "filememorystore.h"
#include "scrollbarmarks.h"
#include "bookmarkpanelwidget.h"
#include "quicksearchfield.h"
#include "ui_mainwindow.h"
#include "fieldvaluespanel.h"
#include "logfieldslist.h"
#include "patternspanel.h"
#include "logviewwidget.h"
#include "encodingindicator.h"
#include "lineformatindicator.h"
#include "logtabwidget.h"
#include "logtabbar.h"
#include "schemaeditorwindow.h"
#include "fulllogcontroller.h"
#include "gotodialog.h"
#include "gotolocation.h"
#include "directoryscanner.h"
#include "directoryscannerpanel.h"
#include "appsettings.h"
#include "shortcutmanager.h"
#include "shortcount.h"
#include "settingsdialog.h"
#include "schemacandidateswindow.h"
#include "filterpanelwidget.h"
#include "markerpanelwidget.h"
#include "timelinehistogramwidget.h"
#include "entrydetailspanel.h"
#include "statisticspanel.h"
#include "schemastore.h"
#include "cardframe.h"
#include "apptheme.h"
#include "levelbuttons.h"
#include "currentfilelabel.h"
#include "updatechecker.h"
#include "stdinspooler.h"
#include "commandspooler.h"
#include "commandoutputdialog.h"
#include "spooldir.h"
#include "openrouting.h"
#include "archiveregistry.h"
#include "tararchive.h"
#include "singleinstance.h"
#include "viewexport.h"
#include "searchresultscontroller.h"
#include "searchresultsnavigator.h"
#include "fieldschemacontroller.h"
#include "welcomewidget.h"
#include "compactstyle.h"
#include "searchpanelwidget.h"
#include "filterchipstrip.h"
#include "panelflash.h"
#include "filelegend.h"

#include <QSplitter>
#include <QFileDialog>
#include <QFileInfo>
#include <QProgressBar>
#include <QLabel>
#include <QTimer>
#include <QToolBar>
#include <QDateTimeEdit>
#include <QLineEdit>
#include <QCheckBox>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QDockWidget>
#include <QTreeWidget>
#include <QHeaderView>
#include <QDir>
#include <QDirIterator>
#include <QtConcurrent>
#include "spooldir.h"
#include <QFutureWatcher>
#include <QInputDialog>
#include <QPainter>
#include <QRadioButton>
#include <QStyledItemDelegate>
#include <QStylePainter>
#include <QMenu>
#include <QActionGroup>
#include <QApplication>
#include <QToolTip>
#include <QFormLayout>
#include <QSettings>
#include <QCloseEvent>
#include <QMessageBox>
#include "sessioncontroller.h"
#include "sessionfile.h"
#include "sessionreportdialog.h"
#include "timedelta.h"
#include <QComboBox>
#include <QToolButton>
#include <QMouseEvent>
#include <QItemSelectionModel>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QTextStream>
#include <QFile>
#include <QIcon>
#include <QPixmap>
#include <QPainter>
#include <QKeySequence>
#include <QTextBrowser>
#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QDesktopServices>
#include <QProcess>
#include <QClipboard>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QLocale>
#include <QUrl>
#include <QDate>
#include <QScrollArea>
#include <QSignalBlocker>

#include <algorithm>
#include <limits>

// Recolouring a monochrome SVG resource so the glyph stays visible on both
// light and dark palettes lives in CardFrame, next to the other shared chrome
// helpers — the scanner panel needs the same treatment for its buttons.
static QIcon tintedIcon(const QString& resourcePath, const QColor& color)
{
    return CardFrame::tintedIcon(resourcePath, color);
}

// Подсказка действия без сочетания клавиш: applyShortcuts() дописывает к
// первой её строке текущее сочетание, так что после переназначения клавиш
// подсказка не врёт.
static const char* const kBaseToolTipProperty = "dendroBaseToolTip";

// Приписка к подсказке после сочетания (U-48: точное число записей уровня).
static const char* const kToolTipNoteProperty = "dendroToolTipNote";

// Уровень кнопки тулбара Log Levels (U-60: её фильтр событий ловит жесты).
static const char* const kLevelButtonProperty = "dendroLevelButton";

// Подсказка действия: базовая, текущее сочетание в конце первой строки,
// приписка отдельным абзацем.
static QString composedToolTip(const QAction* action)
{
    QString tip = action->property(kBaseToolTipProperty).toString();
    if (!action->shortcut().isEmpty()) {
        const QString keys = QStringLiteral(" (%1)")
            .arg(action->shortcut().toString(QKeySequence::NativeText));
        const int eol = tip.indexOf(QLatin1Char('\n'));
        tip.insert(eol < 0 ? tip.size() : eol, keys);
    }
    const QString note = action->property(kToolTipNoteProperty).toString();
    if (!note.isEmpty())
        tip += QStringLiteral("\n\n") + note;
    return tip;
}

static void setBaseToolTip(QAction* action, const QString& tip)
{
    action->setProperty(kBaseToolTipProperty, tip);
    action->setToolTip(composedToolTip(action));
}

// Шрифт панели результатов поиска — на пункт меньше, чем в основном view:
// это вспомогательный список (обычно 2–5 строк высотой), и при крупном
// основном шрифте он съедал бы половину окна. Отдельной настройки нет
// намеренно — размер всегда следует за настройкой шрифта лога.
// Schema combo item: the description (if any) is its tooltip.
static void addSchemaComboItem(QComboBox* combo, const SchemaStore::SchemaEntry& entry)
{
    combo->addItem(entry.name);
    const QString description = entry.description();
    if (!description.isEmpty())
        combo->setItemData(combo->count() - 1, description, Qt::ToolTipRole);
}

namespace {

// Комбобокс схем дока (F-17, шаг 8): текст пункта — имя схемы (его ищут
// findText и тест окна), заметка справа — покрытие вкладки и «auto»; у
// закрытого — имя и « · auto».
constexpr int kSchemaIndexRole = Qt::UserRole + 7;   // номер в каталоге
constexpr int kSchemaNoteRole = Qt::UserRole + 8;    // «auto · 99%»

class SchemaNoteDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        QStyledItemDelegate::paint(painter, option, index);
        const QString note = index.data(kSchemaNoteRole).toString();
        if (note.isEmpty())
            return;
        painter->save();
        const bool selected = option.state & QStyle::State_Selected;
        painter->setPen(option.palette.color(selected ? QPalette::HighlightedText
                                                      : QPalette::PlaceholderText));
        painter->drawText(option.rect.adjusted(0, 0, -6, 0), Qt::AlignRight | Qt::AlignVCenter, note);
        painter->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QSize size = QStyledItemDelegate::sizeHint(option, index);
        const QString note = index.data(kSchemaNoteRole).toString();
        if (!note.isEmpty())
            size.rwidth() += option.fontMetrics.horizontalAdvance(note) + 18;
        return size;
    }
};

} // namespace

class SchemaComboBox : public QComboBox {
public:
    using QComboBox::QComboBox;
    void setAutoMark(const QString& mark)
    {
        if (m_mark != mark) {
            m_mark = mark;
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        // Без пометки (и при пустом выборе — «(none)», «(mixed)») — как Qt.
        if (currentIndex() < 0 || m_mark.isEmpty()) {
            QComboBox::paintEvent(event);
            return;
        }
        QStylePainter painter(this);
        QStyleOptionComboBox opt;
        initStyleOption(&opt);
        opt.currentText = QStringLiteral("%1 \u00B7 %2").arg(opt.currentText, m_mark);
        painter.drawComplexControl(QStyle::CC_ComboBox, opt);
        painter.drawControl(QStyle::CE_ComboBoxLabel, opt);
    }

private:
    QString m_mark;
};

static QFont searchResultsFont()
{
    QFont f(AppSettings::instance().fontFamily());
    f.setPointSize(qMax(6, AppSettings::instance().fontSize() - 1));
    f.setWeight(QFont::Medium);
    return f;
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent), ui(new Ui::MainWindow), m_progressBar(nullptr), m_statusLabel(nullptr), m_activeLogView(nullptr), m_lineInfoLabel(nullptr), m_timeFilterFrom(nullptr), m_timeFilterTo(nullptr), m_applyTimeFilterButton(nullptr), m_resetTimeFilterButton(nullptr)
{
    ui->setupUi(this);

    // Load persistent application preferences before anything else so that
    // setup methods (e.g. setupDirectoryScanner) can read correct values.
    AppSettings::instance().load();
    ShortcutManager::instance().load();
    m_fileMemory = std::make_unique<FileMemoryStore>(AppSettings::fileMemoryDir());
    // Временные каталоги распаковки (F-2), брошенные упавшими экземплярами, —
    // в фоне: удаление копии бывает на десятки ГБ. Живые не трогаются.
    {
        const QString spoolRoot = AppSettings::spoolRoot();
        (void)QtConcurrent::run([spoolRoot]() { SpoolDir::removeOrphans(spoolRoot); });
    }

    setupStatusBar();
    setupTimeFilterDockContents();
    setupTextFilterDockContents();
    setupRowMarkerDock();
    setupTimelineDock();
    setupSearchDock();
    setupEntryDetailsDock();
    setupStatisticsDock();
    setupPatternsDock();
    setupBookmarksDock();
    setupDirectoryScanner();
    m_schemas = new FieldSchemaController(this);
    m_schemas->setWindow({ [this]() { return logViews(); } });
    setupFieldVisibilityDock();
    // После setupFieldVisibilityDock (нужен переключатель показа полей) и
    // ДО loadSettings — restoreState() должен знать тулбар по objectName.
    setupFilterStatusToolbar();

    // Лог вплотную к тулбару и докам: у вкладок своя рамка, а поля
    // центральной раскладки давали лишние ~10 px пустоты до панелей.
    ui->centralwidget->layout()->setContentsMargins(0, 0, 0, 0);

    // Стартовый экран — в той же раскладке центрального виджета, что и
    // вкладки; виден, пока их нет (updateWelcomeVisibility).
    m_welcome = new WelcomeWidget(ui->centralwidget);
    ui->centralwidget->layout()->addWidget(m_welcome);
    connect(m_welcome, &WelcomeWidget::openFilesRequested,
            this, &MainWindow::on_actionOpen_triggered);
    connect(m_welcome, &WelcomeWidget::scanDirectoryRequested,
            this, &MainWindow::onScanDirectoryClicked);
    connect(m_welcome, &WelcomeWidget::recentFileRequested,
            this, [this](const QString& path) { openRecentFile(path); });
    connect(m_welcome, &WelcomeWidget::clearRecentRequested,
            this, &MainWindow::clearRecentFiles);

    // Propagate settings changes that originate from the Settings dialog
    // (e.g. word-wrap toggled there) back into the UI without requiring a restart.
    connect(&AppSettings::instance(), &AppSettings::settingsChanged,
            this, [this]() {
        ui->actionWordWrap->setChecked(AppSettings::instance().wordWrap());

        // Apply font to all open log views. setFont() triggers changeEvent(FontChange)
        // inside LogListView which rebuilds the metrics and height cache.
        QFont f(AppSettings::instance().fontFamily());
        f.setPointSize(AppSettings::instance().fontSize());
        f.setWeight(QFont::Medium);
        for (int t = 0; t < ui->tabWidget->count(); ++t) {
            auto* lvw = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(t));
            if (!lvw)
                continue;
            LogListView* lv = lvw->view();
            if (!lv)
                continue;
            // setFont() is a no-op (no changeEvent) when the font didn't change,
            // so we always call viewport()->update() to repaint for colour changes.
            lv->setFont(f);
            lv->viewport()->update();
        }

        // Панель результатов поиска — свой (уменьшенный) шрифт; раньше она
        // оставалась со шрифтом, снятым при её создании.
        if (m_searchResultsView) {
            m_searchResultsView->setFont(searchResultsFont());
            m_searchResultsView->viewport()->update();
        }

        // Re-apply auto-reload timer whenever settings change.
        applyAutoReloadSettings();

        // Цвета уровней могли смениться в Settings → Colors.
        refreshToolIcons();
        updateLogLevelFilterButtons();
    });

    // Auto-reload timer – ticks for every tab that has per-tab auto-reload on
    m_autoReloadTimer = new QTimer(this);
    m_autoReloadTimer->setSingleShot(false);
    connect(m_autoReloadTimer, &QTimer::timeout, this, &MainWindow::onAutoReloadTimerTick);

    // Env-gated замер отзывчивости GUI (DENDRO_UI_TRACE, src/debughooks.h).
    DebugHooks::startUiTrace(this);

    // --- Toolbars -------------------------------------------------------------
    // File (открыть, обновление, follow-tail, перенос) | Find | Log Levels |
    // Filters. Иконки — монохромные SVG в цвет текста палитры (refreshToolIcons,
    // заново при смене темы); подсказки дополняются текущими сочетаниями
    // клавиш в applyShortcuts().
    // Иконки File/Find — размера тулбара из CompactStyle; у уровней — точка.
    ui->levelToolBar->setIconSize(QSize(10, 10));
    ui->levelToolBar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    setBaseToolTip(ui->actionOpen, tr("Open log files in a new tab"));
    setBaseToolTip(ui->actionReloadFile,
        tr("Reload: read the lines appended to the files of this tab\n"
           "Right-click: toggle auto-reload for this tab"));
    setBaseToolTip(ui->actionAutoReload,
        tr("Auto-reload this tab: pick up new lines by itself\n"
           "(the check interval is set in Settings → General)"));
    setBaseToolTip(ui->actionFollowTail,
        tr("Follow tail: keep the newest lines in view\n"
           "Scrolling up turns it off"));
    setBaseToolTip(ui->actionWordWrap, tr("Word wrap"));
    setBaseToolTip(ui->actionSearchPrevious, tr("Find previous"));
    setBaseToolTip(ui->actionSearchNext, tr("Find next"));
    {
        const QString levelTip = tr("Show only %1 lines. Several levels can be combined;\n"
                                    "with none selected, every level is shown.\n")
                               + LevelButtons::gestureHint();
        const QList<QPair<QAction*, QString>> levels {
            { ui->actionFatal, QStringLiteral("Fatal") }, { ui->actionError, QStringLiteral("Error") },
            { ui->actionWarn,  QStringLiteral("Warn")  }, { ui->actionInfo,  QStringLiteral("Info")  },
            { ui->actionDebug, QStringLiteral("Debug") }, { ui->actionTrace, QStringLiteral("Trace") },
        };
        for (const auto& [action, name] : levels) {
            setBaseToolTip(action, levelTip.arg(name));
            // Ctrl+щелчок и Shift+щелчок по кнопке тулбара (U-60) — жесты;
            // QAction::triggered модификаторов не несёт, поэтому — фильтр
            // событий кнопки. Пункт меню Filters и сочетание — переключатель.
            if (auto* button = qobject_cast<QToolButton*>(ui->levelToolBar->widgetForAction(action))) {
                button->setProperty(kLevelButtonProperty, int(StrToLevel(name)));
                button->installEventFilter(this);
            }
        }
    }

    // Reload — разовое дочитывание; авто-обновление — отдельный тогл рядом.
    connect(ui->actionReloadFile, &QAction::triggered, this, &MainWindow::onReloadFileTriggered);
    connect(ui->actionAutoReload, &QAction::triggered, this, [this](bool on) {
        if (m_activeLogView)
            setTabAutoReload(m_activeLogView, on);
        else
            syncReloadButton(); // вкладки нет — тогл не залипает
    });
    // Прежний жест сохранён: правый клик по Reload переключает авто-обновление.
    if (QToolButton* btn = qobject_cast<QToolButton*>(ui->fileToolBar->widgetForAction(ui->actionReloadFile))) {
        m_reloadButton = btn;
        m_reloadButton->installEventFilter(this);
    }

    // --- Follow-tail (автопрокрутка к концу растущего лога) ---
    m_followTailAction = ui->actionFollowTail;
    connect(m_followTailAction, &QAction::toggled, this, [this](bool on) {
        if (m_activeLogView && m_activeLogView->view()
            && m_activeLogView->view()->followTail() != on)
            m_activeLogView->view()->setFollowTail(on);
    });

    connect(ui->actionScanDirectory, &QAction::triggered, this, &MainWindow::onScanDirectoryClicked);
    m_newTabFromClipboardAction = new QAction(tr("New Tab from &Clipboard"), this);
    m_newTabFromClipboardAction->setObjectName(QStringLiteral("actionNewTabFromClipboard"));
    m_newTabFromClipboardAction->setToolTip(tr("Open text from the clipboard in a new log tab"));
    connect(m_newTabFromClipboardAction, &QAction::triggered, this, &MainWindow::openClipboardTab);
    ui->menuFile->insertAction(ui->actionScanDirectory, m_newTabFromClipboardAction);
    m_shortcutActions.insert(QStringLiteral("newTabFromClipboard"), m_newTabFromClipboardAction);
    // Вывод команды как растущий лог (F-7): только по явному действию.
    QAction* openCommandAction = new QAction(tr("Open Co&mmand Output..."), this);
    openCommandAction->setObjectName(QStringLiteral("actionOpenCommandOutput"));
    openCommandAction->setToolTip(tr("Run a command and show its output as a growing log"));
    connect(openCommandAction, &QAction::triggered, this, &MainWindow::openCommandOutputDialog);
    ui->menuFile->insertAction(ui->menuRecentFiles->menuAction(), openCommandAction);
    connect(ui->actionCloseTab, &QAction::triggered, this, [this]() {
        if (ui->tabWidget->count() > 0)
            closeTab(ui->tabWidget->currentIndex());
    });
    connect(ui->actionExit, &QAction::triggered, this, &QWidget::close);
    // Сессии (R-5): файл *.dlsession — вкладки целиком, схема и колонки.
    m_sessionController = new SessionController(this);
    QAction* openSessionAction = new QAction(tr("Open Session..."), this);
    openSessionAction->setToolTip(tr("Open the tabs of a saved session next to the open ones"));
    connect(openSessionAction, &QAction::triggered, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(this, tr("Open Session"), m_lastOpenDir,
            tr("DendroLog sessions (*.dlsession);;All files (*)"));
        if (!path.isEmpty())
            openSessionFile(path);
    });
    QAction* saveSession = new QAction(tr("Save Session As..."), this);
    saveSession->setObjectName(QStringLiteral("saveSessionAction"));
    saveSession->setToolTip(tr("Save all tabs with their filters, bookmarks and positions to a file"));
    connect(saveSession, &QAction::triggered, this, &MainWindow::saveSessionAs);
    ui->menuFile->insertActions(ui->actionCloseTab, { openSessionAction, saveSession });
    ui->menuFile->insertSeparator(ui->actionCloseTab);
    connect(m_sessionController, &SessionController::reportChanged, this, [this]() {
        if (m_sessionReportLink && m_sessionController->report().isEmpty())
            m_sessionReportLink->hide(); // вкладки с проблемами закрыты
    });
    // Сессия окна для контроллера: вкладки по порядку ряда, схема и колонки.
    m_sessionController->setWindow({
        [this]() { return logViews(); },
        [this]() { return qobject_cast<LogViewWidget*>(ui->tabWidget->currentWidget()); },
        [this]() {
            SessionController::WindowSettings w;
            w.schema = m_schemas->activeSchema();
            w.schemaName = m_schemas->activeSchemaName();
            w.showFields = m_schemas->showFields();
            w.visibleFields = m_schemas->visibleFieldNames();
            return w;
        } });
    // Ctrl+Shift+T — вернуть закрытую вкладку; прошлый сеанс — ссылкой на
    // стартовом экране (последняя сессия читается в startUp).
    QAction* reopenTab = new QAction(tr("Reopen Closed Tab"), this);
    reopenTab->setEnabled(false);
    connect(reopenTab, &QAction::triggered, this, &MainWindow::reopenClosedTab);
    connect(m_sessionController, &SessionController::closedTabsChanged, reopenTab,
            [reopenTab](int count) { reopenTab->setEnabled(count > 0); });
    ui->menuFile->insertAction(ui->actionCloseTab, reopenTab);
    m_shortcutActions.insert(QStringLiteral("reopenTab"), reopenTab);
    connect(m_sessionController, &SessionController::lastSessionAvailabilityChanged,
            m_welcome, &WelcomeWidget::setRestoreSessionAvailable);
    connect(m_welcome, &WelcomeWidget::restoreSessionRequested, this, [this]() {
        QString error;
        if (const std::optional<SessionState> session = m_sessionController->takeLastSession(&error))
            openSession(*session, m_sessionController->lastSessionFile(), SessionController::Origin::LastSession);
        else
            statusBar()->showMessage(tr("Could not restore the previous session: %1").arg(error), 10000);
    });
    connect(ui->actionZoomIn,  &QAction::triggered, this, [this]() { changeFontSize(+1); });
    connect(ui->actionZoomOut, &QAction::triggered, this, [this]() { changeFontSize(-1); });
    connect(ui->actionZoomReset, &QAction::triggered, this, [this]() { changeFontSize(0); });
    connect(ui->actionShowAllLevels, &QAction::triggered, this, &MainWindow::showAllLevels);
    connect(ui->actionResetAllFilters, &QAction::triggered,
            this, &MainWindow::resetAllFiltersOnActiveView);
    ui->menuRecentFiles->setToolTipsVisible(true);

    // "Tools" menu: field schemas and Settings.
    QMenu* menuTools = menuBar()->addMenu(tr("&Tools"));
    QAction* schemasAction = menuTools->addAction(tr("Field &Schemas..."));
    connect(schemasAction, &QAction::triggered, this, &MainWindow::onManagePatterns);
    QAction* findSchemaAction = menuTools->addAction(tr("&Find a Schema..."));
    findSchemaAction->setObjectName(QStringLiteral("findSchemaAction"));
    findSchemaAction->setToolTip(tr("Variants of field schemas for the lines of this tab: your schemas, "
                                    "the structure of the lines, AI"));
    connect(findSchemaAction, &QAction::triggered, this, &MainWindow::openSchemaCandidates);
    // Схема всем вкладкам (U-43: из View) — рядом с остальной работой со схемами.
    if (m_applySchemaToAllAction)
        menuTools->addAction(m_applySchemaToAllAction);
    menuTools->addSeparator();
    QAction* settingsAction = menuTools->addAction(tr("Settings..."));
    connect(settingsAction, &QAction::triggered, this, &MainWindow::onSettingsTriggered);
    m_shortcutActions.insert(QStringLiteral("settings"), settingsAction);

    setupHelpMenu();

    // В конец подменю View → Panels, под переключателями доков (U-43), —
    // сброс раскладки панелей к дефолтной. Переключатели addPanelToggle
    // вставляет перед сепаратором подменю, так что этот пункт остаётся внизу.
    {
        QAction* resetLayout = ui->menuPanels->addAction(tr("Reset Panel Layout"));
        connect(resetLayout, &QAction::triggered,
                this, &MainWindow::applyDefaultPanelLayout);
    }

    // Файлы можно бросать в окно из проводника.
    setAcceptDrops(true);

    // Search input is created in code because the .ui currently defines only actions.
    // Placeholder (с текущим сочетанием клавиш) ставит applyShortcuts().
    m_searchLineEdit = new QuickSearchField(ui->findToolBar);
    m_searchLineEdit->setObjectName("searchLineEdit");
    m_searchLineEdit->setMinimumWidth(160);
    m_searchLineEdit->setMaximumWidth(280);
    m_searchLineEdit->setClearButtonEnabled(true);
    ui->findToolBar->insertWidget(ui->actionSearchPrevious, m_searchLineEdit);

    // Переключатели запроса — «Aa» (регистр), «ab» (слово целиком), «.*»
    // (регекс) — рядом с полем; состояние и история живут между запусками.
    {
        AppSettings& settings = AppSettings::instance();
        QuickSearchField* field = m_searchLineEdit;
        field->matchCaseAction()->setChecked(settings.quickSearchMatchCase());
        field->wholeWordAction()->setChecked(settings.quickSearchWholeWord());
        field->regexAction()->setChecked(settings.quickSearchRegex());
        field->setHistory(settings.quickSearchHistory());
        const struct { QAction* action; const char* id; } toggles[] = {
            {field->matchCaseAction(), "findMatchCase"},
            {field->wholeWordAction(), "findWholeWord"},
            {field->regexAction(), "findRegex"},
        };
        for (const auto& t : toggles) {
            setBaseToolTip(t.action, t.action->toolTip());
            ui->findToolBar->insertAction(ui->actionSearchPrevious, t.action);
            m_shortcutActions.insert(QString::fromLatin1(t.id), t.action);
        }
        // В ini — сразу: не теряется при аварии, а у второго окна
        // (--new-instance) пропадает только то, что оно перепишет само.
        connect(field, &QuickSearchField::optionsChanged, this, [field]() {
            AppSettings& s = AppSettings::instance();
            s.setQuickSearchMatchCase(field->matchCaseAction()->isChecked());
            s.setQuickSearchWholeWord(field->wholeWordAction()->isChecked());
            s.setQuickSearchRegex(field->regexAction()->isChecked());
            s.saveQuickSearch();
        });
        connect(field, &QuickSearchField::historyChanged, this, [](const QStringList& entries) {
            AppSettings::instance().setQuickSearchHistory(entries);
            AppSettings::instance().saveQuickSearch();
        });
        // Запрос из истории — сразу поиск вперёд: повтор без набора.
        connect(field, &QuickSearchField::historyActivated, this,
                [this]() { onSearchNextTriggered(); });
    }

    // «All» — тот же текст, но списком всех строк в панели Search: поле
    // тулбара прыгает по совпадениям, панель их перечисляет.
    m_findAllAction = new QAction(tr("All"), this);
    setBaseToolTip(m_findAllAction,
        tr("Find all: list every line with this text in the Search panel\n"
           "(the log is not filtered; match case, whole word and regex carry over)"));
    ui->findToolBar->addAction(m_findAllAction);
    connect(m_findAllAction, &QAction::triggered, this, [this]() {
        TextQuery query = m_searchLineEdit->query();
        // Пустое поле — просто открыть панель; невалидный регекс — не идём.
        if (!query.isEmpty() && !takeQuickSearchQuery(&query))
            return;
        findAllInSearchPanel(query);
    });
    m_shortcutActions.insert(QStringLiteral("findAll"), m_findAllAction);
    // Подложка «не найдено» живёт до правки запроса или флагов — это делает
    // само поле.

    // Connect search actions
    connect(m_searchLineEdit, &QLineEdit::returnPressed, this, &MainWindow::onSearchEnterPressed);
    connect(ui->actionSearchNext, &QAction::triggered, this, &MainWindow::onSearchNextTriggered);
    connect(ui->actionSearchPrevious, &QAction::triggered, this, &MainWindow::onSearchPreviousTriggered);

    // Быстрый поиск идёт в фоне; Esc в поле поиска его отменяет.
    QAction* cancelSearchAction = new QAction(tr("Cancel Search"), m_searchLineEdit);
    cancelSearchAction->setShortcut(QKeySequence(Qt::Key_Escape));
    cancelSearchAction->setShortcutContext(Qt::WidgetShortcut);
    static_cast<QWidget*>(m_searchLineEdit)->addAction(cancelSearchAction);
    connect(cancelSearchAction, &QAction::triggered, this, [this]() {
        if (m_activeLogView && m_activeLogView->isQuickSearchRunning()) {
            m_activeLogView->cancelQuickSearch();
            m_quickSearchStatusShown = false;
            m_statusLabel->setText(tr("Search cancelled."));
        }
    });

    // Quick-search focus action (Ctrl+F by default): just move focus to the
    // search field and pre-select its text for an immediate new query.
    // Тулбар Find скрыт (контекстное меню окна) — показать: фокус в
    // невидимое поле ничего бы не дал.
    QAction* focusSearchAction = new QAction(tr("Find"), this);
    connect(focusSearchAction, &QAction::triggered, this, [this]() {
        if (ui->findToolBar->isHidden())
            ui->findToolBar->show();
        m_searchLineEdit->setFocus(Qt::ShortcutFocusReason);
        m_searchLineEdit->selectAll();
    });
    addAction(focusSearchAction);   // window-level shortcut
    m_shortcutActions.insert(QStringLiteral("focusSearch"), focusSearchAction);

    // Действия поиска живут только в тулбаре Find, а сочетание действия
    // работает, пока виден хоть один его виджет: скрытый тулбар (контекстное
    // меню окна) отнимал бы F3, Shift+F3, Ctrl+Shift+F и Alt+C/W/R. Окно —
    // ещё один их виджет, всегда видимый; одно действие — одно сочетание,
    // неоднозначности нет. Сработав, команда показывает скрытый тулбар:
    // искать невидимый запрос и щёлкать невидимыми переключателями нельзя.
    for (QAction* findAction : { ui->actionSearchNext, ui->actionSearchPrevious, m_findAllAction,
                                 m_searchLineEdit->matchCaseAction(),
                                 m_searchLineEdit->wholeWordAction(),
                                 m_searchLineEdit->regexAction() }) {
        addAction(findAction);
        connect(findAction, &QAction::triggered, this, [this]() {
            if (ui->findToolBar->isHidden())
                ui->findToolBar->show();
        });
    }

    // Перенос текущей строки (U-23): пункт под Word Wrap. Сочетание (Пробел)
    // действует, только пока фокус в логе — у каждого view вкладки и у
    // выдачи Search (attachLineWrapAction): в полях ввода и на кнопках
    // панелей Пробел остаётся своим.
    {
        m_toggleLineWrapAction = new QAction(tr("Wrap / Unwrap Current Line"), this);
        m_toggleLineWrapAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        connect(m_toggleLineWrapAction, &QAction::triggered, this, [this]() {
            LogListView* target = nullptr;
            for (QWidget* w = QApplication::focusWidget(); w && !target; w = w->parentWidget())
                target = qobject_cast<LogListView*>(w);
            if (!target && m_activeLogView)
                target = m_activeLogView->view();
            if (target && !target->toggleCurrentLineWrap())
                m_statusLabel->setText(tr("The current line fits the window: nothing to wrap"));
        });
        const QList<QAction*> viewActions = ui->menuView->actions();
        const int wrapAt = viewActions.indexOf(ui->actionWordWrap);
        QAction* after = wrapAt >= 0 && wrapAt + 1 < viewActions.size() ? viewActions[wrapAt + 1] : nullptr;
        if (after)
            ui->menuView->insertAction(after, m_toggleLineWrapAction);
        else
            ui->menuView->addAction(m_toggleLineWrapAction);
        m_shortcutActions.insert(QStringLiteral("toggleLineWrap"), m_toggleLineWrapAction);
        attachLineWrapAction(m_searchResultsView);
        for (int i = 0; ui->tabWidget && i < ui->tabWidget->count(); ++i)
            if (auto* tab = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(i)))
                attachLineWrapAction(tab->view());
    }

    // Метка файла слитой вкладки (U-23): View → File Labels, настройка
    // глобальная — view и легенды вкладок следуют за AppSettings сами.
    {
        QMenu* labels = new QMenu(tr("File Labels"), this);
        labels->setObjectName(QStringLiteral("menuFileLabels"));
        auto* group = new QActionGroup(labels);
        const struct { FileLabelMode mode; const char* text; const char* id; } modes[] = {
            {FileLabelMode::Name, QT_TR_NOOP("Name"), "fileLabelsName"},
            {FileLabelMode::ColorOnly, QT_TR_NOOP("Color Only"), "fileLabelsColorOnly"},
            {FileLabelMode::Hidden, QT_TR_NOOP("Hidden"), "fileLabelsHidden"},
        };
        for (const auto& m : modes) {
            QAction* a = labels->addAction(tr(m.text));
            a->setCheckable(true);
            a->setActionGroup(group);
            a->setChecked(AppSettings::instance().fileLabelMode() == m.mode);
            const FileLabelMode mode = m.mode;
            connect(a, &QAction::triggered, this, [mode]() {
                AppSettings::instance().setFileLabelMode(mode);
                AppSettings::instance().save();
            });
            connect(&AppSettings::instance(), &AppSettings::settingsChanged, a, [a, mode]() {
                a->setChecked(AppSettings::instance().fileLabelMode() == mode);
            });
            m_shortcutActions.insert(QString::fromLatin1(m.id), a);
        }
        const QList<QAction*> viewActions = ui->menuView->actions();
        const int wrapAt = viewActions.indexOf(m_toggleLineWrapAction);
        QAction* after = wrapAt >= 0 && wrapAt + 1 < viewActions.size() ? viewActions[wrapAt + 1] : nullptr;
        if (after)
            ui->menuView->insertMenu(after, labels);
        else
            ui->menuView->addMenu(labels);
    }

    // Номера строк (U-23, часть 3): View → Line Numbers, общая настройка.
    {
        QAction* numbers = new QAction(tr("Line Numbers"), this);
        numbers->setCheckable(true);
        numbers->setChecked(AppSettings::instance().lineNumbers());
        connect(numbers, &QAction::toggled, this, [](bool on) {
            if (AppSettings::instance().lineNumbers() == on)
                return;
            AppSettings::instance().setLineNumbers(on);
            AppSettings::instance().save();
        });
        connect(&AppSettings::instance(), &AppSettings::settingsChanged, numbers, [numbers]() {
            numbers->setChecked(AppSettings::instance().lineNumbers());
        });
        const QList<QAction*> viewActions = ui->menuView->actions();
        const int wrapAt = viewActions.indexOf(m_toggleLineWrapAction);
        QAction* after = wrapAt >= 0 && wrapAt + 2 < viewActions.size() ? viewActions[wrapAt + 2] : nullptr;
        if (after)
            ui->menuView->insertAction(after, numbers);
        else
            ui->menuView->addAction(numbers);
        m_shortcutActions.insert(QStringLiteral("lineNumbers"), numbers);
    }

    // Колонка дельты времени (F-8): View → Time Delta, общая настройка, за
    // номерами строк.
    {
        QAction* delta = new QAction(tr("Time Delta"), this);
        delta->setObjectName(QStringLiteral("timeDeltaAction"));
        delta->setCheckable(true);
        delta->setChecked(AppSettings::instance().timeDelta());
        connect(delta, &QAction::toggled, this, [](bool on) {
            if (AppSettings::instance().timeDelta() == on)
                return;
            AppSettings::instance().setTimeDelta(on);
            AppSettings::instance().save();
        });
        connect(&AppSettings::instance(), &AppSettings::settingsChanged, delta, [delta]() {
            delta->setChecked(AppSettings::instance().timeDelta());
        });
        const QList<QAction*> viewActions = ui->menuView->actions();
        const int numbersAt = viewActions.indexOf(m_shortcutActions.value(QStringLiteral("lineNumbers")));
        QAction* after = numbersAt >= 0 && numbersAt + 1 < viewActions.size()
            ? viewActions[numbersAt + 1] : nullptr;
        if (after)
            ui->menuView->insertAction(after, delta);
        else
            ui->menuView->addAction(delta);
        m_shortcutActions.insert(QStringLiteral("timeDelta"), delta);

        // Разрывы во времени между строками (U-25): View → Time Gaps, общая
        // настройка за Time Delta; команда без сочетания.
        QAction* gaps = new QAction(tr("Time Gaps"), this);
        gaps->setObjectName(QStringLiteral("timeGapsAction"));
        gaps->setCheckable(true);
        gaps->setChecked(AppSettings::instance().timeGaps());
        connect(gaps, &QAction::toggled, this, [](bool on) {
            if (AppSettings::instance().timeGaps() == on)
                return;
            AppSettings::instance().setTimeGaps(on);
            AppSettings::instance().save();
        });
        connect(&AppSettings::instance(), &AppSettings::settingsChanged, gaps, [gaps]() {
            gaps->setChecked(AppSettings::instance().timeGaps());
        });
        const QList<QAction*> afterDelta = ui->menuView->actions();
        const int deltaAt = afterDelta.indexOf(delta);
        QAction* next = deltaAt >= 0 && deltaAt + 1 < afterDelta.size() ? afterDelta[deltaAt + 1] : nullptr;
        if (next)
            ui->menuView->insertAction(next, gaps);
        else
            ui->menuView->addAction(gaps);
        m_shortcutActions.insert(QStringLiteral("timeGaps"), gaps);
    }

    // Цвета ANSI (F-3): View → ANSI Colors, общая настройка рядом с номерами
    // строк; коды сняты в любом случае.
    {
        QAction* ansi = new QAction(tr("ANSI Colors"), this);
        ansi->setObjectName(QStringLiteral("ansiColorsAction"));
        ansi->setCheckable(true);
        ansi->setChecked(AppSettings::instance().ansiColors());
        connect(ansi, &QAction::toggled, this, [](bool on) {
            if (AppSettings::instance().ansiColors() == on)
                return;
            AppSettings::instance().setAnsiColors(on);
            AppSettings::instance().save();
        });
        connect(&AppSettings::instance(), &AppSettings::settingsChanged, ansi, [ansi]() {
            ansi->setChecked(AppSettings::instance().ansiColors());
        });
        const QList<QAction*> viewActions = ui->menuView->actions();
        const int numbersAt = viewActions.indexOf(m_shortcutActions.value(QStringLiteral("lineNumbers")));
        QAction* after = numbersAt >= 0 && numbersAt + 1 < viewActions.size()
            ? viewActions[numbersAt + 1] : nullptr;
        if (after)
            ui->menuView->insertAction(after, ansi);
        else
            ui->menuView->addAction(ansi);

        // Выделенное слово во всех видимых строках (U-49): View → Highlight
        // Selected Text, общая настройка за ANSI Colors; команда без сочетания.
        QAction* occurrences = new QAction(tr("Highlight Selected Text"), this);
        occurrences->setObjectName(QStringLiteral("highlightOccurrencesAction"));
        occurrences->setCheckable(true);
        occurrences->setChecked(AppSettings::instance().highlightOccurrences());
        connect(occurrences, &QAction::toggled, this, [](bool on) {
            if (AppSettings::instance().highlightOccurrences() == on)
                return;
            AppSettings::instance().setHighlightOccurrences(on);
            AppSettings::instance().save();
        });
        connect(&AppSettings::instance(), &AppSettings::settingsChanged, occurrences, [occurrences]() {
            occurrences->setChecked(AppSettings::instance().highlightOccurrences());
        });
        const QList<QAction*> afterAnsi = ui->menuView->actions();
        const int ansiAt = afterAnsi.indexOf(ansi);
        QAction* next = ansiAt >= 0 && ansiAt + 1 < afterAnsi.size() ? afterAnsi[ansiAt + 1] : nullptr;
        if (next)
            ui->menuView->insertAction(next, occurrences);
        else
            ui->menuView->addAction(occurrences);
        m_shortcutActions.insert(QStringLiteral("highlightOccurrences"), occurrences);
    }

    // Меню Go (U-43): все переходы — к строке и времени, история, ошибки и
    // предупреждения, закладки, «нулевая» строка дельты времени.
    // Go to Line / Time (Ctrl+G) — первым.
    m_goToAction = new QAction(tr("Go to Line / Time…"), this);
    connect(m_goToAction, &QAction::triggered, this, &MainWindow::showGoToDialog);
    ui->menuGo->addAction(m_goToAction);
    m_shortcutActions.insert(QStringLiteral("goTo"), m_goToAction);

    // То же время в другой вкладке (U-26).
    m_sameTimeInTabAction = new QAction(tr("Same Time in Another Tab…"), this);
    m_sameTimeInTabAction->setObjectName(QStringLiteral("sameTimeInTabAction"));
    connect(m_sameTimeInTabAction, &QAction::triggered, this, &MainWindow::showSameTimeInTabDialog);
    ui->menuGo->addAction(m_sameTimeInTabAction);
    m_shortcutActions.insert(QStringLiteral("sameTimeInTab"), m_sameTimeInTabAction);

    // История переходов вкладки (R-7): Alt+← / Alt+→, рядом с Go to.
    // Доступность — по истории активной вкладки (updateTabCommands, U-47).
    {
        const auto addHistoryAction = [this](const QString& text, const QString& shortcutId,
                                             bool forward) {
            auto* action = new QAction(text, this);
            connect(action, &QAction::triggered, this, [this, forward]() {
                if (!m_activeLogView)
                    return;
                if (!m_activeLogView->navigateHistory(forward))
                    m_statusLabel->setText(forward ? tr("No later place in navigation history")
                                                   : tr("No earlier place in navigation history"));
                updateTabCommands();
            });
            ui->menuGo->addAction(action);
            m_shortcutActions.insert(shortcutId, action);
            return action;
        };
        m_navBackAction = addHistoryAction(tr("Navigate Back"), QStringLiteral("navigateBack"), false);
        m_navForwardAction = addHistoryAction(tr("Navigate Forward"), QStringLiteral("navigateForward"), true);
    }
    ui->menuGo->addSeparator();

    // Следующая / предыдущая ошибка (F8 / Shift+F8) и предупреждение
    // (F7 / Shift+F7) среди показанных строк активной вкладки.
    {
        const LogLevelMask errors = levelBit(LogLevel::Error) | levelBit(LogLevel::Fatal);
        const LogLevelMask warnings = levelBit(LogLevel::Warn);
        const auto addLevelJump = [this](const QString& text, const QString& shortcutId,
                                         LogLevelMask levels, bool forward) {
            QAction* action = new QAction(text, this);
            connect(action, &QAction::triggered, this, [this, levels, forward]() {
                if (m_activeLogView)
                    m_activeLogView->goToLevel(levels, forward);
            });
            ui->menuGo->addAction(action);
            m_shortcutActions.insert(shortcutId, action);
        };
        addLevelJump(tr("Next Error"), QStringLiteral("nextError"), errors, true);
        addLevelJump(tr("Previous Error"), QStringLiteral("prevError"), errors, false);
        addLevelJump(tr("Next Warning"), QStringLiteral("nextWarning"), warnings, true);
        addLevelJump(tr("Previous Warning"), QStringLiteral("prevWarning"), warnings, false);
        ui->menuGo->addSeparator();
    }

    // Закладки (R-2): поставить / снять на выбранной строке (Ctrl+F2),
    // следующая / предыдущая видимая (F2 / Shift+F2).
    {
        QAction* toggle = new QAction(tr("Add / Remove Bookmark"), this);
        connect(toggle, &QAction::triggered, this, [this]() {
            // Фокус в выдаче Search (U-19) — закладка строки вкладки-источника.
            QWidget* focus = QApplication::focusWidget();
            if (m_searchResultsView && focus
                && (focus == m_searchResultsView || m_searchResultsView->isAncestorOf(focus))) {
                toggleSearchResultBookmark(m_searchResultsView->userSelectedRow());
                return;
            }
            if (m_activeLogView && !m_activeLogView->toggleBookmarkAtSelection())
                m_statusLabel->setText(tr("Select a line to bookmark it"));
        });
        ui->menuGo->addAction(toggle);
        m_shortcutActions.insert(QStringLiteral("toggleBookmark"), toggle);
        const auto addBookmarkJump = [this](const QString& text, const QString& id, bool forward) {
            QAction* action = new QAction(text, this);
            connect(action, &QAction::triggered, this, [this, forward]() {
                if (m_activeLogView)
                    m_activeLogView->goToBookmark(forward);
            });
            ui->menuGo->addAction(action);
            m_shortcutActions.insert(id, action);
        };
        addBookmarkJump(tr("Next Bookmark"), QStringLiteral("nextBookmark"), true);
        addBookmarkJump(tr("Previous Bookmark"), QStringLiteral("prevBookmark"), false);
        ui->menuGo->addSeparator();
    }

    // Дельта времени (F-8): «нулевая» на выбранной строке (повтор снимает).
    {
        QAction* zero = new QAction(tr("Set / Clear Time Zero"), this);
        zero->setObjectName(QStringLiteral("timeZeroAction"));
        connect(zero, &QAction::triggered, this, [this]() {
            if (!m_activeLogView)
                return;
            const int row = m_activeLogView->view()->userSelectedRow();
            if (row < 0)
                m_statusLabel->setText(tr("Select a line to make it the time zero"));
            else if (!m_activeLogView->model()->toggleTimeZero(row))
                m_statusLabel->setText(tr("The line has no timestamp"));
        });
        ui->menuGo->addAction(zero);
        m_shortcutActions.insert(QStringLiteral("timeZero"), zero);
    }
    ui->menuGo->addSeparator();
    // Следующий / предыдущий разрыв во времени (U-72) среди показанных строк.
    {
        const auto addGapJump = [this](const QString& text, const QString& shortcutId, bool forward) {
            QAction* action = new QAction(text, this);
            connect(action, &QAction::triggered, this, [this, forward]() {
                if (m_activeLogView)
                    m_activeLogView->goToTimeGap(forward);
            });
            ui->menuGo->addAction(action);
            m_shortcutActions.insert(shortcutId, action);
        };
        addGapJump(tr("Next Time Gap"), QStringLiteral("nextTimeGap"), true);
        addGapJump(tr("Previous Time Gap"), QStringLiteral("prevTimeGap"), false);
    }

    // Переход к строкам, дописанным ниже экрана («↓ N new lines» — та же
    // команда, что щелчок по плашке вкладки).
    {
        QAction* action = new QAction(tr("Go to New Lines"), this);
        connect(action, &QAction::triggered, this, [this]() {
            if (m_activeLogView)
                m_activeLogView->view()->goToNewLines();
        });
        // В первую группу меню Go — сразу за Go to Line / Time.
        ui->menuGo->insertAction(m_navBackAction, action);
        m_shortcutActions.insert(QStringLiteral("goToNewLines"), action);
    }

    // Полный лог (R-3): фильтры вкладки приостановлены, выбранная строка — на
    // месте; та же команда возвращает отфильтрованный вид. Пункт отмечен,
    // пока показ идёт (updateFullLogAction).
    {
        m_fullLogAction = new QAction(tr("Show in Full Log"), this);
        m_fullLogAction->setCheckable(true);
        connect(m_fullLogAction, &QAction::triggered, this, [this]() {
            if (!m_activeLogView) {
                updateFullLogAction();
                return;
            }
            if (!m_activeLogView->toggleFullLog())
                m_statusLabel->setText(tr("No level, time or text filter hides lines in this tab: "
                                          "the full log is already shown"));
            updateFullLogAction();
        });
        // Меню Filters (U-43): показ — тоже действие над фильтрами вкладки.
        ui->menuFilters->addAction(m_fullLogAction);
        m_shortcutActions.insert(QStringLiteral("fullLog"), m_fullLogAction);
    }

    // Replace static dock-toggle actions with QDockWidget::toggleViewAction()
    // so checkmarks automatically reflect actual dock visibility
    {
        auto setupDockToggle = [this](QMenu* menu, QAction* staticAction, QDockWidget* dock,
                                      const QString& text, const QString& shortcutId) -> QAction* {
            QAction* a = dock->toggleViewAction();
            a->setText(text);
            menu->insertAction(staticAction, a);
            menu->removeAction(staticAction);
            if (!shortcutId.isEmpty())
                m_shortcutActions.insert(shortcutId, a);
            return a;
        };
        setupDockToggle(ui->menuPanels, ui->actionToggle_Text_Filters_Panel,
                        ui->textFilterDockWidget, tr("Text Filters"),
                        QStringLiteral("panelTextFilters"));
        setupDockToggle(ui->menuPanels, ui->actionToggle_Directory_Scanner_Panel,
                        ui->directoryScannerDockWidget, tr("Directory Scanner"),
                        QStringLiteral("panelDirScanner"));
        setupDockToggle(ui->menuPanels, ui->actionToggle_Time_Filter_Panel,
                        ui->timeFilterDockWidget, tr("Time Filter"),
                        QStringLiteral("panelTimeFilter"));
        setupDockToggle(ui->menuPanels, ui->actionToggle_Field_Visibility_Panel,
                        ui->fieldVisibilityDockWidget, tr("Log Fields"),
                        QStringLiteral("panelFields"));
    }

    if (ui->tabWidget)
    {
        // Крестик вкладки и средняя кнопка мыши (LogTabBar эмитит тот же сигнал)
        // идут через общий closeTab().
        connect(ui->tabWidget, &QTabWidget::tabCloseRequested,
                this, [this](int index) { closeTab(index); });
        connect(ui->tabWidget, &QTabWidget::currentChanged,
                this, &MainWindow::onCurrentTabChanged);
        // Правый клик по заголовку — контекстное меню; бросок вкладки на вкладку
        // — объединение документов.
        connect(ui->tabWidget, &LogTabWidget::tabContextMenuRequested,
                this, &MainWindow::onTabContextMenu);
        connect(ui->tabWidget, &LogTabWidget::mergeTabsRequested,
                this, &MainWindow::mergeTabs);
        connect(ui->tabWidget, &LogTabWidget::tabRenameRequested,
                this, &MainWindow::beginRenameTab);
        connect(ui->tabWidget, &LogTabWidget::tabRenamed,
                this, &MainWindow::onTabRenamed);
        // Нет вкладок — стартовый экран вместо пустой рамки.
        connect(ui->tabWidget, &LogTabWidget::tabCountChanged,
                this, &MainWindow::updateWelcomeVisibility);
        updateWelcomeVisibility();

        if (ui->tabWidget->count() > 0)
        {
            onCurrentTabChanged(ui->tabWidget->currentIndex());
        }
    }

    if (!m_activeLogView)
    {
        updateStatusBarDefaultText();
        updateLogLevelFilterButtons();
        updateFilterInputsFromModel();
    }

    loadSettings();
    applyAutoReloadSettings();
    refreshToolIcons();

    // Configurable keyboard shortcuts: map the remaining actions and assign the
    // current sequences. Re-apply automatically when the user edits them.
    registerShortcutActions();
    registerTabCommands();
    applyShortcuts();
    connect(&ShortcutManager::instance(), &ShortcutManager::shortcutsChanged,
            this, &MainWindow::applyShortcuts);
    m_constructed = true;
}

// ---------------------------------------------------------------------------
void MainWindow::registerShortcutActions()
{
    // Dock-toggle actions and the Settings action are inserted into
    // m_shortcutActions where they are created; register the static ones here.
    m_shortcutActions.insert(QStringLiteral("open"),       ui->actionOpen);
    m_shortcutActions.insert(QStringLiteral("saveAs"),     ui->actionSaveAs);
    m_shortcutActions.insert(QStringLiteral("closeTab"),   ui->actionCloseTab);
    m_shortcutActions.insert(QStringLiteral("quit"),       ui->actionExit);
    m_shortcutActions.insert(QStringLiteral("reload"),     ui->actionReloadFile);
    m_shortcutActions.insert(QStringLiteral("autoReload"), ui->actionAutoReload);
    m_shortcutActions.insert(QStringLiteral("followTail"), ui->actionFollowTail);
    m_shortcutActions.insert(QStringLiteral("searchNext"), ui->actionSearchNext);
    m_shortcutActions.insert(QStringLiteral("searchPrev"), ui->actionSearchPrevious);
    m_shortcutActions.insert(QStringLiteral("wordWrap"),   ui->actionWordWrap);
    m_shortcutActions.insert(QStringLiteral("zoomIn"),     ui->actionZoomIn);
    m_shortcutActions.insert(QStringLiteral("zoomOut"),    ui->actionZoomOut);
    m_shortcutActions.insert(QStringLiteral("zoomReset"),  ui->actionZoomReset);
    m_shortcutActions.insert(QStringLiteral("levelFatal"), ui->actionFatal);
    m_shortcutActions.insert(QStringLiteral("levelError"), ui->actionError);
    m_shortcutActions.insert(QStringLiteral("levelWarn"),  ui->actionWarn);
    m_shortcutActions.insert(QStringLiteral("levelInfo"),  ui->actionInfo);
    m_shortcutActions.insert(QStringLiteral("levelDebug"), ui->actionDebug);
    m_shortcutActions.insert(QStringLiteral("levelTrace"), ui->actionTrace);
    m_shortcutActions.insert(QStringLiteral("levelAll"),   ui->actionShowAllLevels);
    m_shortcutActions.insert(QStringLiteral("resetFilters"), ui->actionResetAllFilters);
}

// ---------------------------------------------------------------------------
void MainWindow::applyShortcuts()
{
    const ShortcutManager& mgr = ShortcutManager::instance();
    for (const auto& cmd : mgr.commands()) {
        if (QAction* a = m_shortcutActions.value(cmd.id, nullptr)) {
            a->setShortcut(mgr.sequence(cmd.id));
            // Имя команды ShortcutManager — по нему действие находит оконный
            // смоук-тест (tests/mainwindow_smoke), не завися от текста пункта.
            a->setProperty("commandId", cmd.id);
        }
    }

    // Подсказки кнопок — с текущими сочетаниями (дописываются к первой строке).
    for (QAction* a : findChildren<QAction*>()) {
        const QVariant base = a->property(kBaseToolTipProperty);
        if (!base.isValid())
            continue;
        a->setToolTip(composedToolTip(a));
    }

    const QKeySequence findSeq = mgr.sequence(QStringLiteral("focusSearch"));
    if (m_searchLineEdit)
    {
        m_searchLineEdit->setPlaceholderText(findSeq.isEmpty()
            ? tr("Find in log")
            : tr("Find in log (%1)").arg(findSeq.toString(QKeySequence::NativeText)));
        const auto keys = [&mgr](const char* id) {
            return mgr.sequence(QString::fromLatin1(id)).toString(QKeySequence::NativeText);
        };
        QString tip = tr("Find in log: Enter — next");
        if (!keys("searchNext").isEmpty())
            tip += QStringLiteral(" (%1)").arg(keys("searchNext"));
        if (!keys("searchPrev").isEmpty())
            tip += tr(", %1 — previous").arg(keys("searchPrev"));
        tip += QLatin1Char('\n') + tr("Down arrow — recent searches");
        m_searchLineEdit->setBaseToolTip(tip);
    }
    if (m_welcome)
        m_welcome->setShortcutHints(mgr.sequence(QStringLiteral("open")), findSeq);
}

// ---------------------------------------------------------------------------
void MainWindow::refreshToolIcons()
{
    const QColor glyph = palette().color(QPalette::ButtonText);
    ui->actionOpen->setIcon(tintedIcon(QStringLiteral(":/icons/open.svg"), glyph));
    ui->actionReloadFile->setIcon(tintedIcon(QStringLiteral(":/icons/reload.svg"), glyph));
    ui->actionAutoReload->setIcon(tintedIcon(QStringLiteral(":/icons/autoreload.svg"), glyph));
    ui->actionFollowTail->setIcon(tintedIcon(QStringLiteral(":/icons/followtail.svg"), glyph));
    ui->actionWordWrap->setIcon(tintedIcon(QStringLiteral(":/icons/wordwrap.svg"), glyph));
    ui->actionSearchPrevious->setIcon(tintedIcon(QStringLiteral(":/icons/chevron-up.svg"), glyph));
    ui->actionSearchNext->setIcon(tintedIcon(QStringLiteral(":/icons/chevron-down.svg"), glyph));
    if (m_searchLineEdit) {
        m_searchLineEdit->historyAction()->setIcon(
            tintedIcon(QStringLiteral(":/icons/chevron-down.svg"), glyph));
        m_searchLineEdit->refreshStyle();
    }
    // Точки кнопок уровней — в updateLogLevelFilterButtons (LevelButtons:
    // бледная у уровня, которого в логе нет).

    // Значок авто-обновления на вкладках — того же цвета, что и глифы.
    for (int i = 0; i < ui->tabWidget->count(); ++i)
        updateTabLabel(qobject_cast<LogViewWidget*>(ui->tabWidget->widget(i)));
    if (m_detectedSchemaCard)
        m_detectedSchemaCard->setAccentColor(AppTheme::instance().logInfo);
}

// ---------------------------------------------------------------------------
void MainWindow::updateWelcomeVisibility()
{
    const bool empty = ui->tabWidget->count() == 0;
    ui->tabWidget->setVisible(!empty);
    if (m_welcome)
        m_welcome->setVisible(empty);
    // Доступность команд над вкладкой — одно правило (U-47).
    updateTabCommands();
}

// ---------------------------------------------------------------------------
void MainWindow::updateFullLogAction()
{
    if (!m_fullLogAction)
        return;
    const bool shown = m_activeLogView && m_activeLogView->isFullLogShown();
    m_fullLogAction->setChecked(shown);
    m_fullLogAction->setText(shown ? tr("Return to Filtered View") : tr("Show in Full Log"));
    m_fullLogAction->setToolTip(shown
        ? tr("Apply the paused filters of this tab again")
        : tr("Show the selected line in the log without the filters of this tab"));
}

// ---------------------------------------------------------------------------
// Команды, которым нужна активная вкладка (U-47). Без вкладки они ничего бы
// не сделали — недоступны все сразу; с вкладкой доступны, а команды со своим
// условием (история переходов, идущий экспорт) — ещё и по нему. Новая команда
// над вкладкой — строка в перечне, а не свой setEnabled.
void MainWindow::registerTabCommands()
{
    m_tabCommands.clear();
    const auto add = [this](QAction* a, std::function<bool(LogViewWidget*)> extra = {}) {
        if (a)
            m_tabCommands.append({a, std::move(extra)});
    };
    // По имени команды (commandId).
    for (const char* id : {"closeTab", "reload", "autoReload", "followTail", "toggleLineWrap",
                           "searchNext", "searchPrev", "findAll", "goTo", "goToNewLines",
                           "nextError", "prevError", "nextWarning", "prevWarning",
                           "toggleBookmark", "nextBookmark", "prevBookmark", "timeZero",
                           "nextTimeGap", "prevTimeGap",
                           "fullLog", "levelFatal", "levelError", "levelWarn", "levelInfo",
                           "levelDebug", "levelTrace", "levelAll", "resetFilters"})
        add(m_shortcutActions.value(QString::fromLatin1(id)));
    add(m_shortcutActions.value(QStringLiteral("sameTimeInTab")),
        [this](LogViewWidget*) { return ui->tabWidget && ui->tabWidget->count() > 1; });
    add(m_shortcutActions.value(QStringLiteral("navigateBack")),
        [](LogViewWidget* v) { return v->navHistory().canGoBack(); });
    add(m_shortcutActions.value(QStringLiteral("navigateForward")),
        [](LogViewWidget* v) { return v->navHistory().canGoForward(); });
    add(m_shortcutActions.value(QStringLiteral("saveAs")),
        [this](LogViewWidget*) { return !m_exportJob || !m_exportJob->isRunning(); });
    // Без сочетания — по objectName.
    for (const char* name : {"saveSessionAction", "applySchemaToAllTabs"})
        add(findChild<QAction*>(QString::fromLatin1(name)));
    updateTabCommands();
}

void MainWindow::updateTabCommands()
{
    LogViewWidget* view = m_activeLogView;
    for (const TabCommand& c : std::as_const(m_tabCommands))
        if (c.action)
            c.action->setEnabled(view && (!c.extra || c.extra(view)));
}

// ---------------------------------------------------------------------------
void MainWindow::changeFontSize(int steps)
{
    AppSettings& settings = AppSettings::instance();
    const int size = steps == 0
        ? AppSettings::kDefaultFontSize
        : qBound(AppSettings::kMinFontSize, settings.fontSize() + steps,
                 AppSettings::kMaxFontSize);
    // settingsChanged перешрифтует все вкладки и панель результатов.
    settings.setFontSize(size);
    m_statusLabel->setText(tr("Font size: %1 pt").arg(size));
}

// ---------------------------------------------------------------------------
void MainWindow::showAllLevels()
{
    LogModel* model = m_activeLogView ? m_activeLogView->model() : nullptr;
    if (!model)
        return;
    if (!model->logLevelFilter().isEmpty())
        model->setLogLevelFilter({});
    updateLogLevelFilterButtons();
}

// ---------------------------------------------------------------------------
void MainWindow::resetAllFiltersOnActiveView()
{
    LogModel* model = m_activeLogView ? m_activeLogView->model() : nullptr;
    if (!model)
        return;
    // Полный лог (R-3): приостановленные фильтры тоже сбрасываются — вкладка
    // остаётся без фильтров.
    m_activeLogView->discardFullLogView();
    // Только включённое: каждый сброс — отдельная перефильтрация.
    if (!model->logLevelFilter().isEmpty())
        showAllLevels();
    if (model->startTimeFilter().isValid() || model->endTimeFilter().isValid())
        onResetTimeFilterClicked();
    if (model->filterRules().isActive())
        onResetTextFiltersClicked();
    if (!model->hiddenFiles().isEmpty())
        model->setHiddenFiles({});   // фильтр по файлу (U-23) — тоже
    updateFilterStatusButtons();
    syncPanelAppliedState();
    m_statusLabel->setText(tr("Level, time, text and file filters of this tab are off."));
}

// ---------------------------------------------------------------------------
QString MainWindow::logFileDialogFilter(bool forOpen) const
{
    QStringList patterns;
    for (const QString& ext : AppSettings::instance().scanExtensions()) {
        const QString e = ext.trimmed();
        if (!e.isEmpty())
            patterns << (QStringLiteral("*.") + e);
    }
    if (patterns.isEmpty())
        patterns << QStringLiteral("*.log") << QStringLiteral("*.txt");
    // Сжатые логи (F-2) открываются вкладкой, zip и tar — в Directory
    // Scanner (`*.tar.gz` покрыт `*.gz`). Save View As пишет текст, CSV
    // или JSON Lines: сохранённый под именем архива открывался бы как архив.
    if (forOpen)
        patterns << QStringLiteral("*.gz") << QStringLiteral("*.zip") << QStringLiteral("*.tar")
                 << QStringLiteral("*.tgz");

    return tr("Log files (%1);;All files (*)").arg(patterns.join(QLatin1Char(' ')));
}

MainWindow::~MainWindow()
{
    // Сигналы контроллера схем окну, которое уже разбирают, не доходят.
    disconnect(m_schemas, nullptr, this, nullptr);
    // Вкладки разрушаются позже, в ~QWidget, когда полей окна уже нет: их
    // сигналы (destroyed вкладки → SessionController::reportChanged, смена
    // текущей вкладки) не должны дойти до лямбд и слотов окна (UBSan,
    // tests/mainwindow_smoke под ASan).
    if (m_sessionController)
        disconnect(m_sessionController, nullptr, this, nullptr);
    // Выдача Search: удалённая вкладка-источник сбрасывает её (clear() →
    // statusChanged) уже после того, как окна не стало.
    if (m_searchController)
        disconnect(m_searchController, nullptr, this, nullptr);
    if (ui->tabWidget)
        disconnect(ui->tabWidget, nullptr, this, nullptr);
    // Секция Values (F-20): её модель уходит вместе с вкладками, и секция
    // сообщает новую высоту (contentHeightChanged) уже разбираемому окну.
    if (m_fieldValues)
        disconnect(m_fieldValues, nullptr, this, nullptr);
    if (m_fieldsSplitter) {
        disconnect(m_fieldsSplitter, nullptr, this, nullptr);
        m_fieldsSplitter->removeEventFilter(this);
    }
    for (QFutureWatcher<bool>* watcher : std::as_const(m_clipboardWrites)) {
        if (watcher) {
            disconnect(watcher, nullptr, this, nullptr);
            watcher->waitForFinished();
            delete watcher;
        }
    }
    m_clipboardWrites.clear();
    delete ui;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    saveSettings();
    // Последняя сессия (R-5) — только при штатном выходе и только первичным
    // окном; пустое окно прошлую не затирает (SessionController).
    m_sessionController->saveLastSession();
    // Память файлов открытых вкладок (R-4) — на диск до выхода.
    for (LogViewWidget* logView : logViews())
        logView->saveFileMemory();
    m_fileMemory->waitForWrites();
    QMainWindow::closeEvent(event);
}

static QString settingsFilePath()
{
    return AppSettings::iniFilePath();
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event)
{
    const QMimeData* mime = event->mimeData();
    if (!mime->hasUrls())
        return;
    for (const QUrl& url : mime->urls()) {
        if (url.isLocalFile()) {
            event->acceptProposedAction();
            return;
        }
    }
}

void MainWindow::dropEvent(QDropEvent* event)
{
    QStringList paths;
    for (const QUrl& url : event->mimeData()->urls()) {
        if (url.isLocalFile())
            paths << url.toLocalFile();
    }
    // Файлы открываются, папка уходит в Directory Scanner — правило одно на
    // drop, командную строку и второй экземпляр (OpenRouting::plan).
    if (!OpenRouting::plan(paths).isEmpty()) {
        event->acceptProposedAction();
        // После выхода из обработчика: сообщение (битая сессия) не держит
        // перетаскивание источника (Explorer) открытым.
        QTimer::singleShot(0, this, [this, paths]() { openFilesFromCommandLine(paths); });
    }
}

void MainWindow::applyDefaultPanelLayout()
{
    // Нижняя зона занимает всю ширину окна: таймлайн — шкала времени, ей
    // нужна длина; правая колонка живёт между тулбарами и нижней зоной.
    setCorner(Qt::BottomLeftCorner,  Qt::BottomDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::BottomDockWidgetArea);

    const QList<QDockWidget*> sideDocks {
        ui->textFilterDockWidget,
        ui->timeFilterDockWidget,
        ui->fieldVisibilityDockWidget,
        m_markerDockWidget,
        m_bookmarkDockWidget,
        m_statsDockWidget,
        m_patternsDockWidget,
        ui->directoryScannerDockWidget,
    };
    const QList<QDockWidget*> bottomDocks {
        m_timelineDockWidget,
        m_searchDockWidget,
        m_detailsDockWidget,
    };

    // Стартовое состояние — только список логов. Панели включаются по мере
    // надобности (меню View / Ctrl+F1…) и появляются уже на местах,
    // расставленных ниже: скрытый док запоминает позицию и вкладочную группу.
    for (const auto& docks : { sideDocks, bottomDocks })
        for (QDockWidget* d : docks)
            if (d) {
                d->setFloating(false);
                d->hide();
            }

    // Правая колонка: все панели одной вкладочной группой — сколько бы их ни
    // включили, они делят одно место, а не сжимают друг друга по вертикали.
    QDockWidget* prev = nullptr;
    for (QDockWidget* d : sideDocks) {
        if (!d)
            continue;
        addDockWidget(Qt::RightDockWidgetArea, d);
        if (prev)
            tabifyDockWidget(prev, d);
        prev = d;
    }

    // Низ: таймлайн во всю ширину; под ним — результаты поиска; Entry Details
    // вкладкой при результатах (обе — «инспекция» текущей позиции).
    if (m_timelineDockWidget)
        addDockWidget(Qt::BottomDockWidgetArea, m_timelineDockWidget);
    if (m_searchDockWidget) {
        addDockWidget(Qt::BottomDockWidgetArea, m_searchDockWidget);
        if (m_timelineDockWidget)
            splitDockWidget(m_timelineDockWidget, m_searchDockWidget,
                            Qt::Vertical);
    }
    if (m_detailsDockWidget) {
        addDockWidget(Qt::BottomDockWidgetArea, m_detailsDockWidget);
        if (m_searchDockWidget)
            tabifyDockWidget(m_searchDockWidget, m_detailsDockWidget);
    }
}

void MainWindow::setupHelpMenu()
{
    QMenu* menuHelp = menuBar()->addMenu(tr("&Help"));

    QAction* helpAction = menuHelp->addAction(tr("Quick Help"));
    helpAction->setShortcut(QKeySequence::HelpContents); // F1
    connect(helpAction, &QAction::triggered, this, &MainWindow::showHelp);

    menuHelp->addSeparator();

    QAction* updatesAction = menuHelp->addAction(tr("Check for Updates..."));
    connect(updatesAction, &QAction::triggered,
            this, [this]() { checkForUpdates(/*interactive=*/true); });

    QAction* aboutAction = menuHelp->addAction(tr("About DendroLog"));
    connect(aboutAction, &QAction::triggered, this, &MainWindow::showAbout);

    // Тихая проверка обновлений не чаще раза в неделю, с задержкой после
    // старта, чтобы не задерживать открытие файлов из командной строки.
    QSettings s(settingsFilePath(), QSettings::IniFormat);
    const QDate lastCheck =
        QDate::fromString(s.value(QStringLiteral("Updates/lastCheckDate")).toString(),
                          Qt::ISODate);
    if (!lastCheck.isValid() || lastCheck.daysTo(QDate::currentDate()) >= 7)
        QTimer::singleShot(3000, this, [this]() { checkForUpdates(/*interactive=*/false); });
}

void MainWindow::showHelp()
{
    if (!m_helpDialog) {
        m_helpDialog = new QDialog(this);
        m_helpDialog->setWindowTitle(tr("DendroLog — Help"));
        auto* layout = new QVBoxLayout(m_helpDialog);
        auto* browser = new QTextBrowser(m_helpDialog);
        browser->setOpenExternalLinks(true);
        const QString resource = QLocale().language() == QLocale::Russian
            ? QStringLiteral(":/help/help_ru.md")
            : QStringLiteral(":/help/help_en.md");
        QFile f(resource);
        if (f.open(QIODevice::ReadOnly))
            browser->setMarkdown(QString::fromUtf8(f.readAll()));
        layout->addWidget(browser);
        m_helpDialog->resize(780, 640);
    }
    m_helpDialog->show();
    m_helpDialog->raise();
    m_helpDialog->activateWindow();
}

void MainWindow::showAbout()
{
    const QString text = tr(
        "<h3>DendroLog %1</h3>"
        "<p>A fast viewer for large log files: multi-file tabs, structured field "
        "extraction, filtering, highlighting and live reload.</p>"
        "<p><a href=\"%2\">%2</a></p>"
        "<p>Copyright © 2026 Anton Petrov. Licensed under the MIT License.</p>"
        "<p>Built with Qt %3 (dynamically linked, LGPLv3).</p>")
        .arg(QApplication::applicationVersion(),
             UpdateChecker::repoUrl(),
             QString::fromLatin1(qVersion()));
    QMessageBox::about(this, tr("About DendroLog"), text);
}

void MainWindow::checkForUpdates(bool interactive)
{
    if (!m_updateChecker) {
        m_updateChecker = new UpdateChecker(this);

        connect(m_updateChecker, &UpdateChecker::updateAvailable,
                this, [this](const QString& version, const QString& url) {
            QSettings s(settingsFilePath(), QSettings::IniFormat);
            // Фоновая проверка напоминает об одной и той же версии только раз.
            const QString notifiedKey = QStringLiteral("Updates/lastNotifiedVersion");
            if (!m_updateCheckInteractive && s.value(notifiedKey).toString() == version)
                return;
            s.setValue(notifiedKey, version);

            QMessageBox box(this);
            box.setWindowTitle(tr("Update Available"));
            box.setText(tr("DendroLog %1 is available (you have %2).")
                            .arg(version, QApplication::applicationVersion()));
            QPushButton* open = box.addButton(tr("Open Download Page"),
                                              QMessageBox::AcceptRole);
            box.addButton(QMessageBox::Close);
            box.exec();
            if (box.clickedButton() == open)
                QDesktopServices::openUrl(QUrl(url));
        });

        connect(m_updateChecker, &UpdateChecker::upToDate, this, [this]() {
            if (m_updateCheckInteractive)
                QMessageBox::information(this, tr("Check for Updates"),
                                         tr("You are running the latest version (%1).")
                                             .arg(QApplication::applicationVersion()));
        });

        connect(m_updateChecker, &UpdateChecker::checkFailed,
                this, [this](const QString& error) {
            if (m_updateCheckInteractive)
                QMessageBox::warning(this, tr("Check for Updates"),
                                     tr("Could not check for updates:\n%1").arg(error));
        });
    }

    m_updateCheckInteractive = interactive;
    QSettings s(settingsFilePath(), QSettings::IniFormat);
    s.setValue(QStringLiteral("Updates/lastCheckDate"),
               QDate::currentDate().toString(Qt::ISODate));
    m_updateChecker->check();
}

// Версия раскладки окна в [Window] layoutVersion: 1 — тулбар Filters своим
// рядом (0.7.1). Раскладка без ключа — до 0.7.1, см. loadSettings.
static constexpr int kWindowLayoutVersion = 1;

void MainWindow::saveSettings()
{
    QSettings s(settingsFilePath(), QSettings::IniFormat);

    s.beginGroup("Window");
    s.setValue("geometry", saveGeometry());
    s.setValue("state",    saveState());
    s.setValue("layoutVersion", kWindowLayoutVersion);
    s.endGroup();

    s.beginGroup("Files");
    s.setValue("lastOpenDir", m_lastOpenDir);
    s.setValue("lastScanDir", m_lastScanDir);
    s.endGroup();

    s.beginGroup("View");
    // Схема, показ полей, колонки и порядок каталога — FieldSchemaController.
    m_schemas->save(s);
    s.endGroup();

    s.beginGroup("Filters");
    if (m_filterPanel) {
        const QJsonDocument doc(m_filterPanel->profilesToJson());
        s.setValue("textFilterProfiles", QString::fromUtf8(doc.toJson(QJsonDocument::Compact)));
        s.remove("textFilterRules"); // legacy одиночный набор больше не пишем
        s.remove("textFilterMode");  // режим Filter/Search стал двумя панелями
        s.setValue("highlightInMainView", m_filterPanel->highlightInMainView());
    }
    if (m_searchQuery) {
        const QJsonDocument doc(m_searchQuery->profilesToJson());
        s.setValue("searchProfiles", QString::fromUtf8(doc.toJson(QJsonDocument::Compact)));
        s.setValue("searchHighlightInMainView", m_searchQuery->highlightInMainView());
    }
    if (m_markerPanel) {
        const QJsonDocument doc(QJsonObject{
            {QStringLiteral("markers"), highlightPatternsToJson(m_markerPanel->markers())}});
        s.setValue("rowMarkers", QString::fromUtf8(doc.toJson(QJsonDocument::Compact)));
    }
    s.endGroup();

    s.beginGroup("RecentFiles");
    s.setValue("files", m_recentFiles.paths());
    s.endGroup();

    // Sync the current word-wrap toggle state back to AppSettings and persist
    // all app-level preferences (scan extensions, word wrap, etc.) in one call.
    AppSettings::instance().setWordWrap(ui->actionWordWrap->isChecked());
    AppSettings::instance().save();
    ShortcutManager::instance().save();
}

void MainWindow::loadSettings()
{
    QSettings s(settingsFilePath(), QSettings::IniFormat);

    s.beginGroup("Window");
    QByteArray geometry = s.value("geometry").toByteArray();
    QByteArray state    = s.value("state").toByteArray();
    const int layoutVersion = s.value("layoutVersion", 0).toInt();
    s.endGroup();

    if (!geometry.isEmpty())
        restoreGeometry(geometry);
    if (!state.isEmpty()) {
        restoreState(state);
        // Раскладка до 0.7.1 тулбара Filters (U-46) не знает: restoreState
        // ставит незнакомый тулбар в конец последнего ряда, к File / Find /
        // Log Levels, где чипы сжимаются первыми. Один раз — своим рядом;
        // дальше раскладку, в том числе перетащенный тулбар, хранит state.
        if (layoutVersion < 1 && m_filtersToolBar) {
            removeToolBar(m_filtersToolBar);
            addToolBarBreak(Qt::TopToolBarArea);
            addToolBar(Qt::TopToolBarArea, m_filtersToolBar);
            m_filtersToolBar->show();
        }
    } else
        // Первый запуск (или удалённый ini): вместо сырой Qt-раскладки —
        // аккуратная дефолтная, со скрытыми панелями.
        applyDefaultPanelLayout();

    // Layout, сохранённый версией без таймлайн-дока, оставляет новому доку
    // нулевую высоту. До show() resizeDocks игнорируется, поэтому проверка
    // откладывается до первого прохода event loop; трогаем размер только у
    // реально сплющенного дока, чтобы не затирать выбранную пользователем высоту.
    QTimer::singleShot(0, this, [this]() {
        if (m_timelineDockWidget && m_timelinePanel && !m_timelineDockWidget->isFloating()
            && m_timelineDockWidget->isVisible()
            && m_timelinePanel->height() < m_timelinePanel->minimumSizeHint().height())
        {
            resizeDocks({ m_timelineDockWidget },
                        { m_timelinePanel->sizeHint().height() }, Qt::Vertical);
        }
    });

    s.beginGroup("Files");
    m_lastOpenDir = s.value("lastOpenDir").toString();
    m_lastScanDir = s.value("lastScanDir").toString();
    s.endGroup();

    // Word wrap is owned by AppSettings (already loaded in the constructor
    // before this method is called).
    ui->actionWordWrap->setChecked(AppSettings::instance().wordWrap());

    s.beginGroup("View");
    // Каталог схем (с миграцией и встроенными схемами), активная схема,
    // Показ полей и колонки; док следует за контроллером по сигналам.
    m_schemas->load(s);
    s.endGroup();

    updateFilterStatusButtons();

    s.beginGroup("Filters");
    if (m_filterPanel) {
        const QByteArray profilesJson = s.value("textFilterProfiles").toString().toUtf8();
        if (!profilesJson.isEmpty()) {
            const QJsonDocument doc = QJsonDocument::fromJson(profilesJson);
            if (doc.isObject())
                m_filterPanel->profilesFromJson(doc.object());
        } else {
            // Миграция старого формата: одиночный textFilterRules → профиль «Default».
            const QByteArray rulesJson = s.value("textFilterRules").toString().toUtf8();
            if (!rulesJson.isEmpty()) {
                const QJsonDocument doc = QJsonDocument::fromJson(rulesJson);
                if (doc.isObject())
                    m_filterPanel->setRuleSet(FilterRuleSet::fromJson(doc.object()));
            }
        }
        // Галочка восстанавливается тихо (setHighlightInMainView блокирует
        // сигналы) — видимость самого дока восстановит restoreState.
        m_filterPanel->setHighlightInMainView(
            s.value("highlightInMainView", true).toBool());
    }
    if (m_searchQuery) {
        // У поиска свои профили. Версии с переключателем Filter/Search в
        // одной панели хранили один набор на оба режима — при первом запуске
        // он достаётся и поиску, чтобы сохранённые запросы не пропали.
        QByteArray profilesJson = s.value("searchProfiles").toString().toUtf8();
        if (profilesJson.isEmpty())
            profilesJson = s.value("textFilterProfiles").toString().toUtf8();
        if (!profilesJson.isEmpty()) {
            const QJsonDocument doc = QJsonDocument::fromJson(profilesJson);
            if (doc.isObject())
                m_searchQuery->profilesFromJson(doc.object());
        }
        m_searchQuery->setHighlightInMainView(
            s.value("searchHighlightInMainView", true).toBool());
    }
    if (m_markerPanel) {
        const QByteArray markersJson = s.value("rowMarkers").toString().toUtf8();
        if (!markersJson.isEmpty()) {
            const QJsonDocument doc = QJsonDocument::fromJson(markersJson);
            if (doc.isObject()) {
                m_markerPanel->setMarkers(highlightPatternsFromJson(
                    doc.object()[QStringLiteral("markers")].toArray()));
            }
        }
    }
    s.endGroup();
    // Привязать загруженные правила к восстановленной схеме полей.
    // К документам ничего не применяется: фильтрация пер-вкладочная,
    // пользователь применяет правила к нужному документу сам.
    updateFilterPanelFieldNames();
    syncPanelAppliedState();

    s.beginGroup("RecentFiles");
    m_recentFiles.setPaths(s.value("files").toStringList());
    s.endGroup();

    updateRecentFilesMenu();
}

// =============================================================================
// Field-visibility dock
// =============================================================================

void MainWindow::setupFieldVisibilityDock()
{
    QWidget* contents = ui->fieldVisibilityContentsWidget;
    if (!contents) return;

    // Поля и промежутки — от CompactStyle, как у остальных панелей.
    auto* rootLayout = new QVBoxLayout(contents);

    // ---- Схема (F-17, шаг 8; раздел 7 F-17.md) ----
    //   Schema: [ Spring Boot · auto ▾ ] [Edit…] [⋯]
    //   Parsed 99.6% of 2300 record lines · 3 did not match
    //   Show in the log: (•) Whole line ( ) Selected fields
    m_schemaRow = new QWidget(contents);
    auto* schemaRow = new QHBoxLayout(m_schemaRow);
    schemaRow->setContentsMargins(0, 0, 0, 0);
    auto* patternLabel = new QLabel(tr("Schema:"), m_schemaRow);
    patternLabel->setToolTip(tr(
        "How a line is split into fields: one template line such as\n"
        "{Timestamp:time} [{Thread}] {Level:level} {Message}.\n"
        "Schemas that fit the lines of this tab come first, with the share of lines they parse."));
    schemaRow->addWidget(patternLabel);
    m_conversionPatternCombo = new SchemaComboBox(m_schemaRow);
    m_conversionPatternCombo->setObjectName(QStringLiteral("schemaCombo"));
    m_conversionPatternCombo->setEditable(false);
    m_conversionPatternCombo->setToolTip(patternLabel->toolTip());
    m_conversionPatternCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_conversionPatternCombo->setMinimumContentsLength(8);
    m_conversionPatternCombo->setPlaceholderText(tr("(none)"));
    m_conversionPatternCombo->setItemDelegate(new SchemaNoteDelegate(m_conversionPatternCombo));
    patternLabel->setBuddy(m_conversionPatternCombo);
    connect(m_conversionPatternCombo,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onPatternComboChanged);
    connect(m_schemas, &FieldSchemaController::catalogueChanged, this, &MainWindow::syncSchemaCombo);
    schemaRow->addWidget(m_conversionPatternCombo, 1);

    auto* editBtn = new QPushButton(tr("Edit..."), m_schemaRow);
    editBtn->setObjectName(QStringLiteral("editSchemaButton"));
    editBtn->setToolTip(tr("Edit this schema and the others of the catalogue on the lines of this tab"));
    connect(editBtn, &QPushButton::clicked, this, &MainWindow::onManagePatterns);
    schemaRow->addWidget(editBtn);

    // «⋯»: Detect for This Tab, Apply Schema to All Tabs, Find a Schema…,
    // Manage Schemas…
    m_detectSchemaAction = new QAction(tr("Detect for This Tab"), this);
    m_detectSchemaAction->setObjectName(QStringLiteral("detectSchemaAction"));
    m_detectSchemaAction->setToolTip(tr("Pick the schema for this tab again: the one chosen before for "
                                        "files with this name, else the best fitting one"));
    connect(m_detectSchemaAction, &QAction::triggered, this, [this]() {
        if (auto* view = qobject_cast<LogViewWidget*>(ui->tabWidget->currentWidget()))
            m_schemas->detectForView(view);
    });
    // Схема — у каждой вкладки своя (F-5); прежнее «одна на окно» — одним
    // действием. Оно же — в меню View.
    m_applySchemaToAllAction = new QAction(tr("Apply Schema to All Tabs"), this);
    m_applySchemaToAllAction->setObjectName(QStringLiteral("applySchemaToAllTabs"));
    m_applySchemaToAllAction->setToolTip(tr("Use this tab's schema, the way lines are shown and the "
                                            "visible fields in every open tab"));
    connect(m_applySchemaToAllAction, &QAction::triggered, this, [this]() {
        m_schemas->applyToAllViews();
        updateFilterStatusButtons();
    });
    auto* findAction = new QAction(tr("Find a Schema..."), this);
    findAction->setObjectName(QStringLiteral("dockFindSchemaAction"));
    findAction->setToolTip(tr("Find a schema for the lines of this tab: your schemas, the structure of "
                              "the lines, AI"));
    connect(findAction, &QAction::triggered, this, &MainWindow::openSchemaCandidates);
    auto* manageAction = new QAction(tr("Manage Schemas..."), this);
    manageAction->setObjectName(QStringLiteral("dockManageSchemasAction"));
    connect(manageAction, &QAction::triggered, this, &MainWindow::onManagePatterns);
    auto* moreBtn = new QToolButton(m_schemaRow);
    moreBtn->setObjectName(QStringLiteral("schemaMoreButton"));
    moreBtn->setIcon(CardFrame::themedIcon(QStringLiteral(":/icons/more.svg")));
    moreBtn->setIconSize(QSize(16, 16));
    moreBtn->setToolTip(tr("More: detect the schema, apply it to all tabs, find or manage schemas"));
    moreBtn->setPopupMode(QToolButton::InstantPopup);
    auto* moreMenu = new QMenu(moreBtn);
    moreMenu->addAction(m_detectSchemaAction);
    moreMenu->addAction(m_applySchemaToAllAction);
    moreMenu->addSeparator();
    moreMenu->addAction(findAction);
    moreMenu->addAction(manageAction);
    moreBtn->setMenu(moreMenu);
    schemaRow->addWidget(moreBtn);
    rootLayout->addWidget(m_schemaRow);

    // «Applies to» (F-5, PR 3): у слитой вкладки схема — всем файлам или
    // одному. У вкладки из одного файла строки нет.
    m_schemaTargetRow = new QWidget(contents);
    auto* targetLayout = new QHBoxLayout(m_schemaTargetRow);
    targetLayout->setContentsMargins(0, 0, 0, 0);
    auto* targetLabel = new QLabel(tr("Applies to:"), m_schemaTargetRow);
    targetLayout->addWidget(targetLabel);
    m_schemaTargetCombo = new QComboBox(m_schemaTargetRow);
    m_schemaTargetCombo->setObjectName(QStringLiteral("schemaTargetCombo"));
    m_schemaTargetCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_schemaTargetCombo->setMinimumContentsLength(8);
    m_schemaTargetCombo->setToolTip(tr("Which files of the merged tab the schema applies to: "
                                       "all of them, or one file with its own schema"));
    targetLabel->setBuddy(m_schemaTargetCombo);
    connect(m_schemaTargetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
                if (index >= 0)
                    m_schemas->setTargetFile(m_schemaTargetCombo->itemData(index).toString());
            });
    targetLayout->addWidget(m_schemaTargetCombo, 1);
    m_schemaTargetRow->hide();
    rootLayout->addWidget(m_schemaTargetRow);

    m_schemaCoverageLabel = new MutedLabel(QString(), contents);
    m_schemaCoverageLabel->setObjectName(QStringLiteral("schemaCoverageLabel"));
    m_schemaCoverageLabel->setWordWrap(true);
    m_schemaCoverageLabel->setToolTip(tr("Checked on the first lines of the tab and lines spread over "
                                         "the file"));
    m_schemaCoverageLabel->hide();
    rootLayout->addWidget(m_schemaCoverageLabel);

    // ---- Файл JSON / logfmt: ключи начала файла вместо схемы ----
    m_keysBox = new QWidget(contents);
    m_keysBox->setObjectName(QStringLiteral("schemaKeysBox"));
    auto* keysRoot = new QVBoxLayout(m_keysBox);
    keysRoot->setContentsMargins(0, 0, 0, 0);
    m_keysTitle = new QLabel(m_keysBox);
    m_keysTitle->setObjectName(QStringLiteral("schemaKeysTitle"));
    m_keysTitle->setToolTip(tr("The lines of this file are JSON objects or key=value pairs: time, "
                               "level and message come from their keys. Checked keys are fields."));
    keysRoot->addWidget(m_keysTitle);
    m_keysLayout = new QVBoxLayout();
    m_keysLayout->setContentsMargins(12, 0, 0, 0);
    m_keysLayout->setSpacing(2);
    keysRoot->addLayout(m_keysLayout);
    auto* addKeyBtn = new QPushButton(tr("Add Key..."), m_keysBox);
    addKeyBtn->setObjectName(QStringLiteral("addKeyButton"));
    addKeyBtn->setToolTip(tr("Make another key of the lines a field"));
    connect(addKeyBtn, &QPushButton::clicked, this, [this]() {
        bool ok = false;
        const QString key = QInputDialog::getText(this, tr("Add Key"), tr("Key of the lines:"),
                                                  QLineEdit::Normal, QString(), &ok);
        if (ok)
            m_schemas->addKey(key);
    });
    keysRoot->addWidget(addKeyBtn, 0, Qt::AlignLeft);
    m_keysBox->hide();
    rootLayout->addWidget(m_keysBox);
    connect(m_schemas, &FieldSchemaController::keysChanged, this, &MainWindow::syncKeyControls);
    rootLayout->addSpacing(CompactStyle::kSpacing);

    // ---- Показ в логе: строка целиком или выбранные поля ----
    auto* showRow = new QHBoxLayout();
    auto* showLabel = new QLabel(tr("Show in the log:"), contents);
    showRow->addWidget(showLabel);
    m_showWholeLineRadio = new QRadioButton(tr("Whole line"), contents);
    m_showWholeLineRadio->setObjectName(QStringLiteral("showWholeLineRadio"));
    m_showWholeLineRadio->setToolTip(tr("Show each line as it is in the file"));
    m_showSelectedFieldsRadio = new QRadioButton(tr("Selected fields"), contents);
    m_showSelectedFieldsRadio->setObjectName(QStringLiteral("showSelectedFieldsRadio"));
    m_showSelectedFieldsRadio->setToolTip(tr("Show only the fields checked below"));
    m_showWholeLineRadio->setChecked(true);
    showRow->addWidget(m_showWholeLineRadio);
    showRow->addWidget(m_showSelectedFieldsRadio);
    showRow->addStretch(1);
    rootLayout->addLayout(showRow);

    // Поля: строка на поле — цвет (как у блока в редакторе схем), галочка,
    // значение у выбранной строки лога и действия над ним (U-31). Галочки
    // доступны в режиме «Selected fields», значения и действия — всегда.
    m_fieldFilterControlsWidget = new QWidget(contents);
    auto* filterControlsLayout = new QVBoxLayout(m_fieldFilterControlsWidget);
    filterControlsLayout->setContentsMargins(0, 0, 0, 0);
    filterControlsLayout->setSpacing(2);
    filterControlsLayout->setSizeConstraint(QLayout::SetMinAndMaxSize);

    // "All fields" tri-state master toggle — под галочками строк.
    auto* allRow = new QHBoxLayout();
    allRow->setContentsMargins(0, 0, 0, 0);
    allRow->addSpacing(12);
    m_allFieldsCheckBox = new QCheckBox(tr("(all fields)"), m_fieldFilterControlsWidget);
    m_allFieldsCheckBox->setTristate(true);
    m_allFieldsCheckBox->setCheckState(Qt::Checked);
    connect(m_allFieldsCheckBox, &QCheckBox::stateChanged, this, [this](int state) {
        if (static_cast<Qt::CheckState>(state) == Qt::PartiallyChecked) return;
        m_schemas->setVisibleFieldNames(static_cast<Qt::CheckState>(state) == Qt::Checked
                                            ? m_schemas->fieldNames() : QStringList());
    });
    allRow->addWidget(m_allFieldsCheckBox, 1);
    filterControlsLayout->addLayout(allRow);

    m_detectedSchemaCard = new CardFrame(m_fieldFilterControlsWidget);
    m_detectedSchemaCard->setObjectName(QStringLiteral("detectedSchemaCard"));
    m_detectedSchemaCard->setAccentColor(AppTheme::instance().logInfo);
    m_detectedSchemaLabel = new QLabel(m_detectedSchemaCard);
    m_detectedSchemaLabel->setObjectName(QStringLiteral("detectedSchemaLabel"));
    m_detectedSchemaLabel->setWordWrap(true);
    m_detectedSchemaLabel->setToolTip(tr("Fields automatically inferred from the lines of this log"));
    m_detectedSchemaCard->rowsLayout()->addWidget(m_detectedSchemaLabel);
    {
        auto* btnRow = new QHBoxLayout();
        btnRow->setContentsMargins(0, 0, 0, 0);
        btnRow->setSpacing(CompactStyle::kSpacing);
        m_useDetectedSchemaButton = new QPushButton(tr("Use"), m_detectedSchemaCard);
        m_useDetectedSchemaButton->setObjectName(QStringLiteral("useDetectedSchemaButton"));
        m_useDetectedSchemaButton->setToolTip(tr("Use the inferred fields for this tab"));
        m_editDetectedSchemaButton = new QPushButton(tr("Edit\u2026"), m_detectedSchemaCard);
        m_editDetectedSchemaButton->setObjectName(QStringLiteral("editDetectedSchemaButton"));
        m_editDetectedSchemaButton->setToolTip(tr("Open this inferred template in the schema editor"));
        btnRow->addWidget(m_useDetectedSchemaButton);
        btnRow->addWidget(m_editDetectedSchemaButton);
        btnRow->addStretch(1);
        m_detectedSchemaCard->rowsLayout()->addLayout(btnRow);
    }
    m_detectedSchemaCard->hide();
    filterControlsLayout->addWidget(m_detectedSchemaCard);
    connect(m_useDetectedSchemaButton, &QPushButton::clicked, this, [this]() {
        m_schemas->acceptDetectedSchema();
    });
    connect(m_editDetectedSchemaButton, &QPushButton::clicked, this, [this]() {
        const FieldSchemaController::DetectedOffer offer = m_schemas->detectedOffer();
        if (!offer.isValid())
            return;
        onManagePatterns();
        if (m_schemaEditor)
            m_schemaEditor->newFromTemplate(offer.templateText, offer.schemaName);
    });
    connect(m_schemas, &FieldSchemaController::detectedOfferChanged,
            this, &MainWindow::syncDetectedSchemaOffer);

    m_fieldsList = new LogFieldsList(m_fieldFilterControlsWidget);
    m_fieldsList->setObjectName(QStringLiteral("logFieldsList"));
    m_fieldsList->setPlaceholder(tr("No schema. Choose one above, or find one with \u22EF \u2192 Find a Schema..."));
    filterControlsLayout->addWidget(m_fieldsList);
    connect(m_fieldsList, &LogFieldsList::checkedChanged, this, &MainWindow::onFieldVisibilityChanged);
    connect(m_fieldsList, &LogFieldsList::valueActionRequested, this,
            [this](const QString& field, const QString& value, LogFieldsList::ValueAction action) {
                onFieldValueAction(field, value, int(action));
            });
    connect(m_fieldsList, &LogFieldsList::valuesRequested, this, &MainWindow::showFieldValues);
    connect(m_fieldsList, &LogFieldsList::editRequested, this, [this](int column) {
        // Поле — в редакторе схем, выбранным (колонки вкладки с одной схемой
        // — колонки схемы).
        onManagePatterns();
        if (m_schemaEditor)
            m_schemaEditor->selectColumn(column);
    });

    // Схема на два десятка полей не должна растягивать док за край окна —
    // список полей прокручивается, остальное стоит на месте.
    auto* fieldsScroll = new QScrollArea(contents);
    fieldsScroll->setWidgetResizable(true);
    fieldsScroll->setFrameShape(QFrame::NoFrame);
    auto* fieldsHost = new QWidget(fieldsScroll);
    auto* fieldsHostLayout = new QVBoxLayout(fieldsHost);
    fieldsHostLayout->setContentsMargins(0, 0, 0, 0);
    fieldsHostLayout->addWidget(m_fieldFilterControlsWidget);
    fieldsHostLayout->addStretch(1);
    fieldsScroll->setWidget(fieldsHost);

    // Секция Values (F-20): значения одного поля среди показанных строк —
    // под списком полей, делит с ним док сплиттером. Скрыта, пока не открыта
    // пунктом «Values…» меню поля.
    m_fieldsSplitter = new QSplitter(Qt::Vertical, contents);
    m_fieldsSplitter->setObjectName(QStringLiteral("logFieldsSplitter"));
    m_fieldsSplitter->setChildrenCollapsible(false);
    m_fieldsSplitter->addWidget(fieldsScroll);
    m_fieldValues = new FieldValuesPanel(m_fieldsSplitter);
    m_fieldValues->setObjectName(QStringLiteral("fieldValuesPanel"));
    m_fieldsSplitter->addWidget(m_fieldValues);
    m_fieldValues->hide();
    rootLayout->addWidget(m_fieldsSplitter, 1);
    connect(m_fieldValues, &FieldValuesPanel::closeRequested, this, [this]() {
        m_fieldValues->hide();
        m_fieldValuesUserSized = false;
    });
    // Ручку подвинул пользователь — его делёж до закрытия секции.
    connect(m_fieldsSplitter, &QSplitter::splitterMoved, this, [this]() { m_fieldValuesUserSized = true; });
    connect(m_fieldValues, &FieldValuesPanel::contentHeightChanged, this, &MainWindow::fitFieldValuesSplit);
    m_fieldsSplitter->installEventFilter(this);
    connect(m_fieldValues, &FieldValuesPanel::filterRequested, this,
            [this](const QString& field, const QString& regex, bool exclude) {
                // Правило по полю с регексом ровно этого значения.
                addQuickFilter(regex, exclude, field, /*regex=*/true);
            });
    connect(m_fieldValues, &FieldValuesPanel::highlightRequested, this, [this](const QString& value) {
        onFieldValueAction(QString(), value, int(LogFieldsList::ValueAction::Highlight));
    });
    connect(m_fieldValues, &FieldValuesPanel::statusMessage, this,
            [this](const QString& text) { statusBar()->showMessage(text, 4000); });

    connect(m_schemas, &FieldSchemaController::fieldsChanged, this, &MainWindow::syncFieldControls);
    connect(m_schemas, &FieldSchemaController::filtersRebound, this,
            [this](LogViewWidget* view) { refreshMainViewHighlights(view); });
    connect(m_schemas, &FieldSchemaController::schemaApplied, this, [this](LogViewWidget* view) {
        // Схема активной вкладки изменилась — список колонок в конструкторе
        // фильтров; поиск, сброшенный в начале применения, повторяется с
        // правилами, привязанными к новым полям, если панель результатов на
        // виду (иначе его запустит её появление). Схема соседней вкладки
        // выдачу Search не трогает: она — по активной.
        if (view != m_activeLogView)
            return;
        updateFilterPanelFieldNames();
        // Правила выдачи привязаны к прежней схеме: на виду — поиск заново,
        // иначе выдача сбрасывается (её повторит появление панели).
        if (searchResultsLive())
            runSearchIntoResults();
        else
            clearSearchResults();
    });
    connect(m_schemas, &FieldSchemaController::statusMessage, this,
            [this](const QString& text) { statusBar()->showMessage(text, 10000); });
    // Схемы прежнего формата, которые перевод при запуске не смог перевести
    // (F-17, шаг 9): их файлы целы, но в списке их нет — сказать, почему.
    if (!m_schemas->conversionFailures().isEmpty()) {
        const qsizetype failed = m_schemas->conversionFailures().size();
        const QString msg = failed == 1
            ? tr("1 schema file of an earlier version could not be converted and is not in the list: %1")
                  .arg(m_schemas->conversionFailures().constFirst())
            : tr("%1 of an earlier version could not be converted and are not in the list: %2")
                  .arg(ShortCount::plural(failed, u"schema file", u"schema files", true),
                       m_schemas->conversionFailures().join(QStringLiteral("; ")));
        statusBar()->showMessage(msg, 60000);
    }
    connect(m_showSelectedFieldsRadio, &QRadioButton::toggled, this, [this](bool enabled) {
        m_fieldsList->setCheckable(enabled);
        m_allFieldsCheckBox->setEnabled(enabled && !m_fieldsList->fields().isEmpty());
        // Только показ выбранных колонок (F-17, шаг 3): правила по полю и
        // Entry Details от выбора не зависят.
        m_schemas->setShowFields(enabled);
        updateFilterStatusButtons();
    });
    connect(m_schemas, &FieldSchemaController::schemaPicked, this,
            [this](LogViewWidget* view, const QString& name) {
                if (view == ui->tabWidget->currentWidget()
                    && !(m_schemaStatusLabel && !m_schemaStatusLabel->isHidden()
                         && statusBar() && !statusBar()->isHidden())) {
                    statusBar()->showMessage(tr("Schema: %1 (auto)").arg(name), 10000);
                }
            });
    m_fieldsList->setCheckable(false);
    m_allFieldsCheckBox->setEnabled(false);

    m_fieldFilterControlsWidget->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);

    contents->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    ui->fieldVisibilityDockWidget->setSizePolicy(QSizePolicy::Preferred,
                                                  QSizePolicy::Preferred);

    // «Schema: X (auto)» — схема активной вкладки в строке статуса.
    m_schemaStatusLabel = new QLabel(this);
    m_schemaStatusLabel->setObjectName(QStringLiteral("schemaStatusLabel"));
    m_schemaStatusLabel->setToolTip(tr("Field schema of this tab; \"auto\" — picked when the log was opened"));
    m_schemaStatusLabel->hide();
    statusBar()->addPermanentWidget(m_schemaStatusLabel);

    syncSchemaCombo();
    syncFieldControls();
    syncKeyControls();
}

void MainWindow::syncDetectedSchemaOffer()
{
    if (!m_detectedSchemaCard || !m_fieldsList)
        return;
    const FieldSchemaController::DetectedOffer offer = m_schemas->detectedOffer();
    const bool show = offer.isValid();
    if (show) {
        m_detectedSchemaLabel->setText(tr("Fields detected: %1").arg(offer.fields.join(QStringLiteral(", "))));
        m_fieldsList->setPlaceholder(QString());
    } else {
        m_fieldsList->setPlaceholder(tr("No schema. Choose one above, or find one with \u22EF \u2192 Find a Schema..."));
    }
    m_detectedSchemaCard->setVisible(show);
}

void MainWindow::syncSchemaCombo()
{
    if (!m_conversionPatternCombo)
        return;
    m_conversionPatternCombo->blockSignals(true);
    m_conversionPatternCombo->clear();
    // Подходящие вкладке схемы — первыми, с покрытием (F-17, шаг 8); текст
    // пункта — имя схемы, номер каталога — в данных пункта.
    const auto& list = m_schemas->schemas();
    const int active = m_schemas->isMixed() ? -1 : m_schemas->activeIndex();
    const bool autoPicked = m_schemas->shownIsAuto();
    for (int index : m_schemas->comboOrder()) {
        if (index < 0 || index >= list.size())
            continue;
        addSchemaComboItem(m_conversionPatternCombo, list[index]);
        const int item = m_conversionPatternCombo->count() - 1;
        m_conversionPatternCombo->setItemData(item, index, kSchemaIndexRole);
        QString note = m_schemas->coverageText(index);
        if (index == active && autoPicked)
            note = note.isEmpty() ? tr("auto") : tr("auto · %1").arg(note);
        m_conversionPatternCombo->setItemData(item, note, kSchemaNoteRole);
    }
    // No active schema (the default — extraction off) must show as none, not
    // as the first schema that addItem() selects by itself. Files of the
    // merged tab with different schemas — «(mixed)» (F-5, PR 3).
    m_conversionPatternCombo->setPlaceholderText(m_schemas->isMixed() ? tr("(mixed)") : tr("(none)"));
    m_conversionPatternCombo->setCurrentIndex(
        active < 0 ? -1 : m_conversionPatternCombo->findData(active, kSchemaIndexRole));
    static_cast<SchemaComboBox*>(m_conversionPatternCombo)->setAutoMark(autoPicked ? tr("auto") : QString());
    m_conversionPatternCombo->blockSignals(false);

    if (m_schemaCoverageLabel) {
        const QString summary = m_schemas->coverageSummary();
        m_schemaCoverageLabel->setText(summary);
        m_schemaCoverageLabel->setVisible(!summary.isEmpty() && !m_schemas->keyedFile());
    }
    if (m_detectSchemaAction)
        m_detectSchemaAction->setEnabled(m_schemas->currentView() != nullptr);
    if (m_schemaStatusLabel) {
        LogViewWidget* view = m_schemas->currentView();
        const FieldSettings tab = m_schemas->tabSettings();
        if (view && tab.hasSchema()) {
            const QString name = tab.schemaName.isEmpty() ? tr("(unnamed)") : tab.schemaName;
            m_schemaStatusLabel->setText(m_schemas->shownIsAuto() ? tr("Schema: %1 (auto)").arg(name)
                                                                  : tr("Schema: %1").arg(name));
            m_schemaStatusLabel->show();
        } else {
            m_schemaStatusLabel->hide();
        }
    }
    syncKeyControls();
    syncDetectedSchemaOffer();

    // «Applies to»: все файлы и каждый файл вкладки дока.
    if (m_schemaTargetCombo) {
        LogViewWidget* view = m_schemas->currentView();
        const QList<LogFilePtr> files = view ? view->loadedFiles() : QList<LogFilePtr>();
        m_schemaTargetCombo->blockSignals(true);
        m_schemaTargetCombo->clear();
        m_schemaTargetCombo->addItem(tr("All files"), QString());
        // Одинаковые имена (app.log с двух серверов) — с папкой.
        QHash<QString, int> nameCount;
        for (const LogFilePtr& f : files)
            if (f)
                ++nameCount[f->displayName];
        for (const LogFilePtr& f : files) {
            if (!f)
                continue;
            QString label = f->displayName;
            if (nameCount.value(f->displayName) > 1) {
                const QFileInfo shown(f->displayPath());
                label = tr("%1 (%2)").arg(f->displayName,
                                          QDir::toNativeSeparators(shown.dir().dirName()));
            }
            m_schemaTargetCombo->addItem(label, f->filePath);
            m_schemaTargetCombo->setItemData(m_schemaTargetCombo->count() - 1,
                                             QDir::toNativeSeparators(f->displayPath()),
                                             Qt::ToolTipRole);
        }
        const int target = m_schemaTargetCombo->findData(m_schemas->targetFile());
        m_schemaTargetCombo->setCurrentIndex(target >= 0 ? target : 0);
        m_schemaTargetCombo->blockSignals(false);
        m_schemaTargetRow->setVisible(files.size() > 1);
    }
}

void MainWindow::syncFieldControls()
{
    if (!m_fieldsList)
        return;

    // Строки перестраиваются только при смене колонок (LogFieldsList сам
    // сравнивает имена): смена выбора приходит и из обработчика галочки.
    const QStringList fieldNames = m_schemas->fieldNames();
    m_fieldsList->setFields(fieldNames);
    const QStringList visible = m_schemas->visibleFieldNames();
    m_fieldsList->setChecked(visible);
    int checkedCount = 0;
    for (const QString& name : fieldNames)
        checkedCount += visible.contains(name) ? 1 : 0;
    if (m_allFieldsCheckBox) {
        m_allFieldsCheckBox->blockSignals(true);
        if (fieldNames.isEmpty() || checkedCount == 0)
            m_allFieldsCheckBox->setCheckState(Qt::Unchecked);
        else if (checkedCount == fieldNames.size())
            m_allFieldsCheckBox->setCheckState(Qt::Checked);
        else
            m_allFieldsCheckBox->setCheckState(Qt::PartiallyChecked);
        m_allFieldsCheckBox->blockSignals(false);
    }
    if (m_showSelectedFieldsRadio && m_showSelectedFieldsRadio->isChecked() != m_schemas->showFields()) {
        for (QRadioButton* r : {m_showWholeLineRadio, m_showSelectedFieldsRadio})
            r->blockSignals(true);
        (m_schemas->showFields() ? m_showSelectedFieldsRadio : m_showWholeLineRadio)->setChecked(true);
        for (QRadioButton* r : {m_showWholeLineRadio, m_showSelectedFieldsRadio})
            r->blockSignals(false);
    }
    m_fieldsList->setCheckable(m_schemas->showFields());
    if (m_allFieldsCheckBox)
        m_allFieldsCheckBox->setEnabled(m_schemas->showFields() && !fieldNames.isEmpty());
    // Колонки могли смениться — значения выбранной строки по новым.
    updateLogFieldValues();
    // Секция Values (F-20): поле — по имени, цвет — по его месту в списке.
    if (m_fieldValues && !m_fieldValues->field().isEmpty())
        m_fieldValues->setField(int(qMax<qsizetype>(0, fieldNames.indexOf(m_fieldValues->field()))),
                                m_fieldValues->field());
    // Кнопка-индикатор Fields тулбара Filters.
    updateFilterStatusButtons();
}

QStringList MainWindow::checkedFieldNames() const
{
    return m_fieldsList ? m_fieldsList->checked() : QStringList();
}

// Значения полей выбранной строки активной вкладки — в список дока Log Fields.
// Поля записи — её первой строки, как в Entry Details.
void MainWindow::updateLogFieldValues()
{
    if (!m_fieldsList)
        return;
    LogModel* model = m_activeLogView ? m_activeLogView->model() : nullptr;
    const int row = m_activeLogView && m_activeLogView->view() ? m_activeLogView->view()->currentIndex().row() : -1;
    const std::shared_ptr<LogEntry> current = model && row >= 0 ? model->entryAt(row) : nullptr;
    if (!current) {
        m_fieldsList->setValues({}, false);
        return;
    }
    const QVector<std::shared_ptr<LogEntry>> lines = model->logicalRecordLines(current);
    const std::shared_ptr<LogEntry> head = lines.isEmpty() ? current : lines.constFirst();
    const FieldLookup lookup = model->fieldLookupOf(*head);
    const QStringList columns = m_fieldsList->fields();
    const QStringList modelColumns = model->availableFields();
    QStringList values;
    values.reserve(columns.size());
    for (const QString& name : columns) {
        const int column = int(modelColumns.indexOf(name));
        values.append(lookup.isReady() && column >= 0 && lookup.fields.has(column)
                          ? lookup.fields.value(column, head->message())
                          : QString());
    }
    m_fieldsList->setValues(values, true, lookup.state == FieldLookup::State::Pending);
}

// «Values…» в меню поля (F-20): секция Values дока Log Fields — значения
// этого поля среди показанных строк активной вкладки.
void MainWindow::showFieldValues(int column)
{
    if (!m_fieldValues || !m_fieldsList)
        return;
    const QString name = m_fieldsList->fields().value(column);
    if (name.isEmpty())
        return;
    m_fieldValues->setModel(m_activeLogView ? m_activeLogView->model() : nullptr);
    m_fieldValues->setField(column, name);
    m_fieldValues->show();
    fitFieldValuesSplit();
    ui->fieldVisibilityDockWidget->show();
    ui->fieldVisibilityDockWidget->raise();
}

// Делёж дока Log Fields между списком полей и секцией Values — функция
// нынешнего состояния, а не истории сплиттера: секции — высота по её
// содержимому, но не больше половины; остальное — списку полей (по нему
// выбирают поле). Подвинутую пользователем ручку не трогаем до закрытия
// секции.
void MainWindow::fitFieldValuesSplit()
{
    if (!m_fieldValues || !m_fieldsSplitter || m_fieldValues->isHidden() || m_fieldValuesUserSized)
        return;
    const int total = m_fieldsSplitter->height() - m_fieldsSplitter->handleWidth();
    if (total <= 0)
        return;
    const int half = total / 2;
    const int values = qMin(half, qMax(m_fieldValues->preferredHeight(), m_fieldValues->minimumSizeHint().height()));
    m_fieldsSplitter->setSizes({total - values, values});
}

void MainWindow::onFieldValueAction(const QString& field, const QString& value, int action)
{
    switch (LogFieldsList::ValueAction(action)) {
    case LogFieldsList::ValueAction::ShowOnly:
        addQuickFilter(value, /*exclude=*/false, field);
        break;
    case LogFieldsList::ValueAction::Hide:
        addQuickFilter(value, /*exclude=*/true, field);
        break;
    case LogFieldsList::ValueAction::Highlight:
        onViewTextAction(LogListView::TextAction::Highlight, value);
        break;
    case LogFieldsList::ValueAction::Copy:
        QGuiApplication::clipboard()->setText(value);
        statusBar()->showMessage(tr("%1 copied").arg(field), 4000);
        break;
    }
}

void MainWindow::onFieldVisibilityChanged()
{
    m_schemas->setVisibleFieldNames(checkedFieldNames());
}

void MainWindow::onPatternComboChanged(int index)
{
    // Пункты упорядочены по покрытию: номер каталога — в данных пункта.
    m_schemas->selectSchema(index < 0 ? -1
                                      : m_conversionPatternCombo->itemData(index, kSchemaIndexRole).toInt());
}

void MainWindow::syncKeyControls()
{
    if (!m_keysBox)
        return;
    // Файл JSON / logfmt (F-17, шаг 8): вместо списка схем — ключи начала
    // файла галочками (отмеченные — поля).
    const LogFilePtr file = m_schemas->keyedFile();
    const bool keyed = file && m_schemas->currentView();
    m_keysBox->setVisible(keyed);
    if (m_schemaRow)
        m_schemaRow->setVisible(!keyed);
    if (!keyed) {
        if (m_schemaCoverageLabel && m_schemaCoverageLabel->text().isEmpty())
            m_schemaCoverageLabel->hide();
        return;
    }
    if (m_schemaCoverageLabel)
        m_schemaCoverageLabel->hide();
    const LineFormat format = m_schemas->currentView()->lineFormat(file);
    m_keysTitle->setText(tr("%1 \u00B7 keys").arg(format.displayName()));
    const QStringList keys = m_schemas->availableKeys();
    const QStringList checked = m_schemas->keyColumns();
    // Пока файл читается, ключи не меняются: проход в полёте перечитал бы файл.
    const bool busy = m_schemas->currentView()->isLoading();
    QStringList shown;
    for (QCheckBox* cb : std::as_const(m_keyCheckBoxes))
        shown << cb->text();
    if (shown != keys) {
        // Перестройка может прийти из обработчика самой галочки — удалять позже.
        for (QCheckBox* cb : std::as_const(m_keyCheckBoxes)) {
            cb->hide();
            m_keysLayout->removeWidget(cb);
            cb->deleteLater();
        }
        m_keyCheckBoxes.clear();
        for (const QString& key : keys) {
            auto* cb = new QCheckBox(key, m_keysBox);
            connect(cb, &QCheckBox::toggled, this, [this]() {
                QStringList on;
                for (QCheckBox* box : std::as_const(m_keyCheckBoxes))
                    if (box->isChecked())
                        on << box->text();
                m_schemas->setKeyColumns(on);
            });
            m_keyCheckBoxes << cb;
            m_keysLayout->addWidget(cb);
        }
    }
    for (QCheckBox* cb : std::as_const(m_keyCheckBoxes)) {
        cb->blockSignals(true);
        cb->setChecked(checked.contains(cb->text()));
        cb->blockSignals(false);
        cb->setEnabled(!busy);
    }
    if (auto* addKey = m_keysBox->findChild<QPushButton*>(QStringLiteral("addKeyButton")))
        addKey->setEnabled(!busy);
}

void MainWindow::onManagePatterns()
{
    // Refresh from the folder so schema files dropped in (or edited) since the
    // last load are picked up, preserving the current display order.
    m_schemas->reloadCatalogue();
    // Одно немодальное окно на окно программы (F-17, шаг 9): образцы — строки
    // активной вкладки с текущей, покрытие — по её файлу.
    if (!m_schemaEditor) {
        m_schemaEditor = new SchemaEditorWindow(m_schemas, this);
        m_schemaEditor->setFieldUses(schemaFieldUses());
        connect(m_schemaEditor, &SchemaEditorWindow::settingsRequested, this,
                [this]() { openSettings(/*aiPage=*/true); });
        connect(m_schemaEditor, &SchemaEditorWindow::schemaSaved, this, [this](const QString& name) {
            statusBar()->showMessage(tr("Schema \"%1\" saved").arg(name), 10000);
        });
        connect(m_schemaEditor, &SchemaEditorWindow::appliedToTab, this, [this](LogViewWidget*) {
            updateFilterStatusButtons();
        });
    }
    m_schemaEditor->setView(qobject_cast<LogViewWidget*>(ui->tabWidget->currentWidget()));
    m_schemaEditor->show();
    m_schemaEditor->raise();
    m_schemaEditor->activateWindow();
}

SchemaEditorWindow::FieldUses MainWindow::schemaFieldUses()
{
    // Где живут имена колонок: правила вкладок со схемой, которую правят
    // (применённые и приостановленные показом полного лога), правила панелей
    // Text Filters и Search и их профили. Правила вкладки, равные текущим
    // правилам панели (применённые оттуда), не считаются второй раз.
    SchemaEditorWindow::FieldUses uses;
    const auto panels = [this]() {
        QList<FilterPanelWidget*> list;
        for (FilterPanelWidget* p : {m_filterPanel, m_searchQuery})
            if (p)
                list << p;
        return list;
    };
    const auto tabsWith = [this](const QString& schema) {
        QList<LogViewWidget*> list;
        for (int i = 0; i < ui->tabWidget->count(); ++i) {
            auto* view = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(i));
            if (view && view->parserPattern() == schema)
                list << view;
        }
        return list;
    };
    uses.count = [this, panels, tabsWith](const QString& field, const QString& schema) {
        int n = 0;
        const FilterRuleSet panelRules = m_filterPanel ? m_filterPanel->ruleSet() : FilterRuleSet();
        for (LogViewWidget* view : tabsWith(schema)) {
            const FilterRuleSet& rules = view->model()->filterRules();
            if (!(rules == panelRules))
                n += rules.countField(field);
            if (const auto& suspended = view->fullLog().suspendedFilters();
                suspended && !(suspended->rules == panelRules))
                n += suspended->rules.countField(field);
        }
        for (FilterPanelWidget* p : panels())
            n += FilterRuleSet::countFieldInJson(p->profilesToJson(), field);
        return n;
    };
    uses.rename = [this, panels, tabsWith](const QString& field, const QString& to, const QString& schema) {
        for (LogViewWidget* view : tabsWith(schema)) {
            view->fullLog().renameSuspendedField(field, to);
            FilterRuleSet rules = view->model()->filterRules();
            if (rules.renameField(field, to) == 0)
                continue;
            FieldSchemaController::bindRules(view, rules);
            view->model()->setFilterRules(rules);
        }
        for (FilterPanelWidget* p : panels()) {
            FilterRuleSet current = p->ruleSet();
            QJsonValue profiles = p->profilesToJson();
            if (FilterRuleSet::renameFieldInJson(profiles, field, to) > 0)
                p->profilesFromJson(profiles.toObject());
            if (current.renameField(field, to) > 0)
                p->setRuleSet(current);
        }
        syncPanelAppliedState();
    };
    return uses;
}

LogViewWidget* MainWindow::createLogViewWidget()
{
    auto* view = new LogViewWidget(this);
    // Схема, показ полей и колонки окна.
    m_schemas->configureView(view);
    attachLineWrapAction(view->view());
    // Память файла (R-4): вкладка читает и пишет её сама; окну — сообщения
    // и флаг авто-обновления, который могла поставить память.
    view->setFileMemory(m_fileMemory.get());
    connect(view, &LogViewWidget::commandStateChanged, this, [this, view]() { updateTabLabel(view); });
    connect(view, &LogViewWidget::customTitleChanged, this, [this, view]() { updateTabLabel(view); });
    // Отметка активности на ярлыке (U-50): копится, пока вкладка не
    // активна; активной её делает onCurrentTabChanged.
    view->setActivityWatched(false);
    connect(view, &LogViewWidget::activityChanged, this, [this, view]() { updateTabLabel(view); });
    connect(view, &LogViewWidget::statusMessage, this,
            [this](const QString& text) { statusBar()->showMessage(text, 10000); });
    // Распаковка сжатого файла (F-2): строка состояния и кнопка отмены — по
    // активной вкладке; подсказка вкладки — размер копии.
    connect(view, &LogViewWidget::unpackingStarted, this, [this, view](const LogFilePtr& lf) {
        if (view != m_activeLogView || !lf)
            return;
        m_statusLabel->setText(tr("Unpacking %1… %2 %").arg(lf->shortName()).arg(0));
        m_unpackStatusShown = true;
        m_progressBar->setValue(0);
        m_progressBar->show();
        m_cancelUnpackButton->show();
    });
    connect(view, &LogViewWidget::unpackingProgress, this, [this, view](const LogFilePtr& lf, int percent) {
        if (view != m_activeLogView || !lf)
            return;
        m_statusLabel->setText(tr("Unpacking %1… %2 %").arg(lf->shortName()).arg(percent));
        m_unpackStatusShown = true;
        m_progressBar->setValue(percent);
        m_progressBar->show(); // вернулись на вкладку посреди распаковки
    });
    connect(view, &LogViewWidget::unpackingFinished, this, [this, view](const LogFilePtr&, bool) {
        updateTabLabel(view);
        if (view == m_activeLogView && !view->isUnpacking()) {
            m_cancelUnpackButton->hide();
            m_progressBar->hide();
            m_unpackStatusShown = false;
        }
    });
    connect(view, &LogViewWidget::offeredFiltersChanged, this, [this, view](bool offered) {
        if (!offered && view == m_activeLogView) { // «Restore Filters»: кнопки уровней и поля времени
            updateLogLevelFilterButtons();
            seedTimeFilterEditors();
            syncPanelAppliedState();
        }
    });
    // Показ полного лога (R-3) начался или кончился: кнопки уровней, поля
    // времени, индикаторы тулбара Filters и пункт меню — по вкладке.
    connect(view, &LogViewWidget::fullLogViewChanged, this, [this, view](bool shown) {
        if (view != m_activeLogView)
            return;
        updateLogLevelFilterButtons();
        updateFilterInputsFromModel();
        updateFilterStatusButtons();
        syncPanelAppliedState();
        refreshMainViewHighlights(view);
        if (shown)
            m_statusLabel->setText(tr("Full log: the filters of this tab are paused"));
    });
    // Числа и чипы тулбара Filters (U-46) — по активной вкладке; надпись
    // «все строки скрыты» видна только на ней же.
    connect(view, &LogViewWidget::filterSummaryChanged, this, [this, view]() {
        if (view == m_activeLogView)
            updateFilterChips();
    });
    connect(view, &LogViewWidget::filterChipActivated, this, &MainWindow::openFilterPanel);
    connect(view, &LogViewWidget::filterChipCloseRequested, this, &MainWindow::clearFilter);
    connect(view, &LogViewWidget::resetFiltersRequested, this, &MainWindow::resetAllFiltersOnActiveView);
    connect(view, &LogViewWidget::autoReloadChanged, this, [this, view]() {
        if (view == m_activeLogView)
            syncReloadButton();
        updateAutoReloadTimer();
        updateTabLabel(view);
    });
    // Отметки поиска на скроллбаре (R-6): view сам решает, источник ли он.
    view->view()->scrollbarMarks()->setSearch(m_searchController);
    // Переход к тому же времени в другой вкладке (U-26).
    view->view()->setSameTimeTargetsProvider([this, view]() { return sameTimeTargetsFor(view); });
    connect(view->view(), &LogListView::sameTimeInTabRequested, this,
            [this, view](QWidget* target, const QDateTime& time, int sourceRow) {
                jumpToSameTimeInTab(view, qobject_cast<LogViewWidget*>(target), time, sourceRow);
            });
    // Новый документ открывается БЕЗ фильтров и маркеров: применение
    // пер-вкладочное — пользователь нажимает Apply в панели фильтров,
    // когда хочет отфильтровать именно этот документ. Сами правила в
    // панелях при этом сохраняются (и переживают перезапуск).

    // Start the timer if this new tab has auto-reload enabled by default.
    updateAutoReloadTimer();
    return view;
}

void MainWindow::setupStatusBar()
{
    m_lineInfoLabel = new QLabel(this);
    m_lineInfoLabel->setMinimumWidth(120);
    m_lineInfoLabel->setContentsMargins(4, 0, 12, 0);
    ui->statusbar->addWidget(m_lineInfoLabel);
    // Сводка выделения (U-51): своя постоянная подпись рядом с числом строк —
    // не временное сообщение; без выделения нескольких строк скрыта.
    m_selectionSummaryLabel = new QLabel(this);
    m_selectionSummaryLabel->setObjectName(QStringLiteral("selectionSummaryLabel"));
    m_selectionSummaryLabel->setContentsMargins(0, 0, 12, 0);
    m_selectionSummaryLabel->hide();
    ui->statusbar->addWidget(m_selectionSummaryLabel);

    m_statusLabel = new QLabel(tr("Ready"), this);
    m_statusLabel->setObjectName(QStringLiteral("statusMessageLabel"));
    ui->statusbar->addWidget(m_statusLabel, 1);
    // Отчёт о восстановлении сессии: ссылка живёт, пока в отчёте что-то есть.
    m_sessionReportLink = new QLabel(this);
    m_sessionReportLink->setObjectName(QStringLiteral("sessionReportLink"));
    m_sessionReportLink->setTextFormat(Qt::RichText);
    m_sessionReportLink->hide();
    connect(m_sessionReportLink, &QLabel::linkActivated, this, [this]() {
        if (!m_sessionReport)
            m_sessionReport = new SessionReportDialog(m_sessionController, this);
        m_sessionReport->show();
        m_sessionReport->raise();
        m_sessionReport->activateWindow();
    });
    ui->statusbar->addPermanentWidget(m_sessionReportLink);
    updateLineInfoLabel(-1, 0);

    m_progressBar = new QProgressBar(this);
    m_progressBar->setObjectName(QStringLiteral("statusProgressBar"));
    m_progressBar->setRange(0, 100);
    m_progressBar->setValue(0);
    m_progressBar->setTextVisible(true);
    m_progressBar->setFixedWidth(200);
    m_progressBar->hide();
    ui->statusbar->addPermanentWidget(m_progressBar);
    m_currentFileLabel = new CurrentFileLabel(this); // файл текущей строки слитой вкладки (U-61)
    ui->statusbar->addPermanentWidget(m_currentFileLabel);
    m_lineFormatIndicator = new LineFormatIndicator(this); // формат строк (F-17, шаг 7)
    ui->statusbar->addPermanentWidget(m_lineFormatIndicator);
    m_encodingIndicator = new EncodingIndicator(this); // логика — во вкладке (F-1)
    ui->statusbar->addPermanentWidget(m_encodingIndicator);

    // Save View As пишет в фоне: прогресс — в строке статуса, рядом отмена.
    m_exportJob = new ViewExportJob(this);
    m_cancelExportButton = new QToolButton(this);
    m_cancelExportButton->setText(tr("Cancel Save"));
    m_cancelExportButton->setToolTip(tr("Stop saving the view; the destination file stays as it was"));
    m_cancelExportButton->hide();
    ui->statusbar->addPermanentWidget(m_cancelExportButton);
    connect(m_cancelExportButton, &QToolButton::clicked, this, [this]() { m_exportJob->cancel(); });
    // Отмена распаковки сжатого файла активной вкладки (F-2).
    m_cancelUnpackButton = new QToolButton(this);
    m_cancelUnpackButton->setObjectName(QStringLiteral("cancelUnpackButton"));
    m_cancelUnpackButton->setText(tr("Cancel Unpacking"));
    m_cancelUnpackButton->setToolTip(tr("Stop unpacking the compressed file; no temporary file is left"));
    m_cancelUnpackButton->hide();
    ui->statusbar->addPermanentWidget(m_cancelUnpackButton);
    connect(m_cancelUnpackButton, &QToolButton::clicked, this, [this]() {
        if (m_activeLogView)
            m_activeLogView->cancelUnpacking();
    });
    connect(m_exportJob, &ViewExportJob::progress, this, [this](int percent) {
        m_statusLabel->setText(tr("Saving view to %1... %2%")
                                   .arg(QFileInfo(m_exportJob->destination()).fileName())
                                   .arg(percent));
    });
    connect(m_exportJob, &ViewExportJob::finished, this, &MainWindow::onViewExportFinished);
}

void MainWindow::setupTimeFilterDockContents()
{
    if (!ui->timeFilterContentsWidget)
    {
        qWarning("timeFilterContentsWidget not found in UI. Time filter dock cannot be populated.");
        return;
    }

    // Поля и промежутки — от CompactStyle, как у остальных панелей.
    QVBoxLayout *timeFilterMainLayout = new QVBoxLayout(ui->timeFilterContentsWidget);

    // Using QFormLayout for a nice label-field alignment
    QFormLayout *formLayout = new QFormLayout();
    formLayout->setLabelAlignment(Qt::AlignRight);

    // Секунды и миллисекунды видны и редактируемы: у логов это рабочая
    // точность, а формат локали по умолчанию обрезает время до минут.
    const QString timeFormat = QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz");
    m_timeFilterFrom = new QDateTimeEdit(this);
    m_timeFilterFrom->setObjectName(QStringLiteral("timeFilterFrom"));
    m_timeFilterFrom->setCalendarPopup(true);
    m_timeFilterFrom->setDisplayFormat(timeFormat);
    m_timeFilterFrom->setToolTip(tr("Show lines at or after this moment.\n"
                                    "Left at the first line of the log, the range is open at the start."));
    formLayout->addRow(tr("From:"), m_timeFilterFrom);

    m_timeFilterTo = new QDateTimeEdit(this);
    m_timeFilterTo->setObjectName(QStringLiteral("timeFilterTo"));
    m_timeFilterTo->setCalendarPopup(true);
    m_timeFilterTo->setDisplayFormat(timeFormat);
    m_timeFilterTo->setToolTip(tr("Show lines at or before this moment.\n"
                                  "Left at the last line of the log, the range is open at the end,\n"
                                  "so lines appended to a growing log keep showing up."));
    formLayout->addRow(tr("To:"), m_timeFilterTo);

    timeFilterMainLayout->addLayout(formLayout);

    // Правка полей пользователем отвязывает их от вкладки до Apply/Reset.
    const auto markEdited = [this]() {
        if (m_seedingTimeFilter)
            return;
        m_timeFilterEdited = true;
        m_timeFilterErrorLabel->hide();
    };
    connect(m_timeFilterFrom, &QDateTimeEdit::dateTimeChanged, this, markEdited);
    connect(m_timeFilterTo, &QDateTimeEdit::dateTimeChanged, this, markEdited);

    m_timeFilterErrorLabel = new QLabel(this);
    m_timeFilterErrorLabel->setObjectName(QStringLiteral("timeFilterError"));
    m_timeFilterErrorLabel->setWordWrap(true);
    m_timeFilterErrorLabel->setStyleSheet(QStringLiteral("color: %1;")
        .arg(AppTheme::instance().logError.darker(115).name()));
    m_timeFilterErrorLabel->hide();
    timeFilterMainLayout->addWidget(m_timeFilterErrorLabel);

    // Быстрые интервалы (U-66) от ПОСЛЕДНЕЙ метки лога (fullTimeRange).
    QHBoxLayout* quickLayout = new QHBoxLayout();
    quickLayout->setSpacing(CompactStyle::kSpacing);
    m_timeQuickButtons.clear();
    struct QuickBtnDef { qint64 ms; const char* label; const char* fullLabel; const char* objectName; };
    static constexpr QuickBtnDef kQuickBtns[] = {
        { 5LL * 60 * 1000,       "Last 5 min", "last 5 minutes",  "timeQuickLast5mButton" },
        { 15LL * 60 * 1000,      "15 min",     "last 15 minutes", "timeQuickLast15mButton" },
        { 60LL * 60 * 1000,      "1 h",        "last 1 hour",     "timeQuickLast1hButton" },
        { 24LL * 60 * 60 * 1000, "24 h",       "last 24 hours",   "timeQuickLast24hButton" },
    };
    for (const QuickBtnDef& def : kQuickBtns) {
        auto* btn = new QToolButton(this);
        btn->setObjectName(QString::fromLatin1(def.objectName));
        btn->setText(tr(def.label));
        btn->setToolTip(tr("Show the %1 up to the last timestamp in this tab").arg(tr(def.fullLabel)));
        btn->setEnabled(false);
        connect(btn, &QToolButton::clicked, this, [this, ms = def.ms]() {
            LogModel* model = m_activeLogView ? m_activeLogView->model() : nullptr;
            if (!model)
                return;
            const auto win = GoToLocation::lastTimeWindow(model->fullTimeRange(), ms);
            applyQuickTimeFilter(win.first, win.second);
        });
        quickLayout->addWidget(btn);
        m_timeQuickButtons.append(btn);
    }
    quickLayout->addStretch(1);
    timeFilterMainLayout->addLayout(quickLayout);

    auto* wholeLogButton = new QPushButton(tr("Whole Log"), this);
    wholeLogButton->setObjectName(QStringLiteral("timeFilterWholeLog"));
    wholeLogButton->setToolTip(tr("Put the first and last timestamps of the log into From / To\n"
                                  "(nothing is applied until you press Apply)."));
    connect(wholeLogButton, &QPushButton::clicked, this, [this]() {
        LogModel* model = m_activeLogView ? m_activeLogView->model() : nullptr;
        if (!model)
            return;
        const auto range = model->fullTimeRange();
        if (!range.first.isValid())
            return;
        m_timeFilterFrom->setDateTime(range.first);
        m_timeFilterTo->setDateTime(range.second);
    });

    m_applyTimeFilterButton = new QPushButton(tr("Apply"), this);
    m_applyTimeFilterButton->setObjectName(QStringLiteral("timeFilterApply"));
    m_applyTimeFilterButton->setToolTip(tr("Show only the lines between From and To in the current tab"));
    connect(m_applyTimeFilterButton, &QPushButton::clicked, this, &MainWindow::onApplyTimeFilterClicked);

    m_resetTimeFilterButton = new QPushButton(tr("Reset"), this);
    m_resetTimeFilterButton->setObjectName(QStringLiteral("timeFilterReset"));
    m_resetTimeFilterButton->setToolTip(tr("Turn the time filter of the current tab off"));
    connect(m_resetTimeFilterButton, &QPushButton::clicked, this, &MainWindow::onResetTimeFilterClicked);

    QHBoxLayout *buttonLayout = new QHBoxLayout();
    buttonLayout->addWidget(wholeLogButton);
    buttonLayout->addStretch(1);
    buttonLayout->addWidget(m_applyTimeFilterButton);
    buttonLayout->addWidget(m_resetTimeFilterButton);
    timeFilterMainLayout->addLayout(buttonLayout);

    // Диапазон лога и состояние фильтра — чтобы не гадать, что уже применено.
    m_timeFilterInfoLabel = new QLabel(this);
    m_timeFilterInfoLabel->setObjectName(QStringLiteral("timeFilterInfo"));
    m_timeFilterInfoLabel->setWordWrap(true);
    m_timeFilterInfoLabel->setTextFormat(Qt::RichText);
    timeFilterMainLayout->addWidget(m_timeFilterInfoLabel);

    timeFilterMainLayout->addStretch(); // Push all content to the top

    // Ensure the content widget can influence the dock's size
    ui->timeFilterContentsWidget->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding); // Content can expand vertically at least to its minimum hint
    ui->timeFilterDockWidget->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding);     // Dock itself should also be able to expand vertically
}

void MainWindow::setupTextFilterDockContents()
{
    QWidget* container = ui->textFilterContentsWidget;
    if (!container)
    {
        qWarning("textFilterContentsWidget not found in UI. Text filter dock will be empty.");
        container = new QWidget(ui->textFilterDockWidget);
        ui->textFilterDockWidget->setWidget(container);
    }

    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);

    m_filterPanel = new FilterPanelWidget(FilterPanelWidget::Mode::Filter, container);
    layout->addWidget(m_filterPanel);

    connect(m_filterPanel, &FilterPanelWidget::applyRequested,
            this, &MainWindow::onApplyAllTextFiltersClicked);
    connect(m_filterPanel, &FilterPanelWidget::resetRequested,
            this, &MainWindow::onResetTextFiltersClicked);
    connect(m_filterPanel, &FilterPanelWidget::highlightInMainViewChanged,
            this, [this]() { refreshMainViewHighlights(m_activeLogView); });

    // Allow the dock widget to expand vertically as its content grows.
    ui->textFilterDockWidget->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding);
}

void MainWindow::addPanelToggle(QAction* toggle, const QString& shortcutId, QAction* before)
{
    if (!before) {
        for (QAction* a : ui->menuPanels->actions())
            if (a->isSeparator()) {
                before = a;
                break;
            }
    }
    if (before)
        ui->menuPanels->insertAction(before, toggle);
    else
        ui->menuPanels->addAction(toggle);
    m_shortcutActions.insert(shortcutId, toggle);
}

void MainWindow::setupRowMarkerDock()
{
    m_markerDockWidget = new QDockWidget(tr("Row Highlighters"), this);
    // objectName обязателен: saveState()/restoreState() узнают док по нему.
    m_markerDockWidget->setObjectName(QStringLiteral("rowMarkerDockWidget"));

    m_markerPanel = new MarkerPanelWidget(m_markerDockWidget);
    m_markerDockWidget->setWidget(m_markerPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_markerDockWidget);

    connect(m_markerPanel, &MarkerPanelWidget::applyRequested,
            this, &MainWindow::onApplyRowMarkersClicked);
    connect(m_markerPanel, &MarkerPanelWidget::resetRequested,
            this, &MainWindow::onResetRowMarkersClicked);

    {
        QAction* toggle = m_markerDockWidget->toggleViewAction();
        toggle->setText(tr("Row Highlighters"));
        addPanelToggle(toggle, QStringLiteral("panelRowHighlighters"));
    }
}

void MainWindow::setupTimelineDock()
{
    m_timelineDockWidget = new QDockWidget(tr("Timeline"), this);
    // objectName обязателен: saveState()/restoreState() узнают док по нему.
    m_timelineDockWidget->setObjectName(QStringLiteral("timelineDockWidget"));
    // Горизонтальная шкала времени — только верх/низ окна.
    m_timelineDockWidget->setAllowedAreas(Qt::TopDockWidgetArea | Qt::BottomDockWidgetArea);

    m_timelinePanel = new TimelineHistogramWidget(m_timelineDockWidget);
    m_timelineDockWidget->setWidget(m_timelinePanel);
    addDockWidget(Qt::BottomDockWidgetArea, m_timelineDockWidget);

    connect(m_timelinePanel, &TimelineHistogramWidget::timeClicked,
            this, &MainWindow::onTimelineTimeClicked);
    connect(m_timelinePanel, &TimelineHistogramWidget::timeRangeSelected,
            this, &MainWindow::onTimelineRangeSelected);
    connect(m_timelinePanel, &TimelineHistogramWidget::quickRangeRequested,
            this, &MainWindow::applyQuickTimeFilter);
    // «Reset Time Filter» из контекстного меню таймлайна — тот же сброс,
    // что и кнопка Reset в доке Time Filter.
    connect(m_timelinePanel, &TimelineHistogramWidget::resetRequested,
            this, &MainWindow::onResetTimeFilterClicked);
    // «Compare with Previous Interval» (F-24): фильтр времени вкладки этим
    // интервалом (как есть — даже на весь файл), док Patterns — в режиме
    // сравнения.
    connect(m_timelinePanel, &TimelineHistogramWidget::compareRequested, this,
            [this](const QDateTime& from, const QDateTime& to) {
                if (!from.isValid() || !to.isValid() || from > to || !m_activeLogView
                    || !m_activeLogView->model() || !m_patternsPanel)
                    return;
                LogModel* model = m_activeLogView->model();
                if (model->startTimeFilter() != from || model->endTimeFilter() != to)
                    model->setTimeRangeFilter(from, to);
                seedTimeFilterEditors();
                m_patternsDockWidget->show();
                m_patternsDockWidget->raise();
                m_patternsPanel->setCompareMode(true);
            });
    // Флажок закладки на шкале (U-55) — переход, как из панели Bookmarks.
    connect(m_timelinePanel, &TimelineHistogramWidget::bookmarkActivated, this, [this](int id) {
        if (!m_activeLogView || m_activeLogView->goToBookmarkId(id))
            return;
        m_statusLabel->setText(m_activeLogView->bookmarks().status(id) == BookmarkStore::Status::Missing
                                   ? tr("The bookmarked line was not found in the file.")
                                   : tr("The bookmarked line is not shown."));
    });

    {
        QAction* toggle = m_timelineDockWidget->toggleViewAction();
        toggle->setText(tr("Timeline"));
        addPanelToggle(toggle, QStringLiteral("panelTimeline"));
    }
}

void MainWindow::setupSearchDock()
{
    m_searchDockWidget = new QDockWidget(tr("Search"), this);
    // objectName обязателен: saveState()/restoreState() узнают док по нему.
    // Имя прежней панели «Search Results»: её сохранённое место и видимость
    // переходят к этой панели.
    m_searchDockWidget->setObjectName(QStringLiteral("searchResultsDockWidget"));

    // Запрос и результаты в одной панели; раскладка сама подстраивается
    // под широкий (снизу) или узкий (сбоку) док.
    m_searchPanel = new SearchPanelWidget(m_searchDockWidget);
    m_searchQuery = m_searchPanel->query();
    m_searchResultsStatusLabel = m_searchPanel->statusLabel();

    connect(m_searchQuery, &FilterPanelWidget::applyRequested,
            this, &MainWindow::onSearchRequested);
    connect(m_searchQuery, &FilterPanelWidget::resetRequested,
            this, &MainWindow::onSearchCleared);
    connect(m_searchQuery, &FilterPanelWidget::highlightInMainViewChanged,
            this, [this]() { refreshMainViewHighlights(m_activeLogView); });

    // Вторая LogListView поверх отдельной LogModel: та же отрисовка/подсветка,
    // что и в основном view, но со своим (отфильтрованным) набором записей.
    m_searchController = new SearchResultsController(this);
    LogModel* resultsModel = m_searchController->model();
    // Выбор строки в результатах (мышь или клавиатура) → прыжок в основном
    // view; перестройка выдачи (reset, Suppress) — не выбор пользователя.
    m_searchResultsView = m_searchPanel->resultsView();
    m_searchNavigator = new SearchResultsNavigator(resultsModel, m_searchResultsView, this);
    m_searchNavigator->setTarget([this]() { return m_activeLogView; });

    // Тот же шрифт, что и у основных view, но на пункт мельче (searchResultsFont).
    m_searchResultsView->setFont(searchResultsFont());
    connect(m_searchResultsView, &LogListView::statusMessage, this,
            [this](const QString& text) { statusBar()->showMessage(text, 10000); });
    // Контекстное меню и Ctrl+колесо работают и здесь — над активной вкладкой.
    connect(m_searchResultsView, &LogListView::textActionRequested,
            this, &MainWindow::onViewTextAction);
    connect(m_searchResultsView, &LogListView::fontZoomRequested,
            this, &MainWindow::changeFontSize);
    connect(m_searchResultsView, &LogListView::timeFilterBoundRequested,
            this, &MainWindow::onTimeFilterBoundRequested);
    connect(m_searchResultsView, &LogListView::timeRangeFilterRequested,
            this, &MainWindow::applyQuickTimeFilter);
    // Закладки из выдачи (U-19): пункты меню строки — на строку источника.
    m_searchResultsView->setBookmarkActionsEnabled(true);
    connect(m_searchResultsView, &LogListView::bookmarkActionRequested, this,
            [this](int row, LogListView::BookmarkAction action) {
        if (action == LogListView::BookmarkAction::Toggle) {
            toggleSearchResultBookmark(row);
            return;
        }
        bool created = false;
        const int id = m_searchController->addBookmark(row, &created);
        if (id >= 0)
            editBookmarkNote(id, created);
        else
            m_statusLabel->setText(tr("The line is no longer shown in the tab - search again"));
    });

    m_searchDockWidget->setWidget(m_searchPanel);
    addDockWidget(Qt::BottomDockWidgetArea, m_searchDockWidget);
    // Обычная панель: видимостью управляет пользователь (меню View, Find All).
    // Открыли панель с запущенным ранее поиском — сразу подтянуть актуальные
    // результаты: отставшую выдачу обновит сам контроллер, пустую — новый поиск.
    connect(m_searchDockWidget, &QDockWidget::visibilityChanged,
            this, [this](bool) {
        m_searchController->setLive(searchResultsLive());
        if (!m_showingSearchDock && searchResultsLive() && !m_searchController->isActive())
            runSearchIntoResults();
    });

    // Подпись: «ищем… N%», число совпадений или почему поиска нет (и как его
    // начать).
    connect(m_searchController, &SearchResultsController::statusChanged,
            this, [this]() { updateSearchResultsStatus(); });
    m_searchController->setLive(searchResultsLive());
    updateSearchResultsStatus();

    {
        QAction* toggle = m_searchDockWidget->toggleViewAction();
        toggle->setText(tr("Search"));
        // Сразу под Text Filters: две панели работы с текстом рядом.
        addPanelToggle(toggle, QStringLiteral("panelSearchResults"), ui->actionToggle_Directory_Scanner_Panel);
    }
}

void MainWindow::setupEntryDetailsDock()
{
    m_detailsDockWidget = new QDockWidget(tr("Entry Details"), this);
    // objectName обязателен: saveState()/restoreState() узнают док по нему.
    m_detailsDockWidget->setObjectName(QStringLiteral("entryDetailsDockWidget"));

    m_detailsPanel = new EntryDetailsPanel(m_detailsDockWidget);
    m_detailsDockWidget->setWidget(m_detailsPanel);
    addDockWidget(Qt::BottomDockWidgetArea, m_detailsDockWidget);
    // Панель по требованию: по умолчанию скрыта (View → Entry Details Panel,
    // Ctrl+F8). Дальше открытость/позицию переживает saveState/restoreState.
    // Пока док скрыт, HTML не строится — панель лишь запоминает текущую запись.
    m_detailsDockWidget->hide();

    {
        QAction* toggle = m_detailsDockWidget->toggleViewAction();
        toggle->setText(tr("Entry Details"));
        addPanelToggle(toggle, QStringLiteral("panelEntryDetails"));
    }
}

// Действие переноса строки и запрос полного текста (U-23) — у каждого view
// лога окна. Повторный вызов для того же view ничего не добавляет.
void MainWindow::attachLineWrapAction(LogListView* view)
{
    if (!view || !m_toggleLineWrapAction || view->actions().contains(m_toggleLineWrapAction))
        return;
    view->addAction(m_toggleLineWrapAction);
    connect(view, &LogListView::fullTextRequested, this, &MainWindow::showEntryDetailsForFullText,
            Qt::UniqueConnection);
}

// «+N» и Пробел на индексной вкладке (переноса нет): полный текст строки —
// в доке Entry Details, строку view уже выбрал.
void MainWindow::showEntryDetailsForFullText()
{
    if (!m_detailsDockWidget)
        return;
    m_detailsDockWidget->show();
    m_detailsDockWidget->raise();
}

void MainWindow::setupBookmarksDock()
{
    m_bookmarkDockWidget = new QDockWidget(tr("Bookmarks"), this);
    // objectName обязателен: saveState()/restoreState() узнают док по нему.
    m_bookmarkDockWidget->setObjectName(QStringLiteral("bookmarksDockWidget"));

    m_bookmarkPanel = new BookmarkPanelWidget(m_bookmarkDockWidget);
    m_bookmarkDockWidget->setWidget(m_bookmarkPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_bookmarkDockWidget);
    // Панель по требованию: по умолчанию скрыта (View → Bookmarks Panel, Ctrl+F11).
    m_bookmarkDockWidget->hide();
    connect(m_bookmarkPanel, &BookmarkPanelWidget::statusMessage,
            this, [this](const QString& text) { m_statusLabel->setText(text); });

    {
        QAction* toggle = m_bookmarkDockWidget->toggleViewAction();
        toggle->setText(tr("Bookmarks"));
        addPanelToggle(toggle, QStringLiteral("panelBookmarks"));
    }
}

void MainWindow::setupPatternsDock()
{
    m_patternsDockWidget = new QDockWidget(tr("Patterns"), this);
    // objectName обязателен: saveState()/restoreState() узнают док по нему.
    m_patternsDockWidget->setObjectName(QStringLiteral("patternsDockWidget"));
    m_patternsPanel = new PatternsPanel(m_patternsDockWidget);
    m_patternsDockWidget->setWidget(m_patternsPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_patternsDockWidget);
    // По требованию (View → Patterns Panel, Ctrl+F12): пока док скрыт, шаблоны
    // не считаются.
    m_patternsDockWidget->hide();

    // «Только этот шаблон» / «скрыть шаблон» — правило Text Filters с
    // регексом шаблона; тот же путь, что у контекстного меню лога.
    connect(m_patternsPanel, &PatternsPanel::filterRequested, this,
            [this](const QString& regex, bool exclude, const QString& label) {
                onViewTextAction(exclude ? LogListView::TextAction::PatternHide
                                         : LogListView::TextAction::PatternShowOnly,
                                 regex, label);
            });
    connect(m_patternsPanel, &PatternsPanel::highlightRequested, this, [this](const QString& regex) {
        onViewTextAction(LogListView::TextAction::PatternHighlight, regex);
    });
    // Следующая строка шаблона — быстрый поиск регексом от выбранной строки
    // (в фоне, через край, как F3). Тот же путь — «Lines Like This ▸» меню
    // строки (U-24).
    connect(m_patternsPanel, &PatternsPanel::goToNextRequested, this, [this](const QString& regex) {
        onViewTextAction(LogListView::TextAction::PatternGoToNext, regex);
    });
    connect(m_patternsPanel, &PatternsPanel::statusMessage, this,
            [this](const QString& text) { statusBar()->showMessage(text, 4000); });

    {
        QAction* toggle = m_patternsDockWidget->toggleViewAction();
        toggle->setText(tr("Patterns"));
        addPanelToggle(toggle, QStringLiteral("panelPatterns"));
    }
}

void MainWindow::setupStatisticsDock()
{
    m_statsDockWidget = new QDockWidget(tr("Statistics"), this);
    // objectName обязателен: saveState()/restoreState() узнают док по нему.
    m_statsDockWidget->setObjectName(QStringLiteral("statisticsDockWidget"));

    m_statsPanel = new StatisticsPanel(m_statsDockWidget);
    m_statsDockWidget->setWidget(m_statsPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_statsDockWidget);
    // Панель по требованию: по умолчанию скрыта (View → Statistics Panel,
    // Ctrl+F9). Пока док скрыт, сбор статистики не запускается — данные
    // помечаются dirty и пересчитываются при показе.
    m_statsDockWidget->hide();

    // Клик по времени всплеска/паузы — переход к моменту (по дорожке ошибок —
    // к ближайшей ошибке), та же логика, что и клик по таймлайну.
    connect(m_statsPanel, &StatisticsPanel::jumpToTimeRequested,
            this, &MainWindow::onTimelineTimeClicked);
    // Клик по шаблону сообщения — переход к его первому вхождению.
    connect(m_statsPanel, &StatisticsPanel::jumpToEntryRequested,
            this, [this](int logicalEntryId, const LogFilePtr& file) {
                if (!m_activeLogView || !m_activeLogView->model()
                    || !m_activeLogView->view())
                    return;
                m_activeLogView->goToEntry(logicalEntryId, file.get(), NavKind::Statistics);
            });

    {
        QAction* toggle = m_statsDockWidget->toggleViewAction();
        toggle->setText(tr("Statistics"));
        addPanelToggle(toggle, QStringLiteral("panelStatistics"));
    }
}

void MainWindow::setupFilterStatusToolbar()
{
    // Свой ряд над логом (U-46): «Shown N of M» и чипы видны целиком, а не
    // делят ряд с File / Find / Log Levels, где на окне в 1200 px им
    // оставалось ~290 px.
    addToolBarBreak(Qt::TopToolBarArea);
    QToolBar* tb = addToolBar(tr("Filters"));
    // Новое имя (было filterStatusToolBar, затем filtersToolBar): сохранённая
    // раскладка прежних версий держала этот тулбар в общем ряду и сжимала его
    // до одной кнопки и «»», восстанавливать её незачем — тулбар встаёт на
    // место по умолчанию, доки не трогаются.
    tb->setObjectName(QStringLiteral("filterChipsToolBar"));
    m_filtersToolBar = tb;

    // U-46: один виджет — «Shown N of M» и чипы. На узком окне он сжимается
    // сам (ступени FilterChipStrip), а не уходит по кнопке в расширение.
    m_filterChips = new FilterChipStrip(FilterChipStrip::Mode::Toolbar, tb);
    tb->addWidget(m_filterChips);
    connect(m_filterChips, &FilterChipStrip::chipClicked, this, &MainWindow::openFilterPanel);
    connect(m_filterChips, &FilterChipStrip::closeClicked, this, &MainWindow::clearFilter);

    updateFilterStatusButtons();
}

void MainWindow::updateFilterChips()
{
    if (!m_filterChips)
        return; // тулбар ещё не создан
    m_filterChips->setSummary(m_activeLogView ? m_activeLogView->filterSummary()
                                              : FilterSummary::of(nullptr));
}

void MainWindow::updateFilterStatusButtons()
{
    if (!m_filterChips)
        return; // тулбар ещё не создан
    updateFilterChips();
    updateTimeFilterInfo();
    updateFullLogAction();
}

void MainWindow::openFilterPanel(FilterSummary::Kind kind)
{
    using Kind = FilterSummary::Kind;
    const auto showDock = [](QDockWidget* dock) {
        if (!dock)
            return;
        dock->show();
        dock->raise();
        PanelFlash::flash(dock);
    };
    switch (kind) {
    case Kind::Levels:
        // Панели у уровней нет: их кнопки — тулбар Log Levels.
        ui->levelToolBar->show();
        PanelFlash::flash(ui->levelToolBar);
        break;
    case Kind::Time:
        showDock(ui->timeFilterDockWidget);
        break;
    case Kind::Text:
        showDock(ui->textFilterDockWidget);
        break;
    case Kind::Files: {
        FileLegend* legend = m_activeLogView ? m_activeLogView->fileLegend() : nullptr;
        if (legend && legend->isVisible())
            PanelFlash::flash(legend);
        else
            m_statusLabel->setText(tr("Files are hidden with the file legend above a merged tab "
                                      "(View → File Labels: Name or Color Only)"));
        break;
    }
    case Kind::Fields:
        showDock(ui->fieldVisibilityDockWidget);
        break;
    case Kind::Markers:
        showDock(m_markerDockWidget);
        break;
    }
}

void MainWindow::clearFilter(FilterSummary::Kind kind)
{
    using Kind = FilterSummary::Kind;
    LogModel* model = m_activeLogView ? m_activeLogView->model() : nullptr;
    if (!model)
        return;
    switch (kind) {
    case Kind::Levels:
        showAllLevels();
        break;
    case Kind::Time:
        onResetTimeFilterClicked();
        break;
    case Kind::Text:
        onResetTextFiltersClicked();
        break;
    case Kind::Files:
        model->setHiddenFiles({});
        break;
    case Kind::Fields:
        // Дальше отрабатывает toggled-пайплайн переключателя Log Fields.
        if (m_showWholeLineRadio)
            m_showWholeLineRadio->setChecked(true);
        break;
    case Kind::Markers:
        onResetRowMarkersClicked();
        break;
    }
    updateFilterStatusButtons();
}

void MainWindow::setupDirectoryScanner()
{
    // The dock content is a self-contained panel (header card + results tree).
    m_dirScannerPanel = new DirectoryScannerPanel(ui->directoryScannerDockWidget);
    ui->directoryScannerDockWidget->setWidget(m_dirScannerPanel);

    m_dirScanner = m_dirScannerPanel->scanner();
    m_dirScanner->setFileExtensions(AppSettings::instance().scanExtensions());

    connect(m_dirScannerPanel, &DirectoryScannerPanel::scanRequested,
            this, &MainWindow::onScanDirectoryClicked);
    connect(m_dirScannerPanel, &DirectoryScannerPanel::statusMessage, this,
            [this](const QString& message) { m_statusLabel->setText(message); });
    connect(m_dirScannerPanel, &DirectoryScannerPanel::configureExtensionsRequested,
            this, &MainWindow::onConfigureScanExtensionsClicked);

    connect(m_dirScanner, &DirectoryScanner::fileActivated,
            this, [this](const QString& path) {
        onOpenSelectedDirectoryFiles({path});
    });
    connect(m_dirScanner, &DirectoryScanner::filesActivated,
            this, &MainWindow::onOpenSelectedDirectoryFiles);
}

void MainWindow::connectToLogView(LogViewWidget *logView)
{
    if (!logView)
        return;
    if (m_activeLogView && m_activeLogView != logView)
    {
        disconnectFromLogView(m_activeLogView);
    }
    m_activeLogView = logView;
    // Док Log Fields показывает схему этой вкладки (F-5); список колонок
    // конструкторов фильтров — тоже её.
    m_schemas->setCurrentView(logView);
    updateFilterPanelFieldNames();

    // Apply current global word wrap setting to the newly active view
    logView->view()->setWordWrap(ui->actionWordWrap->isChecked());

    if (m_cancelUnpackButton)
        m_cancelUnpackButton->setVisible(logView->isUnpacking());
    connect(logView, &LogViewWidget::fileParsingStarted, this, &MainWindow::handleFileParsingStarted);
    connect(logView, &LogViewWidget::fileParsingProgress, this, &MainWindow::handleFileParsingProgress);
    connect(logView, &LogViewWidget::fileParsingFinished, this, &MainWindow::handleFileParsingFinished);
    connect(logView, &LogViewWidget::fileParsingFailed, this, &MainWindow::handleFileParsingFailed);

    connect(logView, &LogViewWidget::totalRowCountChanged, this, &MainWindow::handleTotalRowCountChanged);
    connect(logView, &LogViewWidget::currentRowChanged, this, &MainWindow::updateLineInfoLabel);
    disconnect(m_selectionSummaryConnection);
    m_selectionSummaryConnection = connect(logView->view(), &LogListView::selectedRowsChanged,
                                           this, &MainWindow::updateSelectionSummary);
    // «Нулевая» сменилась — дельты выбранной строки в Entry Details (F-8).
    // Поля, посчитанные в фоне (F-17, шаг 6), — в список дока Log Fields.
    disconnect(m_fieldsReadyConnection);
    m_fieldsReadyConnection = connect(&logView->model()->fieldSource(), &FieldSource::fieldsReady, this,
                                      [this]() { updateLogFieldValues(); });
    // Числа на кнопках уровней (U-48) — за моделью активной вкладки.
    disconnect(m_levelCountsConnection);
    m_levelCountsConnection = connect(logView->model(), &LogModel::levelCountsChanged, this,
                                      &MainWindow::updateLogLevelFilterButtons);
    disconnect(m_timeZeroConnection);
    m_timeZeroConnection = connect(logView->model(), &LogModel::timeZeroChanged, this, [this, logView]() {
        if (logView == m_activeLogView)
            updateEntryDetailsTimeDelta(/*force=*/true);
    });
    connect(logView, &LogViewWidget::modelFiltered, this, &MainWindow::handleModelFiltered);
    connect(logView, &LogViewWidget::quickSearchProgress, this, &MainWindow::onQuickSearchProgress);
    connect(logView, &LogViewWidget::quickSearchFinished, this, &MainWindow::onQuickSearchFinished);
    connect(logView, &LogViewWidget::levelJumpProgress, this, &MainWindow::onLevelJumpProgress);
    connect(logView, &LogViewWidget::levelJumpFinished, this, &MainWindow::onLevelJumpFinished);
    connect(logView, &LogViewWidget::timeGapJumpProgress, this, &MainWindow::onTimeGapJumpProgress);
    connect(logView, &LogViewWidget::timeGapJumpFinished, this, &MainWindow::onTimeGapJumpFinished);
    connect(logView, &LogViewWidget::bookmarkJumpFinished, this, &MainWindow::onBookmarkJumpFinished);
    connect(logView, &LogViewWidget::bookmarkNoteEditRequested, this, &MainWindow::editBookmarkNote);
    connect(logView, &LogViewWidget::timeRangeFilterRequested, this, &MainWindow::applyQuickTimeFilter);
    connect(logView, &LogViewWidget::navHistoryChanged, this, &MainWindow::updateTabCommands);
    updateTabCommands();
    if (m_bookmarkPanel)
        m_bookmarkPanel->setLogView(logView);

    if (logView->view()) {
        connect(logView->view(), &LogListView::timeFilterBoundRequested,
                this, &MainWindow::onTimeFilterBoundRequested);
        connect(logView->view(), &LogListView::textActionRequested,
                this, &MainWindow::onViewTextAction);
        connect(logView->view(), &LogListView::fontZoomRequested,
                this, &MainWindow::changeFontSize);

        // Синхронизация тогла follow-tail с активной вкладкой (в т.ч.
        // автоматическое выключение при уходе пользователя от низа).
        m_followTailConn = connect(logView->view(), &LogListView::followTailChanged,
                                   this, [this](bool on) {
            if (m_followTailAction && m_followTailAction->isChecked() != on)
                m_followTailAction->setChecked(on);
        });
        if (m_followTailAction)
            m_followTailAction->setChecked(logView->view()->followTail());
    }

    // Таймлайн следит за моделью активной вкладки.
    if (m_timelinePanel)
        m_timelinePanel->setModel(logView->model());

    // Панель статистики — тоже (сама пересоберётся, если видима). Состояние
    // загрузки ставим ДО модели: иначе setModel успел бы запустить сбор по
    // ещё не догруженному документу.
    if (m_statsPanel) {
        m_statsPanel->setLoading(logView->isLoading());
        m_statsPanel->setModel(logView->model());
        m_statsLoadingConn = connect(logView, &LogViewWidget::loadingChanged,
                                     this, [this](bool loading) {
            if (m_statsPanel)
                m_statsPanel->setLoading(loading);
            if (m_patternsPanel)
                m_patternsPanel->setLoading(loading);
            if (m_fieldValues)
                m_fieldValues->setLoading(loading);
        });
    }
    // Док Patterns — так же: загрузка до модели.
    if (m_patternsPanel) {
        m_patternsPanel->setLoading(logView->isLoading());
        m_patternsPanel->setModel(logView->model());
    }
    // Секция Values дока Log Fields (F-20) — так же.
    if (m_fieldValues) {
        m_fieldValues->setLoading(logView->isLoading());
        m_fieldValues->setModel(logView->model());
    }

    // Панель результатов следит за моделью активной вкладки: дописанные строки
    // проверяет инкрементально, перестройку — полным поиском заново.
    if (m_searchController) {
        SearchResultsNavigator::Suppress quiet(*m_searchNavigator);
        m_searchController->setSource(logView->model());
    }

    if (m_activeLogView && m_activeLogView->model() && m_activeLogView->view())
    {
        int totalRows = m_activeLogView->model()->rowCount();
        QModelIndex currentModelIndex = m_activeLogView->view()->currentIndex();
        int currentRow = currentModelIndex.isValid() ? currentModelIndex.row() : -1;
        updateLineInfoLabel(currentRow, totalRows);
    }
    syncReloadButton();
    updateFilterInputsFromModel();
    updateFilterStatusButtons();

    // Смена вкладки при запущенном поиске: результаты старой вкладки указывали
    // бы на чужие записи — пересобираем под новую активную вкладку (если
    // панель видна; иначе — при её появлении).
    if (m_searchRequested && searchResultsLive())
        runSearchIntoResults();
    refreshMainViewHighlights(logView);
}

void MainWindow::disconnectFromLogView(LogViewWidget *logView)
{
    if (!logView)
        return;
    // Распаковка уходящей вкладки (F-2): её прогресс и кнопка — не наши.
    if (m_cancelUnpackButton)
        m_cancelUnpackButton->hide();
    if (m_unpackStatusShown) {
        m_unpackStatusShown = false;
        m_progressBar->hide();
        m_statusLabel->clear();
    }
    disconnect(logView, &LogViewWidget::fileParsingStarted, this, &MainWindow::handleFileParsingStarted);
    disconnect(logView, &LogViewWidget::fileParsingProgress, this, &MainWindow::handleFileParsingProgress);
    disconnect(logView, &LogViewWidget::fileParsingFinished, this, &MainWindow::handleFileParsingFinished);
    disconnect(logView, &LogViewWidget::fileParsingFailed, this, &MainWindow::handleFileParsingFailed);

    disconnect(logView, &LogViewWidget::totalRowCountChanged, this, &MainWindow::handleTotalRowCountChanged);
    disconnect(logView, &LogViewWidget::currentRowChanged, this, &MainWindow::updateLineInfoLabel);
    disconnect(m_selectionSummaryConnection);
    disconnect(m_timeZeroConnection);
    disconnect(m_levelCountsConnection);
    disconnect(logView, &LogViewWidget::modelFiltered, this, &MainWindow::handleModelFiltered);
    disconnect(logView, &LogViewWidget::quickSearchProgress, this, &MainWindow::onQuickSearchProgress);
    disconnect(logView, &LogViewWidget::quickSearchFinished, this, &MainWindow::onQuickSearchFinished);
    disconnect(logView, &LogViewWidget::levelJumpProgress, this, &MainWindow::onLevelJumpProgress);
    disconnect(logView, &LogViewWidget::levelJumpFinished, this, &MainWindow::onLevelJumpFinished);
    disconnect(logView, &LogViewWidget::timeGapJumpProgress, this, &MainWindow::onTimeGapJumpProgress);
    disconnect(logView, &LogViewWidget::timeGapJumpFinished, this, &MainWindow::onTimeGapJumpFinished);
    disconnect(logView, &LogViewWidget::bookmarkJumpFinished, this, &MainWindow::onBookmarkJumpFinished);
    disconnect(logView, &LogViewWidget::bookmarkNoteEditRequested, this, &MainWindow::editBookmarkNote);
    disconnect(logView, &LogViewWidget::timeRangeFilterRequested, this, &MainWindow::applyQuickTimeFilter);
    disconnect(logView, &LogViewWidget::navHistoryChanged, this, &MainWindow::updateTabCommands);
    // Поиск ушедшей вкладки больше некому показывать.
    logView->cancelQuickSearch();
    logView->cancelLevelJump();
    logView->cancelTimeGapJump();
    const bool ownLevelJumpStatus = m_levelJumpStatusShown
        && m_statusLabel->text() == m_levelJumpStatusText;
    m_levelJumpStatusShown = false;
    if (m_quickSearchStatusShown || ownLevelJumpStatus) {
        m_quickSearchStatusShown = false;
        m_statusLabel->setText(tr("Ready"));
    }

    if (logView->view()) {
        disconnect(logView->view(), &LogListView::timeFilterBoundRequested,
                   this, &MainWindow::onTimeFilterBoundRequested);
        disconnect(logView->view(), &LogListView::textActionRequested,
                   this, &MainWindow::onViewTextAction);
        disconnect(logView->view(), &LogListView::fontZoomRequested,
                   this, &MainWindow::changeFontSize);
    }

    disconnect(m_followTailConn);

    if (m_timelinePanel)
        m_timelinePanel->setModel(nullptr);

    disconnect(m_statsLoadingConn);
    if (m_statsPanel) {
        m_statsPanel->setModel(nullptr);
        m_statsPanel->setLoading(false); // состояние уходящей вкладки больше не наше
    }
    if (m_patternsPanel) {
        m_patternsPanel->setModel(nullptr);
        m_patternsPanel->setLoading(false);
    }
    if (m_fieldValues) {
        m_fieldValues->setModel(nullptr);
        m_fieldValues->setLoading(false);
    }

    // Выдача уходящей вкладки указывала бы на чужие записи.
    if (m_searchController) {
        SearchResultsNavigator::Suppress quiet(*m_searchNavigator);
        m_searchController->setSource(nullptr);
    }

    if (m_activeLogView == logView)
    {
        m_activeLogView = nullptr;
    }
    updateTabCommands();
    // Подсветка поиска принадлежала активной вкладке — у ушедшей остаётся
    // только подсветка её собственного фильтра.
    refreshMainViewHighlights(logView);
}

void MainWindow::onCurrentTabChanged(int index)
{
    if (m_activeLogView)
    {
        disconnectFromLogView(m_activeLogView);
    }

    LogViewWidget *currentView = qobject_cast<LogViewWidget *>(ui->tabWidget->widget(index));
    // Видят только активную вкладку (U-50): её отметка гаснет, остальные
    // копят дописанное.
    for (int i = 0; i < ui->tabWidget->count(); ++i)
        if (auto* tab = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(i)))
            tab->setActivityWatched(i == index);
    // Редактор схем (немодальный) описывает активную вкладку: Apply to Tab
    // ставит схему ей (FieldSchemaController — вкладке дока), образцы и
    // покрытие — её строки.
    if (m_schemaEditor && m_schemaEditor->isVisible())
        m_schemaEditor->setView(currentView);
    if (currentView)
    {
        connectToLogView(currentView);
    }
    else
    {
        m_activeLogView = nullptr;
        m_schemas->setCurrentView(nullptr); // док — схема по умолчанию
        updateFilterPanelFieldNames();
        // Вкладок не осталось — очистить счётчик строк, маркер таймлайна
        // и панель деталей (иначе они показывали бы закрытый документ).
        updateLineInfoLabel(-1, 0);
    }
    updateTabCommands();
    m_currentFileLabel->setTab(currentView);
    m_encodingIndicator->setTab(currentView);
    m_lineFormatIndicator->setTab(currentView);
    updateSelectionSummary();
    // Переключение на вкладку — тоже «фокус на view»: с авто-обновлением она
    // должна показывать актуальные данные сразу, а не со следующего тика.
    if (currentView && currentView->autoReload())
        currentView->reloadChangedFiles();
    updateStatusBarDefaultText();
    updateLogLevelFilterButtons();
    updateFilterInputsFromModel();
    updateFilterStatusButtons();
    syncPanelAppliedState();
}

// =============================================================================
// Управление вкладками: закрытие, объединение, контекстное меню
// =============================================================================

void MainWindow::closeTab(int index, bool remember)
{
    QWidget* page = ui->tabWidget->widget(index);
    if (!page)
        return;
    if (auto* logView = qobject_cast<LogViewWidget*>(page)) {
        if (remember) // слитая в другую вкладка не закрыта — её файлы живы там
            m_sessionController->rememberClosedTab(logView, index); // Ctrl+Shift+T (R-5)
        logView->saveFileMemory(); // память файла (R-4)
        disconnectFromLogView(logView);
    }
    ui->tabWidget->removeTab(index);
    delete page;
    // Закрытая вкладка могла держать авто-перезагрузку — обновить таймер.
    updateAutoReloadTimer();
    if (ui->tabWidget->count() == 0)
        updateStatusBarDefaultText();
    syncReloadButton();
}

void MainWindow::closeOtherTabs(int keepIndex)
{
    QWidget* keep = ui->tabWidget->widget(keepIndex);
    if (!keep)
        return;
    // Идём справа налево: closeTab сдвигает индексы правее удаляемого.
    for (int i = ui->tabWidget->count() - 1; i >= 0; --i)
        if (ui->tabWidget->widget(i) != keep)
            closeTab(i);
}

void MainWindow::closeTabsToRight(int index)
{
    for (int i = ui->tabWidget->count() - 1; i > index; --i)
        closeTab(i);
}

void MainWindow::closeAllTabs()
{
    for (int i = ui->tabWidget->count() - 1; i >= 0; --i)
        closeTab(i);
}

void MainWindow::updateTabLabel(LogViewWidget* view)
{
    if (!view)
        return;
    const int idx = ui->tabWidget->indexOf(view);
    if (idx < 0)
        return;

    const auto files = view->loadedFiles();
    const int n = files.size();
    QString text;
    QString tip;
    const bool isStream = n == 1 && files.first()
        && files.first()->source().kind == LogSource::Kind::Stream;
    if (isStream) {
        // Файл спула — техническая деталь: вкладка — «stdin» или команда (F-7).
        const LogFilePtr& lf = files.first();
        text = lf->shortName();
        const QList<CommandSpooler*> commands = view->commands();
        if (commands.isEmpty()) {
            tip = tr("Standard input (spooled to %1)").arg(QDir::toNativeSeparators(lf->filePath));
        } else {
            const CommandSpooler* cmd = commands.first();
            tip = tr("Command: %1").arg(cmd->spec().commandLine) + QLatin1Char('\n')
                + cmd->statusText() + QLatin1Char('\n')
                + tr("Output spooled to %1").arg(QDir::toNativeSeparators(lf->filePath));
            // Процесс вышел — видно и по имени вкладки.
            if (!cmd->isRunning())
                text += QStringLiteral(" \u25A0");
        }
    } else if (n == 1 && files.first()) {
        text = files.first()->shortName();
        tip  = files.first()->nativeDisplayPath();
        // Сжатый файл (F-2): распакованная копия занимает место на диске.
        if (files.first()->source().kind == LogSource::Kind::Archive && view->isUnpacked(files.first()))
            tip += QLatin1Char('\n') + tr("Unpacked copy: %1")
                       .arg(QLocale().formattedDataSize(files.first()->fileSize));
    } else if (n > 1) {
        // Имя первого файла узнаваемее безликого «Logs (3)».
        text = tr("%1 +%2").arg(files.first() ? files.first()->shortName() : tr("Logs"))
                           .arg(n - 1);
        QStringList paths;
        for (const auto& lf : files)
            if (lf)
                paths << lf->nativeDisplayPath();
        tip = tr("%1, merged by time:").arg(ShortCount::plural(n, u"file", u"files", true))
              + QLatin1Char('\n') + paths.join(QLatin1Char('\n'));
    } else {
        text = tr("Logs");
    }
    if (!view->customTitle().isEmpty()) {
        text = view->customTitle();
        if (isStream && !view->commands().isEmpty() && !view->commands().first()->isRunning())
            text += QStringLiteral(" \u25A0");
    }
    if (view->autoReload())
        tip += QStringLiteral("\n\n") + tr("Auto-reload is on for this tab.");
    // Дописано, пока вкладку не видели (U-50): строка подсказки и точка.
    const LogViewWidget::Activity activity = view->unseenActivity();
    LogTabBar::Activity mark = LogTabBar::Activity::None;
    if (!activity.isEmpty()) {
        QString line = activity.lines == 1 ? tr("1 new line")
                                           : tr("%1 new lines").arg(activity.lines);
        if (activity.errors > 0)
            line += QStringLiteral(", ") + (activity.errors == 1 ? tr("1 error")
                                                                 : tr("%1 errors").arg(activity.errors));
        tip += QStringLiteral("\n\n") + line;
        mark = activity.errors > 0 ? LogTabBar::Activity::Errors : LogTabBar::Activity::Lines;
    }
    ui->tabWidget->setTabText(idx, text);
    ui->tabWidget->setTabToolTip(idx, tip);
    // Вкладки с авто-обновлением отмечены значком — видно, какие логи «живые».
    ui->tabWidget->setTabIcon(idx, view->autoReload()
        ? tintedIcon(QStringLiteral(":/icons/autoreload.svg"), AppTheme::instance().logInfo)
        : QIcon());
    if (auto* bar = ui->tabWidget->logTabBar())
        bar->setTabActivity(idx, mark);
}

void MainWindow::mergeTabs(int fromIndex, int toIndex)
{
    if (fromIndex == toIndex)
        return;
    auto* src = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(fromIndex));
    auto* dst = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(toIndex));
    if (!src || !dst)
        return;

    // Файлы — в приёмник штатным addLogFile (бэкенд, дубли), с их кодировкой.
    dst->addFilesFrom(*src);
    // Процессы команд (F-7) переходят с файлами — не останавливаются.
    dst->adoptCommandsFrom(*src);

    updateTabLabel(dst);

    // addLogFile вкладок не двигает — индекс источника ещё валиден.
    closeTab(fromIndex, /*remember=*/false);

    // Индекс приёмника мог сдвинуться после закрытия источника.
    const int dstIdx = ui->tabWidget->indexOf(dst);
    if (dstIdx >= 0)
        ui->tabWidget->setCurrentIndex(dstIdx);
}

void MainWindow::mergeAllTabsInto(int keepIndex)
{
    auto* dst = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(keepIndex));
    if (!dst)
        return;

    for (int i = 0; i < ui->tabWidget->count(); ++i)
        if (auto* v = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(i)); v && i != keepIndex) {
            dst->addFilesFrom(*v);
            dst->adoptCommandsFrom(*v);
        }

    updateTabLabel(dst);

    for (int i = ui->tabWidget->count() - 1; i >= 0; --i)
        if (ui->tabWidget->widget(i) != dst)
            closeTab(i, /*remember=*/false);

    const int dstIdx = ui->tabWidget->indexOf(dst);
    if (dstIdx >= 0)
        ui->tabWidget->setCurrentIndex(dstIdx);
}

void MainWindow::revealTabFile(int index)
{
    auto* view = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(index));
    if (!view)
        return;
    const auto files = view->loadedFiles();
    if (files.isEmpty() || !files.first())
        return;
    // Сжатый файл (F-2) — показать архив, а не временную копию.
    const QString path = files.first()->source().kind == LogSource::Kind::Archive
        ? files.first()->source().path : files.first()->filePath;

#ifdef Q_OS_WIN
    // Открыть Проводник с выделенным файлом.
    QProcess::startDetached(QStringLiteral("explorer.exe"),
        { QStringLiteral("/select,") + QDir::toNativeSeparators(path) });
#else
    // Прочие ОС — открыть содержащую папку.
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
#endif
}

void MainWindow::copyTabPath(int index)
{
    auto* view = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(index));
    if (!view)
        return;
    QStringList paths;
    for (const auto& lf : view->loadedFiles())
        if (lf)
            paths << lf->nativeDisplayPath();
    if (paths.isEmpty())
        return;
    QApplication::clipboard()->setText(paths.join(QLatin1Char('\n')));
}

void MainWindow::onTabContextMenu(int index, const QPoint& globalPos)
{
    if (index < 0 || index >= ui->tabWidget->count())
        return;

    const int total = ui->tabWidget->count();
    auto* view = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(index));
    QPointer<LogViewWidget> viewGuard(view);
    const bool hasFile = view && !view->loadedFiles().isEmpty();

    QMenu menu(this);
    QAction* actClose       = menu.addAction(tr("Close"));
    QAction* actCloseOthers = menu.addAction(tr("Close Others"));
    QAction* actCloseRight  = menu.addAction(tr("Close Tabs to the Right"));
    QAction* actCloseAll    = menu.addAction(tr("Close All"));
    menu.addSeparator();
    QAction* actRename      = menu.addAction(tr("Rename Tab…"));
    actRename->setObjectName(QStringLiteral("tabRenameAction"));
    menu.addSeparator();
    QAction* actReveal      = menu.addAction(tr("Open Containing Folder"));
    QAction* actCopyPath    = menu.addAction(tr("Copy Full Path"));
    QAction* actMergeAll    = nullptr;
    if (total > 1) {
        menu.addSeparator();
        actMergeAll = menu.addAction(tr("Merge All Tabs Into This One"));
    }

    actCloseOthers->setEnabled(total > 1);
    actCloseRight->setEnabled(index < total - 1);
    actReveal->setEnabled(hasFile);
    actCopyPath->setEnabled(hasFile);

    QAction* chosen = menu.exec(globalPos);
    if (!chosen)
        return;
    if (chosen == actClose)                          closeTab(index);
    else if (chosen == actCloseOthers)               closeOtherTabs(index);
    else if (chosen == actCloseRight)                closeTabsToRight(index);
    else if (chosen == actCloseAll)                  closeAllTabs();
    else if (chosen == actRename) {
        const int liveIdx = viewGuard ? ui->tabWidget->indexOf(viewGuard.data()) : -1;
        if (liveIdx >= 0)
            beginRenameTab(liveIdx);
    }
    else if (chosen == actReveal)                    revealTabFile(index);
    else if (chosen == actCopyPath)                  copyTabPath(index);
    else if (actMergeAll && chosen == actMergeAll)   mergeAllTabsInto(index);
}

void MainWindow::beginRenameTab(int index)
{
    if (!ui->tabWidget || index < 0 || index >= ui->tabWidget->count())
        return;
    auto* view = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(index));
    auto* bar = ui->tabWidget->logTabBar();
    if (!view || !bar)
        return;
    const QString initial = view->customTitle().isEmpty()
        ? ui->tabWidget->tabText(index) : view->customTitle();
    bar->beginRenameTab(index, initial);
}

void MainWindow::onTabRenamed(int index, const QString& newTitle)
{
    if (!ui->tabWidget || index < 0 || index >= ui->tabWidget->count())
        return;
    auto* view = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(index));
    if (!view)
        return;
    QString clean = newTitle;
    clean.replace(QLatin1Char('\r'), QLatin1Char(' '));
    clean.replace(QLatin1Char('\n'), QLatin1Char(' '));
    clean = clean.trimmed();
    if (view->customTitle().isEmpty() && clean == ui->tabWidget->tabText(index))
        return;
    view->setCustomTitle(clean);
}

void MainWindow::on_actionOpen_triggered()
{
    auto files = QFileDialog::getOpenFileNames(
        this,
        tr("Open log files"),
        m_lastOpenDir,
        logFileDialogFilter());

    if (files.isEmpty())
        return;

    m_lastOpenDir = QFileInfo(files.first()).absolutePath();

    // Файл сессии, выбранный здесь, открывается как сессия (R-5).
    for (const QString& f : files)
        if (SessionFile::isSessionFile(f))
            openSessionFile(f);
    files.removeIf([](const QString& f) { return SessionFile::isSessionFile(f); });
    if (files.isEmpty())
        return;
    // Архив (zip, tar) — в Directory Scanner (F-2, шаги 4–5).
    takeArchivesToScanner(files);
    if (files.isEmpty())
        return;

    for (const QString& f : files)
        addToRecentFiles(f);

    LogViewWidget* view = tabForOpening();
    for (const QString &f : files)
        view->addLogFile(f);

    updateTabLabel(view);
}

void MainWindow::on_actionSaveAs_triggered()
{
    if (!m_activeLogView || !m_activeLogView->model() ||
        m_activeLogView->model()->rowCount() == 0)
    {
        QMessageBox::information(this, tr("Save View As"),
            tr("There is nothing to save — the current view is empty."));
        return;
    }

    // Формат (F-9): по расширению имени, иначе по выбранному фильтру диалога;
    // имя без расширения под фильтром CSV / JSON Lines его получает.
    const QString csvFilter = tr("CSV (*.csv)");
    const QString jsonFilter = tr("JSON Lines (*.jsonl *.ndjson)");
    QStringList filters = logFileDialogFilter(/*forOpen=*/false).split(QStringLiteral(";;"));
    filters.insert(1, csvFilter);
    filters.insert(2, jsonFilter);
    QString selectedFilter;
    QString fileName = QFileDialog::getSaveFileName(
        this,
        tr("Save view as"),
        m_lastOpenDir,
        filters.join(QStringLiteral(";;")),
        &selectedFilter);

    if (fileName.isEmpty())
        return;
    const ViewExport::Format byFilter = selectedFilter == csvFilter ? ViewExport::Format::Csv
                                      : selectedFilter == jsonFilter ? ViewExport::Format::JsonLines
                                                                     : ViewExport::Format::Text;
    if (byFilter != ViewExport::Format::Text && QFileInfo(fileName).suffix().isEmpty()) {
        fileName += QLatin1Char('.') + ViewExport::defaultSuffix(byFilter);
        // Диалог спрашивал о перезаписи имени без расширения — спросить заново.
        if (QFileInfo::exists(fileName)
            && QMessageBox::question(this, tr("Save View As"),
                                     tr("%1 already exists.\nDo you want to replace it?")
                                         .arg(QFileInfo(fileName).fileName()))
                   != QMessageBox::Yes)
            return;
    }
    startViewExport(fileName, ViewExport::formatForFileName(fileName, byFilter));
}

void MainWindow::startViewExport(const QString& fileName, ViewExport::Format format)
{
    if (!m_activeLogView || !m_activeLogView->model())
        return;

    // Protect sources in every tab, including aliases of their filesystem paths.
    QStringList sourcePaths;
    for (int t = 0; t < ui->tabWidget->count(); ++t) {
        auto* lvw = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(t));
        if (!lvw)
            continue;
        // Сжатый файл (F-2): и копия, и архив.
        sourcePaths += ViewExport::protectedPaths(lvw->loadedFiles());
    }

    // Save exactly what the view currently shows: the model's visible rows
    // (already filtered + merged across all documents in this tab) with the
    // display text, so the active Log Fields selection is honoured too. The
    // rows are snapshotted now and written in the background.
    // CSV / JSON Lines (F-9) — те же снимок и задание, колонки — выбор Log Fields.
    if (!m_exportJob->start(*m_activeLogView->model(), fileName, sourcePaths, format)) {
        QMessageBox::information(this, tr("Save View As"),
            tr("The view is still being saved. Wait for it to finish or cancel it."));
        return;
    }
    updateTabCommands(); // Save View As — недоступна, пока идёт экспорт
    m_cancelExportButton->show();
    m_statusLabel->setText(tr("Saving view to %1...").arg(QFileInfo(fileName).fileName()));
}

void MainWindow::onViewExportFinished(const ViewExport::Result& result)
{
    updateTabCommands();
    m_cancelExportButton->hide();
    const QString fileName = m_exportJob->destination();
    if (result.error == ViewExport::Error::Cancelled) {
        m_statusLabel->setText(tr("Save View As cancelled; %1 was not changed.")
                                   .arg(QFileInfo(fileName).fileName()));
        return;
    }
    if (!result.ok()) {
        updateStatusBarDefaultText();
        if (result.error == ViewExport::Error::SourceFile) {
            QMessageBox::warning(this, tr("Save View As"),
                tr("This file is currently open. Please choose a different, new file."));
        } else {
            QMessageBox::warning(this, tr("Save View As"),
                tr("Could not save '%1'.\n%2").arg(fileName, result.detail));
        }
        return;
    }
    const int rows = m_exportJob->rowCount();

    m_lastOpenDir = QFileInfo(fileName).absolutePath();
    m_statusLabel->setText(tr("Saved %1 lines to %2")
                               .arg(rows)
                               .arg(QFileInfo(fileName).fileName()));
}

void MainWindow::handleFileParsingStarted(const LogFilePtr &logFile)
{
    if (!logFile)
        return;
    m_statusLabel->setText(tr("Parsing: %1...").arg(logFile->shortName()));
    m_progressBar->setValue(0);
    m_progressBar->show();
}

void MainWindow::handleFileParsingProgress(const LogFilePtr &logFile, int progressPercentage)
{
    if (m_statusLabel->text().contains(logFile->shortName()))
    {
        m_progressBar->setValue(progressPercentage);
    }
}

void MainWindow::handleFileParsingFinished(const LogFilePtr &logFile, int totalEntries)
{
    if (!logFile)
        return;
    const QString finishedText = tr("Finished parsing: %1 (%2 entries)").arg(logFile->shortName()).arg(totalEntries);
    m_statusLabel->setText(finishedText);
    m_progressBar->hide();

    // Основная обработка файла закончена — пнуть сбор статистики. Страхует
    // редкий случай, когда слитый батч целиком скрыт активным фильтром и
    // модельные сигналы (rowsInserted/modelReset) не приходили.
    if (m_statsPanel)
        m_statsPanel->scheduleRefresh();
    if (m_patternsPanel)
        m_patternsPanel->scheduleRefresh();
    if (m_fieldValues)
        m_fieldValues->scheduleRefresh();

    // Update tab text to reflect the loaded file (updateTabLabel сам оставит
    // вкладке спула stdin её имя — файл там технический).
    for (int i = 0; i < ui->tabWidget->count(); ++i) {
        auto *view = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(i));
        if (view && view->loadedFiles().contains(logFile)) {
            updateTabLabel(view);
            // Поля фильтра по времени, которых пользователь не касался,
            // следуют за диапазоном только что прочитанного лога.
            if (view == m_activeLogView && !m_timeFilterEdited)
                seedTimeFilterEditors();
            break;
        }
    }

    // Через 3 с — убрать СВОЁ сообщение. Строку статуса за это время мог
    // занять кто-то другой (итог Save View As, сессии, перехода): его не трогать.
    QTimer::singleShot(3000, this, [this, finishedText]()
                       {
        if (m_progressBar->isHidden() && m_statusLabel->text() == finishedText) {
            updateStatusBarDefaultText();
        } });

    // Env-gated базлайн (DENDRO_BASELINE_DUMP, src/debughooks.h).
    DebugHooks::maybeStartBaselineDump(m_activeLogView ? m_activeLogView->model() : nullptr);
}

void MainWindow::handleFileParsingFailed(const LogFilePtr &logFile)
{
    if (!logFile)
        return;
    const auto* view = qobject_cast<LogViewWidget*>(sender()); // причина — у вкладки (UTF-16 и др.)
    const QString failedText = view ? view->loadFailureMessage(logFile)
                                    : tr("Failed to parse: %1").arg(logFile->shortName());
    m_statusLabel->setText(failedText);
    m_progressBar->hide();
    QTimer::singleShot(3000, this, [this, failedText]()
                       {
        if (m_progressBar->isHidden() && m_statusLabel->text() == failedText) {
            updateStatusBarDefaultText();
        } });
}

void MainWindow::handleTotalRowCountChanged(int totalRows)
{
    int currentRow = -1;
    if (m_activeLogView && m_activeLogView->view() && m_activeLogView->view()->selectionModel())
    {
        QModelIndex currentIndex = m_activeLogView->view()->currentIndex();
        if (currentIndex.isValid())
        {
            currentRow = currentIndex.row();
        }
    }
    updateLineInfoLabel(currentRow, totalRows);
}

void MainWindow::setFilterLogLvl(LogLevel level, bool add)
{
    auto view = qobject_cast<LogViewWidget*>(ui->tabWidget->currentWidget());
    if (view && view->model())
    {
        auto currentLogLvlFilter = view->model()->logLevelFilter();
        if (add)
        {
            currentLogLvlFilter.insert(level);
        }
        else
        {
            currentLogLvlFilter.remove(level);
        }
        view->model()->setLogLevelFilter(currentLogLvlFilter);
        updateLogLevelFilterButtons();
    }
}

void MainWindow::applyLevelGesture(LogLevel level, LevelButtons::Gesture gesture)
{
    LogModel* model = m_activeLogView ? m_activeLogView->model() : nullptr;
    if (!model)
        return;
    const QSet<LogLevel> levels = LevelButtons::applyGesture(model->logLevelFilter(), level, gesture);
    if (levels != model->logLevelFilter())
        model->setLogLevelFilter(levels);
    // Кнопки — по модели, без своих toggled (иначе перефильтровка на каждую).
    updateLogLevelFilterButtons();
}

void MainWindow::on_actionFatal_toggled(bool checked)
{
    setFilterLogLvl(LogLevel::Fatal, checked);
}

void MainWindow::on_actionError_toggled(bool checked)
{
    setFilterLogLvl(LogLevel::Error, checked);
}

void MainWindow::on_actionWarn_toggled(bool checked)
{
    setFilterLogLvl(LogLevel::Warn, checked);
}

void MainWindow::updateStatusBarDefaultText()
{
    m_statusLabel->setText(tr("Ready"));
    m_progressBar->hide();
}

void MainWindow::updateSelectionSummary()
{
    if (!m_selectionSummaryLabel)
        return;
    // Число строк — из диапазонов выделения, метки — от краёв (TimeDelta).
    TimeDelta::SelectionSummary summary;
    if (m_activeLogView && m_activeLogView->view() && m_activeLogView->model())
        summary = TimeDelta::summarizeSelection(*m_activeLogView->model(),
                                                m_activeLogView->view()->selectedRowRanges());
    if (!summary.shown()) {
        m_selectionSummaryLabel->hide();
        m_selectionSummaryLabel->clear();
        return;
    }
    m_selectionSummaryLabel->setText(TimeDelta::selectionText(summary));
    m_selectionSummaryLabel->setToolTip(TimeDelta::selectionToolTip(summary));
    m_selectionSummaryLabel->show();
}

void MainWindow::updateLineInfoLabel(int currentRow, int totalRows)
{
    // «Line 12 of 5 000 (filtered from 116 384)»: позиция, видимые строки и,
    // если фильтры что-то скрыли, сколько строк в документе всего.
    LogModel* model = m_activeLogView ? m_activeLogView->model() : nullptr;
    const QLocale locale;
    const qint64 allLines = model ? model->totalLineCount() : 0;
    QString text;
    if (totalRows > 0 && currentRow >= 0)
        text = tr("Line %1 of %2").arg(locale.toString(currentRow + 1), locale.toString(totalRows));
    else if (totalRows > 0)
        text = tr("%1 lines").arg(locale.toString(totalRows));
    else if (allLines > 0)
        text = tr("No lines match the filters");
    else
        text = QStringLiteral("—");
    if (allLines > totalRows)
        text += QLatin1Char(' ') + tr("(filtered from %1)").arg(locale.toString(allLines));
    m_lineInfoLabel->setText(text);

    // Текущая запись в отфильтрованном списке активной вкладки (если есть).
    std::shared_ptr<LogEntry> currentEntry;
    if (currentRow >= 0 && model)
        currentEntry = model->entryAt(currentRow);

    // Маркер позиции текущей строки на таймлайн-гистограмме.
    if (m_timelinePanel)
        m_timelinePanel->setCurrentTime(currentEntry ? currentEntry->timestamp()
                                                     : QDateTime());

    // Панель деталей следует за текущей строкой. Скармливаем запись всегда:
    // пока док скрыт, панель лишь запоминает её и строит HTML при показе.
    if (m_detailsPanel)
    {
        if (currentEntry) {
            const QVector<std::shared_ptr<LogEntry>> lines = model->logicalRecordLines(currentEntry);
            // Поля записи — первой её строки (F-17, шаги 3 и 6): панель берёт
            // их у модели сама и ждёт, если они считаются в фоне.
            m_detailsPanel->showEntry(currentEntry, lines, model->availableFields(),
                                      currentEntry->sourceFile()
                                          ? model->fileSchemaFor(currentEntry->sourceFile()->filePath)
                                          : FileSchemaPtr(),
                                      model);
        }
        else
            m_detailsPanel->clearEntry();
        if (currentEntry)
            updateEntryDetailsTimeDelta(/*force=*/false);
    }
    // Список полей дока Log Fields — значения выбранной строки.
    updateLogFieldValues();
}

void MainWindow::updateEntryDetailsTimeDelta(bool force)
{
    if (!m_detailsPanel || !m_activeLogView)
        return;
    LogModel& model = *m_activeLogView->model();
    const int row = m_activeLogView->view()->currentIndex().row();
    if (row < 0)
        return;
    // updateLineInfoLabel зовут и на каждую порцию дозаписи: полный проход
    // назад (до kMaxBackScan строк) — только для новой строки или по смене
    // «нулевой»; та же строка — короткий проход, а упёрся — дельта прежняя
    // (инвариант 3).
    const RecordKey key = model.keyAt(row);
    DetailsDeltaLine line;
    line.model = &model;
    line.file = key.file.get();
    line.line = key.line;
    line.timestampMs = key.timestampMs;
    line.entryId = key.logicalEntryId;
    const bool sameLine = !force && key.isValid() && line == m_detailsDeltaLine;
    int previous = -2;
    if (sameLine) {
        bool exhausted = false;
        previous = TimeDelta::previousTimedRow(model, row, 64, &exhausted);
        if (exhausted)
            return;
    }
    m_detailsDeltaLine = line;
    m_detailsPanel->setTimeDelta(TimeDelta::forRow(model, row, previous));
}

void MainWindow::on_actionInfo_toggled(bool checked)
{
    setFilterLogLvl(LogLevel::Info, checked);
}

void MainWindow::on_actionDebug_toggled(bool checked)
{
    setFilterLogLvl(LogLevel::Debug, checked);
}

void MainWindow::on_actionTrace_toggled(bool checked)
{
    setFilterLogLvl(LogLevel::Trace, checked);
}

void MainWindow::on_actionWordWrap_toggled(bool checked)
{
    for (LogViewWidget* v : logViews())
        v->view()->setWordWrap(checked);
}

void MainWindow::updateLogLevelFilterButtons()
{
    LogViewWidget *currentView = qobject_cast<LogViewWidget *>(ui->tabWidget->currentWidget());
    LogModel *model = currentView ? currentView->model() : nullptr;

    // Числа записей каждого уровня во всей вкладке (U-48) — до фильтров;
    // без вкладки — только имена.
    const LogLevelCounts counts = model ? model->levelCounts() : LogLevelCounts{};
    auto updateButtonState = [&](QAction *action, LogLevel level, const QString& name)
    {
        const bool active = model ? model->logLevelFilter().contains(level)
                                  : action->isChecked();
        // Синхронизация состояния, а не выбор пользователя: без сигналов, иначе
        // toggled снова дёрнул бы setLogLevelFilter и перефильтровал вкладку
        // (при смене вкладки — по разу на каждую включённую кнопку).
        {
            const QSignalBlocker blocker(action);
            action->setChecked(active);
        }
        const qint64 count = counts[int(level)];
        const QString note = model ? LevelButtons::toolTipNote(name, count) : QString();
        if (action->property(kToolTipNoteProperty).toString() != note) {
            action->setProperty(kToolTipNoteProperty, note);
            action->setToolTip(composedToolTip(action));
        }
        LevelButtons::dress(action,
                            qobject_cast<QToolButton*>(ui->levelToolBar->widgetForAction(action)),
                            level, name, active, model != nullptr, count, palette());
    };

    updateButtonState(ui->actionTrace, LogLevel::Trace, QStringLiteral("Trace"));
    updateButtonState(ui->actionDebug, LogLevel::Debug, QStringLiteral("Debug"));
    updateButtonState(ui->actionInfo, LogLevel::Info, QStringLiteral("Info"));
    updateButtonState(ui->actionWarn, LogLevel::Warn, QStringLiteral("Warn"));
    updateButtonState(ui->actionError, LogLevel::Error, QStringLiteral("Error"));
    updateButtonState(ui->actionFatal, LogLevel::Fatal, QStringLiteral("Fatal"));
}

void MainWindow::onApplyTimeFilterClicked()
{
    if (!m_activeLogView || !m_activeLogView->model())
        return;
    LogModel* model = m_activeLogView->model();

    QDateTime fromDateTime = m_timeFilterFrom->dateTime();
    QDateTime toDateTime = m_timeFilterTo->dateTime();
    if (!fromDateTime.isValid() || !toDateTime.isValid() || fromDateTime > toDateTime) {
        // Раньше неверный диапазон молча снимал фильтр — теперь объясняем,
        // а применённый фильтр вкладки не трогаем.
        m_timeFilterErrorLabel->setText(tr("“From” is later than “To” "
                                           "— nothing was applied."));
        m_timeFilterErrorLabel->show();
        return;
    }
    m_timeFilterErrorLabel->hide();

    // Граница на краю данных (или за ним) — не граница: такой край остаётся
    // открытым, и дописанные в растущий лог строки продолжают показываться.
    const auto fullRange = model->fullTimeRange();
    if (fullRange.first.isValid() && fromDateTime <= fullRange.first)
        fromDateTime = QDateTime();
    if (fullRange.second.isValid() && toDateTime >= fullRange.second)
        toDateTime = QDateTime();
    model->setTimeRangeFilter(fromDateTime, toDateTime);
    seedTimeFilterEditors();
}

void MainWindow::onResetTimeFilterClicked()
{
    if (m_activeLogView && m_activeLogView->model())
    {
        m_activeLogView->model()->setTimeRangeFilter(QDateTime(), QDateTime()); // Clear filter in model
    }
    // Поля возвращаются к диапазону лога — готовы к следующему Apply.
    seedTimeFilterEditors();
}

void MainWindow::seedTimeFilterEditors()
{
    if (!m_timeFilterFrom || !m_timeFilterTo)
        return;
    LogModel* model = m_activeLogView ? m_activeLogView->model() : nullptr;
    QDateTime from, to;
    if (model) {
        from = model->startTimeFilter();
        to = model->endTimeFilter();
        if (!from.isValid() || !to.isValid()) {
            const auto range = model->fullTimeRange();
            if (!from.isValid())
                from = range.first;
            if (!to.isValid())
                to = range.second;
        }
    }
    // Документа (или меток в нём) нет — прежний нейтральный диапазон.
    if (!from.isValid())
        from = QDateTime::currentDateTime().addDays(-1).date().startOfDay();
    if (!to.isValid())
        to = QDateTime::currentDateTime().date().endOfDay();

    m_seedingTimeFilter = true;
    m_timeFilterFrom->setDateTime(from);
    m_timeFilterTo->setDateTime(to);
    m_seedingTimeFilter = false;
    m_timeFilterEdited = false;
    if (m_timeFilterErrorLabel)
        m_timeFilterErrorLabel->hide();
    updateTimeFilterInfo();
}

void MainWindow::updateTimeFilterInfo()
{
    if (!m_timeFilterInfoLabel)
        return;
    LogModel* model = m_activeLogView ? m_activeLogView->model() : nullptr;
    const bool haveModel = model != nullptr;
    m_applyTimeFilterButton->setEnabled(haveModel);
    m_resetTimeFilterButton->setEnabled(haveModel);
    if (!haveModel) {
        for (QToolButton* b : std::as_const(m_timeQuickButtons))
            b->setEnabled(false);
        m_timeFilterInfoLabel->setText(QString());
        return;
    }

    const QString fmt = QStringLiteral("yyyy-MM-dd HH:mm:ss");
    const QString muted = CardFrame::mutedTextColor(palette()).name();
    const auto range = model->fullTimeRange();
    const bool haveRange = range.first.isValid() && range.second.isValid() && range.first <= range.second;
    for (QToolButton* b : std::as_const(m_timeQuickButtons))
        b->setEnabled(haveRange);
    const QString span = range.first.isValid()
        ? tr("The log spans %1 – %2.").arg(range.first.toString(fmt), range.second.toString(fmt))
        : tr("The log has no timestamps yet.");
    const QDateTime from = model->startTimeFilter();
    const QDateTime to = model->endTimeFilter();
    QString state;
    if (from.isValid() && to.isValid())
        state = tr("Filter on: %1 – %2.").arg(from.toString(fmt), to.toString(fmt));
    else if (from.isValid())
        state = tr("Filter on: from %1.").arg(from.toString(fmt));
    else if (to.isValid())
        state = tr("Filter on: until %1.").arg(to.toString(fmt));
    else
        state = tr("Filter off.");
    m_timeFilterInfoLabel->setText(QStringLiteral("<span style=\"color:%1;\">%2</span><br><b>%3</b>")
        .arg(muted, span.toHtmlEscaped(), state.toHtmlEscaped()));
}

void MainWindow::onTimeFilterBoundRequested(const QDateTime& dt, bool isStart)
{
    if (!dt.isValid())
        return;

    // Подставляем выбранный таймстамп в нужное поле и показываем панель фильтра
    // по времени, но НЕ применяем фильтр автоматически — пользователь сам решает,
    // когда нажать Apply (вторая граница по умолчанию — край лога, т.е. открыта).
    if (isStart)
        m_timeFilterFrom->setDateTime(dt);
    else
        m_timeFilterTo->setDateTime(dt);
    m_timeFilterEdited = true;

    if (ui->timeFilterDockWidget) {
        ui->timeFilterDockWidget->setVisible(true);
        ui->timeFilterDockWidget->raise();
    }
}

void MainWindow::onTimelineTimeClicked(const QDateTime& time, bool preferErrors)
{
    if (!time.isValid() || !m_activeLogView || !m_activeLogView->model()
        || !m_activeLogView->view())
        return;

    LogModel* model = m_activeLogView->model();
    const int visibleRows = model->rowCount();
    if (visibleRows == 0)
        return;

    // Первая строка с timestamp >= time. Список отсортирован по времени,
    // строки без валидной метки — в конце и считаются «больше» любого времени.
    int row = qMin(model->firstVisibleRowAtOrAfter(time), visibleRows - 1);

    if (preferErrors) {
        // Клик в дорожке ошибок — ближайшая по времени строка Warn/Error/Fatal.
        const auto isError = [model](int i) {
            const LogLevel lvl = model->visibleLevelAt(i);
            return lvl == LogLevel::Warn || lvl == LogLevel::Error
                || lvl == LogLevel::Fatal;
        };
        int before = -1, after = -1;
        for (int i = row; i >= 0; --i)
            if (isError(i)) { before = i; break; }
        for (int i = row + 1; i < visibleRows; ++i)
            if (isError(i)) { after = i; break; }

        const auto distanceMs = [model, &time](int i) {
            const QDateTime ts = model->visibleTimestampAt(i);
            return ts.isValid() ? qAbs(ts.msecsTo(time))
                                : std::numeric_limits<qint64>::max();
        };
        if (before >= 0 && after >= 0)
            row = distanceMs(before) <= distanceMs(after) ? before : after;
        else if (before >= 0)
            row = before;
        else if (after >= 0)
            row = after;
        // ни одной ошибки в видимом списке — остаёмся на строке по времени
    }

    // Общий путь переходов: строка — выбор пользователя, follow-tail снимается.
    m_activeLogView->view()->goToRow(row, NavKind::Timeline);
}

void MainWindow::onTimelineRangeSelected(const QDateTime& from, const QDateTime& to)
{
    // from == to — корзина в 1 мс (U-53): фильтр включает обе границы.
    if (!from.isValid() || !to.isValid() || from > to
        || !m_activeLogView || !m_activeLogView->model())
        return;

    // Интервал покрывает весь файл (zoom-out «до упора») — честнее снять
    // фильтр по времени совсем, чем держать фильтр шире данных.
    const auto fullRange = m_activeLogView->model()->fullTimeRange();
    if (fullRange.first.isValid()
        && from <= fullRange.first && to >= fullRange.second)
    {
        m_activeLogView->model()->setTimeRangeFilter(QDateTime(), QDateTime());
    } else {
        // Фильтр применяется исходными границами, не значениями QDateTimeEdit:
        // редактор обрезает время до отображаемых секций, и записи на краях
        // интервала выпадали бы из выборки.
        m_activeLogView->model()->setTimeRangeFilter(from, to);
    }
    // Поля дока Time Filter показывают применённый интервал (сам док не
    // показываем и не поднимаем).
    seedTimeFilterEditors();
}

void MainWindow::applyQuickTimeFilter(const QDateTime& from, const QDateTime& to)
{
    if (!from.isValid() || !to.isValid() || from > to
        || !m_activeLogView || !m_activeLogView->model())
        return;
    m_activeLogView->model()->setTimeRangeFilter(from, to);
    seedTimeFilterEditors();
    updateFilterStatusButtons();
}

void MainWindow::syncPanelAppliedState()
{
    LogModel* model = m_activeLogView ? m_activeLogView->model() : nullptr;
    const bool hasTab = (model != nullptr);
    if (m_filterPanel)
        m_filterPanel->setAppliedRuleSet(hasTab ? model->filterRules() : FilterRuleSet{}, hasTab);
    if (m_markerPanel)
        m_markerPanel->setAppliedMarkers(hasTab ? model->rowMarkers() : QVector<HighlightPattern>{}, hasTab);
}

void MainWindow::onApplyAllTextFiltersClicked()
{
    applyTextFiltersToActiveView();
}

void MainWindow::onResetTextFiltersClicked()
{
    if (!m_activeLogView)
        return;

    // Снять фильтр (и его подсветку) с активного документа; правила в панели
    // остаются и могут быть применены заново. Поиск не трогаем — у него своя
    // панель и своя кнопка Clear.
    if (m_activeLogView->model())
        m_activeLogView->model()->setFilterRules(FilterRuleSet{});
    refreshMainViewHighlights(m_activeLogView);
    syncPanelAppliedState();
}

void MainWindow::onApplyRowMarkersClicked()
{
    applyRowMarkersToActiveView();
    // Маркеры не перефильтровывают модель (modelFiltered не придёт) —
    // кнопку-индикатор обновляем явно.
    updateFilterStatusButtons();
    syncPanelAppliedState();
}

void MainWindow::onResetRowMarkersClicked()
{
    // Снять окраску маркеров с активного документа; маркеры в панели
    // остаются и могут быть применены заново.
    if (m_activeLogView && m_activeLogView->model())
        m_activeLogView->model()->setRowMarkers({});
    updateFilterStatusButtons();
    syncPanelAppliedState();
}

void MainWindow::applyTextFiltersToActiveView()
{
    if (!m_filterPanel || !m_activeLogView)
        return;

    // Фильтрация пер-вкладочная: Apply действует только на текущий документ.
    // Остальные документы сохраняют свои (или никакие) фильтры.
    FilterRuleSet rules = m_filterPanel->ruleSet();
    FieldSchemaController::bindRules(m_activeLogView, rules); // к схеме этой вкладки (F-5)

    if (m_activeLogView->model())
        m_activeLogView->model()->setFilterRules(rules);
    // Подсветка совпадений в основном view — по галочке Highlight.
    refreshMainViewHighlights(m_activeLogView);
    syncPanelAppliedState();
}

void MainWindow::onSearchRequested()
{
    m_searchRequested = true;
    // Явный запуск поиска показывает панель, если её скрыли. Появление
    // панели само запустило бы поиск — здесь он идёт один раз, ниже.
    if (m_searchDockWidget && !m_searchDockWidget->isVisible()) {
        m_showingSearchDock = true;
        m_searchDockWidget->show();
        m_searchDockWidget->raise();
        m_showingSearchDock = false;
    }
    runSearchIntoResults();
}

void MainWindow::onSearchCleared()
{
    m_searchRequested = false;
    clearSearchResults();
}

void MainWindow::showGoToDialog()
{
    LogViewWidget* tab = m_activeLogView;
    if (!tab || !tab->model() || !tab->view())
        return;

    // Опорная строка — выбранная пользователем: текущую без выделения мог
    // назначить Qt при возврате фокуса (инвариант 10).
    const QModelIndex current = tab->view()->currentIndex();
    const int currentRow = tab->view()->userSelectedRow();

    GoToDialog dialog(tab->model(), tab->loadedFiles(), currentRow, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    // Вкладку могли закрыть, пока диалог был открыт (второй экземпляр, таймер).
    if (tab != m_activeLogView || dialog.target().row < 0)
        return;
    tab->view()->goToRow(dialog.target().row, NavKind::GoTo);
    tab->view()->setFocus(Qt::OtherFocusReason);
    // Точное попадание пояснений не требует, но прошлое пояснение убираем.
    m_statusLabel->setText(dialog.targetNote().isEmpty() ? tr("Ready") : dialog.targetNote());
}

QVector<LogListView::SameTimeTabTarget> MainWindow::sameTimeTargetsFor(LogViewWidget* exclude) const
{
    QVector<LogListView::SameTimeTabTarget> targets;
    if (!ui->tabWidget)
        return targets;
    for (int i = 0; i < ui->tabWidget->count(); ++i) {
        QWidget* w = ui->tabWidget->widget(i);
        if (!w || w == exclude)
            continue;
        targets.append({ w, ui->tabWidget->tabText(i) });
    }
    return targets;
}

void MainWindow::showSameTimeInTabDialog()
{
    LogViewWidget* tab = m_activeLogView;
    if (!tab || !tab->model() || !tab->view())
        return;

    const QVector<LogListView::SameTimeTabTarget> targets = sameTimeTargetsFor(tab);
    if (targets.isEmpty()) {
        m_statusLabel->setText(tr("Open another tab to jump to the same time"));
        return;
    }

    const int sourceRow = tab->view()->userSelectedRow();
    if (sourceRow < 0) {
        m_statusLabel->setText(tr("Select a line with a timestamp first"));
        return;
    }
    const QDateTime ts = tab->view()->recordTimestampAt(sourceRow);
    if (!ts.isValid()) {
        m_statusLabel->setText(tr("The selected line has no timestamp"));
        return;
    }

    if (targets.size() == 1) {
        jumpToSameTimeInTab(tab, qobject_cast<LogViewWidget*>(targets.first().tab), ts, sourceRow);
        return;
    }

    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("sameTimeTabDialog"));
    dialog.setWindowTitle(tr("Same Time in Another Tab"));
    dialog.setModal(true);
    dialog.setMinimumWidth(340);

    auto* layout = new QVBoxLayout(&dialog);
    auto* prompt = new QLabel(
        tr("Jump to %1 in tab:")
            .arg(ts.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"))),
        &dialog);
    layout->addWidget(prompt);

    auto* list = new QListWidget(&dialog);
    list->setObjectName(QStringLiteral("sameTimeTabList"));
    QVector<QPointer<LogViewWidget>> targetGuards;
    targetGuards.reserve(targets.size());
    for (const LogListView::SameTimeTabTarget& target : targets) {
        auto* targetView = qobject_cast<LogViewWidget*>(target.tab);
        targetGuards.append(targetView);
        auto* item = new QListWidgetItem(target.title, list);
        if (targetView) {
            const int idx = ui->tabWidget->indexOf(targetView);
            if (idx >= 0)
                item->setToolTip(ui->tabWidget->tabToolTip(idx));
        }
    }
    if (list->count() > 0)
        list->setCurrentRow(0);
    layout->addWidget(list);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    if (QPushButton* ok = buttons->button(QDialogButtonBox::Ok))
        ok->setText(tr("Go"));
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(list, &QListWidget::itemActivated, &dialog, &QDialog::accept);
    layout->addWidget(buttons);

    QPointer<LogViewWidget> sourceGuard(tab);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const int chosen = list->currentRow();
    if (chosen < 0 || chosen >= targetGuards.size())
        return;
    LogViewWidget* targetView = targetGuards[chosen].data();
    if (!sourceGuard || !targetView)
        return;
    jumpToSameTimeInTab(sourceGuard.data(), targetView, ts, sourceRow);
}

void MainWindow::jumpToSameTimeInTab(LogViewWidget* sourceView, LogViewWidget* targetView,
                                     const QDateTime& time, int sourceRow)
{
    if (!ui->tabWidget || !targetView || !targetView->model() || !targetView->view() || !time.isValid())
        return;
    const int targetIdx = ui->tabWidget->indexOf(targetView);
    if (targetIdx < 0)
        return;

    const QString tabTitle = ui->tabWidget->tabText(targetIdx);
    const GoToResult found =
        GoToLocation::resolve(*targetView->model(), GoToTarget{ GoToTarget::Kind::Time, 0, time }, nullptr);
    if (found.row < 0) {
        m_statusLabel->setText(targetView->model()->rowCount() == 0
            ? tr("“%1” has no shown lines").arg(tabTitle)
            : tr("“%1” has no shown lines with timestamps").arg(tabTitle));
        return;
    }

    if (sourceView && sourceView != targetView && sourceView->view() && sourceView->model()
        && sourceRow >= 0 && sourceRow < sourceView->model()->rowCount()
        && sourceRow != sourceView->view()->userSelectedRow()) {
        const QRect rect = sourceView->view()->visualRect(sourceView->model()->index(sourceRow, 0));
        if (rect.isValid())
            sourceView->view()->goToRowAt(sourceRow, rect.top(), NavKind::GoTo);
        else
            sourceView->view()->goToRow(sourceRow, NavKind::GoTo);
    }

    ui->tabWidget->setCurrentIndex(targetIdx);
    targetView->view()->goToRow(found.row, NavKind::GoTo);
    targetView->view()->setFocus(Qt::OtherFocusReason);

    const QDateTime reqLocal = time.toLocalTime();
    const QDateTime foundLocal = found.time.toLocalTime();
    const bool sameDate = foundLocal.isValid() && reqLocal.date() == foundLocal.date();
    const QString fmt = sameDate ? QStringLiteral("HH:mm:ss.zzz")
                                 : QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz");
    const QString reqText = reqLocal.toString(fmt);
    const QString foundText = foundLocal.isValid() ? foundLocal.toString(fmt) : QString();

    if (found.exact) {
        m_statusLabel->setText(tr("Jumped to %1 in “%2”").arg(foundText, tabTitle));
    } else if (found.time.isValid() && found.time < time) {
        m_statusLabel->setText(
            tr("Later than the last shown timestamp in “%1” — jumped to %2")
                .arg(tabTitle, foundText));
    } else {
        m_statusLabel->setText(
            tr("No shown line at %1 in “%2” — jumped to %3")
                .arg(reqText, tabTitle, foundText));
    }
}

void MainWindow::findAllInSearchPanel(const TextQuery& query)
{
    if (!m_searchQuery || !m_searchDockWidget)
        return;
    if (query.isEmpty()) {
        m_searchDockWidget->show();
        m_searchDockWidget->raise();
        m_searchQuery->focusFirstRule();
        return;
    }
    // Сначала новый запрос, потом показ панели и поиск — иначе появление
    // панели успело бы запустить прежний запрос.
    m_searchQuery->setSingleRule(query);
    onSearchRequested();
    m_searchDockWidget->raise();
}

void MainWindow::refreshMainViewHighlights(LogViewWidget* view)
{
    if (!view || !view->view())
        return;
    QVector<HighlightPattern> patterns;
    // Фильтр вкладки — по правилам, реально применённым к ней.
    if (m_filterPanel && m_filterPanel->highlightInMainView() && view->model())
        patterns += view->model()->filterRules().highlightPatterns();
    // Поиск идёт только по активной вкладке.
    if (view == m_activeLogView && m_searchQuery && m_searchQuery->highlightInMainView()
        && m_searchController && m_searchController->isActive())
        patterns += m_searchRules.highlightPatterns();
    view->view()->setTextHighlightPatterns(patterns);
}

void MainWindow::runSearchIntoResults()
{
    if (!m_searchRequested || !m_searchQuery || !m_searchController || !m_activeLogView
        || !m_activeLogView->model())
        return;

    // Поиск ведём над текущим ВИДИМЫМ набором активной вкладки (после Time/Level/
    // Fields-фильтров) — тогда любой результат гарантированно виден в main и клик
    // всегда попадает точно на строку. Пустой или испорченный запрос контроллер
    // превращает в пустую выдачу с объясняющей подписью.
    FilterRuleSet rules = m_searchQuery->ruleSet();
    FieldSchemaController::bindRules(m_activeLogView, rules);
    m_searchRules = rules;

    // Подавляем авто-навигацию: reset модели результатов дёрнет currentRowChanged.
    {
        SearchResultsNavigator::Suppress quiet(*m_searchNavigator);
        m_searchController->setSource(m_activeLogView->model());
        m_searchController->search(rules);
    }

    // Подсветка совпадений: всегда в списке результатов; в основном view — по
    // галочке Highlight панели Search (вместе с подсветкой фильтра вкладки).
    m_searchResultsView->setTextHighlightPatterns(m_searchController->isActive()
        ? rules.highlightPatterns() : QVector<HighlightPattern>{});
    refreshMainViewHighlights(m_activeLogView);
}

void MainWindow::clearSearchResults()
{
    if (!m_searchController)
        return;
    // Reset модели дёрнет currentRowChanged — не даём ему прыгнуть в main.
    {
        SearchResultsNavigator::Suppress quiet(*m_searchNavigator);
        m_searchController->clear();
    }
    if (m_searchResultsView)
        m_searchResultsView->setTextHighlightPatterns({});
    refreshMainViewHighlights(m_activeLogView);
}

bool MainWindow::searchResultsLive() const
{
    return m_searchDockWidget && m_searchDockWidget->isVisible();
}

void MainWindow::applyRowMarkersToActiveView()
{
    if (!m_markerPanel || !m_activeLogView || !m_activeLogView->model())
        return;
    m_activeLogView->model()->setRowMarkers(m_markerPanel->markers());
}

void MainWindow::updateFilterPanelFieldNames()
{
    // Правило по полю ищет в поле при любом показе полей (F-17, шаг 3):
    // список колонок карточки доступен всегда.
    const QStringList fieldNames = m_schemas->fieldNames();
    if (m_filterPanel)
        m_filterPanel->setFieldNames(fieldNames);
    if (m_searchQuery)
        m_searchQuery->setFieldNames(fieldNames);
}

void MainWindow::updateFilterInputsFromModel()
{
    // Текстовые фильтры и маркеры пер-вкладочные и применяются явно
    // (Apply / автоприменение маркеров), поэтому при смене вкладки
    // синхронизируется только фильтр по времени: поля показывают применённый
    // интервал вкладки, а без него — весь диапазон её лога.
    seedTimeFilterEditors();
}

void MainWindow::handleModelFiltered()
{
    if (m_activeLogView && m_activeLogView->model())
    {
        int totalRows = m_activeLogView->model()->rowCount();
        handleTotalRowCountChanged(totalRows);
    }
    // Любая перефильтрация (Apply/Reset из панелей, зум таймлайна, уровни)
    // могла изменить состояние фильтров — обновить кнопки-индикаторы.
    updateFilterStatusButtons();
    syncPanelAppliedState();
    // Панель результатов за видимым набором следит сама (контроллер поиска
    // слушает модель вкладки): здесь её не трогаем — modelFiltered приходит и
    // после каждой дописанной порции, и полный поиск заново на него свёл бы
    // на нет инкрементальное обновление.
}

void MainWindow::onScanDirectoryClicked()
{
    QString dirPath = QFileDialog::getExistingDirectory(this, tr("Select Directory to Scan"),
        m_lastScanDir.isEmpty() ? QDir::homePath() : m_lastScanDir,
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (!dirPath.isEmpty())
        scanDirectory(dirPath);
}

void MainWindow::scanDirectory(const QString& dirPath)
{
    m_lastScanDir = dirPath;
    m_dirScanner->setFileExtensions(AppSettings::instance().scanExtensions());
    m_dirScannerPanel->scanDirectory(dirPath);
    // Скан из меню, со стартового экрана или брошенной папки — результат
    // должен быть виден.
    ui->directoryScannerDockWidget->show();
    ui->directoryScannerDockWidget->raise();
}

bool MainWindow::isScannerArchive(const QString& path)
{
    return OpenRouting::isArchiveName(path) || ArchiveFormats::isMultiFileArchive(path);
}

void MainWindow::takeArchivesToScanner(QStringList& files)
{
    // У сканера один корень — первый архив; остальные названы пропущенными.
    const auto firstArchive = std::find_if(files.cbegin(), files.cend(), &MainWindow::isScannerArchive);
    if (firstArchive == files.cend())
        return;
    const QString archive = *firstArchive;
    const qsizetype archives = files.removeIf(&MainWindow::isScannerArchive);
    addToRecentFiles(archive);
    scanArchive(archive);
    if (archives > 1) {
        m_statusLabel->setText(
            tr("Scanning %1. The Directory Scanner shows one folder or archive at a time: %2 skipped.")
                .arg(QDir::toNativeSeparators(archive),
                     ShortCount::plural(archives - 1, u"other", u"others", true)));
    }
}

void MainWindow::scanArchive(const QString& archivePath)
{
    m_dirScanner->setFileExtensions(AppSettings::instance().scanExtensions());
    m_dirScannerPanel->openArchive(archivePath);
    ui->directoryScannerDockWidget->show();
    ui->directoryScannerDockWidget->raise();
}

void MainWindow::onOpenSelectedDirectoryFiles(const QStringList &filePaths)
{
    if (filePaths.isEmpty())
        return;

    // Архив, выбранный в дереве (расширения сканера его пропустили), — в
    // сканер, как из Open; вкладка — только если есть что открыть.
    QStringList files = filePaths;
    takeArchivesToScanner(files);
    if (files.isEmpty())
        return;

    LogViewWidget* view = tabForOpening();
    for (const QString &fPath : files)
    {
        view->addLogFile(fPath);
        // Как у Open: открытое из сканера — в Recent Files (раньше не
        // попадало); файл, пропавший после скана, — нет.
        if (QFileInfo::exists(fPath))
            addToRecentFiles(fPath);
    }

    updateTabLabel(view);
}

void MainWindow::onConfigureScanExtensionsClicked()
{
    // Delegate to the full Settings dialog — opens on the General tab
    // where the user can add/remove file extensions properly.
    SettingsDialog dlg(this);
    dlg.setFileMemory(m_fileMemory.get());
    dlg.exec();
    // If the user applied changes, AppSettings::settingsChanged() was already
    // emitted and the scanner will use the new extensions on the next scan.
}

void MainWindow::onSettingsTriggered()
{
    openSettings(false);
}

void MainWindow::openSettings(bool aiPage)
{
    SettingsDialog dlg(this);
    dlg.setFileMemory(m_fileMemory.get());
    if (aiPage)
        dlg.showAiPage();
    dlg.exec();
}

void MainWindow::openSchemaCandidates()
{
    // Одно окно на окно программы: повторный вызов — для активной вкладки.
    if (!m_schemaCandidates) {
        m_schemaCandidates = new SchemaCandidatesWindow(m_schemas, this);
        m_schemaCandidates->setAttribute(Qt::WA_DeleteOnClose);
        connect(m_schemaCandidates, &SchemaCandidatesWindow::settingsRequested, this,
                [this]() { openSettings(/*aiPage=*/true); });
        connect(m_schemaCandidates, &SchemaCandidatesWindow::schemaSaved, this, [this](const QString& name) {
            m_schemas->reloadCatalogue();
            statusBar()->showMessage(tr("Schema \"%1\" saved to your schemas").arg(name), 10000);
        });
        connect(m_schemaCandidates, &SchemaCandidatesWindow::schemaUsed, this, [this](LogViewWidget*) {
            updateFilterStatusButtons();
        });
    }
    m_schemaCandidates->setView(qobject_cast<LogViewWidget*>(ui->tabWidget->currentWidget()));
    m_schemaCandidates->show();
    m_schemaCandidates->raise();
    m_schemaCandidates->activateWindow();
}

void MainWindow::toggleTextFilterDock()
{
    if (ui->textFilterDockWidget)
    {
        ui->textFilterDockWidget->setVisible(!ui->textFilterDockWidget->isVisible());
    }
}

void MainWindow::toggleDirectoryScannerDock()
{
    if (ui->directoryScannerDockWidget)
    {
        ui->directoryScannerDockWidget->setVisible(!ui->directoryScannerDockWidget->isVisible());
    }
}

void MainWindow::toggleTimeFilterDock()
{
    if (ui->timeFilterDockWidget)
    {
        ui->timeFilterDockWidget->setVisible(!ui->timeFilterDockWidget->isVisible());
    }
}

void MainWindow::addToRecentFiles(const QString& filePath)
{
    // Спул stdin в недавние не попадает (RecentFiles::accepts): после выхода
    // временного файла нет, запись была бы мёртвой. Файл извлечённого архива
    // (F-2, шаг 4) — тоже временный: вместо него — сам архив.
    if (const auto member = ArchiveRegistry::instance().locate(filePath)) {
        if (m_recentFiles.add(member->archivePath))
            updateRecentFilesMenu();
        return;
    }
    if (m_recentFiles.add(filePath))
        updateRecentFilesMenu();
}

void MainWindow::updateRecentFilesMenu()
{
    const QStringList recent = m_recentFiles.paths();
    if (m_welcome)
        m_welcome->setRecentFiles(recent);
    ui->menuRecentFiles->clear();
    if (recent.isEmpty()) {
        QAction* empty = ui->menuRecentFiles->addAction(tr("(No recent files)"));
        empty->setEnabled(false);
        return;
    }
    for (int i = 0; i < recent.size(); ++i) {
        const QString filePath = recent.at(i);
        // Мнемоники 1…9 и 0 для десятого пункта.
        const QString number = i < 9 ? QStringLiteral("&%1").arg(i + 1)
                                     : QStringLiteral("1&0");
        QString label = QStringLiteral("%1  %2").arg(number, QFileInfo(filePath).fileName());
        QAction* a = ui->menuRecentFiles->addAction(label);
        a->setToolTip(QDir::toNativeSeparators(filePath));
        connect(a, &QAction::triggered, this, [this, filePath]() {
            openRecentFile(filePath);
        });
    }
    ui->menuRecentFiles->addSeparator();
    ui->menuRecentFiles->addAction(tr("Clear Recent Files"), this, &MainWindow::clearRecentFiles);
}

void MainWindow::clearRecentFiles()
{
    m_recentFiles.clear();
    updateRecentFilesMenu();
}

void MainWindow::openCommandLine(const OpenRouting::CommandLine& commandLine)
{
    const FileEncoding initial = OpenRouting::initialEncoding(commandLine);
    openFilesFromCommandLine(commandLine.paths, initial);
    if (commandLine.readStdin)
        openStdinStream(initial);
    if (!commandLine.error.isEmpty()) // неизвестная кодировка: файлы открыты с автоопределением
        QMessageBox::warning(this, tr("Command line"), commandLine.error);
}

void MainWindow::openFilesFromCommandLine(const QStringList& paths, const FileEncoding& initial)
{
    // Что куда идёт, решает OpenRouting::plan: файлы — вкладками, как раньше;
    // папка — в Directory Scanner (из нескольких — первая).
    // Архив под чужим именем (по содержимому) делит с папками и архивами по
    // имени один корень сканера — первый по порядку передачи, остальные
    // названы пропущенными (иначе его извлечение молча отменял бы следующий
    // скан).
    const OpenRouting::Plan plan = OpenRouting::plan(paths, &ArchiveFormats::isMultiFileArchive);
    for (const QString& session : plan.sessions)
        openSessionFile(session);
    for (const QString& file : plan.files)
        openRecentFile(file, initial);
    const QString scanned = plan.scanArchive.isEmpty() ? plan.scanDirectory : plan.scanArchive;
    if (scanned.isEmpty())
        return;
    if (plan.scanArchive.isEmpty()) {
        scanDirectory(plan.scanDirectory);
    } else {
        addToRecentFiles(plan.scanArchive);
        scanArchive(plan.scanArchive);
    }
    if (!plan.skippedDirectories.isEmpty()) {
        m_statusLabel->setText(
            tr("Scanning %1. The Directory Scanner shows one folder or archive at a time: %2 skipped.")
                .arg(QDir::toNativeSeparators(scanned),
                     ShortCount::plural(plan.skippedDirectories.size(), u"other", u"others", true)));
    }
}

void MainWindow::startUp(const OpenRouting::CommandLine& commandLine, bool primary)
{
    // Последняя сессия (R-5) — только у первичного окна; включена настройка —
    // вкладки прошлого сеанса, затем файлы командной строки; выключена —
    // ссылка на стартовом экране.
    m_sessionController->setLastSessionFile(AppSettings::lastSessionFile(), primary);
    QString error;
    m_sessionController->startUp(AppSettings::instance().restoreSessionOnStartup(),
        [this](const SessionState& session, const QString& path) {
            openSession(session, path, SessionController::Origin::LastSession);
        },
        [this, &commandLine]() { openCommandLine(commandLine); }, &error);
    if (!error.isEmpty())
        statusBar()->showMessage(tr("Could not restore the previous session: %1").arg(error), 10000);
}

void MainWindow::attachSingleInstance(SingleInstance* guard)
{
    connect(guard, &SingleInstance::filesReceived, this, [this](const QStringList& arguments) {
        openCommandLine(OpenRouting::parseCommandLine(arguments));
        setWindowState((windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
        raise();
        activateWindow();
    });
}

void MainWindow::openSessionFile(const QString& path)
{
    const SessionFile::LoadResult loaded = SessionFile::load(path);
    const QString name = QDir::toNativeSeparators(path);
    if (!loaded.state) {
        QMessageBox::warning(this, tr("Open Session"), loaded.newerVersion
            ? tr("%1 was saved by a newer version of DendroLog and cannot be opened here. "
                 "The file was not changed.").arg(name)
            : tr("%1 is not a DendroLog session or is damaged:\n%2").arg(name, loaded.error));
        return;
    }
    m_lastOpenDir = QFileInfo(path).absolutePath();
    openSession(*loaded.state, path, SessionController::Origin::SessionFile);
}

void MainWindow::openSession(const SessionState& session, const QString& path, SessionController::Origin origin)
{
    // Схема — у каждой вкладки своя (F-5): её ставит applyState вкладки до
    // фильтров (FieldSchemaController по savedFieldSettingsFound).
    const SessionController::OpenResult result =
        m_sessionController->open(session, path, [this]() {
            LogViewWidget* view = createLogViewWidget();
            ui->tabWidget->addTab(view, tr("Logs"));
            return view;
        });
    showSessionResult(result, origin);
}

void MainWindow::reopenClosedTab()
{
    const SessionController::OpenResult result =
        m_sessionController->reopenClosedTab([this](int position) {
            LogViewWidget* view = createLogViewWidget();
            ui->tabWidget->insertTab(qMin(position, ui->tabWidget->count()), view, tr("Logs"));
            return view;
        });
    showSessionResult(result, SessionController::Origin::ClosedTab);
}

void MainWindow::showSessionResult(const SessionController::OpenResult& result, SessionController::Origin origin)
{
    if (result.tabs.isEmpty() && origin == SessionController::Origin::ClosedTab)
        return;
    for (LogViewWidget* view : result.tabs)
        updateTabLabel(view);
    if (result.active)
        ui->tabWidget->setCurrentWidget(result.active);
    syncPanelAppliedState();
    // Модальных окон нет: проблемы — ссылкой на отчёт в строке состояния.
    const QString summary = SessionController::summary(result, origin);
    if (result.hasProblems() || result.relocated) {
        m_sessionReportLink->setText(QStringLiteral("<a href=\"report\">%1</a>")
            .arg((summary + QLatin1Char(' ') + tr("Details…")).toHtmlEscaped()));
        m_sessionReportLink->show();
    } else {
        statusBar()->showMessage(summary, 10000);
    }
}

void MainWindow::saveSessionAs()
{
    const SessionState session = m_sessionController->captureWindow();
    if (session.tabs.isEmpty()) {
        QMessageBox::information(this, tr("Save Session As"),
            tr("There is nothing to save: no tab has files (standard input is not saved)."));
        return;
    }

    // defaultSuffix — до проверки «файл уже есть, заменить?» внутри диалога.
    QFileDialog dialog(this, tr("Save Session As"), m_lastOpenDir,
                       tr("DendroLog sessions (*.dlsession)"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(QLatin1String(SessionState::kFileSuffix));
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
        return;
    const QString path = SessionFile::withSuffix(dialog.selectedFiles().first());
    QString error;
    if (!SessionFile::save(path, session, &error)) {
        QMessageBox::warning(this, tr("Save Session As"),
            tr("Could not save %1:\n%2").arg(QDir::toNativeSeparators(path), error));
        return;
    }
    statusBar()->showMessage(tr("Session saved to %1: %2.")
                                 .arg(QDir::toNativeSeparators(path),
                                      ShortCount::plural(session.tabs.size(), u"tab", u"tabs", true)),
                             10000);
}

void MainWindow::openStdinStream(const FileEncoding& initial)
{
    if (m_stdinSpooler)
        return;
    m_stdinSpooler = new StdinSpooler(this);
    QString error;
    if (!m_stdinSpooler->startSpooling(AppSettings::spoolRoot(), &error)) {
        QMessageBox::warning(this, tr("stdin"),
            tr("Could not create a spool file for standard input: %1").arg(error));
        m_stdinSpooler->deleteLater();
        m_stdinSpooler = nullptr;
        return;
    }

    // Спул — в общем каталоге временных файлов (F-7): поток, а не файл —
    // ни недавних, ни памяти файла, ни сессий.
    LogViewWidget* lv = tabForOpening();
    lv->addStream(m_stdinSpooler->spool(), tr("stdin"), QStringLiteral("stdin"), initial);
    updateTabLabel(lv);

    // Живой поток: авто-догрузка + автопрокрутка к новым строкам.
    setTabAutoReload(lv, true);
    if (lv->view())
        lv->view()->setFollowTail(true);

    // Пинки от спулера — сверх обычного поллинга, чтобы хвост подтягивался
    // живо (спулер сигналит не чаще ~3 раз в секунду). Вкладку ищем по
    // файлу: после объединения вкладок спул живёт в другой.
    const QString spoolPath = LogViewWidget::normalizedPath(m_stdinSpooler->spoolFilePath());
    connect(m_stdinSpooler, &StdinSpooler::bytesAppended, this, [this, spoolPath](qint64) {
        for (LogViewWidget* view : logViews()) {
            const auto files = view->loadedFiles();
            if (std::any_of(files.cbegin(), files.cend(), [&spoolPath](const LogFilePtr& f) {
                    return f && LogViewWidget::samePath(f->filePath, spoolPath);
                }))
                view->onStreamGrew();
        }
    });
}

void MainWindow::openCommandOutputDialog()
{
    const QList<CommandSpec> recent = CommandHistory::fromStrings(AppSettings::instance().recentCommands());
    const QString dir = !recent.isEmpty() && !recent.first().workingDirectory.isEmpty()
        ? recent.first().workingDirectory
        : (m_lastOpenDir.isEmpty() ? QDir::homePath() : m_lastOpenDir);
    CommandOutputDialog dialog(recent, dir, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const CommandSpec spec = dialog.spec();
    AppSettings::instance().setRecentCommands(
        CommandHistory::toStrings(CommandHistory::pushed(recent, spec)));
    AppSettings::instance().saveRecentCommands();
    openCommand(spec);
}

LogViewWidget* MainWindow::openCommand(const CommandSpec& spec)
{
    QString error;
    const std::shared_ptr<SpoolDir> dir = SpoolDir::shared(AppSettings::spoolRoot(), &error);
    if (!dir) {
        QMessageBox::warning(this, tr("Open Command Output"),
            tr("No place for the output file of the command: %1").arg(error));
        return nullptr;
    }
    auto* spooler = new CommandSpooler(spec, dir->createStreamFile(spec.shortLabel()));
    // Своя вкладка (или пустая текущая): у команды свой процесс и плашка.
    LogViewWidget* view = tabForOpening();
    view->addCommandOutput(spooler);
    updateTabLabel(view);
    syncReloadButton();
    return view;
}

void MainWindow::openClipboardTab()
{
    const QClipboard* clipboard = QApplication::clipboard();
    const QMimeData* mime = clipboard ? clipboard->mimeData() : nullptr;
    if (!mime || !mime->hasText()) {
        const bool hasOtherData = mime && !mime->formats().isEmpty();
        const QString msg = hasOtherData ? tr("Clipboard does not contain text")
                                         : tr("Clipboard is empty");
        m_statusLabel->setText(msg);
        statusBar()->showMessage(msg, 4000);
        return;
    }
    QString text = clipboard->text();
    if (text.isEmpty()) {
        const QString msg = tr("Clipboard is empty");
        m_statusLabel->setText(msg);
        statusBar()->showMessage(msg, 4000);
        return;
    }

    QString error;
    const std::shared_ptr<SpoolDir> dir = SpoolDir::shared(AppSettings::spoolRoot(), &error);
    if (!dir) {
        QMessageBox::warning(this, tr("New Tab from Clipboard"),
            tr("Could not create a temporary file for the clipboard: %1").arg(error));
        return;
    }
    std::shared_ptr<SpoolItem> spool = dir->createStreamFile(QStringLiteral("clipboard"));
    const QString spoolPath = spool->path();
    const QString tabTitle = tr("Clipboard %1").arg(QTime::currentTime().toString(QStringLiteral("HH:mm")));

    auto errorOut = std::make_shared<QString>();
    auto* watcher = new QFutureWatcher<bool>(this);
    m_clipboardWrites.append(watcher);
    connect(watcher, &QFutureWatcher<bool>::finished, this,
            [this, watcher, spool = std::move(spool), tabTitle, errorOut]() {
        m_clipboardWrites.removeOne(watcher);
        const bool ok = watcher->result();
        watcher->deleteLater();
        if (!ok) {
            QMessageBox::warning(this, tr("New Tab from Clipboard"),
                tr("Could not write clipboard text: %1").arg(*errorOut));
            return;
        }
        LogViewWidget* lv = tabForOpening();
        lv->addStream(spool, tabTitle, tabTitle);
        setTabAutoReload(lv, false);
        if (lv->view())
            lv->view()->setFollowTail(false);
        updateTabLabel(lv);
    });
    watcher->setFuture(QtConcurrent::run([spoolPath, content = std::move(text), errorOut]() -> bool {
        QFile out(spoolPath);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            *errorOut = out.errorString();
            return false;
        }
        constexpr qsizetype kChunkChars = 256 * 1024;
        QStringEncoder encoder(QStringEncoder::Utf8);
        for (qsizetype pos = 0; pos < content.size();) {
            qsizetype len = qMin(kChunkChars, content.size() - pos);
            if (pos + len < content.size() && content.at(pos + len - 1).isHighSurrogate())
                ++len;
            const QStringView slice = QStringView(content).mid(pos, len);
            const QByteArray bytes = encoder(slice);
            if (out.write(bytes) != bytes.size()) {
                *errorOut = out.errorString();
                return false;
            }
            pos += len;
        }
        if (!content.endsWith(QLatin1Char('\n'))) {
            if (out.write("\n", 1) != 1) {
                *errorOut = out.errorString();
                return false;
            }
        }
        if (!out.flush()) {
            *errorOut = out.errorString();
            return false;
        }
        out.close();
        return true;
    }));
}

QList<LogViewWidget*> MainWindow::logViews() const
{
    QList<LogViewWidget*> views;
    for (int i = 0; i < ui->tabWidget->count(); ++i)
        if (auto* view = qobject_cast<LogViewWidget*>(ui->tabWidget->widget(i)))
            views << view;
    return views;
}

LogViewWidget* MainWindow::tabForOpening()
{
    // Текущая пустая вкладка занимается; вкладка из снимка (сессия,
    // Ctrl+Shift+T), даже без файлов, — нет: у неё свои фильтры и закладки.
    auto* view = qobject_cast<LogViewWidget*>(ui->tabWidget->currentWidget());
    if (view && view->isBlank()) {
        if (m_activeLogView != view)
            connectToLogView(view);
        return view;
    }
    view = createLogViewWidget();
    ui->tabWidget->setCurrentIndex(ui->tabWidget->addTab(view, tr("Logs")));
    return view;
}

void MainWindow::openRecentFile(const QString& filePath, const FileEncoding& initial)
{
    if (!QFileInfo::exists(filePath)) {
        QMessageBox::warning(this, tr("File Not Found"),
            tr("The file '%1' no longer exists.").arg(filePath));
        m_recentFiles.remove(filePath);
        updateRecentFilesMenu();
        return;
    }

    // Архив с набором файлов (zip, tar — по имени или содержимому) — в
    // Directory Scanner, а не вкладкой (F-2, шаги 4–5): недавние, второй
    // экземпляр, архив под чужим именем, `.gz` с tar внутри.
    if (isScannerArchive(filePath)) {
        m_lastOpenDir = QFileInfo(filePath).absolutePath();
        addToRecentFiles(filePath);
        scanArchive(filePath);
        return;
    }

    LogViewWidget* view = tabForOpening();
    view->addLogFile(filePath, initial);
    updateTabLabel(view);

    // Спул stdin — временный файл: ни в недавние, ни в «последнюю папку»
    // диалога Open он не идёт.
    if (RecentFiles::accepts(filePath))
        m_lastOpenDir = QFileInfo(filePath).absolutePath();
    addToRecentFiles(filePath);
}

// Search slot implementations
void MainWindow::onSearchEnterPressed()
{
    onSearchNextTriggered(); // Enter behaves like "Find Next"
}

void MainWindow::onSearchNextTriggered()
{
    TextQuery query;
    if (m_activeLogView && takeQuickSearchQuery(&query))
        m_activeLogView->searchTextNext(query);
}

bool MainWindow::takeQuickSearchQuery(TextQuery* query)
{
    if (!m_searchLineEdit)
        return false;
    *query = m_searchLineEdit->query();
    if (query->isEmpty())
        return false;
    // Невалидный регекс: поле уже в красной рамке, причина — в строке статуса.
    const QString error = m_searchLineEdit->queryError();
    if (!error.isEmpty()) {
        m_statusLabel->setText(error);
        return false;
    }
    m_searchLineEdit->remember(query->text);
    return true;
}

void MainWindow::onQuickSearchProgress(const QString& term, int percent)
{
    // Приходит, только если скан длится дольше ~200 мс: короткий поиск
    // строку статуса не трогает.
    m_quickSearchStatusShown = true;
    m_statusLabel->setText(tr("Searching for \"%1\"... %2% (Esc to cancel)").arg(term).arg(percent));
}

void MainWindow::onQuickSearchFinished(const QString& term, bool found)
{
    if (!found) {
        m_statusLabel->setText(tr("\"%1\" not found").arg(term));
    } else if (m_quickSearchStatusShown) {
        m_statusLabel->setText(tr("Ready"));
    }
    m_quickSearchStatusShown = false;
    // «Не найдено» видно и в самом поле, а не только в строке статуса.
    // Только если поле всё ещё держит ТОТ запрос (текст и флаги): поиск,
    // запущенный до переключения флага, поле не красит.
    const auto* view = qobject_cast<const LogViewWidget*>(sender());
    if (m_searchLineEdit && view && view->quickSearchQuery() == m_searchLineEdit->query())
        m_searchLineEdit->setNotFound(!found);
}

void MainWindow::onLevelJumpProgress(LogLevelMask levels, bool forward, int percent)
{
    // Приходит, только если скан длится дольше ~200 мс (огромная вкладка).
    const bool warnings = levels == levelBit(LogLevel::Warn);
    m_levelJumpStatusShown = true;
    m_statusLabel->setText(
        (forward ? (warnings ? tr("Looking for the next warning... %1%")
                             : tr("Looking for the next error... %1%"))
                 : (warnings ? tr("Looking for the previous warning... %1%")
                             : tr("Looking for the previous error... %1%")))
            .arg(percent));
    m_levelJumpStatusText = m_statusLabel->text();
}

void MainWindow::onLevelJumpFinished(LogLevelMask levels, LogViewWidget::LevelJumpOutcome outcome)
{
    const bool warnings = levels == levelBit(LogLevel::Warn);
    QString text;
    switch (outcome) {
    case LogViewWidget::LevelJumpOutcome::Moved:
        break;
    case LogViewWidget::LevelJumpOutcome::Wrapped:
        text = warnings ? tr("No more warnings this way - continued from the other end")
                        : tr("No more errors this way - continued from the other end");
        break;
    case LogViewWidget::LevelJumpOutcome::OnlyCurrent:
        text = warnings ? tr("This is the only warning among the shown lines")
                        : tr("This is the only error among the shown lines");
        break;
    case LogViewWidget::LevelJumpOutcome::NotFound:
        text = warnings ? tr("No warnings among the shown lines")
                        : tr("No errors among the shown lines");
        break;
    case LogViewWidget::LevelJumpOutcome::Interrupted:
        text = tr("The shown lines changed during the search - press the key again");
        break;
    }
    showJumpStatus(text);
}

void MainWindow::onTimeGapJumpProgress(bool forward, int percent)
{
    m_levelJumpStatusShown = true;
    m_statusLabel->setText(
        (forward ? tr("Looking for the next time gap... %1%")
                 : tr("Looking for the previous time gap... %1%"))
            .arg(percent));
    m_levelJumpStatusText = m_statusLabel->text();
}

void MainWindow::onTimeGapJumpFinished(bool forward, qint64 thresholdMs,
                                       LogViewWidget::LevelJumpOutcome outcome)
{
    Q_UNUSED(forward);
    QString text;
    switch (outcome) {
    case LogViewWidget::LevelJumpOutcome::Moved:
        break;
    case LogViewWidget::LevelJumpOutcome::Wrapped:
        text = tr("No more time gaps this way - continued from the other end");
        break;
    case LogViewWidget::LevelJumpOutcome::OnlyCurrent:
        text = tr("This is the only time gap among the shown lines");
        break;
    case LogViewWidget::LevelJumpOutcome::NotFound:
        text = tr("No time gaps larger than %1 among the shown lines")
                   .arg(TimeDelta::format(thresholdMs).mid(1));
        break;
    case LogViewWidget::LevelJumpOutcome::Interrupted:
        text = tr("The shown lines changed during the search - press the key again");
        break;
    }
    showJumpStatus(text);
}

void MainWindow::showJumpStatus(const QString& text)
{
    // Удачный переход пояснений не требует, но своё прошлое пояснение убираем
    // (только своё: строку статуса с тех пор мог занять кто-то другой).
    if (!text.isEmpty())
        m_statusLabel->setText(text);
    else if (m_levelJumpStatusShown && m_statusLabel->text() == m_levelJumpStatusText)
        m_statusLabel->setText(tr("Ready"));
    m_levelJumpStatusShown = !text.isEmpty();
    m_levelJumpStatusText = text;
}

void MainWindow::onBookmarkJumpFinished(bool forward, LogViewWidget::LevelJumpOutcome outcome)
{
    Q_UNUSED(forward);
    QString text;
    switch (outcome) {
    case LogViewWidget::LevelJumpOutcome::Moved:
    case LogViewWidget::LevelJumpOutcome::Interrupted:
        break;
    case LogViewWidget::LevelJumpOutcome::Wrapped:
        text = tr("No more bookmarks this way - continued from the other end");
        break;
    case LogViewWidget::LevelJumpOutcome::OnlyCurrent:
        text = tr("This is the only bookmark among the shown lines");
        break;
    case LogViewWidget::LevelJumpOutcome::NotFound:
        text = tr("No bookmarks among the shown lines");
        break;
    }
    showJumpStatus(text);
}

void MainWindow::toggleSearchResultBookmark(int resultRow)
{
    if (resultRow < 0) {
        m_statusLabel->setText(tr("Select a line to bookmark it"));
        return;
    }
    if (!m_searchController->toggleBookmark(resultRow))
        m_statusLabel->setText(tr("The line is no longer shown in the tab - search again"));
}

void MainWindow::editBookmarkNote(int bookmarkId, bool created)
{
    if (!m_activeLogView)
        return;
    BookmarkStore& store = m_activeLogView->bookmarks();
    const Bookmark* bookmark = store.find(bookmarkId);
    if (!bookmark)
        return;
    bool ok = false;
    const QString note = QInputDialog::getText(
        this, tr("Bookmark Note"),
        tr("Note for line %1 of %2:").arg(bookmark->line)
            .arg(bookmark->key.file ? bookmark->key.file->shortName() : QFileInfo(bookmark->filePath).fileName()),
        QLineEdit::Normal, bookmark->note, &ok);
    if (ok)
        store.setNote(bookmarkId, note);
    else if (created)
        store.remove(bookmarkId); // «Add Bookmark with Note…» отменён целиком
}

void MainWindow::updateSearchResultsStatus()
{
    if (!m_searchResultsStatusLabel || !m_searchController)
        return;
    QString text = m_searchController->statusText();
    // Пустой список без объяснения выглядел сломанным: подсказываем, как
    // его наполнить.
    if (!m_searchController->isActive())
        text += QLatin1Char(' ') + tr("Type what to find into a rule and press Search "
                                      "or Enter. The log itself is not filtered.");
    m_searchResultsStatusLabel->setText(text);
}

void MainWindow::onViewTextAction(LogListView::TextAction action, const QString& text, const QString& label)
{
    if (text.isEmpty())
        return;
    switch (action) {
    case LogListView::TextAction::Find:
        if (m_searchLineEdit) {
            // Выделенный текст — литерал: «.*» выключаем, а не экранируем
            // текст (иначе в историю ушла бы экранированная строка).
            m_searchLineEdit->regexAction()->setChecked(false);
            m_searchLineEdit->setText(text);
            onSearchNextTriggered();
        }
        break;
    case LogListView::TextAction::FindAll:
        findAllInSearchPanel(TextQuery(text, Qt::CaseInsensitive));
        break;
    case LogListView::TextAction::FilterInclude:
    case LogListView::TextAction::FilterExclude:
        addQuickFilter(text, action == LogListView::TextAction::FilterExclude);
        break;
    case LogListView::TextAction::Highlight:
    case LogListView::TextAction::PatternHighlight: {
        LogModel* model = m_activeLogView ? m_activeLogView->model() : nullptr;
        if (!m_markerPanel || !model)
            return;
        // Маркер всегда попадает в панель (ничего не затирает), а к вкладке —
        // вдобавок к уже применённым к ней маркерам.
        m_markerPanel->addQuickMarker(text, action == LogListView::TextAction::PatternHighlight);
        QVector<HighlightPattern> markers = model->rowMarkers();
        markers.append(m_markerPanel->markers().constLast());
        model->setRowMarkers(markers);
        updateFilterStatusButtons();
        syncPanelAppliedState();
        m_markerDockWidget->show();
        m_markerDockWidget->raise();
        break;
    }
    // Шаблон строки (U-24, док Patterns — F-15): text — регекс шаблона,
    // правило Text Filters вкладки на запись целиком (F-25): шаблон — у
    // первой строки записи, её продолжения (стек-трейс) идут с ней. label —
    // шаблон на виду: им правило и показано (U-68).
    case LogListView::TextAction::PatternShowOnly:
    case LogListView::TextAction::PatternHide:
        addQuickFilter(text, action == LogListView::TextAction::PatternHide, QString(), /*regex=*/true,
                       /*wholeEntry=*/true, label);
        break;
    case LogListView::TextAction::PatternGoToNext: {
        if (!m_activeLogView)
            return;
        TextQuery query(text, Qt::CaseSensitive);
        query.regex = true;
        m_activeLogView->searchTextNext(query);
        break;
    }
    }
}

void MainWindow::addQuickFilter(const QString& text, bool exclude, const QString& fieldName, bool regex,
                                bool wholeEntry, const QString& label)
{
    LogModel* model = m_activeLogView ? m_activeLogView->model() : nullptr;
    if (!m_filterPanel || !model || text.isEmpty())
        return;
    // Сужаем то, что вкладка показывает СЕЙЧАС. Если панель описывает
    // именно это (или обе пусты) — правило добавляется в панель и всё
    // применяется, как по Apply: видно, откуда фильтр. Иначе в панели
    // другие, не применённые к вкладке правила (например, профиль из
    // прошлого сеанса): их не применяем и не затираем — правило
    // добавляется только к фильтру вкладки.
    const FilterRuleSet panelRules = m_filterPanel->ruleSet();
    const FilterRuleSet applied = model->filterRules();
    const bool panelDescribesTab = panelRules == applied
        || (!panelRules.isActive() && !applied.isActive());
    if (panelDescribesTab) {
        m_filterPanel->addQuickRule(text, exclude, fieldName, regex, wholeEntry, label);
        applyTextFiltersToActiveView();
        ui->textFilterDockWidget->show();
        ui->textFilterDockWidget->raise();
    } else {
        FilterRuleSet rules = applied;
        rules.rules.append(m_filterPanel->quickRule(text, exclude, fieldName, regex, wholeEntry, label));
        FieldSchemaController::bindRules(m_activeLogView, rules);
        model->setFilterRules(rules);
        refreshMainViewHighlights(m_activeLogView);
        syncPanelAppliedState();
        m_statusLabel->setText(tr("Filter added to this tab. The Text Filters panel "
                                  "holds other rules and was left as is; "
                                  "Reset there turns this filter off."));
    }
}

void MainWindow::onSearchPreviousTriggered()
{
    TextQuery query;
    if (m_activeLogView && takeQuickSearchQuery(&query))
        m_activeLogView->searchTextPrevious(query);
}

// ---------------------------------------------------------------------------
void MainWindow::onReloadFileTriggered()
{
    // Manual one-shot reload of the active tab (F5 or left-click on the button).
    if (!m_activeLogView)
        return;
    m_activeLogView->reloadChangedFiles(/*force=*/true);
}

// ---------------------------------------------------------------------------
void MainWindow::onAutoReloadTimerTick()
{
    // Reload every tab that has per-tab auto-reload enabled.
    for (LogViewWidget* lvw : logViews())
        if (lvw->autoReload())
            lvw->reloadChangedFiles();
}

// ---------------------------------------------------------------------------
void MainWindow::onToggleTabAutoReload()
{
    if (m_activeLogView)
        setTabAutoReload(m_activeLogView, !m_activeLogView->autoReload());
}

// ---------------------------------------------------------------------------
void MainWindow::updateAutoReloadTimer()
{
    const QList<LogViewWidget*> views = logViews();
    if (std::any_of(views.cbegin(), views.cend(), [](LogViewWidget* v) { return v->autoReload(); }))
        m_autoReloadTimer->start();
    else
        m_autoReloadTimer->stop();
}

// ---------------------------------------------------------------------------
// Single atomic entry-point for changing a tab's auto-reload state.
// Always call this instead of touching setAutoReload/setChecked/updateAutoReloadTimer
// individually, so every caller stays in sync automatically.
void MainWindow::setTabAutoReload(LogViewWidget* view, bool enabled)
{
    if (view) // таймер и значок «живой» вкладки обновляет autoReloadChanged
        view->setAutoReload(enabled);
    syncReloadButton(); // и кнопку, даже если флаг не изменился
}

// ---------------------------------------------------------------------------
// Syncs the toolbar button's checked state to the currently active tab.
void MainWindow::syncReloadButton()
{
    ui->actionAutoReload->setChecked(m_activeLogView && m_activeLogView->autoReload());
}

// ---------------------------------------------------------------------------
void MainWindow::applyAutoReloadSettings()
{
    // Interval is always global (from Settings). Per-tab toggle controls participation.
    const int intervalMs = AppSettings::instance().autoReloadIntervalSecs() * 1000;
    m_autoReloadTimer->setInterval(intervalMs);
    updateAutoReloadTimer();
}

// ---------------------------------------------------------------------------
// Окно снова стало активным (развернули из трея/панели задач, переключились
// на него) — данные вкладок с авто-обновлением могли устареть, пока окно было
// не в фокусе. Подтягиваем хвост сразу, не дожидаясь очередного тика таймера.
void MainWindow::changeEvent(QEvent* event)
{
    QMainWindow::changeEvent(event);
    if (!event)
        return;
    const auto type = event->type();
    const bool activated = (type == QEvent::ActivationChange && isActiveWindow());
    const bool restored  = (type == QEvent::WindowStateChange && !isMinimized());
    if (activated || restored)
        onAutoReloadTimerTick();
    // Смена светлой/тёмной темы: иконки, стили кнопок уровней и фон поля
    // быстрого поиска «не найдено» считаются из палитры — перекрасить (поле —
    // в refreshToolIcons).
    if (type == QEvent::PaletteChange && m_constructed) {
        refreshToolIcons();
        updateLogLevelFilterButtons();
        updateTimeFilterInfo();
    }
}

// ---------------------------------------------------------------------------
bool MainWindow::eventFilter(QObject* obj, QEvent* event)
{
    // Кнопка уровня: Ctrl+щелчок — только этот уровень, Shift+щелчок — этот
    // и серьёзнее (U-60). Отпускание с модификатором забираем у кнопки (она
    // не переключится) и применяем жест одним фильтром.
    if (event->type() == QEvent::MouseButtonRelease) {
        auto* button = qobject_cast<QToolButton*>(obj);
        const QVariant level = button ? button->property(kLevelButtonProperty) : QVariant();
        auto* me = static_cast<QMouseEvent*>(event);
        if (level.isValid() && me->button() == Qt::LeftButton && button->isEnabled()
            && button->rect().contains(me->position().toPoint())) {
            const LevelButtons::Gesture gesture = LevelButtons::gestureFor(me->modifiers());
            if (gesture != LevelButtons::Gesture::Toggle) {
                button->setDown(false);
                applyLevelGesture(LogLevel(level.toInt()), gesture);
                return true;
            }
        }
    }
    // Правый клик по Reload — прежний жест переключения авто-обновления
    // вкладки (рядом теперь есть и отдельный тогл). ContextMenu гасим, иначе
    // он всплыл бы в меню тулбара.
    if (obj == m_reloadButton && event->type() == QEvent::ContextMenu) {
        onToggleTabAutoReload();
        return true;
    }
    // Док Log Fields сменил высоту — делёж с секцией Values заново (F-20).
    if (obj == m_fieldsSplitter && event->type() == QEvent::Resize)
        fitFieldValuesSplit();
    return QMainWindow::eventFilter(obj, event);
}
