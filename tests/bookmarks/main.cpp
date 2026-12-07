// ============================================================================
// bookmarks — закладки с заметками (R-2): BookmarkStore, роль BookmarkRole,
// переходы F2 / Shift+F2 и панель Bookmarks, на обоих бэкендах.
//
// Модель (документ, собранный как во вкладке, testdocuments.h):
//   • постановка, снятие, заметка; роль отвечает «да» ровно на строках
//     закладок — сверка с ключами строк перебором;
//   • все 38 конфигураций фильтров logstore_equivalence (filterconfigs.h):
//     роль на видимых строках, статус Visible / Hidden, переход к скрытой —
//     к ближайшей видимой, следующая / предыдущая — против перебора;
//   • дозапись хвоста; слитая вкладка из двух файлов; строка продолжения
//     многострочной записи (закладка — на физической строке).
// Вкладка (LogViewWidget на живых файлах, резидентная и индексная):
//   • Ctrl+F2 по выбранной строке, F2 / Shift+F2 с исходами (дальше, через
//     край, единственная, нет);
//   • полная перезагрузка того же содержимого (файл удалён и создан заново);
//   • переписанный файл: строка с тем же текстом — закладка жива, другая или
//     пропавшая — «строка не найдена», без отметки на чужой строке;
//   • рост файла за порог — вкладка становится индексной, закладки на месте;
//   • панель: карточки, статус «скрыта фильтром», переход щелчком, заметка,
//     удаление, Clear All;
//   • объединение вкладок (addFilesFrom) переносит закладки источника в
//     приёмник: на своих строках, с заметками (R-4, шаг 1), оба бэкенда.
// ============================================================================

#include "appsettings.h"
#include "bookmarkpanelwidget.h"
#include "bookmarkstore.h"
#include "filterconfigs.h"
#include "logviewwidget.h"
#include "testdocuments.h"

#include "LogListView.h"

#include <QAbstractButton>
#include <QApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QMessageBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>

#include <cstdio>

using namespace testdocs;

static int failures = 0;
static int checks = 0;
static QString g_context;
#define U8(s) ((s).toUtf8().constData())
#define CHECK(condition, label) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        if (failures < 200) \
            std::fprintf(stderr, "FAIL [%s]: %s (line %d)\n", U8(g_context), \
                         U8(QString(label)), __LINE__); \
    } \
} while (0)

using LineId = QPair<QString, qint64>;

static LineId lineOf(const RecordKey& key)
{
    return { key.file ? key.file->filePath : QString(), key.line };
}

// ---------------------------------------------------------------------------
// Сверки
// ---------------------------------------------------------------------------

// Роль на каждой видимой строке против множества строк закладок; статусы
// закладок против того, видна ли их строка.
static void checkRoles(const LogModel& model, const QSet<LineId>& expected,
                       const QString& phase)
{
    const BookmarkStore& store = model.bookmarks();
    int shown = 0;
    for (int row = 0; row < model.rowCount(); ++row) {
        const bool want = expected.contains(lineOf(model.keyAt(row)));
        const bool got = model.data(model.index(row, 0), LogModel::BookmarkRole).toBool();
        CHECK(want == got, QStringLiteral("%1: роль строки %2 — %3, ожидалось %4")
                               .arg(phase).arg(row).arg(got).arg(want));
        shown += got ? 1 : 0;
    }
    int visible = 0;
    for (const Bookmark& b : store.bookmarks()) {
        if (!expected.contains({ b.filePath, b.line }))
            continue; // потерянные (переписанный файл) проверяются отдельно
        const int row = model.rowForKey(b.key);
        const BookmarkStore::Status st = store.status(b.id);
        if (row >= 0) {
            ++visible;
            CHECK(st == BookmarkStore::Status::Visible,
                  QStringLiteral("%1: строка %2 видна, статус %3").arg(phase).arg(b.line).arg(int(st)));
            CHECK(store.visibleRow(b.id) == row && store.targetRow(b.id) == row,
                  QStringLiteral("%1: строка закладки %2").arg(phase).arg(b.line));
        } else {
            CHECK(st == BookmarkStore::Status::Hidden,
                  QStringLiteral("%1: строка %2 скрыта, статус %3").arg(phase).arg(b.line).arg(int(st)));
            // Переход к скрытой — к ближайшей видимой (как у nearestRowForKey).
            CHECK(store.targetRow(b.id) == model.nearestRowForKey(b.key),
                  QStringLiteral("%1: переход к скрытой %2").arg(phase).arg(b.line));
            CHECK(model.rowCount() == 0 || store.targetRow(b.id) >= 0,
                  QStringLiteral("%1: скрытой %2 некуда вести").arg(phase).arg(b.line));
        }
    }
    CHECK(visible == shown, QStringLiteral("%1: отметок %2, видимых закладок %3")
                                .arg(phase).arg(shown).arg(visible));
}

// Следующая / предыдущая закладка — независимый перебор видимых строк.
static int bruteNext(const LogModel& model, int start, bool forward)
{
    QVector<int> rows;
    for (int row = 0; row < model.rowCount(); ++row)
        if (model.data(model.index(row, 0), LogModel::BookmarkRole).toBool())
            rows << row;
    if (rows.isEmpty())
        return -1;
    if (start < 0)
        return forward ? rows.first() : rows.last();
    if (forward) {
        for (const int r : rows)
            if (r > start)
                return r;
        return rows.first();
    }
    for (int i = rows.size() - 1; i >= 0; --i)
        if (rows[i] < start)
            return rows[i];
    return rows.last();
}

static void checkNavigation(const LogModel& model, const QString& phase)
{
    const BookmarkStore& store = model.bookmarks();
    QVector<int> starts = { -1, 0, model.rowCount() / 2, model.rowCount() - 1 };
    starts += store.visibleRows();
    for (const int start : starts) {
        if (start >= model.rowCount())
            continue;
        for (const bool forward : { true, false }) {
            const int want = bruteNext(model, start, forward);
            const int got = store.nextRow(start, forward);
            CHECK(want == got, QStringLiteral("%1: %2 от %3 — %4, ожидалось %5")
                                   .arg(phase, forward ? "вперёд" : "назад")
                                   .arg(start).arg(got).arg(want));
        }
    }
}

// Строки для закладок: равномерно по документу плюс первая, последняя и
// строка продолжения многострочной записи.
static QVector<int> pickRows(const LogModel& model)
{
    QVector<int> rows;
    const int n = model.rowCount();
    for (int i = 0; i < 14 && n > 0; ++i)
        rows << int((qint64(i) * n) / 14);
    if (n > 0)
        rows << n - 1;
    for (int row = n / 3; row < n; ++row) {
        if (model.messageAt(row).startsWith(QStringLiteral("    at "))) {
            rows << row;
            break;
        }
    }
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    return rows;
}

// ---------------------------------------------------------------------------
// Модель: постановка, снятие, 33 конфигурации, дозапись
// ---------------------------------------------------------------------------

