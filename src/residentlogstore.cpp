#include "residentlogstore.h"

#include <QSet>
#include "logmodel.h"

#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>

// ---------------------------------------------------------------------------
// Мутации
// ---------------------------------------------------------------------------

void ResidentLogStore::appendEntries(const QVector<std::shared_ptr<LogEntry>>& entries)
{
    if (entries.isEmpty())
        return;

    // Подсветка «новых» строк переходит на этот батч: строки предыдущего
    // батча теряют зелёный маркер — перерисовываем гаттер. Пометка ставится
    // ДО вставки: view на rowsInserted уже видит строки новыми (по ним
    // считается «↓ N new lines»).
    const bool hadPrevious = !m_newEntries.isEmpty();
    m_newEntries.clear();
    for (const auto& e : entries)
        if (e) m_newEntries.insert(e.get());

    QVector<std::shared_ptr<LogEntry>> sortedBatch = entries;
    std::sort(sortedBatch.begin(), sortedBatch.end(), logEntryPtrLess);
    mergeSortedBatch(sortedBatch);

    if (hadPrevious && visibleCount() > 0)
        emit m_model.dataChanged(m_model.index(0, 0),
                                 m_model.index(visibleCount() - 1, 0),
                                 {LogModel::IsNewRole});
}

void ResidentLogStore::mergeEntries(const QVector<std::shared_ptr<LogEntry>>& sortedBatch)
{
    if (sortedBatch.isEmpty())
        return;
    mergeSortedBatch(sortedBatch);
}

bool ResidentLogStore::appendSearchRows(const ResidentLogStore& source, int first, int last)
{
    if (first > last)
        return true;
    if (first < 0 || last >= source.m_filteredEntries.size())
        return false;
    // Видимые записи источника отсортированы logEntryPtrLess — готовый батч.
    mergeSortedBatch(source.m_filteredEntries.mid(first, last - first + 1));
    return true;
}

void ResidentLogStore::mergeSortedBatch(const QVector<std::shared_ptr<LogEntry>>& sortedBatch)
{
    for (const auto& entry : sortedBatch) {
        if (entry && entry->sourceFile())
            m_model.ensureFileColor(entry->sourceFile()->filePath);
    }
    countFileLines(sortedBatch, +1);

    // Полный список. Частый случай — батч целиком позже конца (загрузка одного
    // файла, tail-догрузка) — чистый append; иначе слияние отсортированного
    // хвоста с отсортированной головой на месте.
    const bool needMerge = !m_allEntries.isEmpty()
        && logEntryPtrLess(sortedBatch.first(), m_allEntries.last());
    const qsizetype oldAllCount = m_allEntries.size();
    m_allEntries.append(sortedBatch);
    if (needMerge) {
        std::inplace_merge(m_allEntries.begin(),
                           m_allEntries.begin() + oldAllCount,
                           m_allEntries.end(), logEntryPtrLess);
    }

    // Правила по полю с Background-извлекателем (F-17, шаг 6): поля на
    // GUI-потоке не считаются — новые строки появятся по итогу фонового
    // джоба по всему набору.
    if (m_model.fieldRulesInBackground()) {
        if (m_filterJobActive) {
            // Полный джоб в полёте не видит порции — заново по всему набору.
            cancelPendingFilter(false);
            startFilterJob();
        } else {
            startBatchFilterJob(sortedBatch);
        }
        return;
    }

    // Видимый список: прошедшие фильтр вставляются с уведомлениями view —
    // без reset, выделение и позиция скролла сохраняются.
    QVector<std::shared_ptr<LogEntry>> passing;
    passing.reserve(sortedBatch.size());
    const FieldScanner scanner = m_model.fieldSource().scanner();
    FieldRecordCursor record(&scanner);
    FieldRecordCursor* const fields = m_model.filterRules().needsRecord() ? &record : nullptr;
    for (const auto& e : sortedBatch) {
        if (passesFilters(e, fields))
            passing.append(e);
    }

    insertPassing(passing);


    // Фоновая перефильтрация (если шла) работала со снапшотом без этого
    // батча — перезапускаем её на актуальных данных.
    if (m_filterJobActive) {
        cancelPendingFilter(false);
        startFilterJob();
    }
}

void ResidentLogStore::insertPassing(const QVector<std::shared_ptr<LogEntry>>& passing)
{
    if (passing.isEmpty())
        return;
    if (m_filteredEntries.isEmpty()
        || !logEntryPtrLess(passing.first(), m_filteredEntries.last())) {
        const int first = int(m_filteredEntries.size());
        m_model.beginInsertRows(QModelIndex(), first, first + int(passing.size()) - 1);
        m_filteredEntries.append(passing);
        m_model.endInsertRows();
    } else {
        insertFilteredSorted(passing);
    }
    emit m_model.modelFiltered(int(m_filteredEntries.size()));
}

