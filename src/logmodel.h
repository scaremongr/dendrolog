#ifndef LOGMODEL_H
#define LOGMODEL_H

#include "logentry.h"
#include "fieldlayout.h"
#include "fieldsource.h"
#include "logscan.h"
#include "recordid.h"
#include "filterruleset.h"
#include "textmatchhighlighter.h"
#include <QAbstractListModel>
#include <QPointer>
#include <QColor>
#include <QDateTime>
#include <QHash>
#include <QSet>
#include <memory>

class BookmarkStore;
class NavHistory;
class RecordLocator;
class LogStore;
class ResidentLogStore;
class IndexedLogStore;

// ============================================================================
// LogModel — фасад QAbstractListModel над хранилищем записей (LogStore).
// Сам держит только презентационное состояние (настройки фильтров, выбор
// полей, маркеры, цвета файлов); данные и фильтрация живут в бэкенде:
//   • ResidentLogStore — прежний резидентный путь (по умолчанию);
//   • IndexedLogStore — блочный индекс для очень больших файлов.
// Вся сигнальная хореография (beginInsertRows/reset/modelFiltered) остаётся
// на GUI-потоке; store дёргает её через дружественный доступ.
// ============================================================================
class LogModel : public QAbstractListModel {
    Q_OBJECT

public:
    explicit LogModel(QObject* parent = nullptr);
    ~LogModel() override;

    // ---- Мутации резидентного бэкенда (путь LogParser) -----------------------
    void setEntries(const QVector<std::shared_ptr<LogEntry>>& entries);
    // Обновление без reset модели для tail-догрузки (auto-reload): сливает батч
    // в данные (как mergeEntries) и помечает его записи «новыми» — IsNewRole,
    // зелёный маркер в гаттере. Сортировка батча не требуется.
    void appendEntries(const QVector<std::shared_ptr<LogEntry>>& entries);
    // Слияние отсортированного батча в отсортированный список БЕЗ reset модели:
    // видимые строки вставляются через beginInsertRows, поэтому выделение и
    // позиция скролла сохраняются самим view. Записи могут вставать в середину
    // (слияние нескольких файлов по времени). Батч должен быть отсортирован
    // компаратором logEntryPtrLess.
    void mergeEntries(const QVector<std::shared_ptr<LogEntry>>& sortedBatch);
    // Drop every entry sourced from `filePath` and reset the view.
    void removeEntriesForFile(const QString& filePath);
    // Записи файла — перечитанными (смена кодировки резидентного файла, F-1)
    // под одним reset; позицию и выделение view возвращает по якорю-записи.
    // Закладки не сбрасываются: ключи строк те же. Resident backend only.
    void replaceEntriesForFile(const QString& filePath,
                               const QVector<std::shared_ptr<LogEntry>>& sortedEntries);
    // Drop one entry without a reset (a provisional tail line about to be
    // read again). Resident backend only.
    void removeEntry(const std::shared_ptr<LogEntry>& entry);

    // ---- Доступ к данным (шов хранилища) --------------------------------------
    // Запись видимой (отфильтрованной) строки; nullptr при выходе за границы.
    std::shared_ptr<LogEntry> entryAt(int visibleRow) const;

    // Идентичность записи видимой строки: пара (logicalEntryId, sourceFile) —
    // id уникален только внутри одного файла. Вне границ — {-1, nullptr}.
    struct EntryKey {
        int logicalEntryId = -1;
        const LogFile* sourceFile = nullptr;
    };
    EntryKey keyForRow(int visibleRow) const;

    // Метаданные видимой строки без обращения к тексту; O(1).
    LogEntryMeta visibleMetaAt(int row) const;
    QDateTime visibleTimestampAt(int row) const;
    LogLevel visibleLevelAt(int row) const;

    // Первая видимая строка с timestamp >= t (список отсортирован по времени,
    // строки без валидной метки — в конце). Может вернуть rowCount().
    int firstVisibleRowAtOrAfter(const QDateTime& t) const;

