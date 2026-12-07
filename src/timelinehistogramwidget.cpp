#include "timelinehistogramwidget.h"
#include "apptheme.h"
#include "bookmarkstore.h"
#include "appsettings.h"
#include "filelabels.h"
#include "gotolocation.h"
#include "logmodel.h"
#include "logscan.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QFutureWatcher>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygon>
#include <QSet>
#include <QToolTip>
#include <QHelpEvent>
#include <QTimer>
#include <QWheelEvent>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>

namespace {
// Порог асинхронной пересборки: ниже — синхронно на GUI-потоке (мгновенно и
// без промежуточного кадра «Building…»), выше — в воркере.
constexpr int kAsyncRebuildThresholdRows = 200000;
// Пока данные растут, асинхронные джобы стартуют не чаще этого интервала.
constexpr qint64 kMinRebuildGapMs = 1500;
} // namespace

// «6 d 06 h», «1 h 05 min», «4 min 30 s», «12 s», «350 ms» — для плашек.
static QString durationText(qint64 ms)
{
    if (ms < 1000)
        return QStringLiteral("%1 ms").arg(ms);
    qint64 s = ms / 1000;
    if (s < 60)
        return QStringLiteral("%1 s").arg(s);
    qint64 m = s / 60;
    s %= 60;
    if (m < 60)
        return QStringLiteral("%1 min %2 s").arg(m).arg(s, 2, 10, QLatin1Char('0'));
    qint64 h = m / 60;
    m %= 60;
    if (h < 24)
        return QStringLiteral("%1 h %2 min").arg(h).arg(m, 2, 10, QLatin1Char('0'));
    const qint64 d = h / 24;
    h %= 24;
    return QStringLiteral("%1 d %2 h").arg(d).arg(h, 2, 10, QLatin1Char('0'));
}

// «07.07.2026 10:41:20 – 11:02:10  (20 min 50 s)»; дата у правой границы
// повторяется, только если день другой — логи легко тянутся на много суток.
static QString rangeText(qint64 fromMs, qint64 toMs)
{
    const QDateTime from = QDateTime::fromMSecsSinceEpoch(fromMs);
    const QDateTime to   = QDateTime::fromMSecsSinceEpoch(toMs);
    const QString timeFmt = (toMs - fromMs) < 3600000 ? QStringLiteral("HH:mm:ss")
                                                      : QStringLiteral("HH:mm");
    const QString dateFmt = QStringLiteral("dd.MM.yyyy ") + timeFmt;
    return from.toString(dateFmt) + QStringLiteral(" – ")
        + to.toString(to.date() == from.date() ? timeFmt : dateFmt)
        + QStringLiteral("  (") + durationText(toMs - fromMs) + QLatin1Char(')');
}

TimelineHistogramWidget::TimelineHistogramWidget(QWidget* parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setCursor(Qt::CrossCursor);

    m_totalPrefix.resize(m_grid.count + 1);
    m_warnPrefix.resize(m_grid.count + 1);
    m_errorPrefix.resize(m_grid.count + 1);
    m_fatalPrefix.resize(m_grid.count + 1);

    // Режим меток Hidden (U-45): легенды нет — и частей по файлам нет.
    m_fileLabelsHidden = AppSettings::instance().fileLabelMode() == FileLabelMode::Hidden;
    connect(&AppSettings::instance(), &AppSettings::settingsChanged, this, [this]() {
        const bool hidden = AppSettings::instance().fileLabelMode() == FileLabelMode::Hidden;
        if (hidden == m_fileLabelsHidden)
            return;
        m_fileLabelsHidden = hidden;
        scheduleRebuild();
    });

    m_rebuildTimer = new QTimer(this);
    m_rebuildTimer->setSingleShot(true);
    m_rebuildTimer->setInterval(200);
    connect(m_rebuildTimer, &QTimer::timeout, this, [this]() {
        rebuildHistogram();
        update();
    });

    // Коммит накопленного Ctrl+wheel-зума после паузы между тиками.
    m_zoomCommitTimer = new QTimer(this);
    m_zoomCommitTimer->setSingleShot(true);
    m_zoomCommitTimer->setInterval(300);
    connect(m_zoomCommitTimer, &QTimer::timeout, this, [this]() {
        if (!m_zoomPending)
            return;
        m_zoomPending = false;
        emit timeRangeSelected(QDateTime::fromMSecsSinceEpoch(m_pendingMin),
                               QDateTime::fromMSecsSinceEpoch(m_pendingMax));
        update();
    });
}

TimelineHistogramWidget::~TimelineHistogramWidget()
{
    // Воркер добежит по cancel-флагу; снапшот самодостаточен, результат
    // никому не нужен (watcher умирает вместе с виджетом).
    cancelRebuildJob();
    endPress();
}

void TimelineHistogramWidget::setModel(LogModel* model)
{
    if (m_model == model)
        return;

    if (m_model)
        disconnect(m_model, nullptr, this, nullptr);
    disconnect(m_bookmarksConnection);

    // Протяжка прежней вкладки не переносится на новую.
    endPress();
    m_flagPressBin = -1;
    m_lastFlagBin = -1;
    m_lastFlagIds.clear();
    m_flagsDirty = true;
    m_model = model;
    m_currentTime = QDateTime();

    if (m_model) {
        connect(m_model, &LogModel::modelFiltered,
                this, &TimelineHistogramWidget::scheduleRebuild);
        connect(m_model, &QAbstractItemModel::rowsInserted,
                this, &TimelineHistogramWidget::scheduleRebuild);
        connect(m_model, &QAbstractItemModel::rowsRemoved,
                this, &TimelineHistogramWidget::scheduleRebuild);
        connect(m_model, &QAbstractItemModel::modelReset,
                this, &TimelineHistogramWidget::scheduleRebuild);
        // Набор файлов, их метки и цвета (U-45).
        connect(m_model, &LogModel::fileSetChanged,
                this, &TimelineHistogramWidget::scheduleRebuild);
        // Флажки закладок (U-55): статус Visible / Hidden меняют фильтр и
        // reset, набор и заметки — хранилище; гистограмма не пересчитывается.
        connect(m_model, &LogModel::modelFiltered, this, &TimelineHistogramWidget::markFlagsDirty);
        connect(m_model, &QAbstractItemModel::modelReset, this, &TimelineHistogramWidget::markFlagsDirty);
        m_bookmarksConnection = connect(&m_model->bookmarks(), &BookmarkStore::changed,
                                        this, &TimelineHistogramWidget::markFlagsDirty);
        // Страховка: вкладка может быть закрыта без setModel(nullptr).
        connect(m_model, &QObject::destroyed, this, [this]() {
            m_model = nullptr;
            m_flagsDirty = true;
            m_rebuildTimer->stop();
            rebuildHistogram();
            update();
        });
    }

    // Смена вкладки — перестроить сразу, без дебаунса; недокоммиченный
    // зум прежней модели больше не имеет смысла. Гистограмму прежней вкладки
    // не показываем, пока воркер строит новую (малые модели пересоберутся
    // синхронно тут же).
    m_zoomPending = false;
    m_zoomCommitTimer->stop();
    m_rebuildTimer->stop();
    cancelRebuildJob();
    m_hasData = false;
    m_cacheDirty = true;
    m_lastRebuild.invalidate(); // смена вкладки не троттлится
    rebuildHistogram();
    update();
}

void TimelineHistogramWidget::setCurrentTime(const QDateTime& time)
{
    if (m_currentTime == time)
        return;
    m_currentTime = time;
    update(); // маркер — динамический оверлей, кэш не трогаем
}

void TimelineHistogramWidget::scheduleRebuild()
{
    m_rebuildTimer->start();
}

bool TimelineHistogramWidget::isRebuildPending() const
{
    return m_rebuildTimer->isActive() || m_rebuildJobActive;
}

int TimelineHistogramWidget::maxFileParts()
{
    return AppTheme::fileColorCount();
}

QVector<TimelineHistogramWidget::FilePart> TimelineHistogramWidget::filePartsForModel() const
{
    QVector<FilePart> parts;
    if (!m_model || m_fileLabelsHidden)
        return parts;
    // Как у легенды (FileLegend::shouldShow): частей нет у одного файла.
    const QVector<LogModel::LabeledFile>& files = m_model->labeledFiles();
    if (files.size() < 2)
        return parts;
    const QSet<QString>& hidden = m_model->hiddenFiles();
    for (const LogModel::LabeledFile& f : files) {
        if (!f.file || hidden.contains(f.file->filePath))
            continue;
        if (parts.size() == maxFileParts())
            break; // остальные — «прочие»
        parts.append({ f.file, f.label, f.colorOrdinal });
    }
    return parts;
}