static void runModelScenario(const QString& name, Document doc, const QString& schema,
                             const QStringList& fieldNames, bool resident)
{
    g_context = name;
    for (const QString& e : doc.errors)
        CHECK(false, e);
    LogModel& model = *doc.model;
    model.setAvailableFields(fieldNames);
    BookmarkStore& store = model.bookmarks();
    CHECK(model.rowCount() > 100, QStringLiteral("документ загружен"));

    // ---- Постановка, заметка, снятие ------------------------------------------
    QSet<LineId> expected;
    const QVector<int> rows = pickRows(model);
    for (int i = 0; i < rows.size(); ++i) {
        const int id = store.add(rows[i], QStringLiteral("note %1").arg(i));
        CHECK(id >= 0, QStringLiteral("закладка на строке %1").arg(rows[i]));
        expected.insert(lineOf(model.keyAt(rows[i])));
        const Bookmark* b = store.find(id);
        CHECK(b && b->note == QStringLiteral("note %1").arg(i), QStringLiteral("заметка"));
        CHECK(b && b->preview == model.messageAt(rows[i]).left(BookmarkStore::kPreviewLength),
              QStringLiteral("фрагмент строки"));
        CHECK(store.add(rows[i]) == id, QStringLiteral("повторная постановка — та же закладка"));
    }
    CHECK(store.count() == rows.size(), QStringLiteral("число закладок"));
    checkRoles(model, expected, QStringLiteral("после постановки"));

    {
        const int row = rows[3];
        const int id = store.idAtRow(row);
        CHECK(store.setNote(id, QStringLiteral("правка")) && store.find(id)->note == QStringLiteral("правка"),
              QStringLiteral("правка заметки"));
        CHECK(!store.toggle(row), QStringLiteral("toggle снимает"));
        CHECK(!model.data(model.index(row, 0), LogModel::BookmarkRole).toBool(),
              QStringLiteral("снятая — без отметки"));
        CHECK(store.count() == rows.size() - 1, QStringLiteral("снятая ушла из списка"));
        CHECK(store.toggle(row), QStringLiteral("toggle ставит снова"));
        CHECK(store.find(store.idAtRow(row))->note.isEmpty(), QStringLiteral("новая — без заметки"));
    }
    checkNavigation(model, QStringLiteral("без фильтров"));

    // Закладка на строке продолжения — на ней самой, а не на начале записи.
    for (const int row : rows) {
        if (!model.messageAt(row).startsWith(QStringLiteral("    at ")))
            continue;
        CHECK(store.nextRow(row - 1, true) == row,
              QStringLiteral("переход к строке продолжения многострочной записи"));
    }

    // ---- 38 конфигураций фильтров ---------------------------------------------
    const QPair<QDateTime, QDateTime> range = model.fullTimeRange();
    const QVector<FilterConfig> configs = allConfigs(range.first, range.second);
    CHECK(configs.size() == 38, QStringLiteral("конфигураций %1").arg(configs.size()));
    for (const FilterConfig& cfg : configs) {
        g_context = name + QStringLiteral(" / ") + cfg.name;
        CHECK(applyConfig(model, cfg, fieldNames), QStringLiteral("фильтр не закончился"));
        pump(5); // отложенная сверка закладок — после сигналов модели
        checkRoles(model, expected, cfg.name);
        checkNavigation(model, cfg.name);
    }
    g_context = name + QStringLiteral(" / после фильтров");
    CHECK(applyConfig(model, FilterConfig(), fieldNames), QStringLiteral("сброс фильтров"));
    checkRoles(model, expected, QStringLiteral("фильтры сняты"));

    // ---- Дозапись хвоста ------------------------------------------------------
    g_context = name + QStringLiteral(" / дозапись");
    const QByteArray more = makeLogBytes(120, 77u, "\n", fixtureBaseTime().addDays(2),
                                         false, true, true);
    const int before = model.rowCount();
    const bool appended = resident ? appendResidentTail(doc, 0, more, schema)
                                   : appendIndexedTail(doc, 0, more, schema);
    CHECK(appended && settle(model), QStringLiteral("дозапись"));
    CHECK(model.rowCount() > before, QStringLiteral("строки дописаны"));
    checkRoles(model, expected, QStringLiteral("после дозаписи"));
    const int tailRow = model.rowCount() - 1;
    CHECK(store.add(tailRow) >= 0, QStringLiteral("закладка на дописанной строке"));
    expected.insert(lineOf(model.keyAt(tailRow)));
    checkRoles(model, expected, QStringLiteral("закладка на хвосте"));
    checkNavigation(model, QStringLiteral("после дозаписи"));

    // ---- Снять все --------------------------------------------------------------
    store.clear();
    CHECK(store.isEmpty(), QStringLiteral("clear"));
    checkRoles(model, {}, QStringLiteral("после clear"));
    CHECK(store.nextRow(-1, true) < 0, QStringLiteral("без закладок переходить некуда"));
}

// ---------------------------------------------------------------------------
// Вкладка на живых файлах
// ---------------------------------------------------------------------------

static QByteArray record(int second, const char* level, const QByteArray& text)
{
    return QByteArray("2026-03-05 10:") + QByteArray::number(second / 60).rightJustified(2, '0')
         + ':' + QByteArray::number(second % 60).rightJustified(2, '0') + ".000 [w] "
         + level + " - " + text + '\n';
}

static bool settled(LogViewWidget& tab)
{
    return waitFor([&] { return !tab.isLoading(); }, 60000) && settle(*tab.model());
}

static void reload(LogViewWidget& tab)
{
    tab.reloadChangedFiles(/*force=*/true);
    CHECK(settled(tab), QStringLiteral("перезагрузка закончилась"));
    pump(5);
}

static bool writeBytes(const QString& path, const QByteArray& bytes)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(bytes) == bytes.size();
}

static int rowOfLine(const LogModel& model, const QString& path, qint64 line)
{
    for (int row = 0; row < model.rowCount(); ++row)
        if (lineOf(model.keyAt(row)) == LineId(path, line))
            return row;
    return -1;
}

static QList<BookmarkCard*> cardsOf(const BookmarkPanelWidget& panel)
{
    QList<BookmarkCard*> cards;
    for (BookmarkCard* c : panel.findChildren<BookmarkCard*>())
        if (!c->isHidden())
            cards << c;
    return cards;
}

static BookmarkCard* cardFor(const BookmarkPanelWidget& panel, int id)
{
    for (BookmarkCard* c : cardsOf(panel))
        if (c->bookmarkId() == id)
            return c;
    return nullptr;
}

static QString statusText(const BookmarkPanelWidget& panel, int id)
{
    BookmarkCard* card = cardFor(panel, id);
    auto* label = card ? card->findChild<QLabel*>(QStringLiteral("bookmarkStatus")) : nullptr;
    return label ? label->text() : QStringLiteral("<нет карточки>");
}

static bool waitStatus(const BookmarkPanelWidget& panel, int id, const QString& text)
{
    return waitFor([&] { return statusText(panel, id) == text; }, 5000);
}

static void selectRow(LogViewWidget& tab, int row)
{
    tab.view()->goToRow(row);
}


// Ответить на ближайший QMessageBox кнопкой answer (вопрос появится внутри
// click() — во вложенном цикле событий).
static void clickQuestion(QMessageBox::StandardButton answer)
{
    if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
        if (QAbstractButton* button = box->button(answer))
            button->click();
        return;
    }
    QTimer::singleShot(10, [answer]() { clickQuestion(answer); });
}

static void answerNextQuestion(QMessageBox::StandardButton answer)
{
    QTimer::singleShot(0, [answer]() { clickQuestion(answer); });
}