    // Диапазон валидных таймстампов по ВСЕМ записям (не только видимым).
    QPair<QDateTime, QDateTime> fullTimeRange() const;

    // Число ВСЕХ строк документа, до фильтров (rowCount() — видимые). O(1).
    qint64 totalLineCount() const;

    // Первые maxCount непустых строк лога — сэмплы для эвристики схемы.
    QStringList sampleMessages(int maxCount) const;

    // Сырой текст видимой строки (прокси к LogStore::messageAt).
    QString messageAt(int visibleRow) const;

    // Все строки логической записи, которой принадлежит line (включая её саму).
    QVector<std::shared_ptr<LogEntry>> logicalRecordLines(
        const std::shared_ptr<LogEntry>& line, int maxLines = 2000) const;

    // Search ALL currently visible source rows, preserving its storage backend.
    // Indexed text stays on disk; results are published by the background filter.
    // Replaces any previous request; source must be a different model.
    void searchVisible(const LogModel& source, const FilterRuleSet& rules);
    // Discard data and any pending results, returning to an empty resident store.
    // Waits for a resident worker: it may share entries with a source document.
    void clear();
    // Keep searchVisible results current as the source changes, without
    // searching it all again: source rows [first, last] became visible (tail
    // append, incremental filter), or the text of a visible source row changed
    // (a tail line without '\n' was reindexed). Only those rows are checked and
    // results grow by row insertions. false — a new searchVisible is needed
    // (backend, row order or file set of the source changed, or no search).
    bool appendSearchRows(const LogModel& source, int first, int last);
    bool refreshSearchRow(const LogModel& source, int row);

    // Снапшот для последовательного скана в воркере (статистика, таймлайн).
    LogScanSnapshot scanSnapshot(bool filteredOnly) const;

    // Все записи резидентного бэкенда (тесты, редкие проходы). Записи
    // неизменяемы после публикации. Только для резидентного бэкенда.
    QVector<std::shared_ptr<LogEntry>> residentEntries() const;

    // ---- Бэкенды ---------------------------------------------------------------
    // Резидентный (по умолчанию) или индексный (очень большие файлы).
    bool isIndexedBackend() const;
    // Заменить хранилище индексным (данные текущего отбрасываются — вкладка
    // перезагружает файлы через LogIndexer). Возвращает store для привязки
    // файлов; повторный вызов возвращает существующий.
    IndexedLogStore* convertToIndexedBackend();
    // Текущий индексный бэкенд; nullptr для резидентного.
    IndexedLogStore* indexedOrNull() const;
    // Вернуться к резидентному хранилищу (fallback UTF-16/32: индексный
    // бэкенд не декодирует эти кодировки). Данные отбрасываются — файл
    // перечитывается через LogParser.
    void convertToResidentBackend();
    // --------------------------------------------------------------------------

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;

    // Длина текста, который вернёт DisplayRole для строки row, БЕЗ построения
    // самой строки. Для индексного бэкенда — оценка по байтовой длине (view
    // уточняет высоты лениво при отрисовке).
    int displayTextLength(int row) const;

    enum Roles {
        // Файл строки: quintptr указателя LogFile (visibleMetaAt, O(1) на обоих
        // бэкендах). Метку и цвет view берёт у labeledFile (U-23).
        SourceFileRole = Qt::UserRole + 1,
        // true для записей из последнего батча appendEntries(); подсветка живёт
        // до следующего батча или до полного reset.
        IsNewRole,
        // Цвет фона строки от недеструктивного row-маркера (Row Highlighters).
        RowMarkerColorRole,
        // bool: на строке стоит закладка (BookmarkStore::isBookmarkedRow, O(1)).
        BookmarkRole,
        // AnsiStyles (F-3): спаны цвета ANSI в координатах DisplayRole.
        // Невалидно — у строки нет кодов или показан не сырой текст строки
        // (выбранные колонки полей): позиции бы не совпали.
        AnsiStyleRole,
        // Не данные, а метка в списке ролей dataChanged (F-17, шаг 6): поля
        // строк пришли из фона (FieldSource::fieldsReady). Вместе с ней —
        // DisplayRole и AnsiStyleRole; view обновляет строки, держа на месте
        // выбранную (или верхнюю) строку — LogListView::onFieldsArrived.
        FieldsReadyRole
    };

