#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include "sessioncontroller.h"
#include <QMainWindow>
#include <QPointer>
#include <QPair>
#include <QHash>
#include <QStringList>
#include <QVector>
#include <QFutureWatcher>
#include <functional>
#include <memory>
#include "logentry.h"
#include "logfile.h"
#include "viewexport.h"
#include "LogListView.h"
#include "logviewwidget.h"
#include "filterruleset.h"
#include "openrouting.h"
#include "schemaeditorwindow.h"
#include "schemastore.h"

// Forward declarations for Qt classes used in members or method signatures
class QuickSearchField;
struct TextQuery;
class QProgressBar;
class QLabel;
class FieldValuesPanel;
class QSplitter;
class LogFieldsList;
class PatternsPanel;
class LogViewWidget;
class QDateTimeEdit;
class QLineEdit;
class QCheckBox;
class QRadioButton;
class QPushButton;
class QVBoxLayout;
class QDockWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QDir;
class QMenu;
class QComboBox;
class QInputDialog; // For scan extensions
class DirectoryScanner;
class DirectoryScannerPanel;
class QCloseEvent;
class QTimer;
class QToolButton;
class QWidget;
class FilterPanelWidget;
class MarkerPanelWidget;
class TimelineHistogramWidget;
class EntryDetailsPanel;
class StatisticsPanel;
class BookmarkPanelWidget;
class LogModel;
struct LogFile;
class LogListView;

class SearchResultsController;
class SessionReportDialog;
class SearchResultsNavigator;
class FieldSchemaController;
class QModelIndex;
class QDialog;
class QDragEnterEvent;
class QDropEvent;
class UpdateChecker;
class SingleInstance;
class QPoint;
class WelcomeWidget;
class SearchPanelWidget;

namespace LevelButtons { enum class Gesture; }

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindow; } // Forward declaration for the UI class
QT_END_NAMESPACE

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

    // Открыть пути, переданные в командной строке (DendroLog.exe a.log logs/),
    // брошенные в окно или присланные вторым экземпляром: файлы — вкладками,
    // папка — в Directory Scanner (правило — OpenRouting::plan).
    // initial — состояние кодировки файлов (--encoding: выбор пользователя).
    void openFilesFromCommandLine(const QStringList& paths, const FileEncoding& initial = {});
    // Командная строка целиком (своя или второго экземпляра): файлы и папка,
    // stdin, кодировка из --encoding; ошибка разбора — сообщение в окне.
    void openCommandLine(const OpenRouting::CommandLine& commandLine);
    // Сессия (R-5): вкладки файла сессии добавляются к открытым, схема сессии
    // ставится до них; о пропавших и изменённых файлах — ссылка в строке
    // состояния на отчёт. Логика — SessionController.
    void openSessionFile(const QString& path);
    // Запуск окна (main): primary — окно владеет последней сессией (держит
    // ключ одного экземпляра, SingleInstance::isPrimary). Включена
    // настройка — вкладки прошлого сеанса, затем командная строка; файлы
    // второго экземпляра идут мимо — в openCommandLine.
    void startUp(const OpenRouting::CommandLine& commandLine, bool primary);
    // Первичный экземпляр (main): файлы, присланные вторым запуском, —
    // openCommandLine с его аргументами, окно поднимается поверх остальных.
    void attachSingleInstance(SingleInstance* guard);

protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject* obj, QEvent* event) override;
    // Возврат фокуса на окно — повод подтянуть хвост вкладок с авто-обновлением.
    void changeEvent(QEvent* event) override;
    // Перетаскивание лог-файлов из проводника прямо в окно.
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private slots:
    // Slots connected by objectName in .ui file (or via connectSlotsByName)
    void on_actionOpen_triggered();
    void on_actionSaveAs_triggered();
    void on_actionFatal_toggled(bool checked);
    void on_actionError_toggled(bool checked);
    void on_actionWarn_toggled(bool checked);
    void on_actionInfo_toggled(bool checked);
    void on_actionDebug_toggled(bool checked);
    void on_actionTrace_toggled(bool checked);
    void on_actionWordWrap_toggled(bool checked);
    void onScanDirectoryClicked(); // Connected from ui->scanDirectoryButton
    void onConfigureScanExtensionsClicked(); // Connected from ui->configureScanExtensionsButton
    void toggleTextFilterDock(); // Connected from ui->actionToggle_Text_Filters_Panel
    void toggleDirectoryScannerDock(); // Connected from ui->actionToggle_Directory_Scanner_Panel
    void toggleTimeFilterDock(); // New slot for the time filter dock

    // Slots connected manually
    void onCurrentTabChanged(int index);
    void handleFileParsingStarted(const LogFilePtr& logFile);
    void handleFileParsingProgress(const LogFilePtr& logFile, int progressPercentage);
    void handleFileParsingFinished(const LogFilePtr& logFile, int totalEntries);
    void handleFileParsingFailed(const LogFilePtr& logFile);
    void handleTotalRowCountChanged(int totalRows);
    void updateLineInfoLabel(int currentRow, int totalRows);
    // Сводка выделения активной вкладки (U-51): «12 lines selected · 3.400 s».
    void updateSelectionSummary();
    // Дельты выбранной строки активной вкладки в Entry Details (F-8).
    void updateEntryDetailsTimeDelta(bool force);
    void onApplyTimeFilterClicked();
    void onResetTimeFilterClicked();
    // Подстановка таймстампа (из контекстного меню LogView) в поле фильтра по времени.
    void onTimeFilterBoundRequested(const QDateTime& dt, bool isStart);
    // Клик по таймлайн-гистограмме: переход к моменту (или к ближайшей
    // ошибке, если клик пришёлся в дорожку Warn/Error/Fatal).
    void onTimelineTimeClicked(const QDateTime& time, bool preferErrors);
    // Протяжка по таймлайну: применить выделенный интервал к фильтру по
    // времени (поля дока Time Filter синхронизируются, док не поднимается).
    void onTimelineRangeSelected(const QDateTime& from, const QDateTime& to);
    // Быстрый интервал времени (U-66): кнопки дока Time Filter, меню таймлайна
    // и «Time Around This Line» ставят фильтр напрямую (без авто-сброса).
    void applyQuickTimeFilter(const QDateTime& from, const QDateTime& to);
    void onApplyAllTextFiltersClicked(); // Apply из конструктора фильтров (активная вкладка)
    void onResetTextFiltersClicked();    // Reset — снять фильтры с активной вкладки
    void onApplyRowMarkersClicked();     // Apply из панели маркеров (активная вкладка)
    void onResetRowMarkersClicked();     // Reset — снять маркеры с активной вкладки
    void updateFilterInputsFromModel();
    void handleModelFiltered();
    void onOpenSelectedDirectoryFiles(const QStringList& filePaths);
    void openRecentFile(const QString& filePath, const FileEncoding& initial = {});
    void onSettingsTriggered();

    // Search related slots
    void onSearchNextTriggered();
    void onSearchPreviousTriggered();
    void onSearchEnterPressed();
    void onQuickSearchProgress(const QString& term, int percent);
    void onQuickSearchFinished(const QString& term, bool found);
    void onLevelJumpProgress(LogLevelMask levels, bool forward, int percent);
    void onLevelJumpFinished(LogLevelMask levels, LogViewWidget::LevelJumpOutcome outcome);
    void onTimeGapJumpProgress(bool forward, int percent);
    void onTimeGapJumpFinished(bool forward, qint64 thresholdMs, LogViewWidget::LevelJumpOutcome outcome);
    void onBookmarkJumpFinished(bool forward, LogViewWidget::LevelJumpOutcome outcome);
    // Ctrl+F2 и меню строки выдачи Search (U-19): закладка строки источника.
    void toggleSearchResultBookmark(int resultRow);
    void editBookmarkNote(int bookmarkId, bool created);
    // Пункт контекстного меню лога над выделенным текстом: найти его,
    // добавить правило фильтра или маркер и применить к активной вкладке.
    void onViewTextAction(LogListView::TextAction action, const QString& text, const QString& label = QString());
    // Панель Search: Search/Enter — запустить поиск по активной вкладке,
    // Clear — очистить выдачу (правила остаются).
    void onSearchRequested();
    void onSearchCleared();
    // «Find All»: запрос из одного правила «Contains text» в панели Search
    // и поиск; пустой text — просто открыть панель с курсором в правиле.
    void findAllInSearchPanel(const TextQuery& query);
    // Запрос поля быстрого поиска, годный к запуску: непустой и валидный.
    // Невалидный регекс — сообщение в строке статуса, false. Годный —
    // запоминается в истории.
    bool takeQuickSearchQuery(TextQuery* query);
    // Go to Line / Time (Ctrl+G): диалог над активной вкладкой.
    void showGoToDialog();
    // То же время в другой вкладке (U-26): прямой переход или выбор вкладки.
    void showSameTimeInTabDialog();
    void onViewExportFinished(const ViewExport::Result& result);
    // Save View As of the active tab into fileName, in the background.
    void startViewExport(const QString& fileName, ViewExport::Format format);

    // Reload slot (manual button + auto-timer)
    void onReloadFileTriggered();
    void onAutoReloadTimerTick();   // Timer tick: reloads every tab that has auto-reload on
    void onToggleTabAutoReload();   // Right-click on reload button: toggle current tab's auto-reload

    // Field-visibility dock slots
    void onFieldVisibilityChanged();
    void onPatternComboChanged(int index);
    void onManagePatterns();
    SchemaEditorWindow::FieldUses schemaFieldUses();
    // «Find a Schema» (F-17, шаг 5): окно подбора схемы для активной вкладки.
    void openSchemaCandidates();
    void openSettings(bool aiPage);