QVector<const LogFile*> TimelineHistogramWidget::partFiles(const QVector<FilePart>& parts)
{
    QVector<const LogFile*> files;
    files.reserve(parts.size());
    for (const FilePart& p : parts)
        files.append(p.file.get());
    return files;
}

QStringList TimelineHistogramWidget::filePartLabels() const
{
    QStringList labels;
    for (const FilePart& p : m_fileParts)
        labels << p.label;
    return labels;
}

void TimelineHistogramWidget::rebuildHistogram()
{
    // Диапазон активного фильтра по времени читается на GUI-потоке и
    // передаётся в расчёт значениями (воркер модель не трогает).
    qint64 fMin = 0, fMax = 0;
    bool fValid = false;
    if (m_model) {
        const QDateTime fs = m_model->startTimeFilter();
        const QDateTime fe = m_model->endTimeFilter();
        if (fs.isValid() && fe.isValid() && fs < fe) {
            fValid = true;
            fMin = fs.toMSecsSinceEpoch();
            fMax = fe.toMSecsSinceEpoch();
        }
    }

    const int rows = m_model ? m_model->rowCount() : 0;
    const int maxBins = maxBinsForWidth(layoutForSize(size()).plotW);
    if (rows <= kAsyncRebuildThresholdRows) {
        // Малые логи: синхронно, поведение прежнее.
        cancelRebuildJob();
        QVector<FilePart> parts = filePartsForModel();
        TimeHistogram h = TimeHistogram::build(
            m_model ? m_model->scanSnapshot(/*filteredOnly=*/true) : LogScanSnapshot(),
            maxBins, fMin, fMax, fValid, nullptr, partFiles(parts));
        applyHistogram(std::move(h), std::move(parts));
        return;
    }

    // Большие логи: биннинг в воркере, один джоб в полёте. Запрос во время
    // полёта не теряется — пересборка перезапустится по завершении (данные
    // снапшота к тому моменту уже устарели).
    if (m_rebuildJobActive) {
        m_rebuildAgain = true;
        return;
    }
    if (m_lastRebuild.isValid() && m_lastRebuild.elapsed() < kMinRebuildGapMs) {
        m_rebuildTimer->start(int(kMinRebuildGapMs - m_lastRebuild.elapsed()));
        return;
    }
    startRebuildJob(fMin, fMax, fValid, maxBins);
}

void TimelineHistogramWidget::startRebuildJob(qint64 filterMinMs, qint64 filterMaxMs,
                                              bool filterValid, int maxBins)
{
    m_rebuildJobActive = true;
    m_rebuildAgain = false;
    m_lastRebuild.start();

    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_rebuildCancel = cancel;
    const int generation = ++m_rebuildGeneration;

    // Снапшот дёшев (COW-копии векторов) и держит данные живыми сам.
    const LogScanSnapshot snap = m_model->scanSnapshot(/*filteredOnly=*/true);
    // Части по файлам (U-45): файлы живы, пока их держит parts (лямбда
    // ниже); воркер сравнивает только адреса.
    const QVector<FilePart> parts = filePartsForModel();
    const QVector<const LogFile*> files = partFiles(parts);

    if (!m_hasData)
        m_cacheDirty = true; // показать «Building timeline…» вместо «No entries»

    auto* watcher = new QFutureWatcher<HistogramData>(this);
    connect(watcher, &QFutureWatcher<HistogramData>::finished, this,
            [this, watcher, generation, parts]() {
                watcher->deleteLater();
                if (generation != m_rebuildGeneration)
                    return; // смена вкладки/новый джоб — результат устарел
                m_rebuildJobActive = false;
                m_rebuildCancel.reset();
                applyHistogram(watcher->result(), parts);
                update();
                if (m_rebuildAgain) {
                    m_rebuildAgain = false;
                    scheduleRebuild(); // дебаунс слепит запросы, пришедшие в полёте
                }
            });
    watcher->setFuture(QtConcurrent::run(
        [snap, filterMinMs, filterMaxMs, filterValid, cancel, files, maxBins]() {
            return TimeHistogram::build(snap, maxBins, filterMinMs, filterMaxMs, filterValid,
                                        cancel.get(), files);
        }));
}

void TimelineHistogramWidget::cancelRebuildJob()
{
    ++m_rebuildGeneration;
    m_rebuildJobActive = false;
    m_rebuildAgain = false;
    if (m_rebuildCancel) {
        m_rebuildCancel->store(true);
        m_rebuildCancel.reset();
    }
}

void TimelineHistogramWidget::applyHistogram(HistogramData&& h, QVector<FilePart> parts)
{
    // Части — только если расчёт их дал (пустой снапшот, отмена).
    if (h.filePrefix.size() == parts.size() && !parts.isEmpty()) {
        m_fileParts = std::move(parts);
        m_filePrefix = std::move(h.filePrefix);
        m_otherPrefix = std::move(h.otherPrefix);
    } else {
        m_fileParts.clear();
        m_filePrefix.clear();
        m_otherPrefix.clear();
    }
    m_totalPrefix = std::move(h.totalPrefix);
    m_warnPrefix  = std::move(h.warnPrefix);
    m_errorPrefix = std::move(h.errorPrefix);
    m_fatalPrefix = std::move(h.fatalPrefix);
    m_tMin = h.tMin;
    m_tMax = h.tMax;
    m_grid = h.grid;
    m_rangeMin = h.rangeMin;
    m_rangeMax = h.rangeMax;
    m_utcOffsetMs = h.utcOffsetMs;
    m_hasData = h.hasData;
    m_cacheDirty = true;
    ++m_buildCount;
    m_flagsDirty = true; // сетка могла смениться — места флажков заново
}

QColor TimelineHistogramWidget::levelBarColor(LogLevel level) const
{
    const AppTheme& t = AppTheme::instance();
    const bool darkTheme = palette().color(QPalette::Base).lightness() < 128;
    switch (level) {
        case LogLevel::Warn:  return darkTheme ? t.logWarn  : t.treeBadgeWarn;
        case LogLevel::Error: return darkTheme ? t.logError : t.treeBadgeError;
        case LogLevel::Fatal: return darkTheme ? QColor(210, 60, 45) : t.logFatal;
        default:              return t.forLevel(level);
    }
}

TimelineHistogramWidget::Layout TimelineHistogramWidget::layoutForSize(const QSize& size) const
{
    Layout l;
    const QFontMetrics fm = fontMetrics();
    const int mLeft = 8, mRight = 8, mTop = 3, laneGap = 5;
    const int labelH = fm.height();
    const int axisH  = fm.height() + 4;

    l.plotX = mLeft;
    l.plotW = qMax(1, size.width() - mLeft - mRight);

    // Полоса флажков закладок (U-55) — всегда, с закладками и без: вид не
    // «скачет» при первой закладке.
    const int flagsH = qBound(7, fm.height() / 2, 10) + 2;
    const int availH = qMax(18, size.height() - mTop - 2 * labelH - flagsH - laneGap - axisH - 2);
    const int lane1H = qMax(12, availH * 3 / 5);
    const int lane2H = qMax(6, availH - lane1H);

    int y = mTop;
    l.label1 = QRect(l.plotX, y, l.plotW, labelH);
    y += labelH;
    l.flags = QRect(l.plotX, y, l.plotW, flagsH);
    y += flagsH;
    l.plot1 = QRect(l.plotX, y, l.plotW, lane1H);
    y += lane1H + laneGap;
    l.label2 = QRect(l.plotX, y, l.plotW, labelH);
    y += labelH;
    l.plot2 = QRect(l.plotX, y, l.plotW, lane2H);
    y += lane2H;
    l.axis = QRect(l.plotX, y, l.plotW, axisH);
    return l;
}

int TimelineHistogramWidget::maxBinsForWidth(int plotW) const
{
    return qMax(1, plotW / (kBarPx + kGapPx));
}