static void checkTab(const QDir& dir, const QString& name, const QString& schema)
{
    g_context = name + QStringLiteral(" / вкладка");
    QByteArray bytes;
    for (int i = 0; i < 60; ++i) {
        bytes += record(i, i % 7 == 0 ? "ERROR" : "INFO", "line " + QByteArray::number(i));
        if (i % 10 == 5)
            bytes += "    at continuation of " + QByteArray::number(i) + '\n';
    }
    const QString path = writeFile(dir, name + "-tab.log", bytes);
    LogViewWidget tab;
    tab.setParserPattern(schema);
    tab.setShowFields(true);
    tab.view()->resize(800, 300);
    tab.addLogFile(path);
    CHECK(settled(tab), QStringLiteral("загрузка"));
    LogModel& model = *tab.model();
    BookmarkStore& store = tab.bookmarks();

    // ---- Ctrl+F2 по выбранной строке; F2 / Shift+F2 -----------------------------
    CHECK(!tab.toggleBookmarkAtSelection(), QStringLiteral("без выбранной строки Ctrl+F2 ничего не делает"));
    LogViewWidget::LevelJumpOutcome outcome = LogViewWidget::LevelJumpOutcome::Interrupted;
    QObject::connect(&tab, &LogViewWidget::bookmarkJumpFinished, &tab,
                     [&](bool, LogViewWidget::LevelJumpOutcome o) { outcome = o; });
    tab.goToBookmark(true);
    CHECK(outcome == LogViewWidget::LevelJumpOutcome::NotFound, QStringLiteral("закладок нет — NotFound"));

    // Строки файла: 3 — запись «line 2», 7 — продолжение записи «line 5»,
    // 41 — запись «line 36», 66 — последняя.
    const QVector<qint64> lines = { 3, 7, 41, 66 };
    for (const qint64 line : lines) {
        const int row = rowOfLine(model, path, line);
        CHECK(row >= 0, QStringLiteral("строка %1 есть").arg(line));
        selectRow(tab, row);
        CHECK(tab.toggleBookmarkAtSelection(), QStringLiteral("Ctrl+F2 на строке %1").arg(line));
    }
    CHECK(store.count() == lines.size(), QStringLiteral("четыре закладки"));
    CHECK(model.messageAt(rowOfLine(model, path, 7)).startsWith("    at"),
          QStringLiteral("закладка на строке продолжения"));

    selectRow(tab, rowOfLine(model, path, 20));
    tab.goToBookmark(true);
    CHECK(outcome == LogViewWidget::LevelJumpOutcome::Moved
              && tab.view()->userSelectedRow() == rowOfLine(model, path, 41),
          QStringLiteral("F2 — к следующей, она выбрана"));
    tab.goToBookmark(false);
    CHECK(tab.view()->userSelectedRow() == rowOfLine(model, path, 7), QStringLiteral("Shift+F2 — к предыдущей"));
    selectRow(tab, rowOfLine(model, path, 66));
    tab.goToBookmark(true);
    CHECK(outcome == LogViewWidget::LevelJumpOutcome::Wrapped
              && tab.view()->userSelectedRow() == rowOfLine(model, path, 3),
          QStringLiteral("F2 с последней — через край к первой"));

    // ---- Панель ----------------------------------------------------------------
    BookmarkPanelWidget panel;
    panel.resize(360, 500);
    panel.setLogView(&tab);
    panel.show();
    pump(20);
    CHECK(cardsOf(panel).size() == lines.size(), QStringLiteral("карточки панели: %1").arg(cardsOf(panel).size()));

    const int id40 = store.idAtRow(rowOfLine(model, path, 41));
    BookmarkCard* card40 = cardFor(panel, id40);
    CHECK(card40 != nullptr, QStringLiteral("карточка строки 41"));
    if (card40) {
        auto* note = card40->findChild<QLineEdit*>(QStringLiteral("bookmarkNote"));
        CHECK(note, QStringLiteral("поле заметки"));
        if (note) {
            note->setText(QStringLiteral("первый таймаут"));
            emit note->editingFinished();
            CHECK(store.find(id40)->note == QStringLiteral("первый таймаут"), QStringLiteral("заметка из панели"));
        }
        auto* preview = card40->findChild<QLabel*>(QStringLiteral("bookmarkPreview"));
        CHECK(preview && preview->text().endsWith(QStringLiteral("line 36")), QStringLiteral("фрагмент в карточке"));
    }

    // Фильтр по времени скрывает строку 41 (запись 36): статус и переход.
    model.setTimeRangeFilter(QDateTime(QDate(2026, 3, 5), QTime(10, 0, 0)),
                             QDateTime(QDate(2026, 3, 5), QTime(10, 0, 30)));
    CHECK(settled(tab), QStringLiteral("фильтр"));
    CHECK(waitStatus(panel, id40, QStringLiteral("hidden by filter")),
          QStringLiteral("скрытая отмечена в панели: «%1»").arg(statusText(panel, id40)));
    CHECK(statusText(panel, store.idAtRow(rowOfLine(model, path, 3))).isEmpty(),
          QStringLiteral("видимая — без пометки"));
    if (BookmarkCard* c = cardFor(panel, id40)) {
        auto* go = c->findChild<QToolButton*>(QStringLiteral("bookmarkGo"));
        CHECK(go && go->isEnabled(), QStringLiteral("к скрытой можно перейти"));
        if (go)
            go->click();
        CHECK(tab.view()->userSelectedRow() == model.nearestRowForKey(store.find(id40)->key)
                  && tab.view()->userSelectedRow() >= 0,
              QStringLiteral("переход к скрытой — к ближайшей видимой"));
    }
    model.setTimeRangeFilter(QDateTime(), QDateTime());
    CHECK(settled(tab), QStringLiteral("фильтр снят"));
    CHECK(waitStatus(panel, id40, QString()), QStringLiteral("после снятия фильтра снова видна"));
    if (BookmarkCard* c = cardFor(panel, id40)) {
        if (auto* go = c->findChild<QToolButton*>(QStringLiteral("bookmarkGo")))
            go->click();
        CHECK(tab.view()->userSelectedRow() == rowOfLine(model, path, 41), QStringLiteral("щелчок — переход"));
    }

    // ---- Полная перезагрузка того же содержимого ------------------------------
    g_context = name + QStringLiteral(" / перезагрузка");
    QSet<LineId> expected;
    for (const qint64 line : lines)
        expected.insert({ path, line });
    CHECK(QFile::remove(path), QStringLiteral("файл удалён"));
    reload(tab);
    CHECK(model.rowCount() == 0, QStringLiteral("строки удалённого файла сброшены"));
    CHECK(waitStatus(panel, id40, QStringLiteral("line not loaded")),
          QStringLiteral("пока файла нет — «не загружена»: «%1»").arg(statusText(panel, id40)));
    CHECK(writeBytes(path, bytes), QStringLiteral("файл создан заново"));
    reload(tab);
    checkRoles(model, expected, QStringLiteral("после полной перезагрузки"));
    CHECK(store.find(id40) && store.find(id40)->note == QStringLiteral("первый таймаут"),
          QStringLiteral("заметка пережила перезагрузку"));
    CHECK(waitStatus(panel, id40, QString()), QStringLiteral("в панели снова видна"));

    // ---- Переписанный файл -----------------------------------------------------
    // Строки 1–3 те же, дальше другое содержимое и файл короче: строка 3 жива,
    // 7 и 41 теперь другие (ключ мог совпасть), 66 пропала.
    g_context = name + QStringLiteral(" / переписан");
    QByteArray rewritten;
    for (int i = 0; i < 3; ++i)
        rewritten += record(i, i % 7 == 0 ? "ERROR" : "INFO", "line " + QByteArray::number(i));
    for (int i = 3; i < 45; ++i)
        rewritten += record(i, "WARN", "other " + QByteArray::number(i));
    CHECK(writeBytes(path, rewritten), QStringLiteral("переписан"));
    reload(tab);
    const int id3 = store.idAtRow(rowOfLine(model, path, 3));
    CHECK(id3 >= 0, QStringLiteral("строка с прежним текстом — закладка жива"));
    for (const Bookmark& b : store.bookmarks()) {
        if (b.line == 3)
            continue;
        CHECK(store.status(b.id) == BookmarkStore::Status::Missing,
              QStringLiteral("строка %1 — «не найдена», статус %2").arg(b.line).arg(int(store.status(b.id))));
        CHECK(waitStatus(panel, b.id, QStringLiteral("line not found")),
              QStringLiteral("панель: строка %1 «%2»").arg(b.line).arg(statusText(panel, b.id)));
    }
    checkRoles(model, { LineId(path, 3) }, QStringLiteral("переписанный файл"));
    CHECK(cardsOf(panel).size() == lines.size(), QStringLiteral("потерянные закладки остаются в панели"));
    CHECK(store.find(id40)->preview.endsWith(QStringLiteral("line 36")), QStringLiteral("фрагмент сохранён"));

    // Поставить закладку заново на строку, где была потерянная: та же
    // закладка привязывается к новой строке и сохраняет заметку.
    const int row40 = rowOfLine(model, path, 41);
    CHECK(store.add(row40) == id40 && store.status(id40) == BookmarkStore::Status::Visible
              && store.find(id40)->note == QStringLiteral("первый таймаут"),
          QStringLiteral("повторная постановка привязывает потерянную"));

    // ---- Удаление и Clear All из панели ---------------------------------------
    if (BookmarkCard* c = cardFor(panel, id3)) {
        if (auto* rm = c->findChild<QToolButton*>(QStringLiteral("bookmarkRemove")))
            rm->click();
    }
    pump(5);
    CHECK(!store.find(id3) && cardsOf(panel).size() == lines.size() - 1, QStringLiteral("✕ снимает закладку"));
    if (auto* clearAll = panel.findChild<QToolButton*>(QStringLiteral("bookmarkClearAll"))) {
        // Clear All спрашивает подтверждение (закладки постоянные, R-4): «да».
        answerNextQuestion(QMessageBox::Yes);
        clearAll->click();
    }
    pump(5);
    CHECK(store.isEmpty() && cardsOf(panel).isEmpty(), QStringLiteral("Clear All"));
}

