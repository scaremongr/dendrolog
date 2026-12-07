#ifndef RESIDENTLOGSTORE_H
#define RESIDENTLOGSTORE_H

#include "logstore.h"
#include <QFuture>
#include <QSet>
#include <atomic>

// ============================================================================
// ResidentLogStore — прежнее резидентное хранилище LogModel, перенесённое за
// интерфейс LogStore БЕЗ изменения поведения: два вектора shared_ptr
// (все записи + видимые), синхронный фильтр до порога и фоновый джоб выше,
// слияние отсортированных батчей без reset модели.
// ============================================================================
class FieldRecordCursor;

class ResidentLogStore final : public LogStore {
public:
    explicit ResidentLogStore(LogModel& model) : LogStore(model) {}
    // Search base, shared by COW; applyFilter publishes the matching rows.
    ResidentLogStore(LogModel& model, const QVector<std::shared_ptr<LogEntry>>& entries)
        : LogStore(model), m_allEntries(entries) { recountFileLines(); }

    Backend backend() const override { return Backend::Resident; }

    // ---- Виртуальный интерфейс чтения -----------------------------------------
    qint64 allCount() const override { return m_allEntries.size(); }
    int visibleCount() const override { return int(m_filteredEntries.size()); }
    int uniqueSourceFileCount() const override;
    QVector<FileLines> fileLineCounts() const override { return m_fileLines; }
    std::shared_ptr<LogEntry> entryAt(int visibleRow) const override;
    LogEntryMeta visibleMetaAt(int row) const override;
    QDateTime visibleTimestampAt(int row) const override;
    LogLevel visibleLevelAt(int row) const override;
    QString messageAt(int visibleRow) const override;
    int rawTextLengthAt(int visibleRow) const override;
    AnsiStyles ansiStylesAt(int visibleRow) const override;
    bool isNewAt(int visibleRow) const override;
    int firstVisibleRowAtOrAfter(const QDateTime& t) const override;
    QPair<QDateTime, QDateTime> fullTimeRange() const override;
    QStringList sampleMessages(int maxCount) const override;
    QVector<std::shared_ptr<LogEntry>> logicalRecordLines(
        const std::shared_ptr<LogEntry>& line, int maxLines) const override;
    int rowForEntry(int logicalEntryId, const LogFile* sourceFile) const override;
    int nearestVisibleRow(int logicalEntryId, const LogFile* sourceFile) const override;
    int placeAmongVisible(int logicalEntryId, const LogFile* sourceFile,
                          bool* visible = nullptr) const override;
    int nearestVisibleRowForLine(qint64 lineNumber, const LogFile* sourceFile) const override;
    RecordKey keyAt(int visibleRow) const override;
    int rowForKey(const RecordKey& key) const override;
    int nearestRowForKey(const RecordKey& key) const override;
    std::shared_ptr<LogEntry> entryForKey(const RecordKey& key) const override;
    LogScanSnapshot scanSnapshot(bool filteredOnly) const override;
    void applyFilter() override;
    void cancelPendingFilter(bool wait) override;
    void reapplyFilterIfStale() override;
    bool isFiltering() const override { return m_filterJobActive || m_batchJobs > 0; }

    // Живая поисковая база: строки source [first, last] стали видимыми —
    // слить их и проверить запросом только их (как батч mergeEntries).
    bool appendSearchRows(const ResidentLogStore& source, int first, int last);

    // ---- Резидентные мутации (вызываются фасадом LogModel) ----------------------
    void setEntries(const QVector<std::shared_ptr<LogEntry>>& entries);
    void appendEntries(const QVector<std::shared_ptr<LogEntry>>& entries);
    void mergeEntries(const QVector<std::shared_ptr<LogEntry>>& sortedBatch);
    void removeEntriesForFile(const QString& filePath);
    // Записи файла заменяются перечитанными (смена кодировки, F-1) под ОДНИМ
    // reset: view возвращается к якорю-записи (id записи + файл — у
    // перечитанных те же), а не теряет позицию между удалением и вставкой.
    // sortedEntries отсортированы logEntryPtrLess.
    void replaceEntriesForFile(const QString& filePath,
                               const QVector<std::shared_ptr<LogEntry>>& sortedEntries);
    // Убрать одну запись (предварительную строку хвоста перед её
    // перечитыванием) без reset: видимая строка удаляется rowsRemoved.
    void removeEntry(const std::shared_ptr<LogEntry>& entry);

