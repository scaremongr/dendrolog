#include "schemafit.h"

#include "lineclassifier.h"
#include "logmodel.h"
#include "logscan.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QSet>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace {
constexpr qint64 kSparseWindowBytes = 64 * 1024;
}

namespace SchemaFit {

namespace {

bool hasLeadingIndent(const QString& line)
{
    return !line.isEmpty() && (line.at(0) == QLatin1Char(' ') || line.at(0) == QLatin1Char('\t'));
}

bool isBlank(const QString& line)
{
    for (const QChar c : line) {
        if (!c.isSpace())
            return false;
    }
    return true;
}

// Правило кандидата без схемы — одно на corpus и startsRecord.
struct CandidateRule {
    LineClassifier classifier;
    ClockDates clock;   // время без даты (F-11): контекст есть, предпросмотра нет

    /// hasLevelWord — в строке есть слово уровня (для запасного правила).
    bool operator()(const QString& line, bool* hasLevelWord = nullptr)
    {
        qint64 ms = kNoTimestampMs;
        bool leading = false;
        const bool hasTs = classifier.detectTimestampMs(line, ms, LineClassifier::YearReference(),
                                                        &leading, &clock);
        LogLevel level = LogLevel::Unknown;
        const bool hasLevel = classifier.detectLogLevel(line, level);
        if (hasLevelWord)
            *hasLevelWord = hasLevel;
        return LineClassifier::isPrimaryLine(hasTs, leading, hasLevel);
    }
};

// Класс строки потоковой меры: биты.
constexpr int kClassPrimary = 1;    ///< начинает запись по основному правилу
constexpr int kClassNoIndent = 2;   ///< без ведущего пробела и табуляции
constexpr int kClassLevel = 4;      ///< со словом уровня

QString formatPercentImpl(double share)
{
    const double pct = share * 100.0;
    // 99,96 % не показываем как 100 %, а 100 % — без «.0».
    if (pct >= 100.0)
        return QStringLiteral("100");
    // Десятые вниз целым числом: 0,29·1000 в double — 289,999…
    const qint64 tenths = qint64(std::floor(pct * 10.0 + 1e-6));
    QString text = QString::number(tenths / 10) + QLatin1Char('.') + QString::number(tenths % 10);
    if (text.endsWith(QLatin1String(".0")))
        text.chop(2);
    return text;
}

} // namespace

bool startsRecord(const QString& line)
{
    if (isBlank(line))
        return false;
    CandidateRule rule;
    return rule(line);
}

// ---- StreamCorpus: правило кандидата — одно на corpus() и на поток ---------

struct StreamCorpus::Rule {
    CandidateRule rule;
};

StreamCorpus::StreamCorpus()
    : m_rule(new Rule)
{
}

StreamCorpus::~StreamCorpus()
{
    delete m_rule;
}

int StreamCorpus::classify(const QString& text)
{
    if (isBlank(text))
        return -1;
    bool levelWord = false;
    int cls = 0;
    if (m_rule->rule(text, &levelWord))
        cls |= kClassPrimary;
    if (!hasLeadingIndent(text)) {
        cls |= kClassNoIndent;
        if (levelWord)
            cls |= kClassLevel;
    }
    ++m_counts[cls];
    ++m_nonEmpty;
    return cls;
}

namespace {

// Какие классы — кандидаты: решение по долям всего набора.
struct CandidateChoice {
    quint32 mask = 0;
    bool fallback = false;
};

CandidateChoice chooseCandidates(const qint64* counts, qint64 nonEmpty)
{
    CandidateChoice choice;
    qint64 primary = 0;
    qint64 levelLines = 0;
    quint32 primaryMask = 0;
    quint32 noIndentMask = 0;
    quint32 levelMask = 0;
    for (int cls = 0; cls < StreamCorpus::kClasses; ++cls) {
        if (cls & kClassPrimary) {
            primary += counts[cls];
            primaryMask |= 1u << cls;
        }
        if (cls & kClassNoIndent)
            noIndentMask |= 1u << cls;
        if ((cls & kClassNoIndent) && (cls & kClassLevel)) {
            levelLines += counts[cls];
            levelMask |= 1u << cls;
        }
    }
    choice.mask = primaryMask;
    if (nonEmpty > 0 && primary < kCandidateFallbackShare * nonEmpty) {
        // Лог без меток (WARNING:root:…, JSON с эпохой числом): начало
        // записи — строка без отступа. Если строк без отступа со словом
        // уровня не меньше той же доли — только они: иначе «Traceback (most
        // recent call last):» и «TimeoutError: …» (без отступа) считались
        // бы промахами любой схемы такого лога.
        const bool byLevel = levelLines >= kCandidateFallbackShare * nonEmpty;
        if (!byLevel && primary > 0) {
            // Записи с метками есть, но их мало: строки трасс между ними
            // (java.lang.X: …, Caused by: …) — продолжения, а не промахи.
            // Остаются кандидаты по основному правилу.
            return choice;
        }
        choice.fallback = true;
        choice.mask = byLevel ? levelMask : noIndentMask;
    }
    return choice;
}

} // namespace

quint32 StreamCorpus::candidateMask() const
{
    return chooseCandidates(m_counts, m_nonEmpty).mask;
}

bool StreamCorpus::fallbackRule() const
{
    return chooseCandidates(m_counts, m_nonEmpty).fallback;
}

qint64 StreamCorpus::candidateCount() const
{
    const quint32 mask = candidateMask();
    qint64 count = 0;
    for (int cls = 0; cls < kClasses; ++cls) {
        if (mask & (1u << cls))
            count += m_counts[cls];
    }
    return count;
}

Corpus corpus(const QVector<Sample>& samples)
{
    Corpus c;
    c.samples = samples;
    const int n = int(samples.size());
    c.candidate.fill(false, n);
    c.nonEmpty.fill(false, n);
    StreamCorpus stream;
    QVector<qint8> classes(n, -1);
    for (int i = 0; i < n; ++i) {
        classes[i] = qint8(stream.classify(samples[i].text));
        if (classes[i] >= 0) {
            c.nonEmpty[i] = true;
            ++c.nonEmptyCount;
        }
    }
    const quint32 mask = stream.candidateMask();
    c.fallbackRule = stream.fallbackRule();
    for (int i = 0; i < n; ++i) {
        if (classes[i] >= 0 && (mask & (1u << classes[i]))) {
            c.candidate[i] = true;
            ++c.candidateCount;
        }
    }
    return c;
}

Corpus corpus(const QStringList& lines)
{
    QVector<Sample> samples;
    samples.reserve(lines.size());
    for (const QString& line : lines)
        samples.append(Sample{0, line});
    return corpus(samples);
}

double Result::coverage() const
{
    return candidates > 0 ? (full + 0.5 * partial) / double(candidates) : 0.0;
}

double Result::specificity() const
{
    const int acceptedCandidates = full + partial;
    return acceptedCandidates > 0 ? double(fieldsOnCandidates) / acceptedCandidates : 0.0;
}

namespace {

// Счёт меры — ОДИН на evaluate (набор строк, кандидаты известны заранее: два
// класса) и на Stream (весь файл: восемь классов, кандидаты выбираются в
// конце). Строка приходит со своим классом и итогом разбора.
class Tally {
public:
    Tally(const FieldExtractor& schema, int classes)
        : m_keyed(schema.isKeyed())
        , m_columns(int(schema.fields().size()))
        , m_tail(schema.tailField())
        , m_classes(classes)
        , m_filled(m_columns, 0)
        , m_values(m_columns)
        , m_colFilled(m_columns, false)
    {
    }