    // Закладки вкладки (R-2). Живут вместе с моделью: переживают фильтр,
    // перезагрузку файла и конверсию бэкенда.
    BookmarkStore& bookmarks() const { return *m_bookmarks; }
    // Отметка закладки на видимой строке изменилась (зовёт BookmarkStore):
    // dataChanged только с BookmarkRole — view перерисовывает без сброса кэшей.
    void notifyBookmarkRow(int row);
    // История переходов вкладки (R-7, Alt+← / Alt+→). Пишет её
    // LogListView::goToRow; живёт вместе с моделью, на диск не пишется.
    // Создаётся при первом обращении.
    NavHistory& navHistory() const;
    // Разрешение сохранённых идентификаторов строк в ключи (R-1, шаг 3).
    // Питают его вкладка и тестовая обвязка (порции, конец прохода); сброс
    // строк (invalidateFileRows, конверсия, clear) модель передаёт сама.
    RecordLocator& recordLocator() const { return *m_locator; }
    // Строки файла сброшены вкладкой мимо модели (индексный сброс файла,
    // полная перезагрузка): закладки и история сверят строки заново.
    void invalidateFileRows(const QString& filePath);

    // ---- Dynamic field-visibility control -----------------------------------
    // Колонки вкладки (F-5): раскладка FieldLayout — объединение колонок схем
    // её файлов; поля записей лежат в этих индексах.
    void setAvailableFields(const QStringList& fieldNames);
    QStringList availableFields() const { return m_availableFieldNames; }
    void setFieldDisplaySelection(bool enabled, const QVector<int>& visibleIndexes);
    bool fieldDisplayFilterEnabled() const noexcept { return m_fieldFilterEnabled; }
    QVector<int> visibleFieldIndexes() const { return m_visibleFieldIndexes; }
    /// Force a display refresh without changing the schema or selection.
    void refreshDisplay();

    // Схемы файлов вкладки (F-5, PR 2): своя у файла или общая; nullptr —
    // у файла нет схемы. Модель — единственный владелец во вкладке: её
    // FieldSource (F-17, шаг 3) отдаёт поля строк показу (fieldsFor, кэш) и
    // воркерам (scanner — снимок схем: фильтр, Save View As, поиск). Записи
    // полей не хранят, поэтому смена схем — O(1): поколение источника, кэш
    // пуст, перерисовка видимого (dataChanged); правила по полю, если
    // применены, — перефильтрация (у того, кто их применил).
    void setFileSchemas(const FileSchemaSet& schemas);
    void setFileSchema(const QString& filePath, FileSchemaPtr schema);
    const FileSchemaSet& fileSchemas() const noexcept { return m_fileSchemas; }
    FileSchemaPtr fileSchemaFor(const QString& filePath) const
    {
        return m_fileSchemas.forPath(filePath);
    }
    // Источник полей вкладки (F-17, шаг 3).
    FieldSource& fieldSource() const { return *m_fieldSource; }
    // Поля строки для показа (GUI-поток, через кэш FieldSource); пусто —
    // у файла нет схемы, строка не принята или поля ещё считаются в фоне
    // (Background-извлекатель, шаг 6: показ — сырой текст, по готовности —
    // dataChanged с FieldsReadyRole).
    LogEntryFields fieldsOf(const LogEntry& entry) const;
    // То же с состоянием (Pending — считаются в фоне): Entry Details.
    FieldLookup fieldLookupOf(const LogEntry& entry) const;
    // Правила фильтра по полю есть, а у схемы вкладки Background-извлекатель
    // (F-17, шаг 6): фильтр — только в воркере, на GUI-потоке поля не
    // считаются (синхронный резидентный путь и точечные проверки уходят в
    // фоновый джоб).
    bool fieldRulesInBackground() const;
    // -------------------------------------------------------------------------