int TimelineHistogramWidget::binAtX(int x, int plotW) const
{
    const int count = qMax(1, m_grid.count);
    return qBound(0, int(qint64(qBound(0, x, plotW - 1)) * count / plotW), count - 1);
}

int TimelineHistogramWidget::binLeft(int b, int plotW) const
{
    const int count = qMax(1, m_grid.count);
    // Наименьшая колонка x с binAtX(x) == b: ceil(b · plotW / count).
    return int((qint64(b) * plotW + count - 1) / count);
}

int TimelineHistogramWidget::binAtColumn(int column) const
{
    return binAtX(column, layoutForSize(size()).plotW);
}

QRect TimelineHistogramWidget::binRect(int bin) const
{
    const Layout l = layoutForSize(size());
    const int x0 = binLeft(bin, l.plotW);
    const int x1 = binLeft(bin + 1, l.plotW);
    return QRect(l.plotX + x0, l.plot1.top(), qMax(1, x1 - x0), l.plot2.bottom() - l.plot1.top() + 1);
}

int TimelineHistogramWidget::binAtPoint(const QPoint& pos) const
{
    if (!m_hasData || !m_model)
        return -1;
    const Layout l = layoutForSize(size());
    if (pos.x() < l.plotX || pos.x() >= l.plotX + l.plotW
        || pos.y() < l.plot1.top() || pos.y() > l.plot2.bottom())
        return -1;
    return binAtX(pos.x() - l.plotX, l.plotW);
}

QPair<QDateTime, QDateTime> TimelineHistogramWidget::binFilterRange(int bin) const
{
    // Фильтр времени включает обе границы (отсекается ts > To): To — начало
    // следующей корзины минус 1 мс, запись ровно на границе следующей
    // корзины остаётся ей. Метки — с точностью до мс, так что корзина
    // покрыта целиком.
    const qint64 from = m_grid.binStartMs(bin);
    const qint64 to = from + qMax<qint64>(0, m_grid.stepMs - 1);
    return { QDateTime::fromMSecsSinceEpoch(from), QDateTime::fromMSecsSinceEpoch(to) };
}

void TimelineHistogramWidget::endPress()
{
    m_pressPos = QPoint(-1, -1);
    m_dragging = false;
    if (m_escFilterInstalled) {
        qApp->removeEventFilter(this);
        m_escFilterInstalled = false;
    }
}