// Файл без меток переписан строками той же формы: ключи строк (файл, номер,
// запись, «нет метки») совпадают с прежними, отличает только текст. Закладка
// не должна прицепиться к чужой строке.
static void checkPlainRewrite(const QDir& dir, const QString& name, const QString& schema)
{
    g_context = name + QStringLiteral(" / переписан без меток");
    QByteArray before;
    QByteArray after;
    for (int i = 1; i <= 30; ++i) {
        before += "alpha " + QByteArray::number(i) + '\n';
        after += (i == 4 ? QByteArray("alpha 4") : "beta " + QByteArray::number(i)) + '\n';
    }
    const QString path = writeFile(dir, name + "-plain.log", before);
    LogViewWidget tab;
    tab.setParserPattern(schema);
    tab.addLogFile(path);
    CHECK(settled(tab), QStringLiteral("загрузка"));
    LogModel& model = *tab.model();
    BookmarkStore& store = tab.bookmarks();
    const int id4 = store.add(rowOfLine(model, path, 4));
    const int id9 = store.add(rowOfLine(model, path, 9));
    const RecordKey oldKey9 = store.find(id9)->key;

    // Тот же размер, другой текст в середине: дописыванием это не назвать.
    CHECK(writeBytes(path, after.left(after.size() - 1) + "X\n"), QStringLiteral("переписан"));
    reload(tab);
    const int row9 = rowOfLine(model, path, 9);
    CHECK(row9 >= 0 && model.messageAt(row9) == QStringLiteral("beta 9"), QStringLiteral("новое содержимое"));
    CHECK(model.keyAt(row9) == oldKey9, QStringLiteral("ключ строки 9 совпал с прежним — сценарий тот"));
    CHECK(store.status(id9) == BookmarkStore::Status::Missing,
          QStringLiteral("строка 9 с другим текстом — «не найдена», статус %1").arg(int(store.status(id9))));
    CHECK(!model.data(model.index(row9, 0), LogModel::BookmarkRole).toBool(),
          QStringLiteral("на чужой строке отметки нет"));
    CHECK(store.status(id4) == BookmarkStore::Status::Visible
              && store.idAtRow(rowOfLine(model, path, 4)) == id4,
          QStringLiteral("строка 4 с прежним текстом — закладка жива"));
    CHECK(store.nextRow(-1, true) == rowOfLine(model, path, 4) && store.visibleRows().size() == 1,
          QStringLiteral("F2 ходит только к живой"));
}

// Смена кодировки (F-1, шаг 4): фрагмент закладки переписывается текстом,
// который показан после смены, — иначе сверка после следующей полной
// загрузки (тем же выбранным декодером) объявила бы строку «не найдена».
static void checkEncodingChange(const QDir& dir, const QString& name, const QString& schema)
{
    g_context = name + QStringLiteral(" / смена кодировки");
    QString text;
    for (int i = 0; i < 40; ++i)
        text += QString::fromLatin1(record(i, i % 5 ? "INFO" : "ERROR", QByteArray()).chopped(1))
              + QStringLiteral("Запись номер %1: ошибка диска\n").arg(i);
    QByteArray bytes = encodeText(text, TextEncoding::Windows1251);
    const QString path = writeFile(dir, name + "-cp1251.log", bytes);
    LogViewWidget tab;
    tab.setParserPattern(schema);
    tab.setFallbackEncoding(TextEncoding::Windows1251);
    tab.addLogFile(path);
    CHECK(settled(tab), QStringLiteral("загрузка"));
    LogModel& model = *tab.model();
    BookmarkStore& store = tab.bookmarks();
    const LogFilePtr file = tab.loadedFiles().value(0);
    const int id = store.add(rowOfLine(model, path, 10));
    CHECK(id >= 0 && store.find(id)->preview.contains(QStringLiteral("Запись номер 9")),
          QStringLiteral("фрагмент — текст Windows-1251"));

    tab.setFileEncoding(file, TextEncoding::Koi8R);
    CHECK(settled(tab), QStringLiteral("смена на KOI8-R"));
    const int row = rowOfLine(model, path, 10);
    CHECK(row >= 0 && store.find(id)->preview == model.messageAt(row).left(BookmarkStore::kPreviewLength)
              && !store.find(id)->preview.contains(QStringLiteral("Запись")),
          QStringLiteral("фрагмент — новый текст строки: ") + store.find(id)->preview);

    // Файл переписан (последний байт другой) — полная загрузка тем же
    // выбранным декодером: закладка сверяется по обновлённому фрагменту.
    bytes[bytes.size() - 2] = 'X';
    CHECK(writeBytes(path, bytes), QStringLiteral("переписан"));
    reload(tab);
    CHECK(tab.fileEncoding(file).source == FileEncoding::Source::User,
          QStringLiteral("выбор пережил перечитывание"));
    CHECK(waitFor([&] { return store.status(id) == BookmarkStore::Status::Visible; }, 5000),
          QStringLiteral("после перезагрузки закладка жива, статус %1").arg(int(store.status(id))));

    // Возврат к автоматике — тот же путь: фрагмент снова в Windows-1251.
    tab.restoreAutomaticEncoding(file);
    CHECK(settled(tab), QStringLiteral("«Определить автоматически»"));
    CHECK(store.find(id)->preview.contains(QStringLiteral("Запись номер 9")),
          QStringLiteral("фрагмент после «авто»: ") + store.find(id)->preview);
}

// Панель переключается между вкладками и переживает закрытие вкладки.
static void checkPanelLifecycle(const QDir& dir, const QString& schema)
{
    g_context = QStringLiteral("панель: смена и закрытие вкладки");
    const QByteArray bytes = record(0, "INFO", "a") + record(1, "ERROR", "b") + record(2, "INFO", "c");
    auto tabA = std::make_unique<LogViewWidget>();
    LogViewWidget tabB;
    for (LogViewWidget* tab : { tabA.get(), &tabB }) {
        tab->setParserPattern(schema);
        tab->addLogFile(writeFile(dir, tab == &tabB ? "panel-b.log" : "panel-a.log", bytes));
        CHECK(settled(*tab), QStringLiteral("загрузка"));
    }
    // id в каждом хранилище начинаются с 1 — у двух вкладок закладки с id 1.
    const int idA = tabA->bookmarks().add(1);
    const int idB = tabB.bookmarks().add(1, QStringLiteral("заметка B"));
    CHECK(idA == idB, QStringLiteral("предусловие: одинаковые id"));

    BookmarkPanelWidget panel;
    panel.setLogView(tabA.get());
    panel.show();
    pump(20);
    BookmarkCard* card = cardFor(panel, idA);
    auto* note = card ? card->findChild<QLineEdit*>(QStringLiteral("bookmarkNote")) : nullptr;
    CHECK(note, QStringLiteral("поле заметки"));
    if (note) {
        note->setFocus();
        note->setText(QStringLiteral("набрано без Enter"));
    }
    panel.setLogView(&tabB); // Ctrl+Tab посреди набора
    pump(20);
    CHECK(tabA->bookmarks().find(idA)->note == QStringLiteral("набрано без Enter"),
          QStringLiteral("недописанная заметка сохранена в своей вкладке"));
    CHECK(tabB.bookmarks().find(idB)->note == QStringLiteral("заметка B"),
          QStringLiteral("заметка другой вкладки не перезаписана"));
    CHECK(cardsOf(panel).size() == 1, QStringLiteral("карточки новой вкладки"));

    panel.setLogView(tabA.get());
    pump(20);
    CHECK(cardsOf(panel).size() == 1, QStringLiteral("снова вкладка A"));
    tabA.reset(); // вкладку закрыли
    pump(20);
    CHECK(panel.logView() == nullptr && cardsOf(panel).isEmpty(),
          QStringLiteral("закрытая вкладка не оставляет карточек"));
}