    void setLogLevelFilter(const QSet<LogLevel>& levels);
    QSet<LogLevel> logLevelFilter() const { return m_activeLogLevels; }

    void setTimeRangeFilter(const QDateTime& start, const QDateTime& end);
    QDateTime startTimeFilter() const { return m_filterStartTime; }
    QDateTime endTimeFilter() const { return m_filterEndTime; }

    // ---- Текстовая фильтрация (Include/Exclude + AND/OR + колонки) ----------
    void setFilterRules(const FilterRuleSet& rules);
    const FilterRuleSet& filterRules() const { return m_filterRules; }
    // Уровни, время и текстовые правила разом — одна перефильтрация вместо
    // трёх (применение сохранённого состояния вкладки, R-4). rules уже
    // привязаны к схеме (bindFields).
    void setFilters(const QSet<LogLevel>& levels, const QDateTime& start,
                    const QDateTime& end, const FilterRuleSet& rules);
    // То же вместе со скрытыми файлами (показ полного лога, состояние вкладки).
    void setFilters(const QSet<LogLevel>& levels, const QDateTime& start,
                    const QDateTime& end, const FilterRuleSet& rules,
                    const QSet<QString>& hiddenFiles);
    // ---- Фильтр по файлу (U-23, часть 4) -------------------------------------
    // Пути файлов, строки которых скрыты (щелчок по чипу легенды). Настройка
    // фильтра, как уровни и время: пер-вкладочная, ставится только этим
    // сеттером и испускает filterSettingsChanged. Строка скрытого файла
    // отсекается первой, до текстовых правил (индексный — без чтения текста).
    void setHiddenFiles(const QSet<QString>& filePaths);
    const QSet<QString>& hiddenFiles() const { return m_hiddenFiles; }
    // Растёт при каждой смене набора — хранилища кэшируют по нему указатели.
    int hiddenFilesGeneration() const { return m_hiddenFilesGeneration; }
    // Есть ли фильтр, способный скрывать строки: уровни, граница времени,
    // действующие текстовые правила, скрытые файлы (маркеры строк не скрывают).
    bool hasFilters() const;

    // ---- Недеструктивные row-маркеры ----------------------------------------
    void setRowMarkers(const QVector<HighlightPattern>& markers);
    QVector<HighlightPattern> rowMarkers() const { return m_rowMarkers.patterns(); }

    // ---- Поиск записи в отфильтрованном представлении -----------------------
    int rowForEntry(int logicalEntryId, const LogFile* sourceFile) const;
    int nearestVisibleRow(int logicalEntryId, const LogFile* sourceFile) const;
    // Место записи среди видимых строк (LogStore::placeAmongVisible).
    int placeAmongVisible(int logicalEntryId, const LogFile* sourceFile,
                          bool* visible = nullptr) const;
    // Видимая строка для строки lineNumber (с 1) файла; см. LogStore.
    int nearestVisibleRowForLine(qint64 lineNumber, const LogFile* sourceFile) const;
    // «Нулевая» строка дельты времени (F-8, docs/design/F-8.md): от её
    // МОМЕНТА колонка Δ и Entry Details считают время. Хранится моментом,
    // путём файла и номером строки — переживает фильтр (скрытая работает),
    // дозапись, полную перезагрузку и конверсию бэкенда (модель та же). На
    // диск не пишется.
    struct TimeZero {
        qint64 ms = kNoTimestampMs;
        QString filePath;   // LogFile::orderKey() — у сжатого не путь копии
        qint64 line = 0;
        bool isSet() const { return hasTimestampMs(ms); }
    };
    const TimeZero& timeZero() const { return m_timeZero; }
    bool hasTimeZero() const { return m_timeZero.isSet(); }
    // Строка становится «нулевой»; false — строки нет или у неё нет метки.
    bool setTimeZero(int row);
    void clearTimeZero();
    // Повтор на «нулевой» снимает её, на другой строке — переносит.
    bool toggleTimeZero(int row);
    // Строка row — «нулевая» (тот же файл по пути и номер строки).
    bool isTimeZeroRow(int row) const;