bool TimelineHistogramWidget::eventFilter(QObject* watched, QEvent* event)
{
    // Фильтр приложения стоит только на время нажатой кнопки (U-53): Esc,
    // куда бы ни шла клавиатура, отменяет протяжку. ShortcutOverride
    // принимаем, чтобы сочетание на Esc не перехватило клавишу раньше.
    if (m_pressPos.x() >= 0
        && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)
        && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
        event->accept();
        if (event->type() == QEvent::KeyPress) {
            endPress();
            update();
        }
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

qint64 TimelineHistogramWidget::timeAtX(int x, const Layout& l) const
{
    const qint64 span = qMax<qint64>(1, m_tMax - m_tMin);
    const int col = qBound(0, x - l.plotX, l.plotW - 1);
    return m_tMin + (2 * qint64(col) + 1) * span / (2 * l.plotW);
}

void TimelineHistogramWidget::renderCache()
{
    const qreal dpr = devicePixelRatio();
    m_cache = QPixmap(size() * dpr);
    m_cache.setDevicePixelRatio(dpr);
    m_cache.fill(Qt::transparent);

    QPainter p(&m_cache);
    p.fillRect(rect(), palette().color(QPalette::Base));

    const QColor mutedInk = palette().color(QPalette::PlaceholderText);

    if (!m_hasData) {
        p.setPen(mutedInk);
        p.drawText(rect(), Qt::AlignCenter,
                   m_rebuildJobActive ? tr("Building timeline…")
                                      : tr("No timestamped entries"));
        m_cacheDirty = false;
        return;
    }

    const Layout l = layoutForSize(size());
    const AppTheme& t = AppTheme::instance();
    const QLocale loc;

    // Базовые линии дорожек — рекессивные, под столбиками.
    QColor baseline = mutedInk;
    baseline.setAlpha(90);
    p.setPen(baseline);
    p.drawLine(l.plot1.left(), l.plot1.bottom(), l.plot1.right(), l.plot1.bottom());
    p.drawLine(l.plot2.left(), l.plot2.bottom(), l.plot2.right(), l.plot2.bottom());

    // Максимумы по корзинам; масштаб каждой дорожки свой.
    const int bins = m_grid.count;
    quint32 max1 = 0, max2 = 0;
    for (int b = 0; b < bins; ++b) {
        max1 = qMax(max1, binCount(m_totalPrefix, b));
        max2 = qMax(max2, binCount(m_warnPrefix, b) + binCount(m_errorPrefix, b)
                          + binCount(m_fatalPrefix, b));
    }

    QColor totalColor = t.logDebug;
    totalColor.setAlpha(180);
    const QColor warnColor  = levelBarColor(LogLevel::Warn);
    const QColor errorColor = levelBarColor(LogLevel::Error);
    const QColor fatalColor = levelBarColor(LogLevel::Fatal);

    // Части по файлам (U-45): цвета легенды, порядок легенды снизу вверх,
    // «прочие» — сверху прежним нейтральным цветом.
    QVector<QColor> partColors;
    for (const FilePart& part : std::as_const(m_fileParts))
        partColors.append(AppTheme::fileColor(part.colorOrdinal, palette()));
    const bool byFile = !partColors.isEmpty();

    // Столбик корзины (U-52): от её левой колонки до левой колонки следующей
    // за вычетом зазора; столбик не шире kBarPx — без зазора (пусть лучше
    // сливаются, чем пропадают).
    for (int b = 0; b < bins; ++b) {
        const int x0 = binLeft(b, l.plotW);
        const int x1 = binLeft(b + 1, l.plotW);
        const int full = x1 - x0;
        if (full <= 0)
            continue;
        const int bw = full > kBarPx ? full - kGapPx : full;
        const int px = l.plotX + x0;

        if (max1 > 0) {
            const quint32 c = binCount(m_totalPrefix, b);
            if (c > 0) {
                // Ненулевые корзины — минимум 1px: одиночная запись должна быть видна.
                const int h = qMax(1, qRound(qreal(c) / max1 * (l.plot1.height() - 1)));
                if (!byFile) {
                    p.fillRect(px, l.plot1.bottom() - h, bw, h, totalColor);
                } else {
                    // Высота столбика — итог корзины; части делят её по
                    // накопленной доле, без зазоров и перекрытий.
                    quint64 cum = 0;
                    int y0 = 0;
                    const auto part = [&](quint32 n, const QColor& color) {
                        if (n == 0)
                            return;
                        cum += n;
                        const int y1 = int((cum * quint64(h) + c / 2) / c);
                        if (y1 > y0)
                            p.fillRect(px, l.plot1.bottom() - y1, bw, y1 - y0, color);
                        y0 = y1;
                    };
                    for (int k = 0; k < partColors.size(); ++k)
                        part(binCount(m_filePrefix[k], b), partColors[k]);
                    part(binCount(m_otherPrefix, b), totalColor);
                }
            }
        }
        if (max2 > 0) {
            int y = l.plot2.bottom();
            const int maxH = l.plot2.height() - 1;
            const auto stack = [&](quint32 c, const QColor& color) {
                if (c == 0)
                    return;
                int h = qMax(1, qRound(qreal(c) / max2 * maxH));
                h = qMin(h, y - l.plot2.top()); // стопка не выше дорожки
                if (h <= 0)
                    return;
                p.fillRect(px, y - h, bw, h, color);
                y -= h;
            };
            stack(binCount(m_warnPrefix, b), warnColor);
            stack(binCount(m_errorPrefix, b), errorColor);
            stack(binCount(m_fatalPrefix, b), fatalColor);
        }
    }

    // Подписи дорожек. Идентичность серий — не только цветом: чип + имя.
    const QFontMetrics fm = fontMetrics();
    p.setPen(mutedInk);
    const QString countText =
        tr("All entries — %1").arg(loc.toString(qlonglong(m_totalPrefix.last())));
    p.drawText(l.label1, Qt::AlignLeft | Qt::AlignVCenter, countText);

    // Справа — покрываемый шкалой диапазон: после зума (фильтра по времени)
    // сразу видно, на какой отрезок «смотрим». Прячем, если не влезает.
    const QDateTime rangeFrom = QDateTime::fromMSecsSinceEpoch(m_tMin);
    const QDateTime rangeTo   = QDateTime::fromMSecsSinceEpoch(m_tMax);
    const QString rangeLabel = rangeFrom.toString(QStringLiteral("dd.MM.yyyy HH:mm:ss"))
        + QStringLiteral(" – ")
        + rangeTo.toString(rangeTo.date() == rangeFrom.date()
                               ? QStringLiteral("HH:mm:ss")
                               : QStringLiteral("dd.MM.yyyy HH:mm:ss"))
        + QStringLiteral("  (") + durationText(m_tMax - m_tMin) + QLatin1Char(')');
    if (fm.horizontalAdvance(countText) + fm.horizontalAdvance(rangeLabel) + 24 <= l.label1.width())
        p.drawText(l.label1, Qt::AlignRight | Qt::AlignVCenter, rangeLabel);

    struct LegendItem {
        QColor  color;
        QString text;
    };
    const LegendItem legend[] = {
        { warnColor,  tr("Warn %1").arg(loc.toString(qlonglong(m_warnPrefix.last()))) },
        { errorColor, tr("Error %1").arg(loc.toString(qlonglong(m_errorPrefix.last()))) },
        { fatalColor, tr("Fatal %1").arg(loc.toString(qlonglong(m_fatalPrefix.last()))) },
    };
    const int chip = qBound(7, fm.ascent() - 2, 10);
    int lx = l.label2.left();
    for (const LegendItem& item : legend) {
        p.fillRect(QRect(lx, l.label2.center().y() - chip / 2, chip, chip), item.color);
        lx += chip + 4;
        p.drawText(QRect(lx, l.label2.top(), qMax(0, l.label2.right() - lx), l.label2.height()),
                   Qt::AlignLeft | Qt::AlignVCenter, item.text);
        lx += fm.horizontalAdvance(item.text) + 12;
    }

    paintAxis(p, l);
    m_cacheDirty = false;
}

void TimelineHistogramWidget::paintAxis(QPainter& p, const Layout& l) const
{
    const QColor mutedInk = palette().color(QPalette::PlaceholderText);
    const qint64 span = qMax<qint64>(1, m_tMax - m_tMin);

    QFont f = font();
    f.setPointSizeF(qMax(6.0, f.pointSizeF() - 1.0));
    p.setFont(f);
    const QFontMetrics fm(f);
    p.setPen(mutedInk);

    // Шаг тиков: первый «круглый» интервал, дающий ≥ ~80px между подписями.
    static const qint64 kTickSteps[] = {
        100, 250, 500,                                            // < 1 c
        1000, 2000, 5000, 10000, 15000, 30000,                    // секунды
        60000, 120000, 300000, 600000, 900000, 1800000,           // минуты
        3600000, 7200000, 10800000, 21600000, 43200000,           // часы
        86400000LL, 172800000LL, 604800000LL, 1209600000LL,       // дни/недели
        2592000000LL, 7776000000LL, 31536000000LL,                // месяцы/год
    };
    const qint64 wanted = span * 80 / l.plotW;
    qint64 step = kTickSteps[sizeof(kTickSteps) / sizeof(kTickSteps[0]) - 1];
    for (qint64 s : kTickSteps) {
        if (s >= wanted) {
            step = s;
            break;
        }
    }

    const char* fmt = step < 1000       ? "HH:mm:ss.zzz"
                    : step < 60000      ? "HH:mm:ss"
                    : step < 86400000LL ? "HH:mm"
                                        : "dd.MM";

    // Выравнивание тиков по «круглому» локальному времени (offsetFromUtc),
    // иначе часовые/суточные тики попадают на некруглые локальные значения.
    const qint64 utcOffsetMs =
        qint64(QDateTime::fromMSecsSinceEpoch(m_tMin).offsetFromUtc()) * 1000;
    // Округление вверх до кратного step; деление в C++ к нулю, поэтому для
    // шкалы до 1970 года (отрицательные моменты) — через частное с поправкой.
    const qint64 alignFrom = m_tMin + utcOffsetMs;
    qint64 q = alignFrom / step;
    if (q * step < alignFrom)
        ++q;
    qint64 tick = q * step - utcOffsetMs;

    // Лог может тянуться на много суток: у первого тика (при
    // многодневной шкале) и на каждой смене дня подпись получает дату.
    QDate prevDate;
    bool firstTick = true;
    for (; tick <= m_tMax; tick += step) {
        const int x = l.plotX + int((tick - m_tMin) * l.plotW / span);
        p.drawLine(x, l.axis.top(), x, l.axis.top() + 3);

        const QDateTime dt = QDateTime::fromMSecsSinceEpoch(tick);
        QString text = dt.toString(QLatin1String(fmt));
        if (step < 86400000LL) {
            const bool withDate = firstTick ? (span > 86400000LL)
                                            : (dt.date() != prevDate);
            if (withDate)
                text.prepend(dt.toString(QStringLiteral("dd.MM ")));
        }
        prevDate = dt.date();
        firstTick = false;

        const int tw = fm.horizontalAdvance(text);
        const int tx = x - tw / 2;
        if (tx < 1 || tx + tw > width() - 1)
            continue; // подпись не влезает у края — тик остаётся без текста
        p.drawText(tx, l.axis.top() + 4 + fm.ascent(), text);
    }
}

QString TimelineHistogramWidget::binIntervalText(int b) const
{
    return TimeBins::intervalText(m_grid, b, m_tMin, m_tMax);
}

void TimelineHistogramWidget::hoverLines(int b, QVector<InfoLine>* left,
                                         QVector<InfoLine>* right) const
{
    const quint32 total = binCount(m_totalPrefix, b);
    const quint32 warn  = binCount(m_warnPrefix, b);
    const quint32 error = binCount(m_errorPrefix, b);
    const quint32 fatal = binCount(m_fatalPrefix, b);

    const QLocale loc;
    const QString entries = total == 1 ? tr("1 entry")
                                       : tr("%1 entries").arg(loc.toString(qlonglong(total)));
    left->append({ QColor(), binIntervalText(b) + QStringLiteral(" · ") + entries });
    if (warn > 0)
        left->append({ levelBarColor(LogLevel::Warn),
                       tr("Warn: %1").arg(loc.toString(qlonglong(warn))) });
    if (error > 0)
        left->append({ levelBarColor(LogLevel::Error),
                       tr("Error: %1").arg(loc.toString(qlonglong(error))) });
    if (fatal > 0)
        left->append({ levelBarColor(LogLevel::Fatal),
                       tr("Fatal: %1").arg(loc.toString(qlonglong(fatal))) });

    // Файлы колонки (U-45) — в порядке легенды; больше kMaxTooltipFiles —
    // самые частые (kMaxTooltipFiles − 1), остальные одной строкой с «прочими».
    if (m_fileParts.isEmpty() || total == 0)
        return;
    struct FileCount {
        int part;
        quint32 n;
    };
    QVector<FileCount> counts;
    for (int k = 0; k < m_fileParts.size(); ++k) {
        const quint32 n = binCount(m_filePrefix[k], b);
        if (n > 0)
            counts.append({ k, n });
    }
    quint32 other = binCount(m_otherPrefix, b);
    const int room = kMaxTooltipFiles - (other > 0 ? 1 : 0);
    if (counts.size() > room) {
        const int keep = kMaxTooltipFiles - 1;
        QVector<FileCount> byCount = counts;
        std::stable_sort(byCount.begin(), byCount.end(),
                         [](const FileCount& a, const FileCount& b) { return a.n > b.n; });
        QVector<int> kept;
        for (int i = 0; i < keep; ++i)
            kept.append(byCount[i].part);
        QVector<FileCount> shown;
        for (const FileCount& fc : std::as_const(counts)) {
            if (kept.contains(fc.part)) {
                shown.append(fc);
            } else {
                other += fc.n;
            }
        }
        counts = shown;
    }
    for (const FileCount& fc : std::as_const(counts))
        right->append({ AppTheme::fileColor(m_fileParts[fc.part].colorOrdinal, palette()),
                        tr("%1: %2").arg(m_fileParts[fc.part].label,
                                         loc.toString(qlonglong(fc.n))) });
    if (other > 0) {
        QColor otherColor = AppTheme::instance().logDebug;
        otherColor.setAlpha(180);
        right->append({ otherColor, tr("Other files: %1").arg(loc.toString(qlonglong(other))) });
    }
}

QStringList TimelineHistogramWidget::hoverText(int column) const
{
    QStringList out;
    if (!m_hasData)
        return out;
    const Layout l = layoutForSize(size());
    QVector<InfoLine> left, right;
    hoverLines(binAtX(column, l.plotW), &left, &right);
    for (const InfoLine& ln : std::as_const(left))
        out << ln.text;
    for (const InfoLine& ln : std::as_const(right))
        out << ln.text;
    return out;
}

void TimelineHistogramWidget::paintHoverOverlay(QPainter& p, const Layout& l) const
{
    const int hx = m_hoverPos.x();
    if (hx < l.plotX || hx >= l.plotX + l.plotW || m_hoverPos.y() < 0)
        return;

    // Столбик под курсором (U-52): полоса корзины через обе дорожки —
    // подсветка поверх столбиков и рамка, чтобы было видно, о чём плашка.
    const int bin = binAtX(hx - l.plotX, l.plotW);
    {
        const int x0 = l.plotX + binLeft(bin, l.plotW);
        const int x1 = l.plotX + binLeft(bin + 1, l.plotW);
        const QRect band(x0, l.plot1.top(), qMax(1, x1 - x0), l.plot2.bottom() - l.plot1.top() + 1);
        QColor fill = palette().color(QPalette::Highlight);
        fill.setAlpha(60);
        p.fillRect(band, fill);
        QColor edge = palette().color(QPalette::Highlight);
        edge.setAlpha(200);
        p.setPen(edge);
        p.drawRect(band.adjusted(0, 0, -1, -1));
    }

    // Два столбца: интервал, записи и уровни слева, файлы корзины справа
    // (U-45) — в высоту дока помещается и у слитой вкладки.
    QVector<InfoLine> left, right;
    hoverLines(bin, &left, &right);

    const QFontMetrics fm = fontMetrics();
    const int chip = 8, pad = 6, columnGap = 14;
    const int lineH = fm.height();
    const auto columnWidth = [&](const QVector<InfoLine>& lines) {
        int w = 0;
        for (const InfoLine& ln : lines)
            w = qMax(w, (ln.chip.isValid() ? chip + 4 : 0) + fm.horizontalAdvance(ln.text));
        return w;
    };
    const int leftW = columnWidth(left);
    const int rightW = columnWidth(right);
    const int boxW = pad * 2 + leftW + (right.isEmpty() ? 0 : columnGap + rightW);
    const int boxH = pad * 2 + lineH * qMax(left.size(), right.size());

    int bx = hx + 10;
    if (bx + boxW > width() - 2)
        bx = hx - 10 - boxW;
    bx = qMax(2, bx);
    const int by = qBound(2, l.plot1.top(), qMax(2, height() - boxH - 2));

    QColor bg = palette().color(QPalette::ToolTipBase);
    bg.setAlpha(245);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(palette().color(QPalette::Mid));
    p.setBrush(bg);
    p.drawRoundedRect(QRect(bx, by, boxW, boxH), 3, 3);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setBrush(Qt::NoBrush);

    const auto drawColumn = [&](const QVector<InfoLine>& lines, int x0) {
        int ty = by + pad;
        for (const InfoLine& ln : lines) {
            int tx = x0;
            if (ln.chip.isValid()) {
                p.fillRect(QRect(tx, ty + (lineH - chip) / 2, chip, chip), ln.chip);
                tx += chip + 4;
            }
            p.setPen(palette().color(QPalette::ToolTipText));
            p.drawText(tx, ty + fm.ascent(), ln.text);
            ty += lineH;
        }
    };
    drawColumn(left, bx + pad);
    drawColumn(right, bx + pad + leftW + columnGap);
}

void TimelineHistogramWidget::drawInfoBox(QPainter& p, const Layout& l,
                                          const QString& text, int centerX) const
{
    const QFontMetrics fm = fontMetrics();
    const int pad = 6;
    const int boxW = fm.horizontalAdvance(text) + pad * 2;
    const int boxH = fm.height() + pad * 2;
    const int bx = qBound(2, centerX - boxW / 2, qMax(2, width() - boxW - 2));
    const int by = qMax(2, l.plot1.top());

    QColor bg = palette().color(QPalette::ToolTipBase);
    bg.setAlpha(245);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(palette().color(QPalette::Mid));
    p.setBrush(bg);
    p.drawRoundedRect(QRect(bx, by, boxW, boxH), 3, 3);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setBrush(Qt::NoBrush);
    p.setPen(palette().color(QPalette::ToolTipText));
    p.drawText(bx + pad, by + pad + fm.ascent(), text);
}

void TimelineHistogramWidget::paintDragOverlay(QPainter& p, const Layout& l) const
{
    const int x0 = qMin(m_pressPos.x(), m_dragCurX);
    const int x1 = qMax(m_pressPos.x(), m_dragCurX);
    const QRect sel(x0, l.plot1.top(), x1 - x0 + 1, l.plot2.bottom() - l.plot1.top() + 1);

    const AppTheme& t = AppTheme::instance();
    QColor fill = t.selectionFill;
    fill.setAlpha(70);
    p.fillRect(sel, fill);
    QColor edge = t.badgeBg;
    edge.setAlpha(200);
    p.setPen(edge);
    p.drawLine(sel.left(), sel.top(), sel.left(), sel.bottom());
    p.drawLine(sel.right(), sel.top(), sel.right(), sel.bottom());

    const qint64 span = qMax<qint64>(1, m_tMax - m_tMin);
    const qint64 from = m_tMin + qint64(qBound(0, x0 - l.plotX, l.plotW - 1)) * span / l.plotW;
    const qint64 to   = m_tMin + qint64(qBound(0, x1 - l.plotX, l.plotW - 1) + 1) * span / l.plotW;
    drawInfoBox(p, l, rangeText(from, to), (x0 + x1) / 2);
}

void TimelineHistogramWidget::paintZoomOverlay(QPainter& p, const Layout& l) const
{
    const qint64 span = qMax<qint64>(1, m_tMax - m_tMin);
    const auto xOf = [&](qint64 ms) {
        const qint64 col = qBound<qint64>(0, (ms - m_tMin) * l.plotW / span, qint64(l.plotW));
        return l.plotX + int(col);
    };
    const int x0 = xOf(m_pendingMin);
    const int x1 = xOf(m_pendingMax);

    // Затемняем то, что останется за пределами будущего окна (при
    // отдалении pending-границы шире данных — затемнять нечего).
    QColor shade = palette().color(QPalette::Window);
    shade.setAlpha(160);
    const int top = l.plot1.top();
    const int h = l.plot2.bottom() - top + 1;
    if (x0 > l.plotX)
        p.fillRect(QRect(l.plotX, top, x0 - l.plotX, h), shade);
    if (x1 < l.plotX + l.plotW)
        p.fillRect(QRect(x1, top, l.plotX + l.plotW - x1, h), shade);

    QColor edge = AppTheme::instance().badgeBg;
    edge.setAlpha(200);
    p.setPen(edge);
    p.drawLine(x0, top, x0, top + h - 1);
    p.drawLine(x1, top, x1, top + h - 1);

    drawInfoBox(p, l, rangeText(m_pendingMin, m_pendingMax), (x0 + x1) / 2);
}

void TimelineHistogramWidget::paintEvent(QPaintEvent* /*event*/)
{
    if (m_cacheDirty || m_cache.size() != size() * devicePixelRatio())
        renderCache();

    QPainter p(this);
    p.drawPixmap(0, 0, m_cache);

    if (!m_hasData)
        return;

    const Layout l = layoutForSize(size());

    // Маркер позиции текущей строки списка.
    if (m_currentTime.isValid()) {
        const qint64 ms = m_currentTime.toMSecsSinceEpoch();
        if (ms >= m_tMin && ms <= m_tMax) {
            const qint64 span = qMax<qint64>(1, m_tMax - m_tMin);
            const int x = l.plotX
                + qMin(l.plotW - 1, int((ms - m_tMin) * l.plotW / span));
            QColor c = AppTheme::instance().badgeBg;
            c.setAlpha(170);
            p.setPen(c);
            p.drawLine(x, l.plot1.top(), x, l.plot2.bottom());
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawPolygon(QPolygon({ QPoint(x - 3, l.plot1.top() - 4),
                                     QPoint(x + 3, l.plot1.top() - 4),
                                     QPoint(x, l.plot1.top() + 1) }));
            p.setRenderHint(QPainter::Antialiasing, false);
            p.setBrush(Qt::NoBrush);
        }
    }

    paintBookmarkFlags(p, l);

    if (m_dragging)
        paintDragOverlay(p, l);
    else if (m_zoomPending)
        paintZoomOverlay(p, l);
    else if (!flagAtPoint(m_hoverPos)) // над флажком — его подсказка, не корзины
        paintHoverOverlay(p, l);
}

// ---------------------------------------------------------------------------
// Закладки на шкале (U-55)
// ---------------------------------------------------------------------------

void TimelineHistogramWidget::markFlagsDirty()
{
    m_flagsDirty = true;
    update();
}

void TimelineHistogramWidget::ensureFlags() const
{
    if (!m_flagsDirty)
        return;
    m_flagsDirty = false;
    m_flags.clear();
    if (!m_model || !m_hasData)
        return;
    const BookmarkStore& store = m_model->bookmarks();
    if (store.isEmpty())
        return;

    // Фильтр времени: шкала — его диапазон (сетка выходит за него на долю
    // корзины), закладка вне фильтра флажка не получает.
    const bool timeFiltered = m_model->startTimeFilter().isValid() || m_model->endTimeFilter().isValid();
    struct Item {
        int bin;
        qint64 ms;
        QString path;
        qint64 line;
        int id;
        bool hidden;
    };
    QVector<Item> items;
    const QVector<Bookmark> list = store.bookmarks();
    items.reserve(list.size());
    for (const Bookmark& b : list) {
        if (!b.key.isValid() || !b.key.hasTimestamp())
            continue;
        const qint64 ms = b.key.timestampMs;
        if (ms < m_grid.startMs || ms >= m_grid.endMs())
            continue;
        if (timeFiltered && (ms < m_rangeMin || ms > m_rangeMax))
            continue;
        bool hidden = false;
        switch (store.status(b.id)) {
        case BookmarkStore::Status::Visible:
            break;
        case BookmarkStore::Status::Hidden:
            hidden = true;
            break;
        case BookmarkStore::Status::Pending:
        case BookmarkStore::Status::Missing:
            continue;
        }
        items.append({ m_grid.binOf(ms), ms, b.filePath, b.line, b.id, hidden });
    }
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        if (a.bin != b.bin)
            return a.bin < b.bin;
        if (a.ms != b.ms)
            return a.ms < b.ms;
        if (a.path != b.path)
            return a.path < b.path;
        if (a.line != b.line)
            return a.line < b.line;
        return a.id < b.id;
    });
    for (const Item& it : std::as_const(items)) {
        if (m_flags.isEmpty() || m_flags.last().bin != it.bin) {
            BookmarkFlag f;
            f.bin = it.bin;
            f.muted = true;
            m_flags.append(f);
        }
        BookmarkFlag& f = m_flags.last();
        f.ids.append(it.id);
        f.times.append(it.ms);
        f.muted = f.muted && it.hidden;
    }
}