// Рост файла за порог: вкладка конвертируется в индексную, закладки на месте.
static void checkConversion(const QDir& dir, const QString& schema)
{
    g_context = QStringLiteral("переход порога");
    AppSettings& settings = AppSettings::instance();
    settings.setIndexedThresholdMB(1);
    QByteArray start;
    for (int i = 0; i < 2000; ++i)
        start += record(i / 50, "INFO", "line " + QByteArray::number(i));
    const QString path = writeFile(dir, "grows.log", start);
    LogViewWidget tab;
    tab.setParserPattern(schema);
    tab.setShowFields(true);
    tab.addLogFile(path);
    CHECK(settled(tab), QStringLiteral("загрузка"));
    LogModel& model = *tab.model();
    CHECK(!model.isIndexedBackend(), QStringLiteral("начинает резидентной"));
    QSet<LineId> expected;
    for (const int row : { 0, 7, 999, 1999 }) {
        CHECK(tab.toggleBookmark(row), QStringLiteral("закладка %1").arg(row));
        expected.insert(lineOf(model.keyAt(row)));
    }
    tab.bookmarks().setNote(tab.bookmarks().idAtRow(7), QStringLiteral("до конверсии"));

    QByteArray more;
    for (int i = 2000; i < 30000; ++i)
        more += record(i / 50, "INFO", "line " + QByteArray::number(i));
    CHECK(appendToFile(path, more), QStringLiteral("дозапись за порог"));
    reload(tab);
    CHECK(model.isIndexedBackend(), QStringLiteral("вкладка стала индексной"));
    checkRoles(model, expected, QStringLiteral("после конверсии"));
    const int id7 = tab.bookmarks().idAtRow(rowOfLine(model, path, 8));
    CHECK(id7 >= 0 && tab.bookmarks().find(id7)->note == QStringLiteral("до конверсии"),
          QStringLiteral("заметка пережила конверсию"));
    checkNavigation(model, QStringLiteral("после конверсии"));
    settings.setIndexedThresholdMB(512);
}

// Строка закладки скрыта фильтром, когда кончилась полная загрузка, а ключ
// строки сменился (переписанный файл сдвинул границы записей): прежде
// перепривязка видела только видимые строки, и закладка оставалась «не
// найдена». Строку находит RecordLocator — по номеру и тексту среди всех.
static void checkHiddenAtReload(const QDir& dir, const QString& name, const QString& schema)
{
    g_context = name + QStringLiteral(" / скрыта фильтром при перезагрузке");
    QByteArray before;
    for (int i = 0; i < 60; ++i) {
        before += record(i, i % 7 == 3 ? "ERROR" : "INFO", "line " + QByteArray::number(i));
        if (i % 10 == 5)
            before += "    at continuation of " + QByteArray::number(i) + '\n';
    }
    QByteArray after = before;
    after.replace("    at continuation of 5\n", record(5, "INFO", "inserted record"));
    const QString path = writeFile(dir, name + "-hidden.log", before);
    LogViewWidget tab;
    tab.setParserPattern(schema);
    tab.addLogFile(path);
    CHECK(settled(tab), QStringLiteral("загрузка"));
    LogModel& model = *tab.model();
    BookmarkStore& store = tab.bookmarks();
    // Строка 35 — запись «line 31» (ERROR), строка 23 — «line 20» (INFO).
    const qint64 hiddenLine = 35;
    CHECK(model.messageAt(rowOfLine(model, path, hiddenLine)).endsWith("ERROR - line 31"),
          QStringLiteral("фикстура: строка 35"));
    const int id = store.add(rowOfLine(model, path, hiddenLine), QStringLiteral("скрытая"));
    const int idVisible = store.add(rowOfLine(model, path, 23));
    const RecordKey oldKey = store.find(id)->key;

    model.setLogLevelFilter({ LogLevel::Info });
    CHECK(settled(tab), QStringLiteral("фильтр"));
    CHECK(writeBytes(path, after), QStringLiteral("переписан"));
    reload(tab);
    CHECK(store.status(id) == BookmarkStore::Status::Hidden,
          QStringLiteral("скрытая фильтром — Hidden, а не «не найдена»: статус %1").arg(int(store.status(id))));
    CHECK(store.find(id)->key.logicalEntryId != oldKey.logicalEntryId
              && store.find(id)->key.line == hiddenLine,
          QStringLiteral("сценарий: ключ сменился, строка та же"));
    CHECK(store.status(idVisible) == BookmarkStore::Status::Visible, QStringLiteral("видимая — Visible"));
    CHECK(tab.goToBookmarkId(id) && tab.view()->userSelectedRow() == model.nearestRowForKey(store.find(id)->key),
          QStringLiteral("переход к скрытой — к ближайшей видимой"));
    model.setLogLevelFilter({});
    CHECK(settled(tab), QStringLiteral("фильтр снят"));
    CHECK(store.idAtRow(rowOfLine(model, path, hiddenLine)) == id
              && store.find(id)->note == QStringLiteral("скрытая"),
          QStringLiteral("без фильтра — отметка на своей строке"));
}

// Закладка на строке, скрытой фильтром, когда сменилась кодировка: её
// фрагмент по видимым строкам не переписать. Строку после полной перезагрузки
// сверяет отпечаток (ASCII-скелет, от кодировки не зависит), а не фрагмент.
static void checkHiddenEncodingChange(const QDir& dir, const QString& name, const QString& schema)
{
    g_context = name + QStringLiteral(" / скрыта фильтром при смене кодировки");
    QString text;
    for (int i = 0; i < 40; ++i)
        text += QString::fromLatin1(record(i, i % 5 ? "INFO" : "ERROR", QByteArray()).chopped(1))
              + QStringLiteral("Запись номер %1: ошибка диска\n").arg(i);
    QByteArray bytes = encodeText(text, TextEncoding::Windows1251);
    const QString path = writeFile(dir, name + "-hidden-cp1251.log", bytes);
    LogViewWidget tab;
    tab.setParserPattern(schema);
    tab.setFallbackEncoding(TextEncoding::Windows1251);
    tab.addLogFile(path);
    CHECK(settled(tab), QStringLiteral("загрузка"));
    LogModel& model = *tab.model();
    BookmarkStore& store = tab.bookmarks();
    const LogFilePtr file = tab.loadedFiles().value(0);
    const int id = store.add(rowOfLine(model, path, 10)); // INFO
    const QString previewBefore = store.find(id)->preview;
    model.setLogLevelFilter({ LogLevel::Error });
    CHECK(settled(tab) && store.status(id) == BookmarkStore::Status::Hidden, QStringLiteral("скрыта фильтром"));

    tab.setFileEncoding(file, TextEncoding::Koi8R);
    CHECK(settled(tab), QStringLiteral("смена на KOI8-R"));
    CHECK(store.find(id)->preview == previewBefore,
          QStringLiteral("сценарий: фрагмент скрытой строки не переписан"));
    bytes[bytes.size() - 2] = 'X';
    CHECK(writeBytes(path, bytes), QStringLiteral("переписан"));
    reload(tab);
    CHECK(store.status(id) == BookmarkStore::Status::Hidden,
          QStringLiteral("после перезагрузки — скрыта, а не «не найдена»: %1").arg(int(store.status(id))));
    model.setLogLevelFilter({});
    CHECK(settled(tab), QStringLiteral("фильтр снят"));
    CHECK(store.idAtRow(rowOfLine(model, path, 10)) == id, QStringLiteral("закладка на своей строке"));
}