static bool entryPassesFilters(const std::shared_ptr<LogEntry>& entry,
                               const QSet<const LogFile*>& hiddenFiles,
                               const QSet<LogLevel>& levels,
                               const QDateTime& startTime,
                               const QDateTime& endTime,
                               const FilterRuleSet& rules,
                               FieldRecordCursor* record);

void ResidentLogStore::startBatchFilterJob(const QVector<std::shared_ptr<LogEntry>>& sortedBatch)
{
    using FilterResult = QVector<std::shared_ptr<LogEntry>>;
    if (!m_batchJobCancel)
        m_batchJobCancel = std::make_shared<std::atomic_bool>(false);
    const std::shared_ptr<std::atomic_bool> cancel = m_batchJobCancel;
    const QSet<LogLevel> levels = m_model.logLevelFilter();
    const QDateTime startTime = m_model.startTimeFilter();
    const QDateTime endTime = m_model.endTimeFilter();
    const FilterRuleSet rules = m_model.filterRules();
    const QSet<const LogFile*> hidden = hiddenFilePtrs();
    const FieldScanner scanner = m_model.fieldSource().scanner();

    ++m_batchJobs;
    QFuture<FilterResult> future = QtConcurrent::run(
        [sortedBatch, hidden, levels, startTime, endTime, rules, scanner, cancel]() -> FilterResult {
            FieldRecordCursor record(&scanner);
            FieldRecordCursor* const fields = rules.needsRecord() ? &record : nullptr;
            FilterResult passing;
            for (qsizetype i = 0; i < sortedBatch.size(); ++i) {
                if ((i & 0x3FF) == 0 && cancel->load(std::memory_order_relaxed))
                    return FilterResult();
                if (entryPassesFilters(sortedBatch[i], hidden, levels, startTime, endTime, rules, fields))
                    passing.append(sortedBatch[i]);
            }
            return passing;
        });
    m_batchJobFutures.erase(std::remove_if(m_batchJobFutures.begin(), m_batchJobFutures.end(),
                                           [](const QFuture<FilterResult>& f) { return f.isFinished(); }),
                            m_batchJobFutures.end());
    m_batchJobFutures.append(future);

    auto* watcher = new QFutureWatcher<FilterResult>(&m_model);
    const int generation = m_filterGeneration;
    std::weak_ptr<int> alive = m_aliveGuard;
    QObject::connect(watcher, &QFutureWatcher<FilterResult>::finished, &m_model,
            [this, watcher, generation, alive]() {
                watcher->deleteLater();
                if (alive.expired())
                    return;
                --m_batchJobs;
                if (generation != m_filterGeneration)
                    return; // отменён: видимый список догонит полный джоб
                // Строка порции могла уйти из данных, пока джоб шёл
                // (перечитанная предварительная строка хвоста — removeEntry).
                FilterResult passing;
                for (const auto& entry : watcher->result()) {
                    const auto it = std::lower_bound(m_allEntries.cbegin(), m_allEntries.cend(),
                                                     entry, logEntryPtrLess);
                    if (it != m_allEntries.cend() && it->get() == entry.get())
                        passing.append(entry);
                }
                if (!passing.isEmpty())
                    insertPassing(passing);   // modelFiltered — там
                else if (m_batchJobs == 0 && !m_filterJobActive)
                    emit m_model.modelFiltered(int(m_filteredEntries.size()));
            });
    watcher->setFuture(future);
}

void ResidentLogStore::insertFilteredSorted(const QVector<std::shared_ptr<LogEntry>>& passing)
{
    // Серии подряд идущих записей с общей точкой вставки; позиции считаются
    // относительно СТАРОГО списка. upper_bound даёт вставку ПОСЛЕ равных
    // существующих записей — та же стабильность, что у inplace_merge выше,
    // поэтому m_filteredEntries остаётся подпоследовательностью m_allEntries.
    struct Run { int pos; int first; int count; };
    QVector<Run> runs;
    int searchFrom = 0;
    for (int i = 0; i < passing.size(); ++i) {
        const auto it = std::upper_bound(m_filteredEntries.constBegin() + searchFrom,
                                         m_filteredEntries.constEnd(),
                                         passing[i], logEntryPtrLess);
        const int pos = int(it - m_filteredEntries.constBegin());
        if (!runs.isEmpty() && runs.last().pos == pos)
            ++runs.last().count;
        else
            runs.append({pos, i, 1});
        searchFrom = pos;
    }

    // Патологическое чередование строк двух файлов: сотни вставок в середину
    // дороже одной полной перестройки (и для модели, и для view).
    if (runs.size() > 64) {
        m_model.beginResetModel();
        rebuildFilteredEntries();
        m_model.endResetModel();
        return;
    }

    int shift = 0;
    for (const Run& run : runs) {
        const int first = run.pos + shift;
        m_model.beginInsertRows(QModelIndex(), first, first + run.count - 1);
        m_filteredEntries.insert(first, run.count, std::shared_ptr<LogEntry>());
        for (int k = 0; k < run.count; ++k)
            m_filteredEntries[first + k] = passing[run.first + k];
        m_model.endInsertRows();
        shift += run.count;
    }
}