const TimelineHistogramWidget::BookmarkFlag* TimelineHistogramWidget::flagAt(int bin) const
{
    ensureFlags();
    const auto it = std::lower_bound(m_flags.cbegin(), m_flags.cend(), bin,
                                     [](const BookmarkFlag& f, int b) { return f.bin < b; });
    return it != m_flags.cend() && it->bin == bin ? &*it : nullptr;
}

QRect TimelineHistogramWidget::flagRectFor(int bin, const Layout& l) const
{
    // Середина столбика корзины (столбик — корзина минус зазор, как в
    // renderCache); флажок — лента с вырезом снизу, высотой в полосу.
    const int x0 = binLeft(bin, l.plotW);
    const int full = qMax(1, binLeft(bin + 1, l.plotW) - x0);
    const int bw = full > kBarPx ? full - kGapPx : full;
    const int cx = l.plotX + x0 + bw / 2;
    const int h = l.flags.height() - 2;
    const int w = qMax(5, (h * 3 / 4) | 1);
    return QRect(cx - w / 2, l.flags.top() + 1, w, h);
}

const TimelineHistogramWidget::BookmarkFlag* TimelineHistogramWidget::flagAtPoint(const QPoint& pos) const
{
    if (!m_model || !m_hasData || pos.x() < 0)
        return nullptr;
    const Layout l = layoutForSize(size());
    if (pos.y() < l.flags.top() || pos.y() > l.flags.bottom())
        return nullptr;
    ensureFlags();
    // Ближайший флажок, в чей прямоугольник (с запасом 2 px) попала точка.
    const BookmarkFlag* best = nullptr;
    int bestDist = 0;
    for (const BookmarkFlag& f : std::as_const(m_flags)) {
        const QRect r = flagRectFor(f.bin, l).adjusted(-2, 0, 2, 0);
        if (pos.x() < r.left() || pos.x() > r.right())
            continue;
        const int d = qAbs(pos.x() - r.center().x());
        if (!best || d < bestDist) {
            best = &f;
            bestDist = d;
        }
    }
    return best;
}