// Закладки вне вкладки (R-4): сохранили в JSON → закрыли вкладку → открыли
// заново → закладки на своих строках. Без диска настроек; бэкенд при
// открытии может быть другим.
static void checkSaveRestore(const QDir& dir, const QString& schema)
{
    AppSettings& settings = AppSettings::instance();
    QByteArray bytes;
    for (int i = 0; i < 300; ++i) {
        bytes += record(i, i % 7 == 3 ? "ERROR" : "INFO", "line " + QByteArray::number(i));
        if (i % 10 == 5)
            bytes += "    at continuation of " + QByteArray::number(i) + '\n';
    }
    QByteArray second;
    for (int i = 0; i < 100; ++i)
        second += record(i * 3 + 1, "WARN", "second " + QByteArray::number(i));
    const QString path = writeFile(dir, "saved.log", bytes);
    const QString other = writeFile(dir, "saved-2.log", second);
    for (const bool saveIndexed : { false, true }) {
        for (const bool restoreIndexed : { false, true }) {
            g_context = QStringLiteral("сохранение и восстановление: %1 → %2")
                            .arg(saveIndexed ? "индексная" : "резидентная",
                                 restoreIndexed ? "индексная" : "резидентная");
            QJsonArray saved;
            QSet<LineId> expected;
            QHash<LineId, QString> notes;
            {
                settings.setIndexedThresholdMB(saveIndexed ? 0 : 512);
                LogViewWidget tab;
                tab.setParserPattern(schema);
                tab.addLogFile(path);
                tab.addLogFile(other);
                CHECK(settled(tab), QStringLiteral("загрузка"));
                LogModel& model = *tab.model();
                CHECK(model.isIndexedBackend() == saveIndexed, QStringLiteral("бэкенд сохранения"));
                int n = 0;
                for (const auto& [file, line] : { std::pair{ path, qint64(1) }, { path, qint64(4) }, { path, qint64(7) },
                                                  { path, qint64(150) }, { path, qint64(329) },
                                                  { other, qint64(1) }, { other, qint64(77) } }) {
                    const int row = rowOfLine(model, file, line);
                    CHECK(row >= 0, QStringLiteral("строка %1").arg(line));
                    const QString note = QStringLiteral("заметка %1").arg(++n);
                    tab.bookmarks().add(row, note);
                    expected.insert({ file, line });
                    notes.insert({ file, line }, note);
                }
                for (const BookmarkState& s : tab.bookmarks().states())
                    saved.append(s.toJson());
                CHECK(saved.size() == expected.size(), QStringLiteral("сохранено %1").arg(saved.size()));
            } // вкладку закрыли
            const QByteArray json = QJsonDocument(saved).toJson();

            settings.setIndexedThresholdMB(restoreIndexed ? 0 : 512);
            LogViewWidget tab;
            tab.setParserPattern(schema);
            BookmarkStore& store = tab.bookmarks();
            QVector<int> ids;
            for (const QJsonValue& v : QJsonDocument::fromJson(json).array()) {
                QString error;
                const auto s = BookmarkState::fromJson(v.toObject(), &error);
                CHECK(s.has_value(), QStringLiteral("JSON закладки читается: ") + error);
                if (s)
                    ids.append(store.restore(*s));
            }
            for (const int id : ids)
                CHECK(id >= 0 && store.status(id) == BookmarkStore::Status::Pending,
                      QStringLiteral("до загрузки — Pending"));
            tab.model()->setLogLevelFilter({ LogLevel::Info, LogLevel::Warn }); // ERROR скрыт
            tab.addLogFile(path);
            tab.addLogFile(other);
            CHECK(settled(tab), QStringLiteral("загрузка"));
            LogModel& model = *tab.model();
            CHECK(model.isIndexedBackend() == restoreIndexed, QStringLiteral("бэкенд восстановления"));
            int hidden = 0;
            for (const int id : ids) {
                const Bookmark* b = store.find(id);
                CHECK(b && expected.contains({ b->filePath, b->line }),
                      QStringLiteral("закладка %1 на своей строке").arg(b ? b->line : -1));
                if (!b)
                    continue;
                CHECK(b->note == notes.value({ b->filePath, b->line }), QStringLiteral("заметка"));
                const BookmarkStore::Status st = store.status(id);
                hidden += st == BookmarkStore::Status::Hidden;
                CHECK(st == BookmarkStore::Status::Visible || st == BookmarkStore::Status::Hidden,
                      QStringLiteral("строка %1 найдена: статус %2").arg(b->line).arg(int(st)));
            }
            CHECK(hidden == 1, QStringLiteral("ERROR-строка скрыта фильтром: %1").arg(hidden));
            model.setLogLevelFilter({});
            CHECK(settled(tab), QStringLiteral("фильтр снят"));
            checkRoles(model, expected, QStringLiteral("отметки восстановленных"));

            // Повторное восстановление в открытую вкладку не плодит дублей.
            const int before = store.count();
            for (const QJsonValue& v : QJsonDocument::fromJson(json).array())
                store.restore(*BookmarkState::fromJson(v.toObject()));
            CHECK(store.count() == before, QStringLiteral("повторное восстановление — без дублей"));
        }
    }
    settings.setIndexedThresholdMB(512);

    // Файл переписан между сохранением и открытием — закладки «не найдены»,
    // заметки и фрагменты на месте.
    g_context = QStringLiteral("сохранение: файл переписан");
    QJsonArray saved;
    {
        LogViewWidget tab;
        tab.setParserPattern(schema);
        tab.addLogFile(path);
        CHECK(settled(tab), QStringLiteral("загрузка"));
        tab.bookmarks().add(rowOfLine(*tab.model(), path, 40), QStringLiteral("до перезаписи"));
        for (const BookmarkState& s : tab.bookmarks().states())
            saved.append(s.toJson());
    }
    QByteArray rewritten = bytes;
    rewritten[0] = '1';
    rewritten[1] = '9';
    CHECK(writeBytes(path, rewritten), QStringLiteral("переписан"));
    LogViewWidget tab;
    tab.setParserPattern(schema);
    const int id = tab.bookmarks().restore(*BookmarkState::fromJson(saved.at(0).toObject()));
    tab.addLogFile(path);
    CHECK(settled(tab), QStringLiteral("загрузка"));
    pump(5);
    CHECK(tab.bookmarks().status(id) == BookmarkStore::Status::Missing,
          QStringLiteral("переписанный — «не найдена»: %1").arg(int(tab.bookmarks().status(id))));
    CHECK(tab.bookmarks().find(id)->note == QStringLiteral("до перезаписи")
              && tab.bookmarks().find(id)->preview.endsWith("continuation of 35"),
          QStringLiteral("заметка и фрагмент сохранены"));
    CHECK(tab.bookmarks().state(id).has_value(), QStringLiteral("потерянная тоже сохраняется"));

    // Прежнее содержимое вернули — отказанная сохранённая закладка
    // проверяется заново и находит строку.
    // (Удалить и создать заново: перезапись начала той же длины дочитывание
    // видит, только если сдвинулась mtime (Q-19, filechangedetector.h), а
    // удаление от часов файловой системы не зависит.)
    CHECK(QFile::remove(path), QStringLiteral("файл удалён"));
    reload(tab);
    CHECK(writeBytes(path, bytes), QStringLiteral("содержимое возвращено"));
    reload(tab);
    CHECK(tab.bookmarks().status(id) == BookmarkStore::Status::Visible
              && tab.bookmarks().idAtRow(rowOfLine(*tab.model(), path, 40)) == id,
          QStringLiteral("после возврата содержимого — на своей строке: %1").arg(int(tab.bookmarks().status(id))));
}