void ResidentLogStore::removeEntriesForFile(const QString& filePath)
{
    if (m_allEntries.isEmpty())
        return;

    // Полная синхронная перестройка ниже даёт консистентный список сама —
    // фоновый джоб (если шёл) больше не нужен и не должен примениться.
    cancelPendingFilter(false);

    // Чистим до удаления записей, чтобы не держать висячие указатели.
    m_newEntries.clear();

    m_model.beginResetModel();
    m_allEntries.erase(
        std::remove_if(m_allEntries.begin(), m_allEntries.end(),
            [&filePath](const std::shared_ptr<LogEntry>& e) {
                return e && e->sourceFile() && e->sourceFile()->filePath == filePath;
            }),
        m_allEntries.end());
    zeroFileLines(filePath);

    rebuildFilteredEntries();
    m_model.endResetModel();
    m_filteredListStale = false; // перестроено по текущим настройкам
    emit m_model.modelFiltered(int(m_filteredEntries.size()));
}

void ResidentLogStore::replaceEntriesForFile(
    const QString& filePath, const QVector<std::shared_ptr<LogEntry>>& sortedEntries)
{
    // Как removeEntriesForFile: синхронная перестройка даёт консистентный
    // список сама, фоновый джоб не должен примениться.
    cancelPendingFilter(false);
    const auto ofFile = [&filePath](const std::shared_ptr<LogEntry>& e) {
        return e && e->sourceFile() && e->sourceFile()->filePath == filePath;
    };
    // Отметки «новых» строк — указатели на записи: переходят к перечитанным
    // записям тех же строк файла (пересмотр кодировки дозаписью, F-1 шаг 3а,
    // не должен гасить зелёный маркер только что пришедшего хвоста — как и
    // reset индексной вкладки).
    QSet<int> newLines;
    for (const auto& e : std::as_const(m_allEntries))
        if (ofFile(e) && m_newEntries.remove(e.get()))
            newLines.insert(e->originalLineNumber());
    for (const auto& entry : sortedEntries) {
        if (entry && entry->sourceFile())
            m_model.ensureFileColor(entry->sourceFile()->filePath);
        if (entry && !newLines.isEmpty() && newLines.contains(entry->originalLineNumber()))
            m_newEntries.insert(entry.get());
    }

    m_model.beginResetModel();
    m_allEntries.erase(std::remove_if(m_allEntries.begin(), m_allEntries.end(), ofFile),
                       m_allEntries.end());
    zeroFileLines(filePath);
    countFileLines(sortedEntries, +1);
    const qsizetype kept = m_allEntries.size();
    m_allEntries.append(sortedEntries);
    std::inplace_merge(m_allEntries.begin(), m_allEntries.begin() + kept,
                       m_allEntries.end(), logEntryPtrLess);
    rebuildFilteredEntries();
    m_model.endResetModel();
    m_filteredListStale = false; // перестроено по текущим настройкам
    emit m_model.modelFiltered(int(m_filteredEntries.size()));
}

void ResidentLogStore::removeEntry(const std::shared_ptr<LogEntry>& entry)
{
    if (!entry)
        return;
    // Оба списка отсортированы logEntryPtrLess, а строка файла в нём
    // единственна: lower_bound указывает ровно на неё.
    const auto find = [&entry](QVector<std::shared_ptr<LogEntry>>& list) {
        const auto it = std::lower_bound(list.begin(), list.end(), entry, logEntryPtrLess);
        return (it != list.end() && it->get() == entry.get()) ? it : list.end();
    };
    const auto all = find(m_allEntries);
    if (all == m_allEntries.end())
        return;
    m_allEntries.erase(all);
    countFileLines({entry}, -1);
    m_newEntries.remove(entry.get());

    const auto visible = find(m_filteredEntries);
    if (visible != m_filteredEntries.end()) {
        const int row = int(visible - m_filteredEntries.begin());
        m_model.beginRemoveRows(QModelIndex(), row, row);
        m_filteredEntries.erase(m_filteredEntries.begin() + row);
        m_model.endRemoveRows();
        emit m_model.modelFiltered(int(m_filteredEntries.size()));
    }
    // Фоновая перефильтрация (если шла) держит снапшот с этой записью.
    if (m_filterJobActive) {
        cancelPendingFilter(false);
        startFilterJob();
    }
}

void ResidentLogStore::setEntries(const QVector<std::shared_ptr<LogEntry>>& entries)
{
    // Полная замена данных: фоновый джоб (если шёл) устарел, а старые
    // указатели в m_newEntries недействительны.
    cancelPendingFilter(false);
    m_newEntries.clear();

    m_model.beginResetModel();
    m_allEntries = entries;
    recountFileLines();

    // Полное обновление: номера цветов уже назначенных файлов остаются
    // (Q-27: порядок добавления), новые файлы — в порядке появления.
    for (const auto& entry : m_allEntries) {
        if (entry && entry->sourceFile())
            m_model.ensureFileColor(entry->sourceFile()->filePath);
    }

    rebuildFilteredEntries();
    m_model.endResetModel();
    m_filteredListStale = false; // перестроено по текущим настройкам
    emit m_model.modelFiltered(int(m_filteredEntries.size()));
}