    void add(int cls, qint64 line, const QString& text, FieldExtractor::Outcome outcome,
             const LogEntryFields& fields, const FieldExtractor::Stop& stop)
    {
        Class& c = m_classes[cls];
        ++c.examined;
        const qint64 order = m_order++;
        const auto addMiss = [&](bool partial) {
            if (c.misses.size() >= kMaxMisses)
                return;
            Miss miss;
            miss.line = line;
            miss.text = text;
            miss.partial = partial;
            miss.afterBlock = stop.afterElement;
            miss.stopOffset = qMax(0, stop.offset);
            c.misses.append(miss);
            c.missOrder.append(order);
        };
        if (outcome == FieldExtractor::Outcome::Rejected) {
            ++c.rejected;
            addMiss(false);
            return;
        }
        int nonTail = 0;
        for (int col = 0; col < m_columns; ++col) {
            m_colFilled[col] = col < fields.size() && fields.spans[col].isValid() && fields.spans[col].size() > 0;
            if (!m_colFilled[col])
                continue;
            ++m_filled[col];
            if (col != m_tail)
                ++nonTail;
            if (m_values[col].size() <= kDistinctCap)
                m_values[col].insert(fields.value(col, text));
        }
        if (m_keyed && ((m_columns > 0 && m_colFilled[0]) || (m_columns > 1 && m_colFilled[1])))
            ++m_keyedRoles;
        if (outcome == FieldExtractor::Outcome::Partial) {
            ++c.partial;
            addMiss(true);
        } else {
            ++c.full;
        }
        c.fieldsNonTail += nonTail;
    }