// Закладка на недописанной последней строке: идентификатор без отпечатка,
// пока строку не допишут; дописали — полный (оба бэкенда).
static void checkPartialLine(const QDir& dir, const QString& name, const QString& schema)
{
    g_context = name + QStringLiteral(" / недописанная строка");
    QByteArray bytes;
    for (int i = 0; i < 20; ++i)
        bytes += record(i, "INFO", "line " + QByteArray::number(i));
    bytes += "2026-03-05 10:00:30.000 [w] INFO - unfinished";
    const QString path = writeFile(dir, name + "-partial.log", bytes);
    LogViewWidget tab;
    tab.setParserPattern(schema);
    tab.addLogFile(path);
    CHECK(settled(tab), QStringLiteral("загрузка"));
    LogModel& model = *tab.model();
    const int id = tab.bookmarks().add(rowOfLine(model, path, 21));
    CHECK(id >= 0 && !tab.bookmarks().find(id)->record.hasText,
          QStringLiteral("на недописанной — без отпечатка"));
    CHECK(appendToFile(path, " and finished\n" + record(31, "INFO", "next")), QStringLiteral("дописано"));
    reload(tab);
    const Bookmark* b = tab.bookmarks().find(id);
    CHECK(b && b->record == RecordId::forLine(21, u"2026-03-05 10:00:30.000 [w] INFO - unfinished and finished"),
          QStringLiteral("дописана — отпечаток полной строки"));
    CHECK(tab.bookmarks().status(id) == BookmarkStore::Status::Visible, QStringLiteral("и закладка видна"));

    // Недописанная строка без метки (продолжение записи) дописана в начало
    // новой записи: ключ строки сменился, закладка остаётся на ней.
    CHECK(appendToFile(path, "2026-03-05 10:0"), QStringLiteral("начало строки"));
    reload(tab);
    const qint64 last = model.keyAt(model.rowCount() - 1).line;
    const int idTail = tab.bookmarks().add(rowOfLine(model, path, last));
    const RecordKey before = tab.bookmarks().find(idTail)->key;
    CHECK(appendToFile(path, "0:40.000 [w] ERROR - now a record\n"), QStringLiteral("строка дописана"));
    reload(tab);
    const int row = rowOfLine(model, path, last);
    CHECK(model.keyAt(row).logicalEntryId != before.logicalEntryId,
          QStringLiteral("сценарий: дописанная строка начала запись"));
    CHECK(tab.bookmarks().idAtRow(row) == idTail
              && tab.bookmarks().find(idTail)->record
                     == RecordId::forLine(last, u"2026-03-05 10:00:40.000 [w] ERROR - now a record"),
          QStringLiteral("закладка дописанной строки — на ней, с полным отпечатком"));
}

// Объединение вкладок: закладки исходной вкладки — в приёмник.
static void checkMergeTabs(const QDir& dir, const QString& name, const QString& schema)
{
    g_context = name + QStringLiteral(" / объединение вкладок");
    QByteArray a, b;
    for (int i = 0; i < 120; ++i) {
        a += record(i * 2, i % 7 == 3 ? "ERROR" : "INFO", "alpha " + QByteArray::number(i));
        b += record(i * 2 + 1, "WARN", "beta " + QByteArray::number(i));
    }
    const QString pathA = writeFile(dir, name + "-merge-a.log", a);
    const QString pathB = writeFile(dir, name + "-merge-b.log", b);
    LogViewWidget src;
    src.setParserPattern(schema);
    src.addLogFile(pathA);
    LogViewWidget dst;
    dst.setParserPattern(schema);
    dst.addLogFile(pathB);
    CHECK(settled(src) && settled(dst), QStringLiteral("загрузка"));
    QHash<LineId, QString> expected;
    for (const qint64 line : { qint64(1), qint64(4), qint64(60), qint64(120) }) {
        const QString note = QStringLiteral("из источника %1").arg(line);
        CHECK(src.bookmarks().add(rowOfLine(*src.model(), pathA, line), note) >= 0,
              QStringLiteral("закладка источника %1").arg(line));
        expected.insert({ pathA, line }, note);
    }
    CHECK(dst.bookmarks().add(rowOfLine(*dst.model(), pathB, 10), QStringLiteral("своя")) >= 0,
          QStringLiteral("закладка приёмника"));
    expected.insert({ pathB, 10 }, QStringLiteral("своя"));

    dst.addFilesFrom(src);
    CHECK(settled(dst), QStringLiteral("приёмник дочитал"));
    const QVector<Bookmark> list = dst.bookmarks().bookmarks();
    CHECK(list.size() == expected.size(), QStringLiteral("закладок в приёмнике %1").arg(list.size()));
    QSet<LineId> lines;
    for (const Bookmark& bm : list) {
        const LineId id(bm.filePath, bm.line);
        lines.insert(id);
        CHECK(expected.value(id) == bm.note, QStringLiteral("заметка строки %1").arg(bm.line));
        CHECK(dst.bookmarks().status(bm.id) == BookmarkStore::Status::Visible
                  && dst.bookmarks().idAtRow(rowOfLine(*dst.model(), bm.filePath, bm.line)) == bm.id,
              QStringLiteral("закладка %1:%2 на своей строке").arg(bm.filePath).arg(bm.line));
    }
    checkRoles(*dst.model(), lines, QStringLiteral("отметки после объединения"));
}