// ---------------------------------------------------------------------------
// Чтение
// ---------------------------------------------------------------------------

int ResidentLogStore::uniqueSourceFileCount() const
{
    int n = 0;
    for (const FileLines& f : m_fileLines)
        n += f.lines > 0 ? 1 : 0;
    return n;
}

void ResidentLogStore::countFileLines(const QVector<std::shared_ptr<LogEntry>>& entries, int sign)
{
    // Записи батча идут сериями одного файла — последний найденный файл
    // проверяется первым, поиск по списку файлов — редкость.
    int last = -1;
    for (const auto& e : entries) {
        if (!e || !e->sourceFile())
            continue;
        const LogFile* file = e->sourceFile().get();
        if (last < 0 || m_fileLines[last].file.get() != file) {
            last = -1;
            for (int i = 0; i < m_fileLines.size(); ++i)
                if (m_fileLines[i].file.get() == file) {
                    last = i;
                    break;
                }
            if (last < 0) {
                m_fileLines.append({e->sourceFile(), 0});
                last = int(m_fileLines.size()) - 1;
            }
        }
        m_fileLines[last].lines += sign;
        // Числа уровней (U-48) — правило Statistics: первая строка записи
        // (recordHead пуст) или свободный текст.
        if (e->isPlainText() || !e->recordHead())
            m_fileLines[last].levels[qBound(0, int(e->level()), kLogLevelCount - 1)] += sign;
        if (sign > 0)
            m_fileLines[last].maxLine = qMax<qint64>(m_fileLines[last].maxLine, e->originalLineNumber());
    }
}

void ResidentLogStore::zeroFileLines(const QString& filePath)
{
    for (FileLines& f : m_fileLines)
        if (f.file && f.file->filePath == filePath) {
            f.lines = 0;
            f.maxLine = 0;
            f.levels = {};
        }
}

const QSet<const LogFile*>& ResidentLogStore::hiddenFilePtrs() const
{
    // Пути скрытых файлов → указатели файлов вкладки: O(числа файлов), только
    // при смене набора или списка файлов, а не на каждую запись.
    const int generation = m_model.hiddenFilesGeneration();
    if (generation != m_hiddenPtrsGeneration || m_fileLines.size() != m_hiddenPtrsFiles) {
        m_hiddenPtrs.clear();
        const QSet<QString>& paths = m_model.hiddenFiles();
        if (!paths.isEmpty())
            for (const FileLines& f : m_fileLines)
                if (f.file && paths.contains(f.file->filePath))
                    m_hiddenPtrs.insert(f.file.get());
        m_hiddenPtrsGeneration = generation;
        m_hiddenPtrsFiles = int(m_fileLines.size());
    }
    return m_hiddenPtrs;
}

void ResidentLogStore::recountFileLines()
{
    m_fileLines.clear();
    countFileLines(m_allEntries, +1);
}

std::shared_ptr<LogEntry> ResidentLogStore::entryAt(int visibleRow) const
{
    if (visibleRow < 0 || visibleRow >= m_filteredEntries.size())
        return {};
    return m_filteredEntries.at(visibleRow);
}

LogEntryMeta ResidentLogStore::visibleMetaAt(int row) const
{
    if (row < 0 || row >= m_filteredEntries.size() || !m_filteredEntries.at(row))
        return LogEntryMeta{};
    return LogScanSnapshot::metaFor(*m_filteredEntries.at(row));
}

QDateTime ResidentLogStore::visibleTimestampAt(int row) const
{
    if (row < 0 || row >= m_filteredEntries.size() || !m_filteredEntries.at(row))
        return QDateTime();
    return m_filteredEntries.at(row)->timestamp();
}

LogLevel ResidentLogStore::visibleLevelAt(int row) const
{
    if (row < 0 || row >= m_filteredEntries.size() || !m_filteredEntries.at(row))
        return LogLevel::Unknown;
    return m_filteredEntries.at(row)->level();
}

QString ResidentLogStore::messageAt(int visibleRow) const
{
    if (visibleRow < 0 || visibleRow >= m_filteredEntries.size()
        || !m_filteredEntries.at(visibleRow))
        return QString();
    return m_filteredEntries.at(visibleRow)->message();
}

int ResidentLogStore::rawTextLengthAt(int visibleRow) const
{
    if (visibleRow < 0 || visibleRow >= m_filteredEntries.size()
        || !m_filteredEntries.at(visibleRow))
        return 0;
    return int(m_filteredEntries.at(visibleRow)->message().length());
}