    /// complete = false — проход оборван: счётчики как есть, без числа
    /// разных значений и без valid.
    Result finish(quint32 candidateMask, bool complete) const
    {
        Result r;
        r.keyed = m_keyed;
        r.filled.resize(m_columns);
        for (int col = 0; col < m_columns; ++col)
            r.filled[col] = int(qMin<qint64>(m_filled[col], std::numeric_limits<int>::max()));
        r.distinct.fill(0, m_columns);
        r.keyedRoles = int(qMin<qint64>(m_keyedRoles, std::numeric_limits<int>::max()));
        qint64 examined = 0, candidates = 0, full = 0, partial = 0, missed = 0, loose = 0;
        // Промахи кандидатов — по порядку строк: у класса свои первые
        // kMaxMisses, первые kMaxMisses набора — среди них.
        QVector<QPair<qint64, const Miss*>> misses;
        for (int cls = 0; cls < m_classes.size(); ++cls) {
            const Class& c = m_classes[cls];
            examined += c.examined;
            if (!(candidateMask & (1u << cls))) {
                loose += c.partial + c.full;
                continue;
            }
            candidates += c.examined;
            full += c.full;
            partial += c.partial;
            missed += c.rejected;
            r.fieldsOnCandidates += c.fieldsNonTail;
            for (int i = 0; i < c.misses.size(); ++i)
                misses.append({c.missOrder[i], &c.misses[i]});
        }
        std::sort(misses.begin(), misses.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
        const int shown = int(qMin<qsizetype>(misses.size(), kMaxMisses));
        r.misses.reserve(shown);
        for (int i = 0; i < shown; ++i)
            r.misses.append(*misses[i].second);
        const auto clamp = [](qint64 v) { return int(qMin<qint64>(v, std::numeric_limits<int>::max())); };
        r.examined = clamp(examined);
        r.candidates = clamp(candidates);
        r.full = clamp(full);
        r.partial = clamp(partial);
        r.missed = clamp(missed);
        r.loose = clamp(loose);
        if (complete) {
            for (int col = 0; col < m_columns; ++col)
                r.distinct[col] = int(m_values[col].size());
            r.valid = true;
        }
        return r;
    }

private:
    struct Class {
        qint64 examined = 0;
        qint64 rejected = 0;
        qint64 partial = 0;
        qint64 full = 0;
        qint64 fieldsNonTail = 0;
        QVector<Miss> misses;        ///< отвергнутые и частичные, первые kMaxMisses
        QVector<qint64> missOrder;   ///< их место среди строк набора
    };

    bool m_keyed = false;
    int m_columns = 0;
    int m_tail = -1;
    QVector<Class> m_classes;
    QVector<qint64> m_filled;
    QVector<QSet<QString>> m_values;
    QVector<bool> m_colFilled;
    qint64 m_keyedRoles = 0;
    qint64 m_order = 0;
};

// Ядро меры: lineFn(i, text, out, stop) → итог разбора строки i набора.

template <typename LineFn>
Result evaluateImpl(const FieldExtractor& schema, bool valid, const Corpus& lines,
                    const Budget& budget, LineFn&& lineFn)
{
    if (!valid) {
        Result r;
        r.keyed = schema.isKeyed();
        r.candidates = lines.candidateCount;
        return r;
    }
    // Класс 1 — кандидат (Corpus знает их заранее), класс 0 — остальные.
    Tally tally(schema, 2);
    constexpr quint32 kCandidates = 1u << 1;
    LogEntryFields fields;

    QElapsedTimer timer;
    timer.start();
    const auto now = [&]() -> qint64 { return budget.clock ? budget.clock() : timer.elapsed(); };
    const qint64 started = budget.clock ? budget.clock() : 0;
    const auto interrupted = [&](bool timedOut, bool cancelled) {
        Result r = tally.finish(kCandidates, /*complete=*/false);
        r.candidates = lines.candidateCount;
        r.timedOut = timedOut;
        r.cancelled = cancelled;
        return r;
    };
    const int checkEvery = qMax(1, budget.checkEvery);

    const int n = int(lines.samples.size());
    for (int i = 0; i < n; ++i) {
        if (i > 0 && i % checkEvery == 0) {
            if (budget.cancel && budget.cancel->load(std::memory_order_relaxed))
                return interrupted(false, true);
            if (budget.maxMs > 0 && now() - started > budget.maxMs)
                return interrupted(true, false);
        }
        if (!lines.nonEmpty.value(i))
            continue;
        const QString& text = lines.samples[i].text;
        FieldExtractor::Stop stop;
        const FieldExtractor::Outcome outcome = lineFn(i, text, &fields, &stop);
        tally.add(lines.candidate.value(i) ? 1 : 0, lines.samples[i].line, text, outcome, fields, stop);
    }
    // Проход дошёл до конца — итог годен, сколько бы он ни шёл: бюджет
    // только останавливает проход. Отмена после конца — тоже отмена.
    if (budget.cancel && budget.cancel->load(std::memory_order_relaxed))
        return interrupted(false, true);
    Result r = tally.finish(kCandidates, /*complete=*/true);
    r.candidates = lines.candidateCount;
    return r;
}

} // namespace

// ---- Stream ----------------------------------------------------------------------

struct Stream::Impl {
    FieldExtractorPtr schema;
    std::unique_ptr<Tally> tally;   ///< нет — схема невалидна
    LogEntryFields fields;
};

Stream::Stream(FieldExtractorPtr schema)
    : m_impl(new Impl)
{
    m_impl->schema = std::move(schema);
    if (m_impl->schema && m_impl->schema->isValid())
        m_impl->tally = std::make_unique<Tally>(*m_impl->schema, StreamCorpus::kClasses);
}

Stream::~Stream()
{
    delete m_impl;
}

Stream::Stream(Stream&& other) noexcept
    : m_impl(other.m_impl)
{
    other.m_impl = nullptr;
}

Stream& Stream::operator=(Stream&& other) noexcept
{
    if (this != &other) {
        delete m_impl;
        m_impl = other.m_impl;
        other.m_impl = nullptr;
    }
    return *this;
}

void Stream::add(int cls, qint64 line, const QString& text)
{
    if (!m_impl || !m_impl->tally || cls < 0)
        return;
    FieldExtractor::Stop stop;
    const FieldExtractor::Outcome outcome = m_impl->schema->extract(text, &m_impl->fields, -1, &stop);
    m_impl->tally->add(cls, line, text, outcome, m_impl->fields, stop);
}

Result Stream::result(const StreamCorpus& corpus) const
{
    if (!m_impl || !m_impl->tally) {
        // Невалидная схема — как у evaluate: кандидаты посчитаны, итог не годен.
        Result r;
        r.keyed = m_impl && m_impl->schema && m_impl->schema->isKeyed();
        r.candidates = int(qMin<qint64>(corpus.candidateCount(), std::numeric_limits<int>::max()));
        return r;
    }
    return m_impl->tally->finish(corpus.candidateMask(), /*complete=*/true);
}

Result evaluate(const FieldExtractor& schema, const Corpus& lines, const Budget& budget)
{
    return evaluateImpl(schema, schema.isValid(), lines, budget,
                        [&schema](int, const QString& text, LogEntryFields* out,
                                  FieldExtractor::Stop* stop) {
                            return schema.extract(text, out, -1, stop);
                        });
}

Result evaluate(const FieldExtractor& schema, const QStringList& lines, const Budget& budget)
{
    return evaluate(schema, corpus(lines), budget);
}

Result evaluate(const FieldExtractor& schema, const QVector<Sample>& lines, const Budget& budget)
{
    return evaluate(schema, corpus(lines), budget);
}

QString Result::distinctText(int column) const
{
    const int count = distinct.value(column);
    return count > kDistinctCap ? QStringLiteral("%1+").arg(kDistinctCap) : QString::number(count);
}

Verdict verdict(const Result& r)
{
    if (!r.valid || r.timedOut || r.cancelled)
        return Verdict::NoFit;
    const double cov = r.coverage();
    const int acceptedCandidates = r.full + r.partial;
    if (r.keyed) {
        const int accepted = r.accepted();
        const bool roles = accepted > 0 && r.keyedRoles >= kKeyedRoleShare * accepted;
        if (cov >= kFitCoverage && roles)
            return Verdict::Fits;
        if (cov >= kDoubtfulCoverage && r.keyedRoles > 0 && r.full >= r.partial)
            return Verdict::Doubtful;
        return Verdict::NoFit;
    }
    if (acceptedCandidates == 0)
        return Verdict::NoFit;
    const double spec = r.specificity();
    if (cov >= kFitCoverage && spec >= kFitSpecificity)
        return Verdict::Fits;
    // Схема, которая на большинстве записей лишь деградирует (метка — якорь,
    // найденный где угодно, остальное — в Message), формат не описывает:
    // покрытие 0,5 из одних частичных — «не подходит».
    if (cov >= kDoubtfulCoverage && spec >= kMinSpecificity && r.full >= r.partial)
        return Verdict::Doubtful;
    return Verdict::NoFit;
}

bool better(const Result& a, const Result& b)
{
    const auto usable = [](const Result& r) { return r.valid && !r.timedOut && !r.cancelled; };
    if (usable(a) != usable(b))
        return usable(a);
    if (!usable(a))
        return false;
    const auto strong = [](const Result& r) {
        return r.specificity() >= kMinSpecificity && r.coverage() > 0.0;
    };
    if (strong(a) != strong(b))
        return strong(a);
    const qint64 ca = qRound64(a.coverage() / kCoverageStep);
    const qint64 cb = qRound64(b.coverage() / kCoverageStep);
    if (ca != cb)
        return ca > cb;
    const double sa = a.specificity();
    const double sb = b.specificity();
    if (std::abs(sa - sb) > 1e-9)
        return sa > sb;
    return a.partial < b.partial;
}

QVector<Ranked> rank(const QVector<FieldExtractorPtr>& schemas, const Corpus& lines, const Budget& budget)
{
    QVector<Ranked> ranked;
    ranked.reserve(schemas.size());
    for (int i = 0; i < schemas.size(); ++i) {
        if (budget.cancel && budget.cancel->load(std::memory_order_relaxed))
            break;
        ranked.append(Ranked{i, schemas[i] ? evaluate(*schemas[i], lines, budget) : Result()});
    }
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const Ranked& a, const Ranked& b) { return better(a.result, b.result); });
    return ranked;
}

