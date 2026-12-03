#pragma once

#include <QPointer>
#include <QVector>
#include <QFrame>
#include <QWidget>

class QMenu;

class LogModel;
class LogListView;
class QuickSearch;
struct LogFile;

// ============================================================================
// FileLegend — легенда файлов слитой вкладки над логом (U-23, часть 2).
//
// Строка чипов «цвет + имя файла + число строк» в порядке добавления файлов
// (LogModel::labeledFiles); не помещается в ширину — переносится. Видна в
// режимах меток Name и Color Only, когда у вкладки два файла и больше
// (shouldShow; ставит и прячет её вкладка — LogViewWidget). Число строк — у
// хранилища за O(1) на файл, обновляется на события модели без прохода по
// строкам; больше 99 999 — сокращённо, точное — в подсказке вместе с путём.
// Число — всегда «всего», при любых фильтрах (и у скрытого файла), и стоит
// в поле постоянной ширины: чипы не меняют размер и легенда не «скачет».
// Контекстное меню чипа: следующая / предыдущая строка файла (от выбранной
// строки, через LogListView::goToRow — в историю переходов), Copy Path,
// Show in Folder, ниже — пункты служебных колонок (U-44). Строка файла ищется по снапшоту видимых строк
// (LogScanSnapshot::findRowOfFile): до fileJumpSyncRows видимых строк —
// сразу, больше — в пуле (QuickSearch::startFile, S-14), как F8: на слитой
// вкладке в сотни миллионов строк проход на GUI-потоке был бы фризом.
// Фоновый поиск уступает пользователю (действие во view после старта —
// результат отброшен); модель перестроилась посреди поиска, а пользователь
// ничего не делал — поиск заново от того же выбора, как у F3 (у загружающейся
// слитой индексной вкладки reset на каждый батч). Ход и «строк нет» —
// statusMessage. Цвета — AppTheme::fileColor, как у полос строк.
//
// Десятки файлов (U-58): легенда не выше kMaxRows рядов. Помещаются все —
// вид прежний; нет — первые по порядку чипы, сколько влезает, и последним
// чип переполнения «+N more ▾» (скрытые фильтром среди не показанных —
// «· K hidden»: фильтр не прячется). Ширина чипа переполнения — под самое
// длинное число этого набора файлов, так что раскладка, как и прежде,
// зависит только от ширины, набора файлов и шрифта: дозапись её не трогает
// (fileLinesChanged — только числа, O(файлов) без раскладки). Щелчок по
// нему — FileListPopup: все файлы списком с фильтром по имени.
// ============================================================================
class FileListPopup;

class FileLegend : public QWidget {
    Q_OBJECT
public:
    static constexpr int kMaxRows = 2;

    explicit FileLegend(QWidget* parent = nullptr);
    ~FileLegend() override;

    void setModel(LogModel* model);
    void setView(LogListView* view) { m_view = view; }

    // Режим меток и число файлов позволяют легенду.
    bool shouldShow() const;
    int chipCount() const { return int(m_chips.size()); }
    // Чип i: экранный прямоугольник, текст (имя и число), файл.
    QRect chipRect(int i) const;
    QString chipText(int i) const;
    const LogFile* chipFile(int i) const;
    int chipAt(const QPoint& pos) const;
    // Действия контекстного меню (тестам — без меню). true — перешли
    // (синхронный путь) или поиск ушёл в фон (isFileJumpRunning).
    bool goToFileLine(int chip, bool forward);
    bool isFileJumpRunning() const;
    void cancelFileJump();
    // Порог синхронного поиска строки файла (видимых строк; тестам — 0).
    void setFileJumpSyncRows(int rows) { m_fileJumpSyncRows = rows; }
    // Фильтр по файлу (U-23, часть 4) — то же, что щелчок по чипу: скрыть
    // или вернуть файл; only (Ctrl+щелчок) — оставить только этот файл,
    // повторно — вернуть все. Последний видимый файл не скрывается; false —
    // ничего не изменилось.
    bool toggleFile(int chip, bool only);
    bool isChipHidden(int chip) const;
    // Контекстное меню в точке (без показа — тестам; владелец — вызывающий):
    // над чипом — переходы к строкам файла, путь, папка; всегда — пункты
    // служебных колонок (U-44, LogListView::addColumnActions).
    QMenu* createContextMenu(const QPoint& pos);
    // Меню файла chip (без показа; родитель — parent): то же, что у чипа.
    QMenu* createChipMenu(int chip, QWidget* parent);