AnsiStyles ResidentLogStore::ansiStylesAt(int visibleRow) const
{
    if (visibleRow < 0 || visibleRow >= m_filteredEntries.size()
        || !m_filteredEntries.at(visibleRow))
        return {};
    const AnsiStyles* styles = m_filteredEntries.at(visibleRow)->ansiStyles();
    return styles ? *styles : AnsiStyles();
}

bool ResidentLogStore::isNewAt(int visibleRow) const
{
    if (visibleRow < 0 || visibleRow >= m_filteredEntries.size())
        return false;
    return m_newEntries.contains(m_filteredEntries.at(visibleRow).get());
}

int ResidentLogStore::firstVisibleRowAtOrAfter(const QDateTime& t) const
{
    const auto it = std::lower_bound(
        m_filteredEntries.constBegin(), m_filteredEntries.constEnd(), t,
        [](const std::shared_ptr<LogEntry>& e, const QDateTime& time) {
            return e && e->timestamp().isValid() && e->timestamp() < time;
        });
    return int(it - m_filteredEntries.constBegin());
}

QPair<QDateTime, QDateTime> ResidentLogStore::fullTimeRange() const
{
    // Список отсортирован по времени, записи без валидной метки — в конце:
    // min — первая запись, max — последняя валидная с конца.
    int end = int(m_allEntries.size());
    while (end > 0) {
        const auto& e = m_allEntries[end - 1];
        if (e && e->timestamp().isValid())
            break;
        --end;
    }
    if (end <= 0 || !m_allEntries.first()
        || !m_allEntries.first()->timestamp().isValid())
        return {};
    return { m_allEntries.first()->timestamp(),
             m_allEntries[end - 1]->timestamp() };
}

QStringList ResidentLogStore::sampleMessages(int maxCount) const
{
    QStringList samples;
    for (const auto& entry : m_allEntries) {
        if (!entry || entry->message().trimmed().isEmpty())
            continue;
        samples.append(entry->message());
        if (samples.size() >= maxCount)
            break;
    }
    return samples;
}

QVector<std::shared_ptr<LogEntry>> ResidentLogStore::logicalRecordLines(
    const std::shared_ptr<LogEntry>& line, int maxLines) const
{
    if (!line)
        return {};

    // Свободный текст (не-лог файл или преамбула до первой настоящей записи):
    // «логическая запись» тут номинальна — весь файл слипся в запись #0, и
    // панель деталей печатала бы его целиком. Единица показа — сама строка.
    if (line->isPlainText())
        return { line };

    // m_allEntries отсортирован logEntryPtrLess, а строки одной логической
    // записи делят timestamp/sourceFile/logicalEntryId — значит, лежат в
    // векторе подряд: lower_bound + расширение в обе стороны.
    const auto sameLogicalEntry = [&line](const std::shared_ptr<LogEntry>& e) {
        return e && e->logicalEntryId() == line->logicalEntryId()
            && e->sourceFile() == line->sourceFile();
    };

    auto it = std::lower_bound(m_allEntries.constBegin(), m_allEntries.constEnd(),
                               line, logEntryPtrLess);
    if (it == m_allEntries.constEnd() || !sameLogicalEntry(*it))
        return { line }; // страховка: запись не нашлась на ожидаемом месте

    while (it != m_allEntries.constBegin() && sameLogicalEntry(*(it - 1)))
        --it;

    QVector<std::shared_ptr<LogEntry>> lines;
    for (; it != m_allEntries.constEnd() && sameLogicalEntry(*it)
           && lines.size() < maxLines; ++it)
        lines.append(*it);
    return lines;
}

int ResidentLogStore::rowForEntry(int logicalEntryId, const LogFile* sourceFile) const
{
    for (int i = 0; i < m_filteredEntries.size(); ++i) {
        const auto& e = m_filteredEntries[i];
        if (e->logicalEntryId() == logicalEntryId && e->sourceFile().get() == sourceFile) {
            return i;
        }
    }
    return -1;
}

int ResidentLogStore::nearestVisibleRow(int logicalEntryId, const LogFile* sourceFile) const
{
    if (m_filteredEntries.isEmpty()) {
        return -1;
    }

    // m_filteredEntries — упорядоченная подпоследовательность m_allEntries,
    // поэтому идём по обоим спискам одним проходом: j — количество видимых
    // записей, расположенных до текущей позиции i в полном списке.
    int j = 0;
    for (int i = 0; i < m_allEntries.size(); ++i) {
        const auto& e = m_allEntries[i];
        const bool visible = (j < m_filteredEntries.size()
                              && m_filteredEntries[j].get() == e.get());
        if (e->logicalEntryId() == logicalEntryId && e->sourceFile().get() == sourceFile) {
            if (visible) {
                return j;
            }
            // Запись скрыта: ближайшая видимая — первая после неё (j),
            // если такой нет — последняя перед ней (j - 1).
            return (j < m_filteredEntries.size()) ? j : j - 1;
        }
        if (visible) {
            ++j;
        }
    }
    return -1;
}