    // Ключ строки (R-1, recordid.h): LogStore::keyAt / rowForKey /
    // nearestRowForKey.
    RecordKey keyAt(int visibleRow) const;
    int rowForKey(const RecordKey& key) const;
    int nearestRowForKey(const RecordKey& key) const;
    std::shared_ptr<LogEntry> entryForKey(const RecordKey& key) const;

    // Ближайшая видимая строка с уровнем из levels или -1 (LogStore::findRowWithLevel).
    int findRowWithLevel(LogLevelMask levels, int startRow, bool forward,
                         bool wrapAround = true) const;

    // Быстрый поиск (эталон фонового QuickSearch): ближайшая видимая строка,
    // подходящая под запрос (LogStore::findOccurrence). Next/Previous —
    // простой подстрокой.
    QModelIndex findOccurrence(const TextQuery& query, int startRow, bool forward,
                               bool wrapAround = true) const;
    QModelIndex findNextOccurrence(const QString& text, int startRow, Qt::CaseSensitivity cs, bool wrapAround = true) const;
    QModelIndex findPreviousOccurrence(const QString& text, int startRow, Qt::CaseSensitivity cs, bool wrapAround = true) const;

    // Отменяет фоновую перефильтрацию, если она идёт. wait=true — дождаться
    // фактической остановки воркера (резидентный воркер делит записи с
    // поисковой базой).
    void cancelPendingFilter(bool wait = false);
    // Перефильтровать, если отмена фонового джоба оставила видимый список
    // не соответствующим текущим настройкам фильтров.
    void reapplyFilterIfStale();
    // Фоновый фильтр в полёте: rowCount() ещё не итоговый.
    bool isFiltering() const;

    // ---- Файлы вкладки: метки и цвета (U-23) ---------------------------------
    // Файлы, у которых во вкладке есть строки, — в порядке назначения цвета
    // (порядок добавления файлов): метка FileLabels, порядковый номер цвета
    // (AppTheme::fileColor), строк во вкладке. Пересчитывается O(числа
    // файлов) на события модели; набор или метки сменились — fileSetChanged.
    struct LabeledFile {
        LogFilePtr file;
        QString label;
        int colorOrdinal = 0;
        qint64 lines = 0;
        qint64 maxLine = 0;   // наибольший номер строки файла во вкладке
    };
    const QVector<LabeledFile>& labeledFiles() const
    {
        return m_labelSource ? m_labelSource->m_labeledFiles : m_labeledFiles;
    }
    // Метки и цвета файлов — у другой модели (S-14): выдача Search берёт их у
    // вкладки-источника, иначе набор файлов её базы (только файлы с
    // совпадениями) дал бы другие метки, другую ширину колонки и не показал
    // бы колонку вовсе при совпадениях в одном файле. labeledFiles,
    // labeledFile и fileColorOrdinal отвечают за источник, его fileSetChanged /
    // fileLinesChanged пересылаются как свои. nullptr — свои.
    void setFileLabelSource(LogModel* source);
    // Закладки — у другой модели (U-19): роль BookmarkRole выдачи Search —
    // закладка строки вкладки-источника (BookmarkStore::idForKey по ключу
    // строки, O(1)); его markChanged перерисовывает свой ряд (rowForKey).
    // Свои закладки модели при этом не показываются. nullptr — свои.
    void setBookmarkSource(LogModel* source);
    LogModel* bookmarkSource() const { return m_bookmarkSource; }
    // Файл строки среди labeledFiles или nullptr. O(1).
    const LabeledFile* labeledFile(const LogFile* file) const;
    // Файл добавлен во вкладку (Q-27): номер цвета и место в легенде — по
    // порядку ДОБАВЛЕНИЯ, а не по приходу первой порции (у резидентной её
    // время решала гонка парсеров). Зовёт вкладка там, где LogFile попадает
    // в её список файлов (у сжатого — путь временной копии, до распаковки).
    // Повторный вызов и путь, уже получивший номер, ничего не меняют: номер
    // не отбирается до clear() — перечитывание, полная перезагрузка и
    // конверсия бэкенда цвет файла не меняют. Хранилища зовут то же самое
    // запасным путём (файл без регистрации — номер с первой порции).
    void registerFile(const QString& filePath) { ensureFileColor(filePath); }
    // Порядковый номер цвета файла (по пути); -1 — файла не было.
    int fileColorOrdinal(const QString& filePath) const
    {
        return m_labelSource ? m_labelSource->fileColorOrdinal(filePath)
                             : m_fileOrdinals.value(filePath, -1);
    }
    // Предел длины метки (FileLabels::kDefaultMaxChars).
    void setFileLabelMaxChars(int maxChars);
    // Ближайшая видимая строка файла после (forward) или до строки from, по
    // кругу; from вне диапазона — с начала (с конца). -1 — у файла нет
    // видимых строк. Синхронный проход по снапшоту видимых строк
    // (LogScanSnapshot::findRowOfFile) — на большой вкладке легенда ищет в
    // фоне (QuickSearch::startFile, S-14).
    int findRowOfFile(const LogFile* file, int from, bool forward) const;