    // Переполнение (U-58). Показаны первые shownChipCount() чипов (у
    // остальных chipRect пуст); overflowCount() — сколько не показано,
    // overflowRect() — чип «+N more» (пуст, если все показаны),
    // overflowText() — его текст.
    int shownChipCount() const { return m_shown; }
    int overflowCount() const { return int(m_chips.size()) - m_shown; }
    QRect overflowRect() const { return m_moreRect; }
    QString overflowText() const;
    // Список всех файлов — то же, что щелчок по «+N more»; fileList() —
    // открытый список или nullptr.
    FileListPopup* openFileList();
    FileListPopup* fileList() const;
    // Снять фильтр по файлу («Show All Files» списка); false — нечего снимать.
    bool showAllFiles();

    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    // Набор чипов или их размер сменился: вкладке — показать или спрятать.
    void visibilityWanted(bool show);
    // Сообщение для строки статуса: ход фонового поиска, у файла нет
    // видимых строк.
    void statusMessage(const QString& text);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    bool event(QEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    friend class FileListPopup;
    struct Chip {
        const LogFile* file = nullptr;
        QString name;
        QString count;          // строк файла во вкладке (от фильтров не зависит)
        QString path;           // показывать (displayPath)
        QString filePath;       // ключ фильтра по файлу (LogModel::hiddenFiles)
        qint64 lines = 0;
        int colorOrdinal = 0;
        int nameWidth = 0;      // ширина имени шрифтом виджета (раскладка — O(файлов))
        QRect rect;             // пуст — чип не показан (переполнение)
    };
    // Итог раскладки по ширине.
    struct Layout {
        int height = 0;
        int shown = 0;
        QRect more;
    };
    void rebuild();
    void relayout();
    void updateCounts();
    void onFilterChanged();
    void measureNames();
    QString countText(const Chip& chip) const;
    // Раскладка чипов по ширине width (rect у chips, если не nullptr).
    Layout layoutChips(int width, QVector<Chip>* chips) const;
    int chipWidth(const Chip& chip) const;
    int countFieldWidth() const;
    int overflowWidth() const;
    int hiddenAmongOverflow() const;

    QPointer<LogModel> m_model;
    QPointer<LogListView> m_view;
    QVector<Chip> m_chips;
    int m_shown = 0;
    QRect m_moreRect;
    bool m_morePressed = false;
    QPointer<FileListPopup> m_popup;
    QMetaObject::Connection m_setConnection;
    QMetaObject::Connection m_linesConnection;
    QMetaObject::Connection m_filterConnection;
    QString m_pressedFile;   // чип под нажатием (щелчок — на том же)
    bool startFileJump(const LogFile* file, bool forward);
    void finishFileJump(int row, bool background);

    QuickSearch* m_fileJump = nullptr;
    int m_fileJumpSyncRows = 1000000;
    QString m_fileJumpName;          // имя файла идущего фонового поиска
    const LogFile* m_fileJumpFile = nullptr;   // только сравнивается, не разыменовывается
    bool m_fileJumpForward = true;
    quint64 m_fileJumpUserActions = 0;   // LogListView::userActionCount на старте
};

// ============================================================================
// FileListPopup — все файлы слитой вкладки списком (U-58): всплывает под
// чипом «+N more» легенды. Не модальное окно Qt::Popup — закрывается по Esc
// и щелчку вне его (щелчок, закрывший его, дальше не идёт). Сверху поле
// «Filter files…» (подстрока имени без учёта регистра, фокус в нём), строка
// на файл — цвет, имя, число строк, скрытый фильтром приглушён и зачёркнут,
// как чип. Щелчок по строке — FileLegend::toggleFile (Ctrl — только этот),
// список остаётся открытым; контекстное меню — меню чипа
// (FileLegend::createChipMenu); «Show All Files» — FileLegend::showAllFiles.
// Данных своих нет: строки читает у легенды (номер строки = номер чипа),
// легенда сообщает о смене набора (refresh) и чисел / фильтра (updateRows).
// Цвета — палитра при отрисовке. Можно создать без легенды-родителя (тест
// темы): parent — nullptr, легенда — legend.
// ============================================================================
class QLineEdit;
class QListView;
class QPushButton;
class QLabel;

class FileListPopup : public QFrame {
    Q_OBJECT
public:
    explicit FileListPopup(FileLegend* legend, QWidget* parent = nullptr);
    ~FileListPopup() override;

    int rowCount() const;
    int shownRowCount() const;   // после фильтра по имени
    QLineEdit* filterEdit() const { return m_filter; }
    QListView* listView() const { return m_list; }
    QPushButton* showAllButton() const { return m_showAll; }

    // Набор файлов сменился (строки заново, фильтр по имени — снова).
    void refresh();
    // Числа строк или фильтр по файлу сменились.
    void updateRows();
    // Размер по содержимому: не выше maxHeight, не шире maxWidth.
    void fitSize(int maxWidth, int maxHeight);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    class Model;
    class Delegate;
    void applyNameFilter();
    void toggleRow(int row, bool only);
    void updateFooter();

    QPointer<FileLegend> m_legend;
    Model* m_model = nullptr;
    QLineEdit* m_filter = nullptr;
    QListView* m_list = nullptr;
    QPushButton* m_showAll = nullptr;
    QLabel* m_summary = nullptr;
    int m_pressedRow = -1;
};