public:
    // Приём потокового ввода (`program | DendroLog -`): спулит stdin во
    // временный файл и открывает его вкладкой-растущим логом с follow-tail.
    void openStdinStream(const FileEncoding& initial = {});
    void openClipboardTab();
    // File → Open Command Output… (F-7): диалог и запуск. openCommand —
    // без диалога (команда уже выбрана): новая вкладка, спул, процесс.
    void openCommandOutputDialog();
    LogViewWidget* openCommand(const struct CommandSpec& spec);

private:
    Ui::MainWindow *ui; // Pointer to the UI class generated from mainwindow.ui
    // Конструктор отработал: до этого указатели ui-> ещё не заполнены, а
    // changeEvent (смена палитры) может прийти уже во время setupUi.
    bool m_constructed = false;

    // Widgets not fully managed by .ui (e.g. added to statusbar or dynamic content)
    QProgressBar* m_progressBar;
    QLabel* m_statusLabel;
    // Дельта времени в Entry Details (F-8): подписка на «нулевую» активной
    // вкладки и строка, для которой дельта посчитана полным проходом (без
    // владения файлом: только сравнение).
    QMetaObject::Connection m_timeZeroConnection;
    QMetaObject::Connection m_levelCountsConnection;
    struct DetailsDeltaLine {
        const LogModel* model = nullptr;
        const LogFile* file = nullptr;
        qint64 line = 0;
        qint64 timestampMs = 0;
        int entryId = -1;
        bool operator==(const DetailsDeltaLine& o) const
        {
            return model == o.model && file == o.file && line == o.line
                && timestampMs == o.timestampMs && entryId == o.entryId;
        }
    } m_detailsDeltaLine;
    QLabel* m_lineInfoLabel;
    QLabel* m_selectionSummaryLabel = nullptr;  // U-51, скрыта без выделения строк
    QMetaObject::Connection m_selectionSummaryConnection;
    // Поле быстрого поиска: запрос, переключатели «Aa» / слово / «.*», история.
    QuickSearchField* m_searchLineEdit = nullptr;
    // Стартовый экран вместо пустой рамки, пока нет ни одной вкладки.
    WelcomeWidget* m_welcome = nullptr;
    // Строка статуса показывает прогресс быстрого поиска — вернуть её по итогу.
    bool m_quickSearchStatusShown = false;
    // Фоновый Save View As и кнопка его отмены в строке статуса.
    ViewExportJob* m_exportJob = nullptr;
    QToolButton* m_cancelExportButton = nullptr;
    QToolButton* m_cancelUnpackButton = nullptr; // F-2: распаковка активной вкладки
    bool m_unpackStatusShown = false;            // строка состояния показывает распаковку
    class CurrentFileLabel* m_currentFileLabel = nullptr;   // имя файла текущей строки слитой вкладки (U-61)
    class EncodingIndicator* m_encodingIndicator = nullptr; // кодировка файла текущей строки
    class LineFormatIndicator* m_lineFormatIndicator = nullptr; // формат строк файла (F-17, шаг 7)

    // Time filter widgets (added to ui->timeFilterToolBar)
    QDateTimeEdit* m_timeFilterFrom;
    QDateTimeEdit* m_timeFilterTo;
    QPushButton* m_applyTimeFilterButton;
    QPushButton* m_resetTimeFilterButton; // Added
    QVector<QToolButton*> m_timeQuickButtons; // быстрые интервалы (U-66)
    QLabel* m_timeFilterInfoLabel = nullptr;  // диапазон лога и состояние фильтра
    QLabel* m_timeFilterErrorLabel = nullptr; // «From позже To» и т.п.
    // Поля From/To правил пользователь: пока нет — они следуют за вкладкой
    // (применённый фильтр либо весь диапазон её лога).
    bool m_timeFilterEdited = false;
    bool m_seedingTimeFilter = false;         // программная установка полей

    // Конструктор текстовых фильтров (содержимое textFilterDockWidget).
    // Вся логика динамического списка правил инкапсулирована в виджете.
    FilterPanelWidget* m_filterPanel = nullptr;

    // Недеструктивные row-маркеры (отдельный док, создаётся в коде).
    MarkerPanelWidget* m_markerPanel = nullptr;
    QDockWidget* m_markerDockWidget = nullptr;

    // Таймлайн-гистограмма плотности записей (нижний док, создаётся в коде).
    TimelineHistogramWidget* m_timelinePanel = nullptr;
    QDockWidget* m_timelineDockWidget = nullptr;

    // Панель деталей записи (док, создаётся в коде): выбранная строка целиком —
    // метаданные, извлечённые поля, полный текст логической записи и найденные
    // в нём JSON-фрагменты в отформатированном виде.
    EntryDetailsPanel* m_detailsPanel = nullptr;
    QDockWidget* m_detailsDockWidget = nullptr;

    // Панель статистики по документу (док, создаётся в коде): сводка, уровни,
    // топ повторяющихся сообщений, темп записей и эвристики-аномалии.
    StatisticsPanel* m_statsPanel = nullptr;
    QDockWidget* m_statsDockWidget = nullptr;
    // Док Patterns (F-15): шаблоны сообщений показанных строк активной вкладки.
    PatternsPanel* m_patternsPanel = nullptr;
    QDockWidget* m_patternsDockWidget = nullptr;
    BookmarkPanelWidget* m_bookmarkPanel = nullptr;
    QDockWidget* m_bookmarkDockWidget = nullptr;

    // Панель Search (нижний док, создаётся в коде): запрос (FilterPanelWidget
    // в роли Search) и результаты в одной панели (SearchPanelWidget). Модель
    // результатов и её живое обновление вслед за активной вкладкой —
    // SearchResultsController; здесь view, подпись и навигация: клик прыгает
    // в основном view.
    QDockWidget*       m_searchDockWidget = nullptr;
    SearchPanelWidget* m_searchPanel = nullptr;
    FilterPanelWidget* m_searchQuery = nullptr;   // запрос панели Search
    LogListView* m_searchResultsView = nullptr;
    SearchResultsController* m_searchController = nullptr;
    QLabel*      m_searchResultsStatusLabel = nullptr;
    // Пользователь запустил поиск (Search/Enter/Find All) и не очистил его:
    // тогда выдача следует за сменой вкладки и появлением панели.
    bool         m_searchRequested = false;
    // onSearchRequested сам показывает панель и ищет: её visibilityChanged
    // в этот момент поиск не запускает.
    bool         m_showingSearchDock = false;
    // Правила идущего поиска (привязанные к полям) — для подсветки в логе.
    FilterRuleSet m_searchRules;
    // «Find All» в тулбаре поиска.
    QAction*     m_findAllAction = nullptr;
    QAction*     m_goToAction = nullptr;
    QAction*     m_sameTimeInTabAction = nullptr;
    QAction*     m_navBackAction = nullptr;     // Alt+←, история переходов (R-7)
    QAction*     m_fullLogAction = nullptr;     // Ctrl+Shift+L, показ полного лога (R-3)
    // «Wrap / Unwrap Current Line» (U-23): Пробел, пока фокус в логе.
    QAction*     m_toggleLineWrapAction = nullptr;
    void attachLineWrapAction(LogListView* view);
    void showEntryDetailsForFullText();
    QAction*     m_navForwardAction = nullptr;  // Alt+→
    // Команды, которым нужна активная вкладка (U-47): одно правило —
    // registerTabCommands составляет перечень, updateTabCommands включает его
    // по активной вкладке; у части команд своё условие поверх общего.
    struct TabCommand {
        QPointer<QAction> action;
        std::function<bool(LogViewWidget*)> extra; // пусто — только вкладка
    };
    QVector<TabCommand> m_tabCommands;
    void registerTabCommands();
    void updateTabCommands();
    // Строка статуса занята сообщением перехода по уровню.
    bool         m_levelJumpStatusShown = false;
    QString      m_levelJumpStatusText;
    // Подавляет авто-прыжок в основном view, когда выбор в панели результатов
    // меняется программно (reset модели при пересборке результатов).
    SearchResultsNavigator* m_searchNavigator = nullptr;
    // Состояние загрузки активной вкладки → панель статистики (не считать по
    // недогруженному документу). Рвётся в disconnectFromLogView.
    QMetaObject::Connection m_statsLoadingConn;

    // Follow-tail: тогл в тулбаре + синхронизация с view активной вкладки.
    QAction* m_followTailAction = nullptr;
    QMetaObject::Connection m_followTailConn;

    // Спулер потокового ввода (`DendroLog -`); nullptr, если stdin не читаем.
    class StdinSpooler* m_stdinSpooler = nullptr;
    QAction* m_newTabFromClipboardAction = nullptr;
    QList<QFutureWatcher<bool>*> m_clipboardWrites;
    // Память файлов (R-4): общая на окно; читают и пишут вкладки сами.
    std::unique_ptr<class FileMemoryStore> m_fileMemory;
    // Сессии (R-5): снятие, открытие, отчёт — в контроллере; окну — меню,
    // диалоги, схема окна и ссылка на отчёт в строке состояния.
    SessionController* m_sessionController = nullptr;
    QPointer<SessionReportDialog> m_sessionReport;
    QPointer<class SchemaCandidatesWindow> m_schemaCandidates;
    QPointer<SchemaEditorWindow> m_schemaEditor;   // редактор схем (F-17, шаг 9), немодальный
    QLabel* m_sessionReportLink = nullptr;
    void saveSessionAs();
    void openSession(const SessionState& session, const QString& path, SessionController::Origin origin);
    void showSessionResult(const SessionController::OpenResult& result, SessionController::Origin origin);
    void reopenClosedTab(); // Ctrl+Shift+T
    // Вкладка для обычного открытия файла: текущая пустая (isBlank) или новая.
    LogViewWidget* tabForOpening();
    QList<LogViewWidget*> logViews() const; // вкладки по порядку ряда

    // Тулбар «Filters» (U-46): «Shown N of M» и чипы фильтров активной
    // вкладки (FilterChipStrip по LogViewWidget::filterSummary). Щелчок по
    // чипу открывает и подсвечивает панель-виновника (openFilterPanel),
    // крестик снимает свой фильтр (clearFilter). Синхронизирует
    // updateFilterStatusButtons().
    QToolBar* m_filtersToolBar = nullptr;
    class FilterChipStrip* m_filterChips = nullptr;
    // «Apply Schema to All Tabs» (F-5): схема дока Log Fields на все вкладки.
    QAction* m_applySchemaToAllAction = nullptr;

    // Directory Scanner related members
    QString m_lastOpenDir;
    QString m_lastScanDir;
    RecentFiles m_recentFiles;   // что в недавние не попадает — openrouting.h

    // Other members
    LogViewWidget*     m_activeLogView;
    DirectoryScanner*  m_dirScanner = nullptr;        // owned by m_dirScannerPanel
    DirectoryScannerPanel* m_dirScannerPanel = nullptr;

    // Field-visibility dock widgets
    // Список полей дока Log Fields (U-31): строка на поле — цвет, галочка,
    // значение у выбранной строки лога, действия над значением.
    LogFieldsList* m_fieldsList = nullptr;
    FieldValuesPanel* m_fieldValues = nullptr;   // секция Values дока Log Fields (F-20)
    QSplitter* m_fieldsSplitter = nullptr;
    QMetaObject::Connection m_fieldsReadyConnection;
    void updateLogFieldValues();
    void onFieldValueAction(const QString& field, const QString& value, int action);
    void showFieldValues(int column);
    void fitFieldValuesSplit();
    bool m_fieldValuesUserSized = false;
    // «Показать только / скрыть строки с текстом» одним правилом: общий путь
    // контекстного меню лога (вся строка) и списка полей (поле fieldName).
    // regex — text это регулярное выражение (шаблон сообщения дока Patterns):
    // правило с учётом регистра. wholeEntry — правило на запись целиком
    // (F-25: шаблон решает по первой строке записи, стек-трейс — с ней).
    // label — подпись правила (U-68: шаблон на виду у правил шаблонов).
    void addQuickFilter(const QString& text, bool exclude, const QString& fieldName = QString(),
                        bool regex = false, bool wholeEntry = false, const QString& label = QString());
    // «Show in the log: Whole line / Selected fields» (F-17, шаг 8).
    QRadioButton* m_showWholeLineRadio = nullptr;
    QRadioButton* m_showSelectedFieldsRadio = nullptr;
    // Строка схемы и покрытие вкладки; у JSON-файла вместо неё — ключи.
    QWidget* m_schemaRow = nullptr;
    class CardFrame* m_detectedSchemaCard = nullptr;
    QLabel* m_detectedSchemaLabel = nullptr;
    QPushButton* m_useDetectedSchemaButton = nullptr;
    QPushButton* m_editDetectedSchemaButton = nullptr;
    void syncDetectedSchemaOffer();
    QLabel* m_schemaCoverageLabel = nullptr;
    QWidget* m_keysBox = nullptr;
    QLabel* m_keysTitle = nullptr;
    QVBoxLayout* m_keysLayout = nullptr;
    QVector<QCheckBox*> m_keyCheckBoxes;
    QAction* m_detectSchemaAction = nullptr;
    QLabel* m_schemaStatusLabel = nullptr;   // «Schema: X (auto)» в строке статуса
    QCheckBox* m_allFieldsCheckBox    = nullptr;
    QWidget* m_fieldFilterControlsWidget = nullptr;
    QComboBox* m_conversionPatternCombo = nullptr;
    // «Applies to» (F-5, PR 3): все файлы вкладки или один — только у вкладки
    // из нескольких файлов.
    QWidget* m_schemaTargetRow = nullptr;
    QComboBox* m_schemaTargetCombo = nullptr;
    // Колонки, по которым построены чекбоксы (перестройка — только при их смене).

    // Каталог схем, активная схема, показ полей, колонки и их применение
    // ко вкладкам (M-2); окно — только вид дока Log Fields.
    FieldSchemaController* m_schemas = nullptr;

    // Settings persistence
    void saveSettings();
    void loadSettings();
    void addToRecentFiles(const QString& filePath);
    // Запустить скан каталога и показать панель Directory Scanner.
    void scanDirectory(const QString& dirPath);
    // zip и tar (F-2, шаги 4–5): в Directory Scanner извлечённым — из диалога Open,
    // броска, командной строки, второго экземпляра и недавних.
    void scanArchive(const QString& archivePath);
    // Архивы (isScannerArchive) — из списка в сканер: первый показан,
    // остальные названы пропущенными; в списке остаются файлы.
    void takeArchivesToScanner(QStringList& files);
    // Архив с набором файлов: по имени (OpenRouting::isArchiveName) или по
    // содержимому (ArchiveFormats::detect: zip, tar, gzip с tar внутри).
    static bool isScannerArchive(const QString& path);
    void updateRecentFilesMenu();

    // Auto-reload support
    QTimer*       m_autoReloadTimer = nullptr;
    QToolButton*  m_reloadButton    = nullptr;  // toolbar button (icon + checkable)
    void applyAutoReloadSettings();
    // Монохромные иконки тулбаров в цвет текста текущей палитры и цветные
    // точки кнопок уровней (при смене темы — заново).
    void refreshToolIcons();
    // Стартовый экран виден, пока нет ни одной вкладки.
    void updateWelcomeVisibility();
    // Пункт «Show in Full Log» / «Return to Filtered View» — по активной вкладке.
    void updateFullLogAction();
    void clearRecentFiles();
    // Размер шрифта лога: steps > 0 крупнее, < 0 мельче, 0 — по умолчанию.
    void changeFontSize(int steps);
    // Снять фильтр уровней / все фильтры (уровни, время, текст) с активной вкладки.
    void showAllLevels();
    void resetAllFiltersOnActiveView();
    // Поля From/To дока Time Filter: применённый фильтр активной вкладки
    // либо весь диапазон её лога (а не «вчера–сегодня»).
    void seedTimeFilterEditors();
    void updateTimeFilterInfo();
    void syncPanelAppliedState(bool resetBaseline = true);
    // Подпись списка результатов панели Search: статус контроллера + как
    // начать поиск.
    void updateSearchResultsStatus();
    void updateAutoReloadTimer();   // start/stop timer based on active per-tab flags
    // Atomic operation: update the flag on a tab, sync the button, update the timer.
    void setTabAutoReload(LogViewWidget* view, bool enabled);
    // Sync button checked-state to whatever m_activeLogView says (or false if none).
    void syncReloadButton();

    // Configurable keyboard shortcuts.
    // Maps a ShortcutManager command id to the QAction it drives, so that
    // applyShortcuts() can (re)assign sequences whenever the user edits them.
    QHash<QString, QAction*> m_shortcutActions;
    void registerShortcutActions();   // populate m_shortcutActions
    void applyShortcuts();            // assign sequences from ShortcutManager

    // Builds the file dialog filter string ("Log files (*.log *.txt);;All files (*)")
    // from the shared scan-extension list so Open and Save use the same set.
    // forOpen — с *.gz и *.zip (Open); Save View As пишет только текст.
    QString logFileDialogFilter(bool forOpen = true) const;

    // ---- Help menu -------------------------------------------------------
    // Встроенная справка (docs/help_*.md из ресурсов), About и проверка
    // обновлений. Тихая проверка запускается при старте не чаще раза в
    // неделю; ручная (из меню) всегда показывает результат диалогом.
    void setupHelpMenu();
    void showHelp();
    void showAbout();
    void checkForUpdates(bool interactive);
    QDialog*       m_helpDialog = nullptr;
    UpdateChecker* m_updateChecker = nullptr;
    bool           m_updateCheckInteractive = false;

    // Дефолтная раскладка панелей: правые — одной вкладочной группой,
    // таймлайн и результаты поиска — снизу во всю ширину, всё скрыто.
    // Применяется при первом запуске (нет сохранённого состояния окна)
    // и по команде View → Reset Panel Layout.
    void applyDefaultPanelLayout();

    // Setup methods
    void setupStatusBar();
    void setupTimeFilterDockContents(); // New method to set up the new dock
    void setupTextFilterDockContents();
    // Переключатель дока — в подменю View → Panels (U-43): перед `before`,
    // без него — к остальным переключателям, над Reset Panel Layout.
    void addPanelToggle(QAction* toggle, const QString& shortcutId, QAction* before = nullptr);
    void setupRowMarkerDock();          // Док Row Highlighters
    void setupTimelineDock();           // Док Timeline (гистограмма по времени)
    void setupSearchDock();             // Док Search: запрос + результаты
    void setupEntryDetailsDock();       // Док Entry Details (текущая запись целиком)
    void setupStatisticsDock();         // Док Statistics (сводка по документу)
    void setupPatternsDock();           // Док Patterns (шаблоны сообщений, F-15)
    void setupBookmarksDock();          // Док Bookmarks (закладки активной вкладки)
    // Строка статуса: итог перехода F8 / F2 (пустой текст — убрать своё).
    void showJumpStatus(const QString& text);
    void setupFilterStatusToolbar();    // Тулбар «Filters» (индикаторы-кнопки фильтров)
    void setupDirectoryScanner();
    void setupFieldVisibilityDock();    // New: Log Fields panel

    // Helper methods
    void connectToLogView(LogViewWidget* logView);
    void disconnectFromLogView(LogViewWidget* logView);
    void updateStatusBarDefaultText();
    void updateLogLevelFilterButtons();
    void updateFilterStatusButtons();
    // Только чипы тулбара Filters (U-46): на каждое изменение чисел вкладки.
    void updateFilterChips();
    // Чип фильтра: открыть и подсветить панель-виновника / снять фильтр.
    void openFilterPanel(FilterSummary::Kind kind);
    void clearFilter(FilterSummary::Kind kind);
    void setFilterLogLvl(LogLevel level, bool add);
    // Жест кнопки уровня с модификатором (U-60): один setLogLevelFilter.
    void applyLevelGesture(LogLevel level, LevelButtons::Gesture gesture);

    // Factory: creates a LogViewWidget with current global settings pre-applied
    LogViewWidget* createLogViewWidget();

    // ---- Управление вкладками ------------------------------------------------
    // Закрыть одну вкладку: отсоединить её view, снять со стека, удалить и
    // обновить таймер авто-перезагрузки / статусбар. Общий путь для крестика,
    // средней кнопки мыши и пунктов контекстного меню.
    void closeTab(int index, bool remember = true); // remember — в стек Ctrl+Shift+T
    void closeOtherTabs(int keepIndex);   // закрыть все, кроме keepIndex
    void closeTabsToRight(int index);     // закрыть вкладки правее index
    void closeAllTabs();
    // Слить файлы вкладки fromIndex в toIndex и закрыть источник (D&D-объединение).
    void mergeTabs(int fromIndex, int toIndex);
    // Слить в keepIndex файлы всех остальных вкладок и закрыть их.
    void mergeAllTabsInto(int keepIndex);
    // Показать файл вкладки в системном файловом менеджере (Explorer /select).
    void revealTabFile(int index);
    // Скопировать в буфер обмена полный путь(и) файлов вкладки.
    void copyTabPath(int index);
    // Пересчитать заголовок и подсказку вкладки по её текущему списку файлов.
    void updateTabLabel(LogViewWidget* view);
    // Построить и показать контекстное меню заголовка вкладки index.
    void onTabContextMenu(int index, const QPoint& globalPos);
    // Своё имя вкладки (U-64): правка на месте и применение нового имени.
    void beginRenameTab(int index);
    void onTabRenamed(int index, const QString& newTitle);
    // Переход к тому же времени в другой вкладке (U-26).
    QVector<LogListView::SameTimeTabTarget> sameTimeTargetsFor(LogViewWidget* exclude) const;
    void jumpToSameTimeInTab(LogViewWidget* sourceView, LogViewWidget* targetView,
                             const QDateTime& time, int sourceRow);
    // Применить набор правил из конструктора фильтров (+ inline-подсветку
    // совпадений) к АКТИВНОЙ вкладке. Остальные документы не трогаются —
    // у каждой вкладки свой применённый набор.
    void applyTextFiltersToActiveView();
    // ---- Панель Search (неразрушающий поиск) -------------------------------
    // Поиск правилами панели Search по видимому набору активной вкладки и
    // подсветка совпадений. Без запущенного пользователем поиска
    // (m_searchRequested) — ничего не делает.
    void runSearchIntoResults();
    // Опустошить выдачу (модель + подпись). Запрос и флаг m_searchRequested
    // не трогает: так останавливают воркеры перед сменой схемы полей.
    void clearSearchResults();
    // Подсветка совпадений в основном view вкладки: правила её фильтра
    // (галочка Highlight панели Text Filters) плюс, у активной вкладки,
    // идущий поиск (галочка Highlight панели Search).
    void refreshMainViewHighlights(LogViewWidget* view);
    // Клик/навигация по строке в панели результатов → прыжок в основном view.
    // Панель Search видима: только тогда выдача держится актуальной полными
    // перезапусками поиска (см. SearchResultsController).
    bool searchResultsLive() const;
    // Применить row-маркеры к активной вкладке.
    void applyRowMarkersToActiveView();
    // Синхронизировать список колонок конструктора фильтров с активной
    // схемой Log Fields и состоянием галочки "Show selected fields only".
    void updateFilterPanelFieldNames();
    // Док Log Fields по состоянию FieldSchemaController.
    void syncSchemaCombo();
    void syncFieldControls();
    void syncKeyControls();    // ключи JSON-файла (F-17, шаг 8)
    QStringList checkedFieldNames() const;

};

#endif // MAINWINDOW_H