    // Прямой доступ для посева результатов поиска — только внутри слоя
    // хранения/фасада.
    const QVector<std::shared_ptr<LogEntry>>& allEntries() const { return m_allEntries; }
    // Записи файла с номерами строк из sortedLines (по возрастанию), видимые и
    // скрытые. Один линейный проход по всем записям — O(N log K): строки
    // резидентного бэкенда по номеру не индексированы (плотную таблицу дизайн
    // R-1 отверг). Только поздние запросы RecordLocator — редкий путь.
    QVector<std::shared_ptr<LogEntry>> entriesAtLines(const LogFile* file,
                                                      const QVector<qint64>& sortedLines) const;
    const QVector<std::shared_ptr<LogEntry>>& visibleEntries() const { return m_filteredEntries; }

private:
    // Позиция ключа в списке list (m_allEntries или m_filteredEntries):
    // lower_bound по ключу сортировки; *exact — на ней стоит строка ключа.
    static int lowerBoundForKey(const QVector<std::shared_ptr<LogEntry>>& list,
                                const RecordKey& key, bool* exact);
    bool passesFilters(const std::shared_ptr<LogEntry>& entry, FieldRecordCursor* record) const;
    void rebuildFilteredEntries();
    void mergeSortedBatch(const QVector<std::shared_ptr<LogEntry>>& sortedBatch);
    void insertFilteredSorted(const QVector<std::shared_ptr<LogEntry>>& passing);
    void startFilterJob();

    QVector<std::shared_ptr<LogEntry>> m_allEntries;
    QVector<std::shared_ptr<LogEntry>> m_filteredEntries;

    // Строк каждого файла (U-23) в порядке появления файла: ведётся при
    // вставке и удалении записей — O(батча); uniqueSourceFileCount и
    // fileLineCounts — O(числа файлов), а не проход по всем записям.
    QVector<FileLines> m_fileLines;
    void countFileLines(const QVector<std::shared_ptr<LogEntry>>& entries, int sign);
    void zeroFileLines(const QString& filePath);
    void recountFileLines();
    // Скрытые файлы (U-23) указателями, кэш по поколению набора в модели.
    const QSet<const LogFile*>& hiddenFilePtrs() const;
    mutable QSet<const LogFile*> m_hiddenPtrs;
    mutable int m_hiddenPtrsGeneration = -1;
    mutable int m_hiddenPtrsFiles = -1;

    // Записи из последнего батча appendEntries() — подсвечиваются зелёным
    // маркером в гаттере (IsNewRole). Идентичность — по адресу LogEntry:
    // logicalEntryId уникален только внутри одного файла.
    QSet<const LogEntry*> m_newEntries;

    // ---- Фоновая фильтрация (см. комментарий в logmodel.h истории) -------------
    // До порога фильтр применяется синхронно; выше — в пуле потоков со
    // снапшотами данных и настроек, поколением и cancel-флагом.
    static constexpr int kAsyncFilterThreshold = 100000;
    int m_filterGeneration = 0;
    bool m_filterJobActive = false;
    bool m_filteredListStale = false;
    std::shared_ptr<std::atomic_bool> m_filterJobCancel;
    QFuture<QVector<std::shared_ptr<LogEntry>>> m_filterJobFuture;
    // Фоновый фильтр дописанной порции (F-17, шаг 6: правила по полю при
    // схеме с Background-извлекателем на GUI-потоке не решаются): только
    // строки порции, итог — вставками. Отменяются вместе с полным джобом
    // (поколение, cancel-флаг).
    void startBatchFilterJob(const QVector<std::shared_ptr<LogEntry>>& sortedBatch);
    void insertPassing(const QVector<std::shared_ptr<LogEntry>>& passing);
    int m_batchJobs = 0;
    std::shared_ptr<std::atomic_bool> m_batchJobCancel;
    QVector<QFuture<QVector<std::shared_ptr<LogEntry>>>> m_batchJobFutures;
    // Живучесть store для колбэков watcher'ов: при смене бэкенда (store
    // умирает раньше модели) отложенный finished не должен трогать память.
    std::shared_ptr<int> m_aliveGuard = std::make_shared<int>(0);
};

#endif // RESIDENTLOGSTORE_H