int ResidentLogStore::placeAmongVisible(int logicalEntryId, const LogFile* sourceFile,
                                        bool* visible) const
{
    const int exact = rowForEntry(logicalEntryId, sourceFile);
    if (visible)
        *visible = exact >= 0;
    if (exact >= 0)
        return exact;
    // Тот же проход, что в nearestVisibleRow: j — число видимых записей до
    // позиции i полного списка; здесь оно отдаётся как есть.
    int j = 0;
    for (int i = 0; i < m_allEntries.size(); ++i) {
        const auto& e = m_allEntries[i];
        if (e->logicalEntryId() == logicalEntryId && e->sourceFile().get() == sourceFile)
            return j;
        if (j < m_filteredEntries.size() && m_filteredEntries[j].get() == e.get())
            ++j;
    }
    return -1;
}

int ResidentLogStore::nearestVisibleRowForLine(qint64 lineNumber,
                                               const LogFile* sourceFile) const
{
    if (m_filteredEntries.isEmpty())
        return -1;

    // Один проход по обоим спискам, как в nearestVisibleRow: j — число
    // видимых записей до позиции i полного списка. Ищем строку файла с
    // наименьшим номером >= lineNumber, а если такой нет — с наибольшим
    // (номер за концом файла). Порядок списка — по времени, поэтому номера
    // строк файла в нём не обязаны расти: точное совпадение обрывает проход,
    // остальное досматривается до конца.
    struct Candidate {
        qint64 line = -1;
        int row = -1;        // позиция среди видимых (или место вставки)
    };
    Candidate atOrAfter, last;
    int j = 0;
    for (int i = 0; i < m_allEntries.size(); ++i) {
        const auto& e = m_allEntries[i];
        const bool visible = (j < m_filteredEntries.size()
                              && m_filteredEntries[j].get() == e.get());
        if (e->sourceFile().get() == sourceFile) {
            const qint64 line = e->originalLineNumber();
            if (line >= lineNumber && (atOrAfter.line < 0 || line < atOrAfter.line)) {
                atOrAfter = { line, j };
                if (line == lineNumber)
                    break;
            }
            if (line > last.line)
                last = { line, j };
        }
        if (visible)
            ++j;
    }
    const Candidate& found = atOrAfter.line >= 0 ? atOrAfter : last;
    if (found.line < 0)
        return -1;
    // Видимая запись стоит ровно на j; скрытая — место вставки: следующая
    // видимая, а за концом списка — последняя.
    return qMin(found.row, int(m_filteredEntries.size()) - 1);
}

// ---------------------------------------------------------------------------
// Ключ строки (R-1)
// ---------------------------------------------------------------------------

namespace {

// «Запись строго раньше ключа» — зеркало LogEntry::operator< (время, путь
// файла, id записи, номер строки), где правая сторона — ключ. Расхождение с
// оператором проявится как ненайденная строка; ловит logstore_equivalence.
bool entryLessKey(const std::shared_ptr<LogEntry>& entry, const RecordKey& key)
{
    if (!entry)
        return false; // null — «большие», как в logEntryPtrLess
    const LogEntry& e = *entry;

    // 1. Время логической записи; без метки — в конец.
    const bool entryTs = hasTimestampMs(e.timestampMs());
    if (entryTs && key.hasTimestamp()) {
        const qint64 ms = e.timestampMs();
        if (ms != key.timestampMs)
            return ms < key.timestampMs;
    } else if (entryTs) {
        return true;
    } else if (key.hasTimestamp()) {
        return false;
    }

    // 2. Файл: разные экземпляры — по ключу источника (LogFile::orderKey,
    // как у LogEntry::operator<).
    const LogFile* ef = e.sourceFile().get();
    const LogFile* kf = key.file.get();
    if (ef && kf && ef != kf) {
        if (ef->orderKey() != kf->orderKey())
            return ef->orderKey() < kf->orderKey();
    } else if (ef && !kf) {
        return true;
    } else if (!ef && kf) {
        return false;
    }

    // 3. Запись, 4. строка.
    if (e.logicalEntryId() != key.logicalEntryId)
        return e.logicalEntryId() < key.logicalEntryId;
    return e.originalLineNumber() < key.line;
}

bool entryMatchesKey(const LogEntry& e, const RecordKey& key)
{
    if (e.sourceFile() != key.file || e.originalLineNumber() != key.line
        || e.logicalEntryId() != key.logicalEntryId)
        return false;
    return e.timestampMs() == key.timestampMs;
}

} // namespace

int ResidentLogStore::lowerBoundForKey(const QVector<std::shared_ptr<LogEntry>>& list,
                                       const RecordKey& key, bool* exact)
{
    const auto it = std::lower_bound(list.constBegin(), list.constEnd(), key, entryLessKey);
    *exact = it != list.constEnd() && *it && entryMatchesKey(**it, key);
    return int(it - list.constBegin());
}