Reason explain(const FieldExtractor& extractor, const QString& line)
{
    return extractor.explain(line);
}

QString percent(double share)
{
    return formatPercentImpl(share);
}

QString summary(const Result& r)
{
    if (r.timedOut)
        return QCoreApplication::translate("SchemaFit", "The schema is too slow on these lines");
    if (!r.valid)
        return QString();
    if (r.candidates == 0)
        return QCoreApplication::translate("SchemaFit", "No record lines to check");
    QString text = QCoreApplication::translate("SchemaFit", "Parsed %1% of %2 record lines")
                       .arg(percent(r.coverage()))
                       .arg(r.candidates);
    if (r.missed > 0)
        text += QCoreApplication::translate("SchemaFit", " · %1 did not match").arg(r.missed);
    if (r.partial > 0)
        text += QCoreApplication::translate("SchemaFit", " · %1 partly").arg(r.partial);
    return text;
}

} // namespace SchemaFit

// ---------------------------------------------------------------------------
// SchemaFitJob
// ---------------------------------------------------------------------------

SchemaFitJob::SchemaFitJob(QObject* parent)
    : QObject(parent)
    , m_watcher(new QFutureWatcher<Outcome>(this))
    , m_progressTimer(new QTimer(this))
{
    connect(m_watcher, &QFutureWatcherBase::finished, this, &SchemaFitJob::onWatcherFinished);
    m_progressTimer->setInterval(150);
    connect(m_progressTimer, &QTimer::timeout, this, [this]() {
        const int now = m_progress ? m_progress->load(std::memory_order_relaxed) : 0;
        if (now != m_progressShown) {
            m_progressShown = now;
            emit progressChanged();
        }
    });
}