QColor TimelineHistogramWidget::bookmarkFlagColor(bool muted) const
{
    // Цвет отметки закладки на полосе прокрутки (R-6); скрытая фильтром —
    // треть его на фоне графика.
    const QColor c = AppTheme::instance().gutterBookmark;
    if (!muted)
        return c;
    const QColor base = palette().color(QPalette::Base);
    const auto mix = [](int a, int b) { return (a + 2 * b + 1) / 3; };
    return QColor(mix(c.red(), base.red()), mix(c.green(), base.green()), mix(c.blue(), base.blue()));
}

void TimelineHistogramWidget::paintBookmarkFlags(QPainter& p, const Layout& l) const
{
    ensureFlags();
    if (m_flags.isEmpty())
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(Qt::NoPen);
    // Приглушённые — первыми: яркий флажок соседней корзины поверх.
    for (int pass = 0; pass < 2; ++pass) {
        for (const BookmarkFlag& f : std::as_const(m_flags)) {
            if (f.muted != (pass == 0))
                continue;
            const QRect r = flagRectFor(f.bin, l);
            const int notch = qMax(2, r.height() / 3);
            p.setBrush(bookmarkFlagColor(f.muted));
            p.drawPolygon(QPolygon({ QPoint(r.left(), r.top()),
                                     QPoint(r.left() + r.width(), r.top()),
                                     QPoint(r.left() + r.width(), r.top() + r.height()),
                                     QPoint(r.left() + r.width() / 2, r.top() + r.height() - notch),
                                     QPoint(r.left(), r.top() + r.height()) }));
        }
    }
    p.restore();
}

void TimelineHistogramWidget::activateFlag(const BookmarkFlag& flag)
{
    if (flag.ids.isEmpty())
        return;
    // Повторный щелчок по тому же флажку (тот же набор закладок) — следующая.
    int index = 0;
    if (flag.bin == m_lastFlagBin && flag.ids == m_lastFlagIds)
        index = (m_lastFlagIndex + 1) % flag.ids.size();
    m_lastFlagBin = flag.bin;
    m_lastFlagIds = flag.ids;
    m_lastFlagIndex = index;
    emit bookmarkActivated(flag.ids[index]);
}

QVector<int> TimelineHistogramWidget::bookmarkFlagBins() const
{
    ensureFlags();
    QVector<int> bins;
    for (const BookmarkFlag& f : std::as_const(m_flags))
        bins.append(f.bin);
    return bins;
}

QRect TimelineHistogramWidget::bookmarkFlagRect(int bin) const
{
    return flagAt(bin) ? flagRectFor(bin, layoutForSize(size())) : QRect();
}

QVector<int> TimelineHistogramWidget::bookmarkFlagIds(int bin) const
{
    const BookmarkFlag* f = flagAt(bin);
    return f ? f->ids : QVector<int>();
}

bool TimelineHistogramWidget::bookmarkFlagMuted(int bin) const
{
    const BookmarkFlag* f = flagAt(bin);
    return f && f->muted;
}