QVector<std::shared_ptr<LogEntry>> ResidentLogStore::entriesAtLines(
    const LogFile* file, const QVector<qint64>& sortedLines) const
{
    QVector<std::shared_ptr<LogEntry>> out;
    if (!file || sortedLines.isEmpty())
        return out;
    for (const auto& e : m_allEntries) {
        if (e && e->sourceFile().get() == file
            && std::binary_search(sortedLines.cbegin(), sortedLines.cend(),
                                  qint64(e->originalLineNumber())))
            out.append(e);
    }
    return out;
}

RecordKey ResidentLogStore::keyAt(int visibleRow) const
{
    if (visibleRow < 0 || visibleRow >= m_filteredEntries.size())
        return {};
    const auto& e = m_filteredEntries[visibleRow];
    if (!e)
        return {};
    RecordKey key;
    key.file = e->sourceFile();
    key.line = e->originalLineNumber();
    key.logicalEntryId = e->logicalEntryId();
    key.timestampMs = e->timestampMs();
    return key;
}

int ResidentLogStore::rowForKey(const RecordKey& key) const
{
    if (!key.isValid())
        return -1;
    bool exact = false;
    const int row = lowerBoundForKey(m_filteredEntries, key, &exact);
    return exact ? row : -1;
}

std::shared_ptr<LogEntry> ResidentLogStore::entryForKey(const RecordKey& key) const
{
    if (!key.isValid())
        return {};
    bool exact = false;
    const int index = lowerBoundForKey(m_allEntries, key, &exact);
    return exact ? m_allEntries.at(index) : std::shared_ptr<LogEntry>{};
}

int ResidentLogStore::nearestRowForKey(const RecordKey& key) const
{
    if (!key.isValid() || m_filteredEntries.isEmpty())
        return -1;
    // Видимый список — упорядоченная подпоследовательность всех записей,
    // поэтому нижняя граница в нём и есть место строки среди видимых.
    bool exact = false;
    const int place = lowerBoundForKey(m_filteredEntries, key, &exact);
    if (exact)
        return place;
    bool inData = false;
    lowerBoundForKey(m_allEntries, key, &inData);
    if (!inData)
        return -1;
    return qMin(place, int(m_filteredEntries.size()) - 1);
}

LogScanSnapshot ResidentLogStore::scanSnapshot(bool filteredOnly) const
{
    return LogScanSnapshot::fromEntries(filteredOnly ? m_filteredEntries
                                                     : m_allEntries);
}

// ---------------------------------------------------------------------------
// Фильтрация
// ---------------------------------------------------------------------------

// Общая проверка фильтров. Свободная функция, потому что фоновый воркер
// работает со СНАПШОТАМИ настроек и не имеет права читать члены модели.
static bool entryPassesFilters(const std::shared_ptr<LogEntry>& entry,
                               const QSet<const LogFile*>& hiddenFiles,
                               const QSet<LogLevel>& levels,
                               const QDateTime& startTime,
                               const QDateTime& endTime,
                               const FilterRuleSet& rules,
                               FieldRecordCursor* record)
{
    if (!entry) {
        return false;
    }

    // Скрытый файл (U-23) — первым, до уровней и текста.
    if (!hiddenFiles.isEmpty() && hiddenFiles.contains(entry->sourceFile().get()))
        return false;

    if (!levels.isEmpty() && !levels.contains(entry->level())) {
        return false;
    }

    if (startTime.isValid() && entry->timestamp() < startTime) {
        return false;
    }
    if (endTime.isValid() && entry->timestamp() > endTime) {
        return false;
    }

    if (rules.isActive() && !rules.matches(*entry, record)) {
        return false;
    }

    return true;
}

bool ResidentLogStore::passesFilters(const std::shared_ptr<LogEntry>& entry,
                                     FieldRecordCursor* record) const
{
    return entryPassesFilters(entry, hiddenFilePtrs(), m_model.logLevelFilter(),
                              m_model.startTimeFilter(), m_model.endTimeFilter(),
                              m_model.filterRules(), record);
}

void ResidentLogStore::rebuildFilteredEntries()
{
    if (m_model.fieldRulesInBackground()) {
        // F-17, шаг 6: правила по полю с Background-извлекателем на GUI-потоке
        // не решаются. Видимыми остаются прежние видимые строки, которые ещё
        // есть в данных (порядок — m_allEntries), остальное решит фоновый
        // джоб; его итог заменит список (вызывающий обрамляет reset).
        QSet<const LogEntry*> shown;
        shown.reserve(m_filteredEntries.size());
        for (const auto& entry : std::as_const(m_filteredEntries))
            shown.insert(entry.get());
        QVector<std::shared_ptr<LogEntry>> kept;
        kept.reserve(m_filteredEntries.size());
        for (const auto& entry : std::as_const(m_allEntries))
            if (shown.contains(entry.get()))
                kept.push_back(entry);
        m_filteredEntries = std::move(kept);
        cancelPendingFilter(false);
        startFilterJob();
        return;
    }
    m_filteredEntries.clear();
    m_filteredEntries.reserve(m_allEntries.size());

    const FieldScanner scanner = m_model.fieldSource().scanner();
    FieldRecordCursor record(&scanner);
    FieldRecordCursor* const fields = m_model.filterRules().needsRecord() ? &record : nullptr;
    for (const auto& entry : m_allEntries) {
        if (passesFilters(entry, fields)) {
            m_filteredEntries.push_back(entry);
        }
    }
}