SchemaFitJob::~SchemaFitJob()
{
    cancel(/*wait=*/true);
}

void SchemaFitJob::setModel(LogModel* model)
{
    if (m_model == model)
        return;
    if (m_resetConnection)
        disconnect(m_resetConnection);
    if (m_destroyedConnection)
        disconnect(m_destroyedConnection);
    cancel();
    m_model = model;
    m_hasOutcome = false;
    if (model) {
        m_destroyedConnection = connect(model, &QObject::destroyed, this, [this]() {
            cancel();
            m_model = nullptr;
            m_hasOutcome = false;
        });
        m_resetConnection = connect(model, &QAbstractItemModel::modelReset, this, [this]() {
            // Строки снапшота могли уйти (перезагрузка, смена кодировки,
            // конверсия бэкенда): расчёт и прежний итог — не про эти строки.
            cancel();
            m_hasOutcome = false;
            emit invalidated();
        });
    }
}

int SchemaFitJob::start(const QVector<FieldExtractorPtr>& schemas, const LogFile* file,
                        const SchemaFit::Budget& budget)
{
    cancel();
    const int generation = m_generation;
    auto flag = std::make_shared<std::atomic_bool>(false);
    m_cancel = flag;
    const LogScanSnapshot snapshot = m_model ? m_model->scanSnapshot(/*filteredOnly=*/false)
                                             : LogScanSnapshot();
    SchemaFit::Budget workerBudget = budget;
    workerBudget.cancel = flag.get();
    m_inFlight = true;
    m_watcher->setFuture(QtConcurrent::run([snapshot, schemas, file, workerBudget, flag, generation]() {
        Outcome outcome;
        outcome.generation = generation;
        const QVector<SchemaFit::Sample> samples = sampleLines(snapshot, file, flag.get());
        outcome.sampled = int(samples.size());
        outcome.samples = samples;
        const SchemaFit::Corpus lines = SchemaFit::corpus(samples);
        outcome.results.reserve(schemas.size());
        for (const FieldExtractorPtr& schema : schemas) {
            if (flag->load(std::memory_order_relaxed))
                break;
            outcome.results.append(schema ? SchemaFit::evaluate(*schema, lines, workerBudget)
                                          : SchemaFit::Result());
        }
        outcome.cancelled = flag->load(std::memory_order_relaxed);
        return outcome;
    }));
    return generation;
}