    // Записей каждого уровня во ВСЕЙ вкладке (U-48: числа на кнопках
    // уровней) — сумма LogStore::FileLines::levels по файлам, правило
    // Statistics. Фильтры (уровни, время, текст, файлы) их не меняют.
    // Пересчитывается вместе с labeledFiles — O(числа файлов) на события
    // модели, без прохода по строкам; сменились — levelCountsChanged.
    const LogLevelCounts& levelCounts() const { return m_levelCounts; }

    // Строк и записей по уровням в хранилище ПРЯМО СЕЙЧАС (U-50: счёт
    // дозаписи — разность до и после порции) — O(числа файлов), без прохода
    // по строкам и без ожидания событий модели (levelCounts обновляется по
    // rowsInserted, а строки, скрытые фильтром, его не шлют).
    struct ContentTally {
        qint64 lines = 0;
        LogLevelCounts levels{};
    };
    ContentTally contentTally() const;
    // Строк файла в хранилище вкладки (до фильтров) — то, что увидит
    // снапшот, снятый сейчас (S-35: подбор схемы ждёт строк файла здесь, а
    // не по ходу загрузки). O(числа файлов).
    qint64 storedLinesOf(const LogFile* file) const;

signals:
    void modelFiltered(int totalRowsAfterFilter);
    // Набор файлов со строками или их метки сменились (U-23): view меняет
    // ширину колонки меток, легенда — чипы.
    void fileSetChanged();
    // Сменилась модель, чьи закладки показывает эта (setBookmarkSource, U-19).
    void bookmarkSourceChanged();
    // Число строк файлов могло смениться (легенда).
    void fileLinesChanged();
    // Числа записей по уровням сменились (U-48, levelCounts).
    void levelCountsChanged();
    // Настройки фильтров (уровни, время, текстовые правила) заданы заново —
    // любым из сеттеров, ДО перефильтрации. Маркеры строк сюда не входят.
    // Показ полного лога (FullLogController) по нему узнаёт о правке фильтра.
    void filterSettingsChanged();
    // «Нулевая» строка дельты времени поставлена, перенесена или снята (F-8).
    void timeZeroChanged();
    // Прогресс асинхронной фильтрации индексного бэкенда (он читает диск и
    // может занимать секунды); 100 — фильтр применён.
    void filterProgress(int progressPercentage);

private:
    // Хранилища ведут сигнальную хореографию модели и читают настройки
    // фильтров через дружественный доступ.
    friend class ResidentLogStore;
    friend class IndexedLogStore;
    // Поздний проход по резидентным записям (ResidentLogStore::entriesAtLines).
    friend class RecordLocator;