void ResidentLogStore::applyFilter()
{
    cancelPendingFilter(false);

    // Небольшие данные фильтруем синхронно: мгновенно и без промежуточного
    // состояния. Большие — в пуле потоков, чтобы не замораживать GUI.
    // С Background-извлекателем и правилами по полю — всегда фоновый (F-17,
    // шаг 6: такой извлекатель на GUI-потоке не зовётся).
    if (m_allEntries.size() < kAsyncFilterThreshold && !m_model.fieldRulesInBackground()) {
        m_model.beginResetModel();
        rebuildFilteredEntries();
        m_model.endResetModel();
        m_filteredListStale = false;
        emit m_model.modelFiltered(int(m_filteredEntries.size()));
        return;
    }
    startFilterJob();
}

void ResidentLogStore::reapplyFilterIfStale()
{
    if (m_filteredListStale)
        applyFilter();
}

void ResidentLogStore::startFilterJob()
{
    using FilterResult = QVector<std::shared_ptr<LogEntry>>;

    m_filterJobActive = true;
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_filterJobCancel = cancel;

    // Снапшоты: COW-копия вектора shared_ptr держит записи живыми на время
    // работы воркера, копии настроек отвязывают его от изменений модели.
    const QVector<std::shared_ptr<LogEntry>> entries = m_allEntries;
    const QSet<LogLevel> levels = m_model.logLevelFilter();
    const QDateTime startTime = m_model.startTimeFilter();
    const QDateTime endTime = m_model.endTimeFilter();
    const FilterRuleSet rules = m_model.filterRules();
    const QSet<const LogFile*> hidden = hiddenFilePtrs();
    // Снимок схем (F-17, шаг 3): поля первой строки записи — в воркере.
    const FieldScanner scanner = m_model.fieldSource().scanner();

    QFuture<FilterResult> future = QtConcurrent::run(
        [entries, hidden, levels, startTime, endTime, rules, scanner, cancel]() -> FilterResult {
            FieldRecordCursor record(&scanner);
            FieldRecordCursor* const fields = rules.needsRecord() ? &record : nullptr;
            FilterResult passing;
            passing.reserve(entries.size());
            for (qsizetype i = 0; i < entries.size(); ++i) {
                // Проверка отмены раз в 8192 записи: почти бесплатно, а
                // ненужный воркер обрывается за миллисекунды.
                if ((i & 0x1FFF) == 0 && cancel->load(std::memory_order_relaxed))
                    return FilterResult();
                if (entryPassesFilters(entries[i], hidden, levels, startTime, endTime, rules, fields))
                    passing.append(entries[i]);
            }
            return passing;
        });
    m_filterJobFuture = future;

    // Поколение фиксируется на момент запуска: результат применяется, только
    // если к его приходу не изменились ни настройки фильтра, ни данные.
    auto* watcher = new QFutureWatcher<FilterResult>(&m_model);
    const int generation = m_filterGeneration;
    std::weak_ptr<int> alive = m_aliveGuard;
    QObject::connect(watcher, &QFutureWatcher<FilterResult>::finished, &m_model,
            [this, watcher, generation, alive]() {
                watcher->deleteLater();
                if (alive.expired())
                    return; // store уже заменён другим бэкендом
                if (generation != m_filterGeneration)
                    return; // результат устарел (отменён или заменён новым джобом)
                m_filterJobActive = false;
                m_model.beginResetModel();
                m_filteredEntries = watcher->result();
                m_model.endResetModel();
                m_filteredListStale = false;
                emit m_model.modelFiltered(int(m_filteredEntries.size()));
            });
    watcher->setFuture(future);
}

void ResidentLogStore::cancelPendingFilter(bool wait)
{
    // Смена поколения гарантирует, что уже посчитанный (в т.ч. пустой из-за
    // отмены) результат в полёте не будет применён.
    ++m_filterGeneration;
    // Джоб в полёте означает, что видимый список ещё не догнал настройки —
    // после отмены это надо будет довести (reapplyFilterIfStale / applyFilter).
    if (m_filterJobActive || m_batchJobs > 0)
        m_filteredListStale = true;
    m_filterJobActive = false;
    if (m_filterJobCancel) {
        m_filterJobCancel->store(true);
        m_filterJobCancel.reset();
    }
    if (m_batchJobCancel) {
        m_batchJobCancel->store(true);
        m_batchJobCancel.reset();
    }
    if (wait) {
        m_filterJobFuture.waitForFinished();
        for (QFuture<QVector<std::shared_ptr<LogEntry>>>& f : m_batchJobFutures)
            f.waitForFinished();
        m_batchJobFutures.clear();
    }
}