int SchemaFitJob::startWholeFile(const QVector<FieldExtractorPtr>& schemas, const LogFile* file,
                                 qint64 maxMs)
{
    cancel();
    const int generation = m_generation;
    auto flag = std::make_shared<std::atomic_bool>(false);
    m_cancel = flag;
    auto progress = std::make_shared<std::atomic_int>(0);
    m_progress = progress;
    m_progressShown = 0;
    const LogScanSnapshot snapshot = m_model ? m_model->scanSnapshot(/*filteredOnly=*/false)
                                             : LogScanSnapshot();
    m_inFlight = true;
    m_progressTimer->start();
    m_watcher->setFuture(QtConcurrent::run([snapshot, schemas, file, flag, progress, generation, maxMs]() {
        Outcome outcome;
        outcome.generation = generation;
        outcome.wholeFile = true;
        const qint64 n = snapshot.rowCount();
        const LogFile* target = file;
        if (!target && n > 0)
            snapshot.lineAt(0, &target);
        SchemaFit::StreamCorpus corpus;
        std::vector<SchemaFit::Stream> streams;
        streams.reserve(size_t(schemas.size()));
        for (const FieldExtractorPtr& schema : schemas)
            streams.emplace_back(schema);
        const std::unique_ptr<LogScanSnapshot::LineCursor> cursor = snapshot.lineCursor();
        QElapsedTimer timer;
        timer.start();
        bool timedOut = false;
        QString text;
        for (qint64 row = 0; cursor && row < n; ++row) {
            if ((row & 1023) == 0) {
                if (flag->load(std::memory_order_relaxed))
                    break;
                if (maxMs > 0 && timer.elapsed() > maxMs) {
                    timedOut = true;
                    break;
                }
                progress->store(int(row * 1000 / n), std::memory_order_relaxed);
            }
            const LogFile* f = nullptr;
            const qint64 line = snapshot.lineAt(row, &f);
            if (f != target)
                continue;
            ++outcome.lines;
            // Копия: значения полей и промахи переживают окно курсора.
            text = cursor->lineAt(row).toString();
            const int cls = corpus.classify(text);
            if (cls < 0)
                continue;
            for (SchemaFit::Stream& stream : streams)
                stream.add(cls, line, text);
        }
        outcome.cancelled = flag->load(std::memory_order_relaxed);
        outcome.results.reserve(schemas.size());
        for (const SchemaFit::Stream& stream : streams) {
            SchemaFit::Result r = stream.result(corpus);
            if (timedOut || outcome.cancelled) {
                r.valid = false;
                r.timedOut = timedOut;
                r.cancelled = outcome.cancelled;
            }
            outcome.results.append(r);
        }
        progress->store(1000, std::memory_order_relaxed);
        return outcome;
    }));
    return generation;
}