static void checkReport(const QDir& dir, const QString& name, const QString& schema)
{
    g_context = name + QStringLiteral(" / отчёт по закладкам");
    QByteArray aBytes;
    aBytes += record(0, "INFO", "alpha start");
    aBytes += record(5, "ERROR", "code ```triple``` inside");
    aBytes += record(10, "WARN", "hidden warn line");
    const QString aPath = writeFile(dir, name + "-report-a.log", aBytes);
    const QString bPath = writeFile(dir, name + "-report-b.log",
        record(7, "INFO", "beta middle line"));

    LogViewWidget tab;
    tab.setParserPattern(schema);
    tab.addLogFile(aPath);
    CHECK(settled(tab), QStringLiteral("загрузка одиночного файла"));
    LogModel& model = *tab.model();
    const QStringList cols = testdocs::schemaColumns(schema);
    CHECK(!cols.isEmpty(), QStringLiteral("схема содержит колонки"));
    model.setAvailableFields(cols);
    model.setFieldDisplaySelection(true, { int(cols.size()) - 1 });

    BookmarkStore& store = tab.bookmarks();
    const int id1 = store.add(rowOfLine(model, aPath, 1), QStringLiteral("  check `a` & note  "));
    const int id2 = store.add(rowOfLine(model, aPath, 2));
    const int id3 = store.add(rowOfLine(model, aPath, 3), QStringLiteral("multi\n  line note"));
    CHECK(id1 >= 0 && id2 >= 0 && id3 >= 0, QStringLiteral("три закладки созданы"));

    model.setLogLevelFilter({ LogLevel::Info, LogLevel::Error });
    CHECK(settled(tab), QStringLiteral("WARN скрыт фильтром"));
    CHECK(store.status(id3) == BookmarkStore::Status::Hidden, QStringLiteral("строка 3 в статусе Hidden"));
    const auto hiddenEntry = model.entryForKey(store.find(id3)->key);
    CHECK(hiddenEntry != nullptr, QStringLiteral("entryForKey возвращает скрытую запись"));
    const QString hiddenShown = hiddenEntry ? model.displayTextForEntry(*hiddenEntry) : QString();
    CHECK(!hiddenShown.isEmpty() && hiddenShown != hiddenEntry->message(),
          QStringLiteral("displayTextForEntry применяет SelectedFields: %1").arg(hiddenShown));

    const QString aName = QFileInfo(aPath).fileName();
    const QString bName = QFileInfo(bPath).fileName();
    const QString md = store.formatReport(BookmarkStore::ReportFormat::Markdown);
    const QString txt = store.formatReport(BookmarkStore::ReportFormat::PlainText);
    CHECK(md.startsWith(QStringLiteral("# Bookmarks — ") + aName + QLatin1Char('\n')),
          QStringLiteral("Markdown заголовок одного файла"));
    CHECK(md.contains(QStringLiteral("## Line 1 — ")) && md.contains(QStringLiteral("> check `a` & note"))
              && !md.contains(QStringLiteral(">   check")),
          QStringLiteral("Markdown цитата заметки обрезана по краям"));
    CHECK(md.contains(QStringLiteral("## Line 2 — ")) && md.contains(QStringLiteral("````\n")),
          QStringLiteral("Markdown увеличивает забор из бэктиков при ``` в строке"));
    CHECK(md.contains(QStringLiteral("## Line 3 — ")) && md.contains(hiddenShown)
              && md.contains(QStringLiteral("> multi\n>   line note")),
          QStringLiteral("Markdown показывает скрытую строку через SelectedFields и многострочную заметку"));
    CHECK(txt.startsWith(QStringLiteral("Bookmarks — ") + aName + QLatin1Char('\n'))
              && !txt.contains(QStringLiteral("# Bookmarks")),
          QStringLiteral("PlainText заголовок без решётки"));
    CHECK(txt.contains(QStringLiteral("Note: check `a` & note")) && txt.contains(hiddenShown),
          QStringLiteral("PlainText содержит заметку и скрытую строку"));

    // Слитая вкладка: формат file:N и оба имени файлов в заголовке.
    tab.addLogFile(bPath);
    CHECK(settled(tab), QStringLiteral("добавлен второй файл"));
    const int idB = store.add(rowOfLine(model, bPath, 1), QStringLiteral("from beta"));
    CHECK(idB >= 0, QStringLiteral("закладка во втором файле"));
    const QString mdMerged = store.formatReport(BookmarkStore::ReportFormat::Markdown);
    CHECK(mdMerged.contains(aName) && mdMerged.contains(bName)
              && mdMerged.contains(QStringLiteral("## ") + aName + QStringLiteral(":1"))
              && mdMerged.contains(QStringLiteral("## ") + bName + QStringLiteral(":1"))
              && !mdMerged.contains(QStringLiteral("## Line 1")),
          QStringLiteral("слитая вкладка использует формат file:line"));

    // Проверка saveReport (атомарная запись и ошибка неверного каталога).
    const QString reportPath = dir.filePath(name + QStringLiteral("-report.md"));
    QString saveErr;
    CHECK(BookmarkStore::saveReport(reportPath, mdMerged, &saveErr) && saveErr.isEmpty(),
          QStringLiteral("saveReport записывает отчёт: ") + saveErr);
    QFile savedFile(reportPath);
    CHECK(savedFile.open(QIODevice::ReadOnly) && QString::fromUtf8(savedFile.readAll()) == mdMerged,
          QStringLiteral("saveReport сохранил точный UTF-8 текст"));
    QString failErr;
    CHECK(!BookmarkStore::saveReport(dir.filePath(QStringLiteral("no-such-dir/report.md")), mdMerged, &failErr)
              && !failErr.isEmpty(),
          QStringLiteral("saveReport сообщает об ошибке при несуществующем каталоге"));

    // Статусы Pending и Missing используют сохранённый preview и пометку статуса.
    const QString missPath = writeFile(dir, name + "-report-miss.log",
        record(0, "INFO", "original missed line"));
    QJsonArray statesJson;
    {
        LogViewWidget temp;
        temp.setParserPattern(schema);
        temp.addLogFile(missPath);
        CHECK(settled(temp), QStringLiteral("подготовка Pending/Missing"));
        temp.bookmarks().add(rowOfLine(*temp.model(), missPath, 1), QStringLiteral("note for missing"));
        for (const BookmarkState& s : temp.bookmarks().states())
            statesJson.append(s.toJson());
    }
    CHECK(writeBytes(missPath, record(0, "ERROR", "completely different rewritten line")),
          QStringLiteral("перезапись для Missing"));

    LogViewWidget restoreTab;
    restoreTab.setParserPattern(schema);
    CHECK(statesJson.size() == 1, QStringLiteral("сохранено 1 состояние"));
    const int restoredId = restoreTab.bookmarks().restore(*BookmarkState::fromJson(statesJson.at(0).toObject()));
    CHECK(restoreTab.bookmarks().status(restoredId) == BookmarkStore::Status::Pending,
          QStringLiteral("до загрузки статус Pending"));
    const QString pendingReport = restoreTab.bookmarks().formatReport(BookmarkStore::ReportFormat::Markdown);
    CHECK(pendingReport.contains(QStringLiteral("line not loaded"))
              && pendingReport.contains(QStringLiteral("original missed line")),
          QStringLiteral("Pending-отчёт содержит preview и 'line not loaded'"));

    restoreTab.addLogFile(missPath);
    CHECK(settled(restoreTab), QStringLiteral("загрузка перезаписанного файла"));
    pump(5);
    CHECK(restoreTab.bookmarks().status(restoredId) == BookmarkStore::Status::Missing,
          QStringLiteral("после несовпадения отпечатка статус Missing"));
    const QString missingReport = restoreTab.bookmarks().formatReport(BookmarkStore::ReportFormat::PlainText);
    CHECK(missingReport.contains(QStringLiteral("line not found"))
              && missingReport.contains(QStringLiteral("original missed line")),
          QStringLiteral("Missing-отчёт содержит preview и 'line not found'"));
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);

    QTemporaryDir tmp;
    if (!tmp.isValid()) {
        std::fprintf(stderr, "нет временного каталога\n");
        return 2;
    }
    const QDir dir(tmp.path());
    const QString schema = buildSchema();
    const QStringList fieldNames = testdocs::schemaColumns(schema);
    const QDateTime base = fixtureBaseTime();

    const QString one = writeFile(dir, QStringLiteral("one.log"),
        makeLogBytes(1500, 31u, "\n", base, true, true, true));
    const QString two = writeFile(dir, QStringLiteral("two.log"),
        makeLogBytes(700, 32u, "\r\n", base.addSecs(200), false, true, false));

    runModelScenario(QStringLiteral("резидентный"), buildResident({ one }, schema), schema,
                     fieldNames, true);
    runModelScenario(QStringLiteral("индексный"), buildIndexed({ one }, schema), schema,
                     fieldNames, false);
    runModelScenario(QStringLiteral("резидентный, два файла"), buildResident({ one, two }, schema),
                     schema, fieldNames, true);
    runModelScenario(QStringLiteral("индексный, два файла"),
                     buildIndexed({ one, two }, schema, IndexedLoad::Concurrent), schema,
                     fieldNames, false);

    AppSettings& settings = AppSettings::instance();
    settings.setIndexedThresholdMB(512);
    checkTab(dir, QStringLiteral("resident"), schema);
    checkPlainRewrite(dir, QStringLiteral("resident"), schema);
    checkEncodingChange(dir, QStringLiteral("resident"), schema);
    checkHiddenAtReload(dir, QStringLiteral("resident"), schema);
    checkHiddenEncodingChange(dir, QStringLiteral("resident"), schema);
    checkPartialLine(dir, QStringLiteral("resident"), schema);
    checkMergeTabs(dir, QStringLiteral("resident"), schema);
    checkReport(dir, QStringLiteral("resident"), schema);
    settings.setIndexedThresholdMB(0);
    checkTab(dir, QStringLiteral("indexed"), schema);
    checkPlainRewrite(dir, QStringLiteral("indexed"), schema);
    checkEncodingChange(dir, QStringLiteral("indexed"), schema);
    checkHiddenAtReload(dir, QStringLiteral("indexed"), schema);
    checkHiddenEncodingChange(dir, QStringLiteral("indexed"), schema);
    checkPartialLine(dir, QStringLiteral("indexed"), schema);
    checkMergeTabs(dir, QStringLiteral("indexed"), schema);
    checkReport(dir, QStringLiteral("indexed"), schema);
    settings.setIndexedThresholdMB(512);
    checkSaveRestore(dir, schema);
    checkPanelLifecycle(dir, schema);
    checkConversion(dir, schema);

    std::fprintf(failures ? stderr : stdout, "bookmarks: %d проверок, %d нарушений\n",
                 checks, failures);
    return failures ? 1 : 0;
}