QStringList TimelineHistogramWidget::bookmarkFlagText(int bin) const
{
    QStringList out;
    const BookmarkFlag* f = flagAt(bin);
    if (!f || !m_model)
        return out;
    const BookmarkStore& store = m_model->bookmarks();
    // Дата — только если шкала тянется на несколько дней.
    const bool severalDays = QDateTime::fromMSecsSinceEpoch(m_tMin).date()
                          != QDateTime::fromMSecsSinceEpoch(m_tMax - 1).date();
    const QString timeFmt = severalDays ? QStringLiteral("dd.MM.yyyy HH:mm:ss.zzz")
                                        : QStringLiteral("HH:mm:ss.zzz");
    const int shown = qMin<int>(int(f->ids.size()), kMaxFlagTipLines);
    for (int i = 0; i < shown; ++i) {
        const Bookmark* b = store.find(f->ids[i]);
        if (!b)
            continue;
        QString preview = b->preview.simplified();
        if (preview.size() > 80)
            preview = preview.left(79) + QChar(0x2026);
        QString line = QDateTime::fromMSecsSinceEpoch(f->times[i]).toString(timeFmt) + QStringLiteral("  ");
        if (!b->note.isEmpty())
            line += b->note + QStringLiteral(" — ");
        line += preview;
        if (store.status(b->id) == BookmarkStore::Status::Hidden)
            line += tr("  (hidden by filter)");
        out << line;
    }
    if (f->ids.size() > shown)
        out << tr("+%1 more").arg(f->ids.size() - shown);
    return out;
}

bool TimelineHistogramWidget::event(QEvent* event)
{
    if (event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        if (const BookmarkFlag* f = flagAtPoint(help->pos())) {
            QToolTip::showText(help->globalPos(), bookmarkFlagText(f->bin).join(QLatin1Char('\n')), this,
                               flagRectFor(f->bin, layoutForSize(size())));
        } else {
            QToolTip::hideText();
            event->ignore();
        }
        return true;
    }
    return QWidget::event(event);
}

void TimelineHistogramWidget::resizeEvent(QResizeEvent* event)
{
    m_cacheDirty = true;
    // Число корзин зависит от ширины (U-52): пересчёт — только если сетка
    // для новой ширины другая, и через дебаунс таймера пересборки (протяжка
    // края дока не считает на каждый пиксель); до него прежние корзины
    // растягиваются по новой ширине.
    if (m_hasData) {
        const int maxBins = maxBinsForWidth(layoutForSize(event->size()).plotW);
        if (!(TimeBins::chooseGrid(m_rangeMin, m_rangeMax, maxBins, m_utcOffsetMs) == m_grid))
            scheduleRebuild();
    }
    QWidget::resizeEvent(event);
}

void TimelineHistogramWidget::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::FontChange)
        m_cacheDirty = true;
    QWidget::changeEvent(event);
}

void TimelineHistogramWidget::mouseMoveEvent(QMouseEvent* event)
{
    m_hoverPos = event->pos();
    const Qt::CursorShape shape = m_pressPos.x() < 0 && flagAtPoint(event->pos())
        ? Qt::PointingHandCursor : Qt::CrossCursor;
    if (cursor().shape() != shape)
        setCursor(shape);
    if (m_pressPos.x() >= 0) {
        const Layout l = layoutForSize(size());
        m_dragCurX = qBound(l.plotX, event->pos().x(), l.plotX + l.plotW - 1);
        if (!m_dragging && qAbs(m_dragCurX - m_pressPos.x()) >= kDragThresholdPx)
            m_dragging = true;
    }
    update();
    QWidget::mouseMoveEvent(event);
}

void TimelineHistogramWidget::mousePressEvent(QMouseEvent* event)
{
    // Правая кнопка во время протяжки — отмена выделения (и не показывать
    // контекстное меню по этому же клику).
    if (event->button() == Qt::RightButton && m_pressPos.x() >= 0) {
        endPress();
        m_suppressContextMenu = true;
        update();
        event->accept();
        return;
    }
    // Нажатие на флажок закладки (U-55) — переход по отпусканию над ним;
    // протяжку не начинает.
    if (event->button() == Qt::LeftButton) {
        if (const BookmarkFlag* f = flagAtPoint(event->pos())) {
            m_flagPressBin = f->bin;
            event->accept();
            return;
        }
    }
    if (event->button() == Qt::LeftButton && m_hasData) {
        const Layout l = layoutForSize(size());
        const int x = event->pos().x();
        if (x >= l.plotX && x < l.plotX + l.plotW) {
            // Клик или начало протяжки — решается в mouseReleaseEvent.
            m_pressPos = event->pos();
            m_dragCurX = x;
            m_dragging = false;
            // Esc отменяет протяжку (U-53): фокуса у графика нет (он не
            // отнимает его у лога), поэтому клавишу ловит фильтр приложения
            // на время нажатой кнопки (захват клавиатуры есть не у всех
            // платформ).
            if (!m_escFilterInstalled) {
                qApp->installEventFilter(this);
                m_escFilterInstalled = true;
            }
            event->accept();
            return;
        }
    }
    QWidget::mousePressEvent(event);
}

void TimelineHistogramWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && m_flagPressBin >= 0) {
        const int bin = m_flagPressBin;
        m_flagPressBin = -1;
        const BookmarkFlag* f = flagAtPoint(event->pos());
        if (f && f->bin == bin) {
            const BookmarkFlag flag = *f; // сигнал может пересчитать флажки
            activateFlag(flag);
        }
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && m_pressPos.x() >= 0) {
        const QPoint press = m_pressPos;
        const bool wasDragging = m_dragging;
        endPress();

        if (m_hasData) {
            const Layout l = layoutForSize(size());
            if (wasDragging) {
                // Интервал — от начала левой колонки до конца правой.
                const qint64 span = qMax<qint64>(1, m_tMax - m_tMin);
                const int x0 = qMin(press.x(), m_dragCurX) - l.plotX;
                const int x1 = qMax(press.x(), m_dragCurX) - l.plotX;
                const qint64 from = m_tMin + qint64(qBound(0, x0, l.plotW - 1)) * span / l.plotW;
                const qint64 to   = m_tMin + qint64(qBound(0, x1, l.plotW - 1) + 1) * span / l.plotW;
                emit timeRangeSelected(QDateTime::fromMSecsSinceEpoch(from),
                                       QDateTime::fromMSecsSinceEpoch(to));
            } else {
                const bool preferErrors = press.y() >= l.label2.top()
                                       && press.y() <= l.plot2.bottom();
                emit timeClicked(QDateTime::fromMSecsSinceEpoch(timeAtX(press.x(), l)),
                                 preferErrors);
            }
        }
        update();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void TimelineHistogramWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
    // Двойной щелчок по столбику — фильтр времени на его корзину (U-53).
    // Первый щелчок пары уже перешёл к строке (timeClicked); второй нажатием
    // не считается — протяжка не начинается, отпускание ничего не шлёт.
    if (event->button() == Qt::LeftButton) {
        // Второе нажатие двойного щелчка по флажку — ещё один щелчок по нему
        // (следующая закладка корзины), фильтр корзины не ставится.
        if (const BookmarkFlag* f = flagAtPoint(event->pos())) {
            m_flagPressBin = f->bin;
            event->accept();
            return;
        }
        const int bin = binAtPoint(event->pos());
        if (bin >= 0) {
            endPress();
            const auto range = binFilterRange(bin);
            emit timeRangeSelected(range.first, range.second);
            update();
            event->accept();
            return;
        }
    }
    QWidget::mouseDoubleClickEvent(event);
}