double SchemaFitJob::progress() const
{
    return m_progress ? m_progress->load(std::memory_order_relaxed) / 1000.0 : 0.0;
}

qint64 SchemaFitJob::modelRows() const
{
    return m_model ? m_model->totalLineCount() : 0;
}

void SchemaFitJob::cancel(bool wait)
{
    // Итог, посчитанный до отмены, тоже не доставляется: поколение — новое.
    ++m_generation;
    if (m_cancel)
        m_cancel->store(true, std::memory_order_relaxed);
    if (wait)
        m_watcher->waitForFinished();
}

bool SchemaFitJob::isRunning() const
{
    // Не m_watcher->isRunning(): тот гаснет, когда воркер вышел, а finished
    // ещё в очереди GUI-потока — ожидающий «не идёт» видел бы прежний итог.
    // setFuture снимает недоставленные события прежнего будущего, так что
    // finished приходит ровно один раз на последний setFuture.
    return m_inFlight;
}

void SchemaFitJob::onWatcherFinished()
{
    m_inFlight = false;
    m_progressTimer->stop();
    const QFuture<Outcome> future = m_watcher->future();
    if (future.resultCount() == 0)
        return;
    Outcome outcome = future.result();
    if (outcome.generation != m_generation || outcome.cancelled)
        return;
    m_outcome = std::move(outcome);
    m_hasOutcome = true;
    emit finished();
}