    // Текущий бэкенд как резидентный; assert при несоответствии.
    ResidentLogStore* resident() const;
    // Как resident(), но nullptr вместо assert — для мутаций, которые могут
    // прилететь от устаревшего резидентного парсера после смены бэкенда.
    ResidentLogStore* residentOrNull() const;

    void applyFilter();
    void ensureFileColor(const QString& filePath);
    void resetFileColors();
    void refreshFileSet();
    // Поля строк пришли из фона: строки → слитые диапазоны dataChanged.
    void onFieldsReady(const QVector<RecordKey>& keys);
    // Отбрасывает индексы вне диапазона схемы и дубликаты, сохраняя порядок.
    QVector<int> sanitizeFieldIndexes(const QVector<int>& indexes) const;
    // Уведомляет view о смене отображаемого текста всех строк.
    void notifyDisplayChanged();

    // Returns the message text to display for entry, applying the active field
    // selection when field filtering is enabled.
    QString formatDisplayMessage(const LogEntry& entry) const;

public:
    QString displayTextForEntry(const LogEntry& entry) const;
    // Текст строки row, как он показан СЕЙЧАС, без запроса полей у
    // FieldSource: Background-поля, которых нет в кэше, — сырой текст, и
    // строка в очередь показа не ставится (S-28, копирование фрагмента).
    QString shownTextNoRequest(int row) const;
    // The display text itself, shared with background export so a saved view
    // is exactly what the view shows. fields are spans into message.
    // schema — схема файла строки (F-5): строка, в схеме которой нет ни одной
    // выбранной колонки, показывается сырым текстом (слитая вкладка из файлов
    // с разными схемами). nullptr — правило не действует.
    static QString formatDisplayText(const QString& message, const LogEntryFields& fields,
                                     bool fieldsShown, const QVector<int>& visibleIndexes,
                                     const FileSchema* schema = nullptr);

private:

    std::unique_ptr<LogStore> m_store;

    QSet<LogLevel> m_activeLogLevels;
    QSet<QString> m_hiddenFiles;
    int m_hiddenFilesGeneration = 0;
    QDateTime m_filterStartTime;
    QDateTime m_filterEndTime;
    FilterRuleSet m_filterRules;
    TextMatchHighlighter m_rowMarkers;

    // Порядковый номер цвета файла (по пути) в порядке назначения; цвет —
    // AppTheme::fileColor(ordinal): модель — ядро, темы не знает.
    QHash<QString, int> m_fileOrdinals;
    int m_nextColorIndex;
    QVector<LabeledFile> m_labeledFiles;
    LogLevelCounts m_levelCounts{};
    QHash<const LogFile*, int> m_labeledIndex;
    int m_fileLabelMaxChars = 16;
    QPointer<LogModel> m_labelSource;
    QPointer<LogModel> m_bookmarkSource;
    QMetaObject::Connection m_bookmarkSourceConnection;
    QVector<QMetaObject::Connection> m_labelSourceConnections;

    QStringList m_availableFieldNames;
    QVector<int> m_visibleFieldIndexes;
    FileSchemaSet m_fileSchemas;
    bool m_fieldFilterEnabled = false;

    FieldSource* m_fieldSource = nullptr; // child QObject (F-17, шаг 3)

    TimeZero m_timeZero;                  // F-8
    RecordLocator* m_locator = nullptr;   // child QObject
    BookmarkStore* m_bookmarks = nullptr; // child QObject
    mutable NavHistory* m_navHistory = nullptr; // child QObject, лениво
};

#endif // LOGMODEL_H