void TimelineHistogramWidget::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape && m_pressPos.x() >= 0) {
        // Отмена протяжки: фильтр не меняется, выделение исчезает, а
        // отпускание кнопки ничего не шлёт (нажатия больше нет).
        endPress();
        update();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void TimelineHistogramWidget::wheelEvent(QWheelEvent* event)
{
    if (!(event->modifiers() & Qt::ControlModifier) || !m_hasData) {
        QWidget::wheelEvent(event);
        return;
    }
    const Layout l = layoutForSize(size());
    const int x = int(event->position().x());
    if (x < l.plotX || x >= l.plotX + l.plotW) {
        event->accept();
        return;
    }

    // База — накопленный незакоммиченный зум либо текущие границы шкалы.
    const qint64 curMin = m_zoomPending ? m_pendingMin : m_tMin;
    const qint64 curMax = m_zoomPending ? m_pendingMax : m_tMax;

    // Предел отдаления — полный диапазон файла (allEntries, а не текущая
    // отфильтрованная выборка): zoom-out после зума выделением раздвигает
    // фильтр вплоть до целого файла и останавливается на его границах.
    qint64 fullMin = curMin, fullMax = curMax;
    if (m_model) {
        const auto range = m_model->fullTimeRange();
        if (range.first.isValid()) {
            fullMin = qMin(fullMin, range.first.toMSecsSinceEpoch());
            fullMax = qMax(fullMax, range.second.toMSecsSinceEpoch());
        }
    }

    // Время под курсором — якорь: остаётся на том же x после зума.
    const double frac = double(x - l.plotX) / l.plotW;
    const double anchor = double(curMin) + frac * double(curMax - curMin);

    const double steps = event->angleDelta().y() / 120.0;
    const double factor = std::pow(1.5, steps); // >1 — приближение
    double newSpan = double(curMax - curMin) / factor;
    newSpan = qMax(newSpan, 100.0); // не уже 100 мс

    m_pendingMin = qMax(qint64(anchor - frac * newSpan), fullMin);
    m_pendingMax = qMin(qint64(anchor + (1.0 - frac) * newSpan), fullMax);
    if (m_pendingMax <= m_pendingMin)
        m_pendingMax = m_pendingMin + 1;
    m_zoomPending = true;
    m_zoomCommitTimer->start(); // рестарт паузы на каждом тике
    update();
    event->accept();
}

void TimelineHistogramWidget::contextMenuEvent(QContextMenuEvent* event)
{
    if (m_suppressContextMenu) {
        m_suppressContextMenu = false;
        event->accept();
        return;
    }

    std::unique_ptr<QMenu> menu(createContextMenu(event->pos()));
    menu->exec(event->globalPos());
    event->accept();
}

QMenu* TimelineHistogramWidget::createContextMenu(const QPoint& pos)
{
    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("timelineMenu"));
    menu->setToolTipsVisible(true);

    // Корзина под точкой: границы снимаются сейчас — пока меню открыто,
    // гистограмма может пересобраться.
    const int bin = binAtPoint(pos);
    const bool haveBin = bin >= 0;
    const QString interval = haveBin ? binIntervalText(bin) : QString();
    const auto range = haveBin ? binFilterRange(bin) : QPair<QDateTime, QDateTime>();

    // Над флажком закладки (U-55): переход и снятие — первыми.
    if (const BookmarkFlag* f = flagAtPoint(pos)) {
        const QVector<int> ids = f->ids;
        QAction* go = menu->addAction(tr("Go to Bookmark"));
        go->setObjectName(QStringLiteral("timelineGoToBookmark"));
        connect(go, &QAction::triggered, this, [this, first = ids.first()]() {
            emit bookmarkActivated(first);
        });
        QAction* remove = menu->addAction(ids.size() == 1 ? tr("Remove Bookmark")
                                                          : tr("Remove %n Bookmarks", nullptr, int(ids.size())));
        remove->setObjectName(QStringLiteral("timelineRemoveBookmark"));
        connect(remove, &QAction::triggered, this, [this, ids]() {
            if (!m_model)
                return;
            for (int id : ids)
                m_model->bookmarks().remove(id);
        });
        menu->addSeparator();
    }

    QAction* show = menu->addAction(haveBin ? tr("Show Only This Interval (%1)").arg(interval)
                                            : tr("Show Only This Interval"));
    show->setObjectName(QStringLiteral("timelineShowInterval"));
    show->setEnabled(haveBin);
    show->setToolTip(haveBin ? tr("Set the time filter of the tab to %1").arg(interval)
                             : tr("Right-click a bar to filter by its interval"));
    connect(show, &QAction::triggered, this, [this, range]() {
        emit timeRangeSelected(range.first, range.second);
    });

    QAction* copy = menu->addAction(tr("Copy Interval"));
    copy->setObjectName(QStringLiteral("timelineCopyInterval"));
    copy->setEnabled(haveBin);
    if (haveBin)
        copy->setToolTip(interval);
    connect(copy, &QAction::triggered, this, [interval]() {
        QGuiApplication::clipboard()->setText(interval);
    });

    // Сравнение с предыдущим интервалом (F-24): у корзины — её границы, у
    // фильтра времени с обеими границами — его.
    menu->addSeparator();
    QAction* compare = menu->addAction(haveBin ? tr("Compare with Previous Interval (%1)").arg(interval)
                                               : tr("Compare with Previous Interval"));
    compare->setObjectName(QStringLiteral("timelineCompareInterval"));
    compare->setEnabled(haveBin);
    compare->setToolTip(haveBin ? tr("Show the interval %1 and list in the Patterns panel what changed since the "
                                     "interval of the same length before it")
                                      .arg(interval)
                                : tr("Right-click a bar to compare its interval with the previous one"));
    connect(compare, &QAction::triggered, this, [this, range]() {
        emit compareRequested(range.first, range.second);
    });
    const bool haveFilter = m_model && m_model->startTimeFilter().isValid() && m_model->endTimeFilter().isValid();
    const QDateTime filterFrom = haveFilter ? m_model->startTimeFilter() : QDateTime();
    const QDateTime filterTo = haveFilter ? m_model->endTimeFilter() : QDateTime();
    QAction* compareFilter = menu->addAction(tr("Compare Time Filter with Previous Interval"));
    compareFilter->setObjectName(QStringLiteral("timelineCompareFilter"));
    compareFilter->setEnabled(haveFilter);
    compareFilter->setToolTip(haveFilter ? tr("List in the Patterns panel what changed in the time filter interval "
                                              "since the interval of the same length before it")
                                         : tr("Drag over the timeline to set a time filter first"));
    connect(compareFilter, &QAction::triggered, this, [this, filterFrom, filterTo]() {
        emit compareRequested(filterFrom, filterTo);
    });

    // Быстрые интервалы (U-66): от ПОСЛЕДНЕЙ метки лога (fullTimeRange).
    menu->addSeparator();
    const auto fullRange = m_model ? m_model->fullTimeRange() : QPair<QDateTime, QDateTime>{};
    const bool hasRange = fullRange.first.isValid() && fullRange.second.isValid()
                        && fullRange.first <= fullRange.second;
    struct QuickDef { qint64 ms; const char* text; const char* objectName; };
    static constexpr QuickDef kQuickDefs[] = {
        { 5LL * 60 * 1000,       "Last 5 min",  "timelineQuickLast5m" },
        { 15LL * 60 * 1000,      "Last 15 min", "timelineQuickLast15m" },
        { 60LL * 60 * 1000,      "Last 1 h",    "timelineQuickLast1h" },
        { 24LL * 60 * 60 * 1000, "Last 24 h",   "timelineQuickLast24h" },
    };
    for (const QuickDef& def : kQuickDefs) {
        QAction* qa = menu->addAction(tr(def.text));
        qa->setObjectName(QString::fromLatin1(def.objectName));
        qa->setEnabled(hasRange);
        qa->setToolTip(hasRange
            ? tr("Filter to the %1 before the last timestamp in this tab (%2)")
                  .arg(tr(def.text).toLower(),
                       fullRange.second.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")))
            : tr("The log has no timestamps yet"));
        if (hasRange) {
            const auto win = GoToLocation::lastTimeWindow(fullRange, def.ms);
            connect(qa, &QAction::triggered, this, [this, win]() {
                emit quickRangeRequested(win.first, win.second);
            });
        }
    }

    menu->addSeparator();
    QAction* reset = menu->addAction(tr("Reset Time Filter"));
    reset->setObjectName(QStringLiteral("timelineResetTimeFilter"));
    reset->setEnabled(m_model && (m_model->startTimeFilter().isValid()
                                  || m_model->endTimeFilter().isValid()));
    connect(reset, &QAction::triggered, this, &TimelineHistogramWidget::resetRequested);
    return menu;
}

void TimelineHistogramWidget::leaveEvent(QEvent* event)
{
    m_hoverPos = QPoint(-1, -1);
    if (cursor().shape() != Qt::CrossCursor)
        setCursor(Qt::CrossCursor);
    update();
    QWidget::leaveEvent(event);
}

QSize TimelineHistogramWidget::sizeHint() const
{
    return QSize(800, 132);
}

QSize TimelineHistogramWidget::minimumSizeHint() const
{
    return QSize(240, 104);
}