QVector<SchemaFit::Sample> SchemaFitJob::sampleLines(const LogScanSnapshot& snapshot,
                                                     const LogFile* file,
                                                     const std::atomic_bool* cancel,
                                                     int headLines, int spreadLines)
{
    QVector<SchemaFit::Sample> samples;
    const qint64 n = snapshot.rowCount();
    if (n <= 0)
        return samples;
    const auto cancelled = [cancel]() {
        return cancel && cancel->load(std::memory_order_relaxed);
    };
    const LogFile* target = file;
    if (!target)
        snapshot.lineAt(0, &target);
    const auto ofTarget = [&](qint64 row) {
        const LogFile* f = nullptr;
        snapshot.lineAt(row, &f);
        return f == target;
    };

    QVector<qint64> rows;
    rows.reserve(headLines + spreadLines);
    // Начало файла. В слитой вкладке строки другого файла пропускаются,
    // но просмотр ограничен: файл в меньшинстве не стоит прохода по всем.
    qint64 row = 0;
    const qint64 headScanEnd = qMin<qint64>(n, qint64(headLines) * 16);
    for (; row < headScanEnd && rows.size() < headLines; ++row) {
        if ((row & 255) == 0 && cancelled())
            return {};
        if (ofTarget(row))
            rows.append(row);
    }
    const int headCount = int(rows.size());
    // Равномерно по остальному: по строке файла из каждого из spreadLines
    // окон (не дальше 64 строк от начала окна).
    const qint64 rest = n - row;
    if (rest > 0 && spreadLines > 0) {
        const qint64 count = qMin<qint64>(spreadLines, rest);
        for (qint64 k = 0; k < count; ++k) {
            if ((k & 63) == 0 && cancelled())
                return {};
            const qint64 from = row + (rest * k) / count;
            const qint64 to = qMin(row + (rest * (k + 1)) / count, from + 64);
            for (qint64 r = from; r < to; ++r) {
                if (ofTarget(r)) {
                    rows.append(r);
                    break;
                }
            }
        }
    }

    // Начало — подряд, обычным окном; разреженные строки — малым окном
    // (64 КБ): окно 8 МБ на каждую из 2000 строк — гигабайты чтения на
    // большом файле.
    const std::unique_ptr<LogScanSnapshot::LineCursor> headCursor = snapshot.lineCursor();
    const std::unique_ptr<LogScanSnapshot::LineCursor> sparseCursor =
        snapshot.lineCursor(kSparseWindowBytes);
    if (!headCursor || !sparseCursor)
        return samples;
    samples.reserve(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        if (cancelled())
            return {};
        const qint64 r = rows[i];
        LogScanSnapshot::LineCursor* cursor = i < headCount ? headCursor.get() : sparseCursor.get();
        const LogFile* f = nullptr;
        SchemaFit::Sample s;
        s.line = snapshot.lineAt(r, &f);
        s.text = cursor->lineAt(r).toString();
        samples.append(s);
    }
    return samples;
}
