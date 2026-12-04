// ============================================================================
// row_chrome — служебные элементы строки LogListView (U-23,
// docs/design/U-23.md).
// PR 1, переключатель переноса:
//   • stickyTop — таблица случаев (строка выше, ниже, пересекает верх,
//     короче элемента);
//   • строка в 20 экранов развёрнута, вид в её середине и у последней линии:
//     «−» у верха вьюпорта, рейка — в любой точке по высоте; щелчок
//     сворачивает; свёрнутая строка видна и стоит у верха; верх был на
//     экране — строка не сдвинулась;
//   • «+N»: 9 999, 10 000, миллион скрытых символов — плашка в резерве,
//     показано + скрыто = длина строки (и на строке с табуляцией);
//   • протяжка выделения, законченная на рейке, не сворачивает; нажатие на
//     рейке с протяжкой — тоже;
//   • hugeRowMode (индексный бэкенд): щелчок по «+N» и команда переноса
//     испускают fullTextRequested, строка выбрана, высоты не меняются;
//   • подсказки: над переключателем — текст, над текстом — событие
//     проглочено, подсказки нет;
//   • отрисовка после прокрутки (блит базового scrollContentsBy): вид,
//     прокрученный по шагам, выглядит как свежий вид в той же позиции.
// PR 2, метка файла слитой вкладки:
//   • FileLabels::build — таблица и случайные наборы (метки попарно разные);
//   • вкладка на обоих бэкендах: один файл — ни колонки, ни легенды; второй
//     файл — колонка и легенда (порядок добавления, цвета полос = цвета
//     чипов = AppTheme::fileColor); левый край и ширина текста у строк всех
//     файлов одни; режимы Name / Color Only / Hidden и ini; число строк на
//     чипе против строк файла — после загрузки, дозаписи, полной
//     перезагрузки и удаления файла (колонка и легенда уходят); переход к
//     следующей / предыдущей строке файла против перебора и в историю;
//   • высокая строка: полоса цвета — в любой видимой части, метка — у верха
//     вьюпорта с путём в подсказке;
//   • hit-test: выделение мышью попадает в те же символы с колонкой и без.
// Q-27, порядок файлов: номер цвета и место в легенде — по порядку
// добавления во вкладку (до порций и до конца распаковки .gz), на обоих
// бэкендах; не меняются после перечитывания, полной перезагрузки, снимка
// (снять → открыть) и объединения вкладок; порции, пришедшие в обратном
// порядке, на уровне модели (оба стора) порядка не меняют.
// ============================================================================

#include "LogListView.h"
#include "appsettings.h"
#include "colorschemecontroller.h"
#include "apptheme.h"
#include "filelabels.h"
#include "filelegend.h"
#include "logviewwidget.h"
#include "navhistory.h"
#include "logmodel.h"
#include "shortcount.h"
#include "shortcutmanager.h"
#include "testdocuments.h"
#include "gzipbytes.h"
#include "documentstate.h"

#include <QApplication>
#include <QClipboard>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPushButton>
#include <QMenu>
#include <QRandomGenerator>
#include <QSettings>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QToolTip>
#include <QFile>
#include <cstdio>
#include <memory>

static int failures = 0;
#define CHECK(condition, label) do { \
    if (!(condition)) { ++failures; std::fprintf(stderr, "FAIL: %s (line %d)\n", qPrintable(QString(label)), __LINE__); } \
} while (0)

static void section(const char* name)
{
    std::fprintf(stderr, "== %s\n", name);
}

using Chrome = LogListView::RowChrome;

static QString prefix(int i)
{
    return QStringLiteral("2026-03-05 10:00:%1.000 [w] INFO - ").arg(i % 60, 2, 10, QLatin1Char('0'));
}

static QString writeLines(const QDir& dir, const QString& name, const QStringList& lines)
{
    return testdocs::writeFile(dir, name, (lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());
}

static QString words(int chars)
{
    static const QString w = QStringLiteral("lorem ipsum dolor sit amet consectetur adipiscing elit ");
    QString s;
    s.reserve(chars + w.size());
    while (s.size() < chars)
        s += w;
    s.truncate(chars);
    return s;
}

static bool settleView(LogListView& view, LogModel& model)
{
    testdocs::settle(model);
    return testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 10000);
}

struct ShownView {
    std::unique_ptr<LogListView> view;
    ShownView(LogModel* model, bool wrap, QSize size = QSize(800, 400))
        : view(std::make_unique<LogListView>())
    {
        view->setAttribute(Qt::WA_ShowWithoutActivating);
        view->resize(size);
        view->move(200, 200);
        view->setModel(model);
        view->setWordWrap(wrap);
        view->show();
        settleView(*view, *model);
        testdocs::pump(30);
    }
    LogListView* operator->() const { return view.get(); }
    QWidget* vp() const { return view->viewport(); }
};

static int rowHeight1(LogListView& v)
{
    // Высота однострочной строки: visualRect первой (короткой) строки.
    return v.visualRect(v.model()->index(0, 0)).height();
}

// Поставить контент так, чтобы строка row начиналась на y экрана (может
// быть отрицательным — верх строки над экраном).
static void placeRowTop(LogListView& v, int row, int y)
{
    QScrollBar* bar = v.verticalScrollBar();
    const int contentTop = bar->value() + v.visualRect(v.model()->index(row, 0)).top();
    bar->setValue(contentTop - y);
    testdocs::waitFor([&] { return !v.hasPendingLayout(); }, 5000);
    testdocs::pump(20);
    // Высоты уточняются отрисовкой — второй проход ставит точно.
    const int contentTop2 = bar->value() + v.visualRect(v.model()->index(row, 0)).top();
    if (contentTop2 != contentTop) {
        bar->setValue(contentTop2 - y);
        testdocs::pump(20);
    }
}

static void click(QWidget* w, QPoint p)
{
    QTest::mouseClick(w, Qt::LeftButton, Qt::NoModifier, p);
    testdocs::pump(20);
}

// ---------------------------------------------------------------------------
static void checkStickyTop()
{
    section("stickyTop table");
    const struct { qint64 rowTop; int rowHeight; int item; int expected; const char* what; } cases[] = {
        {  50, 1000, 18,   50, "row top on screen: item at the row top" },
        {   0, 1000, 18,    0, "row top at the viewport top" },
        {-500, 1000, 18,    0, "row crosses the top: item sticks to the viewport top" },
        {-982, 1000, 18,    0, "last line exactly at the top" },
        {-990, 1000, 18,   -8, "row bottom leaves: item goes with the bottom" },
        {-5000, 1000, 18, -4018, "row entirely above the screen" },
        { 300,   18, 18,  300, "one-line row below the top" },
        {  -5,   10, 18,   -5, "row shorter than the item: at the row top" },
        { 700, 1000, 18,  700, "row below the screen" },
    };
    for (const auto& c : cases) {
        const int got = LogListView::stickyTop(c.rowTop, c.rowHeight, c.item);
        CHECK(got == c.expected, QStringLiteral("stickyTop(%1, %2, %3) = %4, expected %5 (%6)")
                                     .arg(c.rowTop).arg(c.rowHeight).arg(c.item).arg(got).arg(c.expected)
                                     .arg(QLatin1String(c.what)));
    }
}

// ---------------------------------------------------------------------------
static void checkShortCount()
{
    section("short counts");
    const struct { qint64 n; const char* expected; } cases[] = {
        {0, "0"}, {9999, "9999"}, {10000, "10K"}, {12345, "12K"}, {999999, "999K"},
        {1000000, "1.0M"}, {3456789, "3.4M"}, {9999999, "9.9M"}, {25000000, "25M"},
        {999999999, "999M"}, {2100000000, "2.1G"},
    };
    for (const auto& c : cases) {
        const QString got = ShortCount::format(c.n, 10000, false);
        CHECK(got == QLatin1String(c.expected),
              QStringLiteral("short(%1) = %2, expected %3").arg(c.n).arg(got, QLatin1String(c.expected)));
        CHECK(got.size() <= 4, QStringLiteral("short(%1) fits four characters").arg(c.n));
    }
    CHECK(ShortCount::format(99999, 100000, true) == QStringLiteral("99,999"), "grouped exact count");
    CHECK(ShortCount::format(120500, 100000, true) == QStringLiteral("120K"), "grouped short count");
    CHECK(ShortcutManager::instance().defaultSequence(QStringLiteral("toggleLineWrap")) == QKeySequence(Qt::Key_Space),
          "toggleLineWrap is a ShortcutManager command with Space by default");
}

// ---------------------------------------------------------------------------
// Строка в 20 экранов, развёрнутая переносом.
// ---------------------------------------------------------------------------
static void checkTallRow(const QDir& dir)
{
    section("tall wrapped row: sticky toggle, rail, collapse keeps the row on screen");
    QStringList lines;
    for (int i = 0; i < 5; ++i)
        lines << prefix(i) + QStringLiteral("short line %1").arg(i);
    const int giant = lines.size();
    lines << prefix(5) + words(90000);
    for (int i = 6; i < 60; ++i)
        lines << prefix(i) + QStringLiteral("tail line %1").arg(i);
    const QString path = writeLines(dir, QStringLiteral("tall.log"), lines);
    testdocs::Document doc = testdocs::buildResident({path}, testdocs::buildSchema());
    CHECK(doc.errors.isEmpty(), "tall fixture loads");

    ShownView v(doc.model.get(), /*wrap=*/true);
    const QModelIndex gi = doc.model->index(giant, 0);
    const int vpH = v.vp()->height();
    const int single = rowHeight1(*v.view);
    const int rowH = v->visualRect(gi).height();
    CHECK(rowH > 20 * vpH, QStringLiteral("the giant row is over 20 screens (%1 px, viewport %2)").arg(rowH).arg(vpH));

    // Середина строки.
    placeRowTop(*v.view, giant, -rowH / 2);
    LogListView::RowWrapInfo info = v->rowWrapInfo(giant);
    CHECK(info.hasToggle && info.expanded, "the giant row is expanded and has a toggle");
    CHECK(info.toggleText == QString(QChar(0x2212)), QStringLiteral("expanded toggle shows the minus: %1").arg(info.toggleText));
    CHECK(info.toggleRect.top() >= 0 && info.toggleRect.bottom() < single,
          QStringLiteral("the minus sticks to the viewport top: %1..%2").arg(info.toggleRect.top()).arg(info.toggleRect.bottom()));
    LogListView::RowChromeHit hit = v->rowChromeAt(info.toggleRect.center());
    CHECK(hit.kind == Chrome::WrapToggle && hit.row == giant, "rowChromeAt finds the minus at the top");
    const int railX = info.toggleRect.center().x();
    for (int y : {single + 2, vpH / 3, vpH / 2, vpH - 3}) {
        hit = v->rowChromeAt(QPoint(railX, y));
        CHECK(hit.kind == Chrome::WrapRail && hit.row == giant,
              QStringLiteral("rail at y=%1 (kind %2, row %3)").arg(y).arg(int(hit.kind)).arg(hit.row));
    }
    CHECK(v->rowChromeAt(QPoint(info.textRect.left() + 40, vpH / 2)).kind == Chrome::None,
          "the text area is not chrome");

    // Протяжка выделения из текста, законченная на рейке, не сворачивает.
    {
        const QPoint from(info.textRect.left() + 30, vpH / 3);
        const QPoint to(railX, vpH / 2);
        QTest::mousePress(v.vp(), Qt::LeftButton, Qt::NoModifier, from);
        QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(v.vp()->mapToGlobal(to)),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(v.vp(), &move);
        QTest::mouseRelease(v.vp(), Qt::LeftButton, Qt::NoModifier, to);
        testdocs::pump(20);
        CHECK(v->rowWrapInfo(giant).expanded, "a selection drag that ends on the rail does not collapse");
    }
    // Нажатие на рейке и протяжка — не щелчок.
    {
        const QPoint from(railX, vpH / 3);
        const QPoint to(railX, vpH / 3 + 60);
        QTest::mousePress(v.vp(), Qt::LeftButton, Qt::NoModifier, from);
        QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(v.vp()->mapToGlobal(to)),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(v.vp(), &move);
        QTest::mouseRelease(v.vp(), Qt::LeftButton, Qt::NoModifier, to);
        testdocs::pump(20);
        CHECK(v->rowWrapInfo(giant).expanded, "press on the rail with a drag is not a click");
    }

    // Щелчок по рейке посреди строки сворачивает; строка — у верха экрана.
    click(v.vp(), QPoint(railX, vpH / 2));
    testdocs::waitFor([&] { return !v->hasPendingLayout(); }, 5000);
    QRect r = v->visualRect(gi);
    CHECK(!v->rowWrapInfo(giant).expanded, "click on the rail collapses the row");
    CHECK(r.height() == single, QStringLiteral("collapsed row is one line (%1)").arg(r.height()));
    CHECK(r.top() == 0, QStringLiteral("collapsed row stands at the viewport top (top %1)").arg(r.top()));

    // Развернуть щелчком по «+N»: верх строки остаётся на месте.
    info = v->rowWrapInfo(giant);
    CHECK(info.hasToggle && info.toggleText.startsWith(QLatin1Char('+')), "collapsed row shows +N");
    click(v.vp(), info.toggleRect.center());
    testdocs::waitFor([&] { return !v->hasPendingLayout(); }, 5000);
    r = v->visualRect(gi);
    CHECK(v->rowWrapInfo(giant).expanded && r.top() == 0 && r.height() > 20 * vpH,
          QStringLiteral("+N expands in place (top %1, height %2)").arg(r.top()).arg(r.height()));

    // Последняя линия строки у верха экрана: «−» над ней, щелчок сворачивает.
    placeRowTop(*v.view, giant, -(r.height() - single));
    info = v->rowWrapInfo(giant);
    r = v->visualRect(gi);
    CHECK(info.toggleRect.top() >= r.top() && info.toggleRect.bottom() <= r.bottom()
              && info.toggleRect.bottom() < single + 2,
          QStringLiteral("at the last line the minus goes with the row bottom (toggle %1..%2, row %3..%4)")
              .arg(info.toggleRect.top()).arg(info.toggleRect.bottom()).arg(r.top()).arg(r.bottom()));
    hit = v->rowChromeAt(info.toggleRect.center());
    CHECK(hit.kind == Chrome::WrapToggle && hit.row == giant, "rowChromeAt finds the minus at the last line");
    click(v.vp(), info.toggleRect.center());
    r = v->visualRect(gi);
    CHECK(r.height() == single && r.top() == 0,
          QStringLiteral("collapse from the last line: the row at the top (top %1)").arg(r.top()));

    // Верх строки на экране: сворачивание не двигает строку.
    click(v.vp(), v->rowWrapInfo(giant).toggleRect.center());
    placeRowTop(*v.view, giant, 50);
    r = v->visualRect(gi);
    CHECK(r.top() == 50 && v->rowWrapInfo(giant).expanded, QStringLiteral("expanded row placed at 50 (%1)").arg(r.top()));
    click(v.vp(), QPoint(railX, 200));
    r = v->visualRect(gi);
    CHECK(r.height() == single && r.top() == 50,
          QStringLiteral("collapse with the top on screen keeps the row in place (top %1)").arg(r.top()));

    // Команда переноса текущей строки: выбрать строку, развернуть и свернуть.
    v->setCurrentIndex(gi);
    CHECK(v->toggleCurrentLineWrap() && v->rowWrapInfo(giant).expanded, "toggleCurrentLineWrap expands");
    CHECK(v->toggleCurrentLineWrap() && !v->rowWrapInfo(giant).expanded, "toggleCurrentLineWrap collapses");
    v->setCurrentIndex(doc.model->index(0, 0));
    CHECK(!v->toggleCurrentLineWrap(), "a short line has nothing to toggle");
    // Текущая без выделения (её назначает Qt по фокусу) — не выбор
    // пользователя: команда её не трогает (инвариант 10).
    v->selectionModel()->setCurrentIndex(gi, QItemSelectionModel::Clear);
    CHECK(v->currentIndex() == gi && v->userSelectedRow() < 0, "current but not selected");
    CHECK(!v->toggleCurrentLineWrap() && !v->rowWrapInfo(giant).expanded,
          "the command ignores a current row the user did not select");

    // Двойной щелчок по «+N» — два щелчка: развернуть и свернуть, а не
    // выделение слова у края строки.
    {
        placeRowTop(*v.view, giant, 40);
        const QPoint at = v->rowWrapInfo(giant).toggleRect.center();
        QTest::mouseClick(v.vp(), Qt::LeftButton, Qt::NoModifier, at);
        CHECK(v->rowWrapInfo(giant).expanded, "first click of a double click expands");
        // Второе нажатие приходит от Qt парой «нажатие + двойной щелчок».
        const QPoint again = v->rowWrapInfo(giant).toggleRect.center();
        QTest::mousePress(v.vp(), Qt::LeftButton, Qt::NoModifier, again);
        QTest::mouseDClick(v.vp(), Qt::LeftButton, Qt::NoModifier, again);
        QTest::mouseRelease(v.vp(), Qt::LeftButton, Qt::NoModifier, again);
        testdocs::pump(20);
        CHECK(!v->rowWrapInfo(giant).expanded, "the double-click event counts as the second click");
        CHECK(v->visualRect(gi).top() == 40, "and the row stays in place");
    }

    // Подсказки: над текстом — событие проглочено, подсказки нет; над
    // переключателем — текст про перенос.
    {
        const QPoint textPos(info.textRect.left() + 30, 5);
        QHelpEvent onText(QEvent::ToolTip, textPos, v.vp()->mapToGlobal(textPos));
        const bool handled = QApplication::sendEvent(v.vp(), &onText);
        CHECK(handled && !QToolTip::isVisible(), "tooltip over the text: swallowed, nothing shown");
        click(v.vp(), v->rowWrapInfo(giant).toggleRect.center()); // развернуть
        placeRowTop(*v.view, giant, -vpH);
        const QPoint togglePos = v->rowWrapInfo(giant).toggleRect.center();
        QHelpEvent onToggle(QEvent::ToolTip, togglePos, v.vp()->mapToGlobal(togglePos));
        QApplication::sendEvent(v.vp(), &onToggle);
        CHECK(QToolTip::isVisible() && QToolTip::text().contains(QStringLiteral("collapse")),
              QStringLiteral("tooltip over the minus: %1").arg(QToolTip::text()));
        const QPoint railPos(railX, vpH / 2);
        CHECK(v->rowChromeAt(railPos).toolTip.contains(QStringLiteral("collapse")), "the rail has the same tooltip");
        QToolTip::hideText();
    }
}

// ---------------------------------------------------------------------------
// «+N»: сокращённое число в резерве, показано + скрыто = длина.
// ---------------------------------------------------------------------------
static void checkHiddenCounts(const QDir& dir)
{
    section("+N: short numbers fit the reserve, visible + hidden = length");
    // Сколько символов строки без табуляции видно при этой ширине.
    int visible = 0;
    int prefixLen = 0;
    {
        const QString path = writeLines(dir, QStringLiteral("probe.log"), {prefix(0) + QString(5000, QLatin1Char('x'))});
        testdocs::Document doc = testdocs::buildResident({path}, testdocs::buildSchema());
        ShownView v(doc.model.get(), false);
        const LogListView::RowWrapInfo info = v->rowWrapInfo(0);
        visible = info.visibleChars;
        prefixLen = info.length - 5000;
        CHECK(visible > 40 && info.hiddenChars == info.length - visible, "probe row: visible and hidden");
    }
    const struct { int hidden; const char* text; } cases[] = {
        {9999, "+9999"}, {10000, "+10K"}, {1000000, "+1.0M"}, {123456, "+123K"},
    };
    QStringList lines;
    for (const auto& c : cases)
        lines << prefix(0) + QString(visible + c.hidden - prefixLen, QLatin1Char('x'));
    QString tabbed = prefix(1);
    for (int i = 0; i < 3000; ++i)
        tabbed += (i % 5 == 0) ? QStringLiteral("\t") : QStringLiteral("ab");
    lines << tabbed;
    const QString path = writeLines(dir, QStringLiteral("hidden.log"), lines);
    testdocs::Document doc = testdocs::buildResident({path}, testdocs::buildSchema());
    ShownView v(doc.model.get(), false);
    for (int row = 0; row < lines.size(); ++row) {
        const LogListView::RowWrapInfo info = v->rowWrapInfo(row);
        CHECK(info.hasToggle && !info.expanded, QStringLiteral("row %1 has +N").arg(row));
        CHECK(info.visibleChars + info.hiddenChars == info.length,
              QStringLiteral("row %1: visible %2 + hidden %3 = length %4")
                  .arg(row).arg(info.visibleChars).arg(info.hiddenChars).arg(info.length));
        CHECK(info.toggleRect.width() <= info.toggleReserve,
              QStringLiteral("row %1: badge %2 px fits the reserve %3 px").arg(row).arg(info.toggleRect.width()).arg(info.toggleReserve));
        CHECK(info.textRect.right() < info.toggleRect.left(), QStringLiteral("row %1: text stops before the badge").arg(row));
        if (row < int(std::size(cases))) {
            CHECK(info.hiddenChars == cases[row].hidden,
                  QStringLiteral("row %1 hides %2 (expected %3)").arg(row).arg(info.hiddenChars).arg(cases[row].hidden));
            CHECK(info.toggleText == QLatin1String(cases[row].text),
                  QStringLiteral("row %1 shows %2 (expected %3)").arg(row).arg(info.toggleText, QLatin1String(cases[row].text)));
        }
        // Подсказка — точное число.
        const QString tip = v->rowChromeAt(info.toggleRect.center()).toolTip;
        QLocale c = QLocale::c();
        c.setNumberOptions(QLocale::DefaultNumberOptions);
        CHECK(tip.contains(c.toString(info.hiddenChars)), QStringLiteral("row %1 tooltip has the exact count: %2").arg(row).arg(tip));
    }
}

// ---------------------------------------------------------------------------
// hugeRowMode: переноса нет — «+N» и команда просят полный текст.
// ---------------------------------------------------------------------------
static void checkHugeRowMode(const QDir& dir)
{
    section("hugeRowMode: +N asks for the full text");
    QStringList lines;
    for (int i = 0; i < 40; ++i)
        lines << prefix(i) + (i % 3 == 1 ? words(3000) : QStringLiteral("short %1").arg(i));
    const QString path = writeLines(dir, QStringLiteral("huge.log"), lines);
    testdocs::Document doc = testdocs::buildIndexed({path}, testdocs::buildSchema());
    CHECK(doc.errors.isEmpty() && doc.model->isIndexedBackend(), "indexed fixture loads");
    ShownView v(doc.model.get(), /*wrap=*/true);
    const int single = v->visualRect(doc.model->index(0, 0)).height();
    const int row = 4;
    LogListView::RowWrapInfo info = v->rowWrapInfo(row);
    CHECK(info.hasToggle && !info.expanded && info.toggleText.startsWith(QLatin1Char('+')),
          "indexed long line shows +N even with Word Wrap on");
    QSignalSpy spy(v.view.get(), &LogListView::fullTextRequested);
    click(v.vp(), info.toggleRect.center());
    CHECK(spy.count() == 1 && spy.at(0).at(0).toInt() == row, "click on +N requests the full text");
    CHECK(v->userSelectedRow() == row, "and selects the row");
    CHECK(v->visualRect(doc.model->index(row, 0)).height() == single && !v->rowWrapInfo(row).expanded,
          "heights do not change");
    CHECK(v->rowChromeAt(info.toggleRect.center()).toolTip.contains(QStringLiteral("Entry Details")),
          "the tooltip says where the full text is");
    v->setCurrentIndex(doc.model->index(7, 0));
    CHECK(v->toggleCurrentLineWrap() && spy.count() == 2 && spy.at(1).at(0).toInt() == 7,
          "the wrap command requests the full text of the current line");
    v->setCurrentIndex(doc.model->index(0, 0));
    CHECK(!v->toggleCurrentLineWrap() && spy.count() == 2, "a short line requests nothing");
}

// ---------------------------------------------------------------------------
// Отрисовка после прокрутки: база QListView сдвигает вьюпорт блитом
// (scrollContentsBy, LogListView его не переопределяет — предположение
// документа). Прилипающий «−» и рейка не должны оставлять след: снимок
// экрана (backing store, а не grab() с полной перерисовкой) после прокрутки
// по шагам равен свежему виду в той же позиции.
// ---------------------------------------------------------------------------
static void checkScrollRepaint(const QDir& dir)
{
    section("scrolling repaints sticky chrome without trails");
    QStringList lines;
    for (int i = 0; i < 3; ++i)
        lines << prefix(i) + QStringLiteral("short line %1").arg(i);
    lines << prefix(3) + words(40000);
    for (int i = 4; i < 30; ++i)
        lines << prefix(i) + QStringLiteral("tail line %1 ").arg(i) + words(i % 4 == 0 ? 400 : 20);
    const QString path = writeLines(dir, QStringLiteral("scroll.log"), lines);
    testdocs::Document doc = testdocs::buildResident({path}, testdocs::buildSchema());

    const auto screenImage = [](LogListView& view) {
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        testdocs::pump(60);
        QWidget* vp = view.viewport();
        const QPoint at = vp->mapTo(&view, QPoint(0, 0));
        return view.screen()->grabWindow(view.winId(), at.x(), at.y(), vp->width(), vp->height())
            .toImage().convertToFormat(QImage::Format_RGB32);
    };

    ShownView scrolled(doc.model.get(), true);
    placeRowTop(*scrolled.view, 3, -600);
    QScrollBar* bar = scrolled->verticalScrollBar();
    for (int step = 0; step < 6; ++step) {
        bar->setValue(bar->value() + (step % 2 ? 37 : 3 * bar->singleStep()));
        testdocs::pump(40);
    }
    const int finalValue = bar->value();
    const QImage afterScroll = screenImage(*scrolled.view);
    CHECK(!afterScroll.isNull() && afterScroll.width() > 100, "screen image of the scrolled view");

    ShownView fresh(doc.model.get(), true);
    placeRowTop(*fresh.view, 3, -600);
    fresh->verticalScrollBar()->setValue(finalValue);
    const QImage reference = screenImage(*fresh.view);
    int differing = 0;
    QPoint first(-1, -1);
    if (afterScroll.size() == reference.size()) {
        for (int y = 0; y < reference.height(); ++y)
            for (int x = 0; x < reference.width(); ++x)
                if (afterScroll.pixel(x, y) != reference.pixel(x, y)) {
                    if (!differing)
                        first = QPoint(x, y);
                    ++differing;
                }
    } else {
        differing = -1;
    }
    CHECK(differing == 0, QStringLiteral("scrolled view looks like a fresh one: %1 px differ, first at (%2,%3)")
                              .arg(differing).arg(first.x()).arg(first.y()));
}


// ---------------------------------------------------------------------------
// PR 2: метки файлов
// ---------------------------------------------------------------------------
static void checkFileLabelWrap()
{
    section("FileLabels::wrap");
    const QString name = QStringLiteral("payment-service-prod-eu-1.log");
    const QStringList three = FileLabels::wrap(name, 12, 3);
    bool fits = !three.isEmpty() && three.size() <= 3 && three.join(QString()) == name;
    for (const QString& l : three)
        fits = fits && !l.isEmpty() && l.size() <= 12;
    CHECK(fits, QStringLiteral("the whole name on up to three lines: %1").arg(three.join(QLatin1String(" | "))));
    CHECK(FileLabels::wrap(QStringLiteral("payment-service.log"), 12, 2)
              == (QStringList{QStringLiteral("payment-"), QStringLiteral("service.log")}),
          "a line breaks after a boundary when the name still fits");
    CHECK(FileLabels::wrap(name, 12, 2).isEmpty(), "does not fit two lines of 12 — no wrap");
    CHECK(FileLabels::wrap(QStringLiteral("app.log"), 12, 1) == QStringList{QStringLiteral("app.log")}, "a short name is one line");
    const QString solid(40, QLatin1Char('x'));
    CHECK(FileLabels::wrap(solid, 16, 3).join(QString()) == solid && FileLabels::wrap(solid, 16, 3).size() == 3,
          "a name without boundaries breaks by width");
}

// Цвета метки файла (U-54) — таблица по всем цветам файлов в обеих темах:
// текст читается на фоне метки (WCAG, не меньше 4,5:1), в том числе у
// выбранной строки; фон метки ближе к фону строки, чем к цвету файла.
static void checkFileLabelColors()
{
    section("File label colours");
    const auto distance = [](const QColor& a, const QColor& b) {
        return std::abs(a.red() - b.red()) + std::abs(a.green() - b.green()) + std::abs(a.blue() - b.blue());
    };
    for (const bool dark : {false, true}) {
        const QPalette pal = dark ? ColorSchemeController::darkPalette() : ColorSchemeController::lightPalette();
        const char* theme = dark ? "dark" : "light";
        CHECK((pal.color(QPalette::Base).lightness() < 128) == dark, QStringLiteral("%1 palette").arg(theme));
        for (int i = 0; i < AppTheme::fileColorCount(); ++i) {
            const QColor fc = AppTheme::fileColor(i, pal);
            for (const bool selected : {false, true}) {
                const QColor rowBg = AppTheme::rowBackground(pal, selected);
                const QColor bg = AppTheme::fileLabelBg(fc, rowBg);
                const QColor fg = AppTheme::fileLabelFg(fc, bg, pal);
                const double ratio = AppTheme::contrastRatio(fg, bg);
                const QString what = QStringLiteral("%1, colour %2 (%3)%4: text %5 on %6")
                                         .arg(theme).arg(i).arg(fc.name(), selected ? " selected" : "",
                                                                fg.name(), bg.name());
                CHECK(ratio >= AppTheme::kFileLabelContrast,
                      QStringLiteral("%1 — contrast %2").arg(what).arg(ratio, 0, 'f', 2));
                CHECK(distance(bg, rowBg) < distance(bg, fc),
                      QStringLiteral("%1 — the label is closer to the line background %2 than to the file colour")
                          .arg(what, rowBg.name()));
                CHECK(AppTheme::fileLabelBg(fc, rowBg) == bg && AppTheme::fileLabelFg(fc, bg, pal) == fg,
                      QStringLiteral("%1 — the same colours every time").arg(what));
            }
        }
    }
    CHECK(qFuzzyCompare(AppTheme::contrastRatio(Qt::black, Qt::white), 21.0)
              && qFuzzyCompare(AppTheme::contrastRatio(Qt::white, Qt::white), 1.0),
          "contrast ratio: black on white is 21, white on white is 1");
}

static void checkFileLabelsTable()
{
    section("FileLabels::build");
    const QChar e(0x2026);
    const struct { QStringList names; int max; QStringList expected; const char* what; } cases[] = {
        // U-59: расширение, общее для всех файлов вкладки, ничего не различает —
        // его нет ни у одной метки, и «…» на его месте нет.
        {{"app.log", "db.log"}, 16, {"app", "db"}, "short names lose the common extension"},
        {{"app.log.1", "app.log.2"}, 16, {"app.log.1", "app.log.2"}, "rotated names fit"},
        {{"payment-service-prod-eu-1.log", "payment-service-prod-us-1.log"}, 12,
         {QString(e) + "eu" + e, QString(e) + "us" + e}, "common prefix and suffix"},
        {{"payment-service-prod-eu-1.log", "payment-service-prod-us-1.log", "auth.log"}, 12,
         {QString::fromUtf8("paymen…-eu-1"), QString::fromUtf8("paymen…-us-1"), "auth"},
         "nothing common but the extension: middle elided"},
        {{"server.log", "server.log"}, 16, {"server", "server~2"}, "same names from different folders"},
        {{"журнал-сервера-основной.log", "журнал-сервера-резервный.log"}, 12,
         {QString(e) + "основной", QString(e) + "резервный"}, "cyrillic"},
        {{"a-very-long-single-file-name.log"}, 16, {"a-very-l…ame.log"}, "one file: elided to the limit"},
        {{"x-aaaaaaaaaaaaaaaaaaaa-1.log", "x-bbbbbbbbbbbbbbbbbbbb-1.log"}, 10,
         {QString(e) + "aaaa…aaa" + e, QString(e) + "bbbb…bbb" + e}, "limit below the distinct part"},
        {{"app.log", "app.log.1", "app.log.2", "very-long-name-of-a-log.log"}, 8,
         {"app.log", "app.…g.1", "app.…g.2", "very…log"}, "a name that is a prefix of another"},
        {{"svc-db.log", "svc-prod-eu.log", "svc-prod-us.log"}, 8,
         {"svc-db", QString(e) + "prod-eu", QString(e) + "prod-us"},
         "a name that fits stays whole next to shortened ones"},
        {{"api-gateway-us-1.log", "worker-eu-2.log", "billing-eu-1.log"}, 16,
         {"api-gateway-us-1", "worker-eu-2", "billing-eu-1"}, "U-59: the extension makes room for the name"},
        {{"api.log.gz", "worker.log.gz"}, 16, {"api", "worker"}, "a compound extension"},
        {{"a.LOG", "b.LOG"}, 16, {"a", "b"}, "any letters after the dot"},
        {{"api.log", "worker.txt"}, 16, {"api.log", "worker.txt"}, "different extensions stay"},
        {{"api.log", "worker.log.gz"}, 16, {"api.log", "worker.log.gz"}, "the extension is the whole common tail"},
        {{".log", "app.log"}, 16, {".log", "app"}, "a name that is only the extension stays"},
        {{"app.log", "app-log"}, 16, {"app.log", "app-log"}, "no dot — no extension"},
    };
    for (const auto& c : cases) {
        const QStringList got = FileLabels::build(c.names, c.max);
        CHECK(got.size() == c.names.size(), QStringLiteral("%1: one label per name").arg(QLatin1String(c.what)));
        for (const QString& l : got)
            CHECK(l.size() <= c.max, QStringLiteral("%1: '%2' fits %3").arg(QLatin1String(c.what), l).arg(c.max));
        CHECK(QSet<QString>(got.begin(), got.end()).size() == got.size(),
              QStringLiteral("%1: labels differ: %2").arg(QLatin1String(c.what), got.join(QLatin1String(" | "))));
        CHECK(got == c.expected, QStringLiteral("%1: %2 (expected %3)")
                                     .arg(QLatin1String(c.what), got.join(QLatin1String(" | ")),
                                          c.expected.join(QLatin1String(" | "))));
    }
    // U-59, картинка приёмки: 50 файлов «<сервис>-<среда>.log» — ни у одной
    // метки нет «.log» и «…» на его месте, имя до 16 знаков — целиком.
    {
        const QStringList services = {"api-gateway", "worker", "billing", "auth", "search"};
        const QStringList envs = {"us-1", "us-2", "eu-1", "eu-2", "ap-1", "ap-2", "sa-1", "sa-2", "af-1", "me-1"};
        QStringList names;
        for (const QString& s : services)
            for (const QString& env : envs)
                names << s + QLatin1Char('-') + env + QStringLiteral(".log");
        const QStringList got = FileLabels::build(names, FileLabels::kDefaultMaxChars);
        bool ok = got.size() == names.size();
        for (int i = 0; ok && i < names.size(); ++i)
            ok = got[i] == names[i].chopped(4);
        CHECK(ok, QStringLiteral("50 files: labels are the names without .log: %1").arg(got.mid(0, 4).join(QLatin1String(" | "))));
    }
    // Случайные наборы: метки попарно разные и в пределе.
    QRandomGenerator rng(2311);
    const QStringList parts = {"app", "srv", "prod", "eu", "us", "1", "2", "log", "worker", "db", "x"};
    const QStringList seps = {"-", "_", ".", " "};
    for (int round = 0; round < 400; ++round) {
        QStringList names;
        const int n = 2 + int(rng.bounded(8));
        for (int i = 0; i < n; ++i) {
            QString name = parts[rng.bounded(parts.size())];
            const int k = 1 + int(rng.bounded(6));
            for (int j = 0; j < k; ++j)
                name += seps[rng.bounded(seps.size())] + parts[rng.bounded(parts.size())];
            names << name;
        }
        const int max = 3 + int(rng.bounded(16));
        const QStringList got = FileLabels::build(names, max);
        bool ok = got.size() == names.size() && QSet<QString>(got.begin(), got.end()).size() == got.size();
        for (const QString& l : got)
            ok = ok && l.size() <= max && !l.isEmpty();
        CHECK(ok, QStringLiteral("random set %1 (max %2): %3 -> %4").arg(round).arg(max)
                      .arg(names.join(QLatin1String(" | ")), got.join(QLatin1String(" | "))));
        if (!ok)
            break;
    }
    // Случайные наборы с общим «.log»: метки без него, попарно разные.
    for (int round = 0; round < 300; ++round) {
        QStringList names;
        const int n = 2 + int(rng.bounded(8));
        for (int i = 0; i < n; ++i) {
            QString name = parts[rng.bounded(parts.size() - 4)];
            const int k = int(rng.bounded(5));
            for (int j = 0; j < k; ++j)
                name += seps[rng.bounded(seps.size() - 2)] + parts[rng.bounded(parts.size() - 4)];
            names << name + QStringLiteral(".log");
        }
        const int max = 3 + int(rng.bounded(16));
        const QStringList got = FileLabels::build(names, max);
        bool ok = got.size() == names.size() && QSet<QString>(got.begin(), got.end()).size() == got.size();
        for (const QString& l : got)
            ok = ok && l.size() <= max && !l.isEmpty() && !l.endsWith(QStringLiteral(".log"));
        CHECK(ok, QStringLiteral("random set with .log %1 (max %2): %3 -> %4").arg(round).arg(max)
                      .arg(names.join(QLatin1String(" | ")), got.join(QLatin1String(" | "))));
        if (!ok)
            break;
    }
    CHECK(FileLabels::modeFromName(FileLabels::modeName(FileLabelMode::ColorOnly)) == FileLabelMode::ColorOnly
              && FileLabels::modeFromName(QStringLiteral("junk")) == FileLabelMode::Name,
          "mode names round-trip");
}

static QByteArray fileLines(const QString& tag, int count, int secondBase, int longAt = -1)
{
    QByteArray out;
    for (int i = 0; i < count; ++i) {
        const int sec = secondBase + 2 * i;
        out += QStringLiteral("2026-03-05 10:%1:%2.000 [w] INFO - %3 line %4 ")
                   .arg(sec / 60 % 60, 2, 10, QLatin1Char('0')).arg(sec % 60, 2, 10, QLatin1Char('0'))
                   .arg(tag).arg(i).toUtf8();
        out += (i == longAt ? words(30000) : QStringLiteral("payload")).toUtf8() + '\n';
    }
    return out;
}

static bool settledTab(LogViewWidget& tab)
{
    return testdocs::waitFor([&] { return !tab.isLoading(); })
        && testdocs::settle(*tab.model())
        && testdocs::waitFor([&] { return !tab.view()->hasPendingLayout(); }, 10000);
}

// Строк каждого файла среди видимых (без фильтра — все строки вкладки).
static QHash<const LogFile*, int> countRows(LogModel& model)
{
    QHash<const LogFile*, int> n;
    for (int r = 0; r < model.rowCount(); ++r)
        ++n[model.keyAt(r).file.get()];
    return n;
}

static void checkLegendCounts(LogViewWidget& tab, const QString& label)
{
    FileLegend* legend = tab.fileLegend();
    const QHash<const LogFile*, int> rows = countRows(*tab.model());
    for (int i = 0; i < legend->chipCount(); ++i) {
        const int expected = rows.value(legend->chipFile(i));
        CHECK(legend->chipText(i).endsWith(QLatin1Char(' ') + QString::number(expected)),
              QStringLiteral("%1: chip %2 '%3' counts %4 lines").arg(label).arg(i).arg(legend->chipText(i)).arg(expected));
    }
}

// Q-27: номер цвета и место в легенде файл получает, когда его ДОБАВИЛИ во
// вкладку, а не когда пришла его первая порция (у резидентной это решала
// гонка парсеров). Сразу после добавления — до порций и до конца
// распаковки сжатого — номера известны и равны порядку добавления, после
// загрузки, перечитывания, снимка и объединения вкладок не меняются.
static void checkAddOrder(const QDir& dir, bool indexed)
{
    const QString label = indexed ? QStringLiteral("indexed") : QStringLiteral("resident");
    section(indexed ? "add order, indexed: colour ordinals" : "add order, resident: colour ordinals");
    AppSettings& settings = AppSettings::instance();
    settings.setIndexedThresholdMB(indexed ? 0 : 512);
    settings.setFileLabelMode(FileLabelMode::Name);
    const bool rememberBefore = settings.rememberFileState();
    settings.setRememberFileState(false);
    const auto restore = qScopeGuard([&] { settings.setRememberFileState(rememberBefore); });

    // A — большой (его строки придут последними), B — сжатый, C — маленький.
    const QString a = testdocs::writeFile(dir, QStringLiteral("order-a-%1.log").arg(label),
                                          fileLines(QStringLiteral("aa"), 20000, 0));
    const QString b = testdocs::writeFile(dir, QStringLiteral("order-b-%1.log.gz").arg(label),
                                          testgzip::gzip(fileLines(QStringLiteral("bb"), 30, 1)));
    const QString c = testdocs::writeFile(dir, QStringLiteral("order-c-%1.log").arg(label),
                                          fileLines(QStringLiteral("cc"), 20, 3));
    const QStringList sources{a, b, c};
    const auto sourceOf = [](const LogFilePtr& lf) { return lf ? lf->source().path : QString(); };

    // Номера и легенда против заданного порядка источников.
    const auto checkOrder = [&](LogViewWidget& tab, const QStringList& expected, const QString& what,
                                bool loaded) {
        LogModel& model = *tab.model();
        const QList<LogFilePtr> files = tab.loadedFiles();
        CHECK(files.size() == expected.size(), QStringLiteral("%1 %2: %3 files").arg(label, what).arg(files.size()));
        for (int i = 0; i < files.size(); ++i) {
            CHECK(sourceOf(files[i]) == expected.value(i),
                  QStringLiteral("%1 %2: file %3 is %4").arg(label, what).arg(i).arg(sourceOf(files[i])));
            CHECK(model.fileColorOrdinal(files[i]->filePath) == i,
                  QStringLiteral("%1 %2: ordinal of %3 = %4").arg(label, what, sourceOf(files[i]))
                      .arg(model.fileColorOrdinal(files[i]->filePath)));
        }
        const QVector<LogModel::LabeledFile>& labeled = model.labeledFiles();
        if (!loaded)
            return; // до порций — только номера
        CHECK(labeled.size() == expected.size(), QStringLiteral("%1 %2: %3 labeled").arg(label, what).arg(labeled.size()));
        for (int i = 0; i < labeled.size(); ++i)
            CHECK(sourceOf(labeled[i].file) == expected.value(i) && labeled[i].colorOrdinal == i,
                  QStringLiteral("%1 %2: labeled %3 is %4 (#%5)").arg(label, what).arg(i)
                      .arg(sourceOf(labeled[i].file)).arg(labeled[i].colorOrdinal));
        FileLegend* legend = tab.fileLegend();
        CHECK(legend->chipCount() == expected.size(), QStringLiteral("%1 %2: chips").arg(label, what));
        for (int i = 0; i < legend->chipCount(); ++i)
            CHECK(legend->chipFile(i) && sourceOf(model.labeledFiles()[i].file) == expected.value(i)
                      && legend->chipFile(i) == model.labeledFiles()[i].file.get(),
                  QStringLiteral("%1 %2: chip %3").arg(label, what).arg(i));
    };

    LogViewWidget tab;
    tab.setParserPattern(testdocs::buildSchema());
    tab.resize(900, 500);
    tab.show();
    tab.addLogFile(a);
    tab.addLogFile(b);
    tab.addLogFile(c);
    checkOrder(tab, sources, QStringLiteral("right after adding"), false);
    CHECK(settledTab(tab), label + ": files load");
    checkOrder(tab, sources, QStringLiteral("loaded"), true);

    // Перечитывание (выбор кодировки) и полная перезагрузка цвет не меняют.
    const QList<LogFilePtr> files = tab.loadedFiles();
    if (files.size() == 3) {
        tab.setFileEncoding(files[2], TextEncoding::Windows1251);
        CHECK(settledTab(tab), label + ": re-read settles");
        checkOrder(tab, sources, QStringLiteral("after re-read"), true);
        testdocs::writeFile(dir, QFileInfo(c).fileName(), fileLines(QStringLiteral("rw"), 25, 5));
        tab.reloadChangedFiles(true);
        CHECK(settledTab(tab), label + ": full reload settles");
        checkOrder(tab, sources, QStringLiteral("after full reload"), true);
    }

    // Снимок: снять → закрыть → открыть — тот же порядок и цвета.
    const TabState state = tab.captureState();
    {
        LogViewWidget restored;
        restored.setParserPattern(testdocs::buildSchema());
        restored.resize(900, 500);
        restored.show();
        restored.applyState(state);
        checkOrder(restored, sources, QStringLiteral("snapshot, right after applying"), false);
        CHECK(settledTab(restored), label + ": snapshot loads");
        checkOrder(restored, sources, QStringLiteral("snapshot loaded"), true);
    }

    // Объединение: свои файлы принимающей вкладки первыми, затем файлы
    // исходной в её порядке.
    {
        LogViewWidget merged;
        merged.setParserPattern(testdocs::buildSchema());
        merged.resize(900, 500);
        merged.show();
        merged.addLogFile(c);
        CHECK(settledTab(merged), label + ": merge target loads");
        merged.addFilesFrom(tab);
        checkOrder(merged, {c, a, b}, QStringLiteral("merged, right after"), false);
        CHECK(settledTab(merged), label + ": merged tab loads");
        checkOrder(merged, {c, a, b}, QStringLiteral("merged loaded"), true);
    }
}

// Q-27 на уровне модели: файлы зарегистрированы в порядке A, B, а порции
// приходят в обратном (B целиком раньше A) — у резидентного стора
// (слияние батчей) и у индексного (подключение B раньше A). Номера и
// легенда — по регистрации.
static void checkReversedPortions(const QDir& dir)
{
    section("add order: portions arrive in reverse order");
    const QString a = testdocs::writeFile(dir, QStringLiteral("reverse-a.log"),
                                          fileLines(QStringLiteral("aa"), 50, 0));
    const QString b = testdocs::writeFile(dir, QStringLiteral("reverse-b.log"),
                                          fileLines(QStringLiteral("bb"), 30, 1));
    for (const bool indexed : {false, true}) {
        const QString label = indexed ? QStringLiteral("indexed") : QStringLiteral("resident");
        testdocs::Document doc;
        doc.model = std::make_unique<LogModel>();
        doc.model->registerFile(a);
        doc.model->registerFile(b);
        CHECK(doc.model->fileColorOrdinal(a) == 0 && doc.model->fileColorOrdinal(b) == 1,
              label + ": ordinals before any portion");
        if (indexed)
            testdocs::addIndexedFiles(doc, {b, a}, testdocs::buildSchema());
        else
            testdocs::addResidentFiles(doc, {b, a}, testdocs::buildSchema());
        CHECK(testdocs::settle(*doc.model), label + ": settles");
        const QVector<LogModel::LabeledFile>& files = doc.model->labeledFiles();
        CHECK(files.size() == 2 && files[0].file->filePath == a && files[0].colorOrdinal == 0
                  && files[1].file->filePath == b && files[1].colorOrdinal == 1,
              QStringLiteral("%1: legend order A, B (%2 files)").arg(label).arg(files.size()));
        // Файл без регистрации (запасной путь) — номер с первой порции, после.
        const QString c = testdocs::writeFile(dir, QStringLiteral("reverse-c-%1.log").arg(label),
                                              fileLines(QStringLiteral("cc"), 10, 3));
        if (indexed)
            testdocs::addIndexedFiles(doc, {c}, testdocs::buildSchema());
        else
            testdocs::addResidentFiles(doc, {c}, testdocs::buildSchema());
        CHECK(testdocs::settle(*doc.model), label + ": third file settles");
        CHECK(doc.model->fileColorOrdinal(c) == 2 && doc.model->fileColorOrdinal(a) == 0
                  && doc.model->fileColorOrdinal(b) == 1,
              label + ": unregistered file gets the next ordinal, others keep theirs");
    }
}

// fontSize > 0 — тот же сценарий крупным шрифтом: колонка шире, перенос
// сильнее (так на Windows CI, где моноширинный шрифт шире).
static void checkMergedTab(const QDir& dir, bool indexed, int fontSize = 0)
{
    const QString label = QString(indexed ? QStringLiteral("indexed") : QStringLiteral("resident"))
                        + (fontSize > 0 ? QStringLiteral("-%1pt").arg(fontSize) : QString());
    section(indexed ? "merged tab, indexed: file column and legend" : "merged tab, resident: file column and legend");
    AppSettings& settings = AppSettings::instance();
    const int fontBefore = settings.fontSize();
    if (fontSize > 0)
        settings.setFontSize(fontSize);
    const auto restoreFont = qScopeGuard([&] { settings.setFontSize(fontBefore); });
    settings.setIndexedThresholdMB(indexed ? 0 : 512);
    settings.setFileLabelMode(FileLabelMode::Name);
    const QString a = testdocs::writeFile(dir, QStringLiteral("payment-service-prod-eu-1-%1.log").arg(label),
                                          fileLines(QStringLiteral("eu"), 60, 0));
    const QString b = testdocs::writeFile(dir, QStringLiteral("payment-service-prod-us-1-%1.log").arg(label),
                                          fileLines(QStringLiteral("us"), 40, 1, /*longAt=*/20));
    LogViewWidget tab;
    tab.setParserPattern(testdocs::buildSchema());
    tab.resize(900, 500);
    tab.show();
    tab.addLogFile(a);
    CHECK(settledTab(tab), label + ": first file loads");
    LogListView& view = *tab.view();
    LogModel& model = *tab.model();
    CHECK(model.isIndexedBackend() == indexed, label + ": backend");
    CHECK(view.fileColumnWidth() == 0 && tab.fileLegend()->isHidden(),
          label + ": one file — no column, no legend");
    const int plainLeft = view.textLeft();

    view.goToRow(10);
    testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    const RecordKey selectedKey = model.keyAt(10);

    tab.addLogFile(b);
    CHECK(settledTab(tab), label + ": second file loads");
    CHECK(model.rowCount() == 100, QStringLiteral("%1: 100 rows (%2)").arg(label).arg(model.rowCount()));
    CHECK(view.fileColumnWidth() > 0 && view.textLeft() == plainLeft + view.fileColumnWidth(),
          QStringLiteral("%1: second file adds the column (%2 px)").arg(label).arg(view.fileColumnWidth()));
    const int selRow = view.userSelectedRow();
    CHECK(selRow >= 0 && model.keyAt(selRow).file == selectedKey.file
              && model.keyAt(selRow).line == selectedKey.line,
          label + ": the selected line stays selected");

    // Легенда: порядок добавления, цвета полос = цвета чипов.
    FileLegend* legend = tab.fileLegend();
    CHECK(legend->isVisible() && legend->chipCount() == 2, label + ": legend shows two chips");
    // Два файла — вид прежний (U-58): оба чипа, переполнения нет.
    CHECK(legend->shownChipCount() == 2 && legend->overflowCount() == 0 && legend->overflowRect().isEmpty()
              && legend->overflowText().isEmpty() && !legend->chipRect(1).isEmpty(),
          QStringLiteral("%1: two files — both chips, no +N more").arg(label));
    CHECK(legend->chipFile(0) && legend->chipFile(0)->filePath == a && legend->chipFile(1)->filePath == b,
          label + ": chips in the order files were added");
    checkLegendCounts(tab, label + " loaded");
    const QVector<LogModel::LabeledFile>& files = model.labeledFiles();
    CHECK(files.size() == 2 && files[0].label != files[1].label
              && files[0].label.contains(QStringLiteral("eu")) && files[1].label.contains(QStringLiteral("us")),
          QStringLiteral("%1: distinguishing labels: %2 / %3").arg(label, files.value(0).label, files.value(1).label));

    // Текст всех строк — с одной вертикали и одной ширины.
    int left = -1, rightEdge = -1;
    bool sameColumn = true;
    for (int r = 0; r < qMin(model.rowCount(), 30); ++r) {
        const LogListView::RowWrapInfo info = view.rowWrapInfo(r);
        if (left < 0) left = info.textRect.left();
        sameColumn = sameColumn && info.textRect.left() == left;
        if (!info.hasToggle) {
            if (rightEdge < 0) rightEdge = info.textRect.right();
            sameColumn = sameColumn && info.textRect.right() == rightEdge;
        }
    }
    CHECK(sameColumn && left == view.textLeft(), label + ": every file's text starts and ends on the same vertical");

    // Цвет полосы строки — цвет её файла.
    {
        view.verticalScrollBar()->setValue(0);
        testdocs::pump(40);
        const QImage image = view.viewport()->grab().toImage();
        const QPalette& pal = view.viewport()->palette();
        bool colors = true;
        int checked = 0;
        for (int r = 0; r < 8; ++r) {
            const QRect vr = view.visualRect(model.index(r, 0));
            // Крупный шрифт (16 pt, а на Windows он ещё шире): не все восемь
            // строк помещаются на экран — проверяются видимые.
            if (vr.top() + vr.height() / 2 >= image.height() / int(image.devicePixelRatio()))
                break;
            ++checked;
            const LogModel::LabeledFile* f = model.labeledFile(model.keyAt(r).file.get());
            const QColor expected = AppTheme::fileColor(f ? f->colorOrdinal : -1, pal);
            colors = colors && f && image.pixelColor(view.textLeft() - view.fileColumnWidth() + 1,
                                                     vr.top() + vr.height() / 2) == expected;
        }
        CHECK(colors && checked >= 2, QStringLiteral("%1: stripes are painted in the file colours (%2 rows)").arg(label).arg(checked));
    }

    // Метка спокойная (U-54): под текстом — фон строки с примесью цвета
    // файла (у выбранной строки — по цвету выделения), не цвет файла.
    {
        view.selectionModel()->setCurrentIndex(model.index(1, 0),
                                               QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        testdocs::pump(40);
        const QImage image = view.viewport()->grab().toImage();
        const QPalette& pal = view.viewport()->palette();
        int checked = 0, selectedChecked = 0;
        QStringList wrong;
        for (int r = 0; r < 8; ++r) {
            const QRect lr = view.fileLabelRect(r);
            if (lr.isEmpty() || lr.center().y() >= image.height() / int(image.devicePixelRatio()))
                break;
            const bool selected = view.selectionModel()->isSelected(model.index(r, 0));
            const LogModel::LabeledFile* f = model.labeledFile(model.keyAt(r).file.get());
            const QColor fc = AppTheme::fileColor(f ? f->colorOrdinal : -1, pal);
            const QColor expected = AppTheme::fileLabelBg(fc, AppTheme::rowBackground(pal, selected));
            // Левый отступ метки — до текста: там только фон.
            const QColor got = image.pixelColor(lr.left() + 1, lr.center().y());
            ++checked;
            selectedChecked += selected;
            if (got.rgb() != expected.rgb() || got.rgb() == fc.rgb())
                wrong << QStringLiteral("row %1%2: %3 (expected %4, file %5)")
                             .arg(r).arg(selected ? " selected" : "", got.name(), expected.name(), fc.name());
        }
        CHECK(wrong.isEmpty() && checked >= 2 && selectedChecked == 1,
              QStringLiteral("%1: the label is a tint of the line background, not the file colour (%2 rows, %3 selected) %4")
                  .arg(label).arg(checked).arg(selectedChecked).arg(wrong.join(QLatin1String("; "))));
    }

    // Колонка появляется и уходит — текущая строка и её место на экране
    // остаются (тот же пересчёт, что при смене ширины вьюпорта).
    {
        view.goToRow(40);
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        const int top = view.visualRect(model.index(40, 0)).top();
        for (FileLabelMode m : {FileLabelMode::Hidden, FileLabelMode::Name}) {
            settings.setFileLabelMode(m);
            testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
            testdocs::pump(20);
            CHECK(view.userSelectedRow() == 40 && view.visualRect(model.index(40, 0)).top() == top,
                  QStringLiteral("%1: column %2 — the selected line keeps its place (%3 vs %4)")
                      .arg(label, m == FileLabelMode::Hidden ? QStringLiteral("removed") : QStringLiteral("added"))
                      .arg(view.visualRect(model.index(40, 0)).top()).arg(top));
        }
    }

    // Режимы.
    settings.setFileLabelMode(FileLabelMode::ColorOnly);
    testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    const int colorOnly = view.fileColumnWidth();
    CHECK(colorOnly > 0 && colorOnly < 12 && legend->isVisible(),
          QStringLiteral("%1: Color Only — a stripe (%2 px) and the legend").arg(label).arg(colorOnly));
    settings.setFileLabelMode(FileLabelMode::Hidden);
    testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    CHECK(view.fileColumnWidth() == 0 && view.textLeft() == plainLeft && legend->isHidden(),
          label + ": Hidden — no column, no legend");
    settings.setFileLabelMode(FileLabelMode::Name);
    testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    CHECK(view.fileColumnWidth() > colorOnly && legend->isVisible(), label + ": back to Name");

    // Переход к следующей / предыдущей строке файла.
    {
        view.goToRow(5);
        const LogFile* fileB = legend->chipFile(1);
        int expectedNext = -1;
        for (int r = 6; r < model.rowCount() && expectedNext < 0; ++r)
            if (model.keyAt(r).file.get() == fileB)
                expectedNext = r;
        const bool hadBack = tab.navHistory().canGoBack();
        CHECK(legend->goToFileLine(1, true) && view.userSelectedRow() == expectedNext,
              QStringLiteral("%1: next line of file B (%2, expected %3)").arg(label).arg(view.userSelectedRow()).arg(expectedNext));
        CHECK(tab.navHistory().canGoBack() || hadBack, label + ": the jump is in the navigation history");
        int expectedPrev = -1;
        for (int r = expectedNext - 1; r >= 0 && expectedPrev < 0; --r)
            if (model.keyAt(r).file.get() == fileB)
                expectedPrev = r;
        if (expectedPrev < 0)
            for (int r = model.rowCount() - 1; r > expectedNext && expectedPrev < 0; --r)
                if (model.keyAt(r).file.get() == fileB)
                    expectedPrev = r;
        CHECK(legend->goToFileLine(1, false) && view.userSelectedRow() == expectedPrev,
              QStringLiteral("%1: previous line of file B (%2, expected %3)").arg(label).arg(view.userSelectedRow()).arg(expectedPrev));
    }

    // Высокая строка (резидентный бэкенд, перенос): полоса в любой части,
    // метка у верха вьюпорта.
    if (!indexed) {
        view.setWordWrap(true);
        int tall = -1;
        for (int r = 0; r < model.rowCount() && tall < 0; ++r)
            if (model.keyAt(r).file.get() == legend->chipFile(1) && model.keyAt(r).line == 21)
                tall = r;
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        const int h = view.visualRect(model.index(tall, 0)).height();
        const int vpH = view.viewport()->height();
        CHECK(h > 3 * vpH, QStringLiteral("resident: the long line is tall (%1 px)").arg(h));
        placeRowTop(view, tall, -h / 2);
        const QImage image = view.viewport()->grab().toImage();
        const QColor color = AppTheme::fileColor(model.labeledFile(legend->chipFile(1))->colorOrdinal,
                                                 view.viewport()->palette());
        const int stripeX = view.textLeft() - view.fileColumnWidth() + 1;
        CHECK(image.pixelColor(stripeX, 3) == color && image.pixelColor(stripeX, vpH / 2) == color
                  && image.pixelColor(stripeX, vpH - 3) == color,
              "resident: the file stripe runs through every visible part of the tall line");
        const LogListView::RowChromeHit hit = view.rowChromeAt(QPoint(stripeX + 8, 6));
        CHECK(hit.kind == LogListView::RowChrome::FileLabel && hit.row == tall
                  && hit.toolTip == legend->chipFile(1)->nativeDisplayPath(),
              QStringLiteral("resident: the label sticks to the top, its tooltip is the path (%1)").arg(hit.toolTip));
        view.setWordWrap(false);
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    }

    // Ширина колонки: авто — не больше 16 символов; имя, которое помещается,
    // пишется целиком; границу колонки тянут мышью; двойной щелчок — авто.
    {
        const QString nameA = legend->chipFile(0)->shortName();
        int rowA = -1;
        for (int r = 0; r < model.rowCount() && rowA < 0; ++r)
            if (model.keyAt(r).file.get() == legend->chipFile(0))
                rowA = r;
        view.scrollToTop();
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        const int autoWidth = view.fileColumnWidth();
        const QStringList shortA = view.fileLabelLines(rowA);
        CHECK(view.fileColumnChars() == 0 && view.effectiveFileColumnChars() == FileLabels::kDefaultMaxChars
                  && shortA.size() == 1 && shortA.first() != nameA && shortA.first().size() <= 16,
              QStringLiteral("%1: auto width — 16 characters, a long name is shortened: '%2'").arg(label, shortA.join('|')));
        CHECK(view.fileLabelRect(rowA).right() < view.textLeft(), label + ": the label stays inside its column");
        // Колонка не шире половины вида: шире — предел.
        view.setFileColumnChars(400);
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        const qreal charW = QFontMetricsF(view.font()).horizontalAdvance(QLatin1Char('0'));
        CHECK(view.effectiveFileColumnChars() * charW <= view.viewport()->width() / 2 + charW,
              QStringLiteral("%1: the column is at most half the view (%2 chars)").arg(label).arg(view.effectiveFileColumnChars()));
        // Вид достаточно широк, чтобы имя поместилось (шрифт на Windows шире).
        const int tabWidth = tab.width();
        tab.resize(qMax(tabWidth, int(2 * (nameA.size() + 6) * charW) + 200), tab.height());
        view.setFileColumnChars(int(nameA.size()) + 2);
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        // U-59: общее расширение «.log» метка не повторяет и тогда.
        CHECK(view.fileColumnWidth() > autoWidth && view.fileLabelLines(rowA) == QStringList{nameA.chopped(4)},
              QStringLiteral("%1: a name that fits the column is written whole: '%2'").arg(label, view.fileLabelLines(rowA).join('|')));
        // Протяжка границы влево и вправо.
        const QRect handle = view.fileColumnHandleRect();
        CHECK(!handle.isEmpty() && handle.right() >= view.textLeft() - 1 && handle.left() < view.textLeft(),
              label + ": the column edge is a handle");
        const QPoint grab(handle.center().x(), 40);
        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, grab);
        QTest::mouseMove(view.viewport(), grab - QPoint(120, 0));
        const int dragged = view.fileColumnChars();
        CHECK(dragged > 0 && dragged < int(nameA.size()) + 2,
              QStringLiteral("%1: dragging the edge narrows the column (%2 chars)").arg(label).arg(dragged));
        QTest::mouseMove(view.viewport(), QPoint(-500, 40));
        CHECK(view.fileColumnChars() == 3, QStringLiteral("%1: the column has a minimum (%2)").arg(label).arg(view.fileColumnChars()));
        QTest::mouseMove(view.viewport(), grab - QPoint(60, 0));
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, grab - QPoint(60, 0));
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        const int released = view.fileColumnChars();
        CHECK(released > dragged && settings.fileColumnChars() == released,
              QStringLiteral("%1: the released width (%2) becomes the setting (%3)").arg(label).arg(released).arg(settings.fileColumnChars()));
        CHECK(view.textLeft() == plainLeft + view.fileColumnWidth() && view.userSelectedRow() >= 0,
              label + ": the text follows the column edge");
        settings.save();
        {
            QSettings ini(AppSettings::iniFilePath(), QSettings::IniFormat);
            CHECK(ini.value(QStringLiteral("View/fileColumnChars")).toInt() == released,
                  label + ": the width is stored in [View] fileColumnChars");
        }
        // Мышь над границей без кнопок — курсор протяжки.
        QTest::mouseMove(view.viewport(), view.fileColumnHandleRect().center());
        CHECK(view.viewport()->cursor().shape() == Qt::SplitHCursor, label + ": resize cursor over the edge");
        QTest::mouseMove(view.viewport(), QPoint(view.textLeft() + 80, 40));
        CHECK(view.viewport()->cursor().shape() != Qt::SplitHCursor, label + ": normal cursor over the text");
        QTest::mouseDClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, view.fileColumnHandleRect().center());
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        CHECK(view.fileColumnChars() == 0 && settings.fileColumnChars() == 0 && view.fileColumnWidth() == autoWidth,
              label + ": a double click on the edge returns the automatic width");
        tab.resize(tabWidth, tab.height());
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    }

    // Строка в несколько линий (резидентный бэкенд, перенос): имя файла —
    // целиком, на нескольких линиях; блок прилипает к верху вьюпорта.
    if (!indexed) {
        view.setWordWrap(true);
        int tall = -1;
        for (int r = 0; r < model.rowCount() && tall < 0; ++r)
            if (model.keyAt(r).file.get() == legend->chipFile(1) && model.keyAt(r).line == 21)
                tall = r;
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        const QString nameB = legend->chipFile(1)->shortName();
        const QStringList lines = view.fileLabelLines(tall);
        bool whole = lines.size() > 1 && lines.join(QString()) == nameB;
        for (const QString& l : lines)
            whole = whole && l.size() <= view.effectiveFileColumnChars();
        CHECK(whole, QStringLiteral("resident: a tall line shows the whole file name on several lines: %1").arg(lines.join('|')));
        const int h = view.visualRect(model.index(tall, 0)).height();
        placeRowTop(view, tall, -h / 2);
        const QRect block = view.fileLabelRect(tall);
        CHECK(block.top() >= 0 && block.top() <= 2 && block.height() >= int(lines.size()) * 10
                  && block.right() < view.textLeft(),
              QStringLiteral("resident: the name block sticks to the viewport top (%1, %2 px high)").arg(block.top()).arg(block.height()));
        const QImage image = view.viewport()->grab().toImage();
        // Фон блока — спокойный фон метки (U-54) по всем линиям.
        const QPalette& pal = view.viewport()->palette();
        const QColor color = AppTheme::fileLabelBg(
            AppTheme::fileColor(model.labeledFile(legend->chipFile(1))->colorOrdinal, pal),
            AppTheme::rowBackground(pal, view.selectionModel()->isSelected(model.index(tall, 0))));
        CHECK(image.pixelColor(block.right() - 1, block.top() + 1).rgb() == color.rgb()
                  && image.pixelColor(block.right() - 1, block.bottom() - 1).rgb() == color.rgb(),
              QStringLiteral("resident: the block is painted in the label colour over all its lines (%1, %2, expected %3)")
                  .arg(image.pixelColor(block.right() - 1, block.top() + 1).name(),
                       image.pixelColor(block.right() - 1, block.bottom() - 1).name(), color.name()));
        view.setWordWrap(false);
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        // Однострочная строка — короткая метка на одной линии.
        CHECK(view.fileLabelLines(tall).size() == 1, "resident: a one-line row shows the short label");
    }

    // Hit-test: выделение мышью попадает в те же символы с колонкой и без.
    {
        const auto selectedChars = [&](int row) {
            view.verticalScrollBar()->setValue(0);
            testdocs::pump(30);
            const QRect vr = view.visualRect(model.index(row, 0));
            const qreal cw = QFontMetricsF(view.font()).horizontalAdvance(QLatin1Char('M'));
            const int y = vr.top() + vr.height() / 2;
            const QPoint from(view.textLeft() + 4 + int(cw * 3.5), y);
            const QPoint to(view.textLeft() + 4 + int(cw * 11.5), y);
            QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, from);
            QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(view.viewport()->mapToGlobal(to)),
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view.viewport(), &move);
            QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, to);
            QApplication::clipboard()->clear();
            QTest::keyClick(view.viewport(), Qt::Key_C, Qt::ControlModifier);
            QKeyEvent copyKey(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
            QApplication::sendEvent(&view, &copyKey);
            return QApplication::clipboard()->text();
        };
        const QString withColumn = selectedChars(2);
        settings.setFileLabelMode(FileLabelMode::Hidden);
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        const QString without = selectedChars(2);
        settings.setFileLabelMode(FileLabelMode::Name);
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        CHECK(withColumn.size() == 8 && withColumn == without,
              QStringLiteral("%1: mouse selection hits the same characters ('%2' vs '%3')").arg(label, withColumn, without));
    }

    // Дозапись в B: число строк на чипе растёт.
    testdocs::appendToFile(b, fileLines(QStringLiteral("us-tail"), 15, 200));
    tab.reloadChangedFiles(true);
    CHECK(settledTab(tab) && testdocs::waitFor([&] { return model.rowCount() == 115; }, 10000),
          QStringLiteral("%1: appended lines arrive (%2)").arg(label).arg(model.rowCount()));
    checkLegendCounts(tab, label + " appended");

    // Полная перезагрузка: B переписан короче.
    {
        QFile f(b);
        f.open(QIODevice::WriteOnly | QIODevice::Truncate);
        f.write(fileLines(QStringLiteral("rewritten"), 12, 3));
    }
    tab.reloadChangedFiles(true);
    CHECK(settledTab(tab) && testdocs::waitFor([&] { return model.rowCount() == 72; }, 10000),
          QStringLiteral("%1: full reload (%2 rows)").arg(label).arg(model.rowCount()));
    checkLegendCounts(tab, label + " reloaded");

    // Файл удалён: его строки уходят, файл остаётся во вкладке — чип с
    // нулём строк, колонка не мигает (как и на полной перезагрузке).
    const int columnBefore = view.fileColumnWidth();
    QFile::remove(b);
    tab.reloadChangedFiles(true);
    CHECK(settledTab(tab) && testdocs::waitFor([&] { return model.rowCount() == 60; }, 10000),
          QStringLiteral("%1: removed file's rows go (%2)").arg(label).arg(model.rowCount()));
    testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    CHECK(view.fileColumnWidth() == columnBefore && legend->isVisible() && legend->chipCount() == 2
              && legend->chipText(1).endsWith(QStringLiteral(" 0")),
          QStringLiteral("%1: the missing file keeps its chip with 0 lines (%2)").arg(label, legend->chipText(1)));

    // ini: режим сохраняется в [View] fileLabels.
    settings.setFileLabelMode(FileLabelMode::ColorOnly);
    settings.save();
    {
        QSettings ini(AppSettings::iniFilePath(), QSettings::IniFormat);
        CHECK(ini.value(QStringLiteral("View/fileLabels")).toString() == QStringLiteral("colorOnly"),
              "the mode is stored in [View] fileLabels");
    }
    settings.setFileLabelMode(FileLabelMode::Name);
    settings.save();
    settings.setIndexedThresholdMB(512);
}

// ---------------------------------------------------------------------------
// PR 3: номера строк
// ---------------------------------------------------------------------------
static QByteArray numberedLines(int first, int count)
{
    QByteArray out;
    for (int i = first; i < first + count; ++i) {
        const int sec = i;
        out += QStringLiteral("2026-03-05 %1:%2:%3.000 [w] %4 - line %5 ")
                   .arg(10 + sec / 3600, 2, 10, QLatin1Char('0')).arg(sec / 60 % 60, 2, 10, QLatin1Char('0'))
                   .arg(sec % 60, 2, 10, QLatin1Char('0'))
                   .arg(i % 5 == 0 ? QStringLiteral("WARN") : QStringLiteral("INFO")).arg(i + 1).toUtf8();
        out += (i == 7 ? words(20000) : QStringLiteral("x")).toUtf8() + '\n';
    }
    return out;
}

static void checkLineNumbers(const QDir& dir, bool indexed)
{
    const QString label = indexed ? QStringLiteral("numbers, indexed") : QStringLiteral("numbers, resident");
    section(indexed ? "line numbers, indexed" : "line numbers, resident");
    AppSettings& settings = AppSettings::instance();
    settings.setIndexedThresholdMB(indexed ? 0 : 512);
    settings.setFileLabelMode(FileLabelMode::Name);
    CHECK(!settings.lineNumbers(), label + ": line numbers are off by default");
    const QString a = testdocs::writeFile(dir, QStringLiteral("numbers-a-%1.log").arg(indexed), numberedLines(0, 9998));
    LogViewWidget tab;
    tab.setParserPattern(testdocs::buildSchema());
    tab.resize(900, 500);
    tab.show();
    tab.addLogFile(a);
    CHECK(settledTab(tab), label + ": loads");
    LogListView& view = *tab.view();
    LogModel& model = *tab.model();
    CHECK(view.lineNumberWidth() == 0 && view.lineNumberText(0) == QStringLiteral("1"), label + ": no column while off");
    const int leftOff = view.textLeft();

    settings.setLineNumbers(true);
    testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    const int width4 = view.lineNumberWidth();
    CHECK(width4 > 0 && view.textLeft() == leftOff + width4,
          QStringLiteral("%1: the column appears, text moves by its width (%2)").arg(label).arg(width4));
    bool same = true;
    for (int r = 0; r < model.rowCount(); r += 97)
        same = same && view.lineNumberText(r) == QString::number(r + 1)
                    && view.lineNumberText(r) == QString::number(model.keyAt(r).line);
    CHECK(same, label + ": row numbers are the lines of the file");

    // Фильтр: номера с пропусками — строки WARN (каждая пятая).
    model.setLogLevelFilter({LogLevel::Warn});
    CHECK(testdocs::settle(model) && model.rowCount() == 2000, QStringLiteral("%1: WARN filter (%2)").arg(label).arg(model.rowCount()));
    same = true;
    for (int r = 0; r < model.rowCount(); r += 37)
        same = same && view.lineNumberText(r) == QString::number(5 * r + 1);
    CHECK(same, label + ": under a filter the numbers skip");
    model.setLogLevelFilter({});
    testdocs::settle(model);

    // Поток батчей без смены разрядности раскладку не трогает; переход
    // 9 999 → 10 000 строк — один пересчёт, выбранная строка на месте.
    view.goToRow(400);
    testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    const int topBefore = view.visualRect(model.index(400, 0)).top();
    int relayouts = view.leftColumnRelayouts();
    testdocs::appendToFile(a, numberedLines(9998, 1));
    tab.reloadChangedFiles(true);
    CHECK(settledTab(tab) && model.rowCount() == 9999, label + ": 9 999 lines");
    CHECK(view.leftColumnRelayouts() == relayouts && view.lineNumberWidth() == width4,
          label + ": appends without a new digit do not relayout");
    testdocs::appendToFile(a, numberedLines(9999, 2));
    tab.reloadChangedFiles(true);
    CHECK(settledTab(tab) && model.rowCount() == 10001, label + ": 10 001 lines");
    testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    CHECK(view.leftColumnRelayouts() == relayouts + 1 && view.lineNumberWidth() > width4,
          QStringLiteral("%1: the fifth digit relayouts once (%2 -> %3, width %4 -> %5)").arg(label)
              .arg(relayouts).arg(view.leftColumnRelayouts()).arg(width4).arg(view.lineNumberWidth()));
    CHECK(view.userSelectedRow() == 400 && view.visualRect(model.index(400, 0)).top() == topBefore,
          QStringLiteral("%1: the selected line keeps its place (%2 vs %3)").arg(label)
              .arg(view.visualRect(model.index(400, 0)).top()).arg(topBefore));

    // Номер — не текст: выделение мышью попадает в те же символы, Ctrl+C без номера.
    {
        const auto selectedChars = [&](int row) {
            view.goToRow(row);
            testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
            const QRect vr = view.visualRect(model.index(row, 0));
            const qreal cw = QFontMetricsF(view.font()).horizontalAdvance(QLatin1Char('M'));
            const int y = vr.top() + vr.height() / 2;
            const QPoint from(view.textLeft() - 2, y);          // от края текста (в колонке номера — выбор строки)
            const QPoint start(view.textLeft() + 4 + int(cw * 0.5), y);
            const QPoint to(view.textLeft() + 4 + int(cw * 10.5), y);
            Q_UNUSED(from);
            QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
            QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(view.viewport()->mapToGlobal(to)),
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view.viewport(), &move);
            QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, to);
            QApplication::clipboard()->clear();
            QKeyEvent copy(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
            QApplication::sendEvent(&view, &copy);
            return QApplication::clipboard()->text();
        };
        const QString on = selectedChars(3);
        settings.setLineNumbers(false);
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        CHECK(view.lineNumberWidth() == 0 && view.textLeft() == leftOff, label + ": off — the text returns");
        const QString off = selectedChars(3);
        settings.setLineNumbers(true);
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        CHECK(on.size() == 10 && on == off && on.startsWith(QStringLiteral("2026")),
              QStringLiteral("%1: selection hits the same characters with and without numbers ('%2' / '%3')").arg(label, on, off));
        // Щелчок по номеру выбирает строку и ничего не выделяет.
        const QRect nr = view.lineNumberRect(5);
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, nr.center());
        QApplication::clipboard()->clear();
        QKeyEvent copy(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
        QApplication::sendEvent(&view, &copy);
        CHECK(view.userSelectedRow() == 5, label + ": a click on the number selects the line");
    }

    // Высокая строка (резидентный, перенос): номер у верха вьюпорта.
    if (!indexed) {
        view.setWordWrap(true);
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
        const int tall = 7;
        const int h = view.visualRect(model.index(tall, 0)).height();
        CHECK(h > 3 * view.viewport()->height(), QStringLiteral("%1: line 8 is tall (%2)").arg(label).arg(h));
        placeRowTop(view, tall, -h / 2);
        const QRect nr = view.lineNumberRect(tall);
        CHECK(nr.top() == 0 && nr.height() == view.visualRect(model.index(0, 0)).height(),
              QStringLiteral("%1: the number sticks to the viewport top (%2)").arg(label).arg(nr.top()));
        const LogListView::RowChromeHit hit = view.rowChromeAt(QPoint(nr.center().x(), view.viewport()->height() / 2));
        CHECK(hit.kind == LogListView::RowChrome::LineNumber && hit.row == tall && hit.rect == nr
                  && !hit.rect.contains(QPoint(nr.center().x(), view.viewport()->height() / 2)),
              label + ": continuation lines show no number");
        view.setWordWrap(false);
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    }

    // Слитая вкладка: номера по своим файлам.
    const QString b = testdocs::writeFile(dir, QStringLiteral("numbers-b-%1.log").arg(indexed), numberedLines(0, 50));
    tab.addLogFile(b);
    CHECK(settledTab(tab) && model.rowCount() == 10051, label + ": merged");
    same = true;
    int bRows = 0;
    for (int r = 0; r < model.rowCount(); ++r) {
        const RecordKey key = model.keyAt(r);
        if (key.file && key.file->filePath == b)
            ++bRows;
        if (r % 13 == 0 || (key.file && key.file->filePath == b))
            same = same && view.lineNumberText(r) == QString::number(key.line);
    }
    CHECK(same && bRows == 50, label + ": in a merged tab every number is its file's line");

    settings.setLineNumbers(true);
    settings.save();
    {
        QSettings ini(AppSettings::iniFilePath(), QSettings::IniFormat);
        CHECK(ini.value(QStringLiteral("View/lineNumbers")).toBool(), "line numbers are stored in [View] lineNumbers");
    }
    settings.setLineNumbers(false);
    settings.save();
    settings.setIndexedThresholdMB(512);
}

// ---------------------------------------------------------------------------
// PR 4: фильтр по файлу
// ---------------------------------------------------------------------------
static void checkFileFilter(const QDir& dir, bool indexed)
{
    const QString label = indexed ? QStringLiteral("file filter, indexed") : QStringLiteral("file filter, resident");
    section(indexed ? "file filter, indexed" : "file filter, resident");
    AppSettings& settings = AppSettings::instance();
    settings.setIndexedThresholdMB(indexed ? 0 : 512);
    settings.setFileLabelMode(FileLabelMode::Name);
    const QString a = testdocs::writeFile(dir, QStringLiteral("ff-a-%1.log").arg(indexed), numberedLines(0, 300));
    const QString b = testdocs::writeFile(dir, QStringLiteral("ff-b-%1.log").arg(indexed), numberedLines(1, 200));
    LogViewWidget tab;
    tab.setParserPattern(testdocs::buildSchema());
    tab.resize(900, 500);
    tab.show();
    tab.addLogFile(a);
    tab.addLogFile(b);
    CHECK(settledTab(tab) && tab.model()->rowCount() == 500, label + ": loads");
    LogModel& model = *tab.model();
    LogListView& view = *tab.view();
    FileLegend* legend = tab.fileLegend();
    CHECK(legend->isVisible() && legend->chipCount() == 2, label + ": legend");
    const int chipA = legend->chipFile(0)->filePath == a ? 0 : 1;
    const int chipB = 1 - chipA;

    // Выбранная строка файла A и её место на экране.
    int selected = -1;
    for (int r = 150; r < model.rowCount() && selected < 0; ++r)
        if (model.keyAt(r).file->filePath == a)
            selected = r;
    view.goToRow(selected);
    testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    const RecordKey selectedKey = model.keyAt(selected);

    // Щелчок по чипу B скрывает B.
    CHECK(legend->toggleFile(chipB, false), label + ": click hides B");
    CHECK(settledTab(tab) && model.rowCount() == 300 && model.hiddenFiles() == QSet<QString>{b}
              && legend->isChipHidden(chipB) && !legend->isChipHidden(chipA),
          QStringLiteral("%1: only A is shown (%2)").arg(label).arg(model.rowCount()));
    bool onlyA = true;
    for (int r = 0; r < model.rowCount(); r += 11)
        onlyA = onlyA && model.keyAt(r).file->filePath == a;
    CHECK(onlyA, label + ": rows of B are hidden");
    const int nowSel = view.userSelectedRow();
    CHECK(nowSel >= 0 && model.keyAt(nowSel).line == selectedKey.line && model.keyAt(nowSel).file == selectedKey.file
              && view.visualRect(model.index(nowSel, 0)).intersects(view.viewport()->rect()),
          label + ": the selected line stays selected and on screen");

    // Последний видимый файл не скрывается.
    CHECK(!legend->toggleFile(chipA, false) && model.hiddenFiles() == QSet<QString>{b},
          label + ": the last shown file cannot be hidden");
    // Повторный щелчок возвращает B.
    CHECK(legend->toggleFile(chipB, false) && settledTab(tab) && model.rowCount() == 500
              && model.hiddenFiles().isEmpty(), label + ": a second click returns B");

    // Строка скрытого файла: выбор переходит к ближайшей видимой.
    int rowB = -1;
    for (int r = 200; r < model.rowCount() && rowB < 0; ++r)
        if (model.keyAt(r).file->filePath == b)
            rowB = r;
    view.goToRow(rowB);
    testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    const RecordKey keyB = model.keyAt(rowB);
    // Ctrl+щелчок: только A; повторный — все.
    CHECK(legend->toggleFile(chipA, true) && settledTab(tab) && model.hiddenFiles() == QSet<QString>{b},
          label + ": Ctrl+click shows only A");
    testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    testdocs::pump(50);
    const int nearest = model.nearestRowForKey(keyB);
    const QRect vr = view.visualRect(model.index(qMax(0, nearest), 0));
    CHECK(nearest >= 0 && vr.intersects(view.viewport()->rect()),
          label + ": a hidden selected line leaves the view at its nearest shown neighbour");

    // Число на чипе — всегда строк файла во вкладке: ни скрытие файла, ни
    // другие фильтры его не меняют, и чипы не меняют размер.
    const QRect rectA = legend->chipRect(chipA);
    const QRect rectB = legend->chipRect(chipB);
    const auto chipsSteady = [&](const QString& a300, const QString& b200) {
        return legend->chipText(chipA).endsWith(a300) && legend->chipText(chipB).endsWith(b200)
            && legend->chipRect(chipA) == rectA && legend->chipRect(chipB) == rectB;
    };
    CHECK(chipsSteady(QStringLiteral(" 300"), QStringLiteral(" 200")),
          QStringLiteral("%1: a hidden file keeps its line count: '%2', '%3'").arg(label, legend->chipText(chipA),
                                                                                legend->chipText(chipB)));
    model.setLogLevelFilter({LogLevel::Warn});
    CHECK(settledTab(tab) && model.rowCount() < 300, label + ": WARN filter");
    CHECK(chipsSteady(QStringLiteral(" 300"), QStringLiteral(" 200")),
          QStringLiteral("%1: a level filter does not change the chips: '%2', '%3'").arg(label, legend->chipText(chipA),
                                                                                       legend->chipText(chipB)));
    model.setLogLevelFilter({LogLevel::Error});
    CHECK(settledTab(tab) && model.rowCount() == 0, label + ": ERROR filter hides everything");
    CHECK(chipsSteady(QStringLiteral(" 300"), QStringLiteral(" 200")), label + ": nothing shown — the chips still say the totals");
    model.setLogLevelFilter({LogLevel::Warn});
    CHECK(settledTab(tab), label + ": back to WARN");
    CHECK(legend->toggleFile(chipA, true) && settledTab(tab) && model.hiddenFiles().isEmpty(),
          label + ": Ctrl+click again shows all");

    // Показ полного лога, когда действует только фильтр по файлу: плашка
    // называет его.
    {
        model.setLogLevelFilter({});
        CHECK(legend->toggleFile(chipB, false) && settledTab(tab), label + ": only the file filter");
        CHECK(tab.toggleFullLog() && settledTab(tab) && model.rowCount() == 500, label + ": full log shown");
        QString barText;
        for (QLabel* l : tab.findChildren<QLabel*>())
            if (l->text().startsWith(QStringLiteral("Showing the full log")))
                barText = l->text();
        CHECK(barText.contains(QStringLiteral("(files)")),
              QStringLiteral("%1: the full log bar names the file filter: '%2'").arg(label, barText));
        CHECK(tab.toggleFullLog() && settledTab(tab) && model.hiddenFiles() == QSet<QString>{b},
              label + ": full log off, B hidden again");
        model.setHiddenFiles({});
        model.setLogLevelFilter({LogLevel::Warn});
        CHECK(settledTab(tab), label + ": WARN again");
    }

    // Дозапись: число растёт, размер чипов — нет (под число постоянное место).
    testdocs::appendToFile(a, numberedLines(300, 20));
    tab.reloadChangedFiles(true);
    CHECK(settledTab(tab) && testdocs::waitFor([&] { return legend->chipText(chipA).endsWith(QStringLiteral(" 320")); }, 10000),
          QStringLiteral("%1: appended lines are counted: '%2'").arg(label, legend->chipText(chipA)));
    CHECK(chipsSteady(QStringLiteral(" 320"), QStringLiteral(" 200")), label + ": the chips keep their size after an append");
    // Третий, большой файл (другая разрядность числа): прежние чипы на месте.
    {
        const QString big = testdocs::writeFile(dir, QStringLiteral("ff-big-%1.log").arg(indexed),
                                                numberedLines(0, 300000));
        tab.addLogFile(big);
        CHECK(settledTab(tab) && testdocs::waitFor([&] { return legend->chipCount() == 3; }, 30000),
              label + ": the big file loads");
        testdocs::waitFor([&] { return legend->chipText(3 - chipA - chipB).endsWith(QStringLiteral(" 300K")); }, 30000);
        CHECK(chipsSteady(QStringLiteral(" 320"), QStringLiteral(" 200")), label + ": a new chip does not move the earlier ones");
        int big3 = 3 - chipA - chipB;
        CHECK(legend->chipText(big3).endsWith(QStringLiteral(" 300K")),
              QStringLiteral("%1: big counts are shortened: '%2'").arg(label, legend->chipText(big3)));
    }
    model.setHiddenFiles({b});
    settledTab(tab);

    // Режим Hidden: легенды нет, фильтр по файлу остаётся.
    settings.setFileLabelMode(FileLabelMode::Hidden);
    CHECK(legend->isHidden() && model.hiddenFiles() == QSet<QString>{b} && model.hasFilters(),
          label + ": Hidden mode keeps the file filter");
    settings.setFileLabelMode(FileLabelMode::Name);
    model.setHiddenFiles({});
    model.setLogLevelFilter({});
    settledTab(tab);
    settings.setIndexedThresholdMB(512);
}

// ---------------------------------------------------------------------------
// U-44: меню служебных колонок. Правый щелчок по жёлобу, номерам, дельте,
// метке файла — меню колонок (общие настройки [View]); по тексту — меню
// строки. Пункт меняет колонку на всех view и ini; скрытое возвращает жёлоб.
// ---------------------------------------------------------------------------
using Zone = LogListView::ColumnZone;

static QAction* menuAction(QMenu* menu, const char* name)
{
    return menu ? menu->findChild<QAction*>(QString::fromLatin1(name)) : nullptr;
}

static void triggerIn(QMenu* menu, const char* name, const QString& label)
{
    QAction* a = menuAction(menu, name);
    CHECK(a, QStringLiteral("%1: the menu has %2").arg(label, QLatin1String(name)));
    if (a)
        a->trigger();
}

static bool hasColumnActions(QMenu* menu)
{
    for (const char* n : {"columnFileLabelsName", "columnFileLabelsColorOnly", "columnFileLabelsHidden",
                          "columnLineNumbers", "columnTimeDelta"})
        if (!menuAction(menu, n))
            return false;
    return true;
}

static bool hasLineItems(QMenu* menu)
{
    for (QAction* act : menu->actions())
        if (act->text() == LogListView::tr("Copy Whole Line"))
            return true;
    return false;
}

// Отметки пунктов колонок = настройки.
static bool columnChecksMatch(QMenu* menu)
{
    const AppSettings& s = AppSettings::instance();
    QAction* name = menuAction(menu, "columnFileLabelsName");
    QAction* color = menuAction(menu, "columnFileLabelsColorOnly");
    QAction* hidden = menuAction(menu, "columnFileLabelsHidden");
    QAction* numbers = menuAction(menu, "columnLineNumbers");
    QAction* delta = menuAction(menu, "columnTimeDelta");
    return name && color && hidden && numbers && delta
        && name->isChecked() == (s.fileLabelMode() == FileLabelMode::Name)
        && color->isChecked() == (s.fileLabelMode() == FileLabelMode::ColorOnly)
        && hidden->isChecked() == (s.fileLabelMode() == FileLabelMode::Hidden)
        && numbers->isChecked() == s.lineNumbers() && delta->isChecked() == s.timeDelta();
}

static QString iniValue(const char* key)
{
    QSettings ini(AppSettings::iniFilePath(), QSettings::IniFormat);
    return ini.value(QStringLiteral("View/") + QLatin1String(key)).toString();
}

static void checkColumnMenus(const QDir& dir, bool indexed)
{
    const QString label = indexed ? QStringLiteral("column menus, indexed") : QStringLiteral("column menus, resident");
    section(indexed ? "column menus (U-44), indexed" : "column menus (U-44), resident");
    AppSettings& settings = AppSettings::instance();
    settings.setIndexedThresholdMB(indexed ? 0 : 512);
    settings.setFileLabelMode(FileLabelMode::Name);
    settings.setLineNumbers(true);
    settings.setTimeDelta(true);
    const QString a = testdocs::writeFile(dir, QStringLiteral("columns-alpha-%1.log").arg(indexed),
                                          fileLines(QStringLiteral("alpha"), 30, 0));
    const QString b = testdocs::writeFile(dir, QStringLiteral("columns-beta-%1.log").arg(indexed),
                                          fileLines(QStringLiteral("beta"), 30, 1));
    LogViewWidget tab;
    tab.setParserPattern(testdocs::buildSchema());
    tab.resize(900, 500);
    tab.show();
    tab.addLogFile(a);
    tab.addLogFile(b);
    CHECK(settledTab(tab), label + ": merged tab loads");
    // Вторая вкладка — один файл: колонки метки нет, пункты есть.
    LogViewWidget single;
    single.setParserPattern(testdocs::buildSchema());
    single.resize(900, 500);
    single.show();
    single.addLogFile(a);
    CHECK(settledTab(single), label + ": single-file tab loads");
    LogListView& view = *tab.view();
    LogModel& model = *tab.model();
    LogListView& other = *single.view();
    CHECK(model.isIndexedBackend() == indexed, label + ": backend");
    const auto settled = [&] {
        testdocs::waitFor([&] { return !view.hasPendingLayout() && !other.hasPendingLayout(); }, 5000);
        testdocs::pump(20);
    };
    settled();
    CHECK(view.lineNumberWidth() > 0 && view.timeDeltaWidth() > 0 && view.fileColumnWidth() > 0,
          label + ": all three columns are shown");

    view.goToRow(5);
    settled();
    const int row = 7;
    const int y = view.visualRect(model.index(row, 0)).center().y();
    const auto at = [&](int x) { return QPoint(x, y); };
    const auto numbersAt = [&] { return at(view.lineNumberRect(row).center().x()); };
    const auto deltaAt = [&] { return at(view.timeDeltaRect(row).center().x()); };
    const auto labelAt = [&] { return at(view.fileLabelRect(row).center().x()); };
    const QPoint gutter = at(3);
    const QPoint text = at(view.textLeft() + 60);
    CHECK(view.columnZoneAt(gutter) == Zone::Gutter, label + ": gutter zone");
    CHECK(view.columnZoneAt(numbersAt()) == Zone::LineNumbers, label + ": line number zone");
    CHECK(view.columnZoneAt(deltaAt()) == Zone::TimeDelta, label + ": time delta zone");
    CHECK(view.columnZoneAt(labelAt()) == Zone::FileLabels, label + ": file label zone");
    CHECK(view.columnZoneAt(text) == Zone::Text, label + ": text zone");

    // Правое нажатие по колонке не меняет выбор строки (событие прямо
    // вьюпорту: без QWidgetWindow контекстное меню не открывается).
    const int selected = view.userSelectedRow();
    for (const QPoint& p : {gutter, numbersAt(), deltaAt(), labelAt()}) {
        QMouseEvent press(QEvent::MouseButtonPress, p, view.viewport()->mapToGlobal(p),
                          Qt::RightButton, Qt::RightButton, Qt::NoModifier);
        QApplication::sendEvent(view.viewport(), &press);
        QMouseEvent release(QEvent::MouseButtonRelease, p, view.viewport()->mapToGlobal(p),
                            Qt::RightButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(view.viewport(), &release);
    }
    CHECK(selected == 5 && view.userSelectedRow() == selected,
          label + ": a right press on a column keeps the selection");

    // Меню по зонам.
    for (const QPoint& p : {gutter, numbersAt(), deltaAt(), labelAt()}) {
        std::unique_ptr<QMenu> menu(view.createContextMenu(p));
        const bool isDelta = p == deltaAt();
        CHECK(menu->objectName() == QStringLiteral("columnsMenu") && hasColumnActions(menu.get())
                  && columnChecksMatch(menu.get()),
              QStringLiteral("%1: the columns menu at x=%2 with checked state").arg(label).arg(p.x()));
        CHECK(bool(menuAction(menu.get(), "setTimeZeroAction")) == isDelta,
              QStringLiteral("%1: Set as Time Zero only in the delta column (x=%2)").arg(label).arg(p.x()));
        CHECK(!hasLineItems(menu.get()), label + ": no line items in the columns menu");
    }
    {
        std::unique_ptr<QMenu> menu(view.createContextMenu(text));
        CHECK(menu->objectName() == QStringLiteral("rowMenu") && hasLineItems(menu.get())
                  && !menuAction(menu.get(), "columnLineNumbers"),
              label + ": the text keeps the line menu");
        std::unique_ptr<QMenu> keyboard(view.createContextMenu(numbersAt(), /*keyboard=*/true));
        CHECK(keyboard->objectName() == QStringLiteral("rowMenu"), label + ": the menu key opens the line menu");
    }

    // «Нулевая» из меню колонки дельты.
    {
        std::unique_ptr<QMenu> menu(view.createContextMenu(deltaAt()));
        triggerIn(menu.get(), "setTimeZeroAction", label);
        CHECK(model.isTimeZeroRow(row), label + ": Set as Time Zero from the delta column");
        std::unique_ptr<QMenu> again(view.createContextMenu(deltaAt()));
        CHECK(menuAction(again.get(), "clearTimeZeroAction") && !menuAction(again.get(), "setTimeZeroAction"),
              label + ": then Clear Time Zero");
        triggerIn(again.get(), "clearTimeZeroAction", label);
        CHECK(!model.hasTimeZero(), label + ": cleared");
        const QPoint otherDelta(other.timeDeltaRect(0).center().x(),
                                other.visualRect(single.model()->index(0, 0)).center().y());
        std::unique_ptr<QMenu> menu2(other.createContextMenu(otherDelta));
        CHECK(menu2->objectName() == QStringLiteral("columnsMenu"), label + ": the other tab's delta column");
    }

    // Line Numbers: снять с колонки номеров — уходят на всех view и в ini;
    // вернуть с жёлоба.
    {
        std::unique_ptr<QMenu> menu(view.createContextMenu(numbersAt()));
        triggerIn(menu.get(), "columnLineNumbers", label);
        settled();
        CHECK(!settings.lineNumbers() && iniValue("lineNumbers") == QStringLiteral("false")
                  && view.lineNumberWidth() == 0 && other.lineNumberWidth() == 0,
              label + ": Line Numbers off from the column hides them everywhere and in the ini");
        std::unique_ptr<QMenu> back(view.createContextMenu(gutter));
        CHECK(columnChecksMatch(back.get()) && !menuAction(back.get(), "columnLineNumbers")->isChecked(),
              label + ": the gutter menu shows them off");
        triggerIn(back.get(), "columnLineNumbers", label);
        settled();
        CHECK(settings.lineNumbers() && iniValue("lineNumbers") == QStringLiteral("true")
                  && view.lineNumberWidth() > 0 && other.lineNumberWidth() > 0,
              label + ": the gutter brings the line numbers back");
    }
    // Time Delta: снять с дельты, вернуть с метки файла.
    {
        std::unique_ptr<QMenu> menu(view.createContextMenu(deltaAt()));
        triggerIn(menu.get(), "columnTimeDelta", label);
        settled();
        CHECK(!settings.timeDelta() && iniValue("timeDelta") == QStringLiteral("false")
                  && view.timeDeltaWidth() == 0 && other.timeDeltaWidth() == 0,
              label + ": Time Delta off from its column");
        std::unique_ptr<QMenu> back(view.createContextMenu(labelAt()));
        CHECK(back->objectName() == QStringLiteral("columnsMenu") && columnChecksMatch(back.get()),
              label + ": the file label column menu shows it off");
        triggerIn(back.get(), "columnTimeDelta", label);
        settled();
        CHECK(settings.timeDelta() && iniValue("timeDelta") == QStringLiteral("true")
                  && view.timeDeltaWidth() > 0 && other.timeDeltaWidth() > 0,
              label + ": the file label column brings the time delta back");
    }
    // File Labels: Hidden с колонки метки — колонки и легенды нет; Color
    // Only с номеров; Name с жёлоба. Однофайловая вкладка не ломается.
    {
        std::unique_ptr<QMenu> menu(view.createContextMenu(labelAt()));
        triggerIn(menu.get(), "columnFileLabelsHidden", label);
        settled();
        CHECK(settings.fileLabelMode() == FileLabelMode::Hidden && view.fileColumnWidth() == 0
                  && tab.fileLegend()->isHidden() && other.fileLabelMode() == FileLabelMode::Hidden
                  && iniValue("fileLabels") == FileLabels::modeName(FileLabelMode::Hidden),
              label + ": Hidden from the file label column");
        std::unique_ptr<QMenu> fromGutter(view.createContextMenu(gutter));
        CHECK(columnChecksMatch(fromGutter.get()), label + ": the gutter menu shows Hidden");
        std::unique_ptr<QMenu> fromNumbers(view.createContextMenu(numbersAt()));
        triggerIn(fromNumbers.get(), "columnFileLabelsColorOnly", label);
        settled();
        CHECK(settings.fileLabelMode() == FileLabelMode::ColorOnly && view.fileColumnWidth() > 0
                  && other.fileColumnWidth() == 0,
              label + ": Color Only from the line numbers; the single-file tab has no column");
        std::unique_ptr<QMenu> back(view.createContextMenu(gutter));
        triggerIn(back.get(), "columnFileLabelsName", label);
        settled();
        CHECK(settings.fileLabelMode() == FileLabelMode::Name && view.fileColumnWidth() > 0
                  && testdocs::waitFor([&] { return tab.fileLegend()->isVisible(); }, 3000)
                  && iniValue("fileLabels") == FileLabels::modeName(FileLabelMode::Name),
              label + ": Name from the gutter brings the column and the legend back");
    }

    // Легенда: над чипом — его пункты и пункты колонок; вне чипа — колонки.
    {
        FileLegend* legend = tab.fileLegend();
        std::unique_ptr<QMenu> chipMenu(legend->createContextMenu(legend->chipRect(0).center()));
        bool goNext = false;
        for (QAction* act : chipMenu->actions())
            goNext = goNext || act->text() == FileLegend::tr("Go to Next Line of This File");
        CHECK(goNext && hasColumnActions(chipMenu.get()) && columnChecksMatch(chipMenu.get()),
              label + ": the legend chip menu has its items and the column items");
        std::unique_ptr<QMenu> outside(legend->createContextMenu(QPoint(legend->width() - 2, 1)));
        CHECK(legend->chipAt(QPoint(legend->width() - 2, 1)) < 0 && hasColumnActions(outside.get()),
              label + ": the legend background menu has the column items");
        triggerIn(chipMenu.get(), "columnLineNumbers", label);
        settled();
        CHECK(!settings.lineNumbers() && view.lineNumberWidth() == 0 && other.lineNumberWidth() == 0,
              label + ": Line Numbers from the legend");
        // Меню строится заново при каждом открытии — отметки свежие.
        std::unique_ptr<QMenu> outsideNow(legend->createContextMenu(QPoint(legend->width() - 2, 1)));
        CHECK(columnChecksMatch(outsideNow.get()), label + ": a new legend menu shows them off");
        triggerIn(outsideNow.get(), "columnLineNumbers", label);
        settled();
        CHECK(settings.lineNumbers() && view.lineNumberWidth() > 0, label + ": and back from the legend");
    }

    settings.setLineNumbers(false);
    settings.setTimeDelta(false);
    settings.setFileLabelMode(FileLabelMode::Name);
    settings.save();
    settings.setIndexedThresholdMB(512);
}

// ---------------------------------------------------------------------------
// Выделенное слово во всех видимых строках (U-49): спаны подсветки видимых
// строк против независимого перебора вхождений в показанном тексте; двойной
// щелчок и выделение мышью, пороги 2 и 200 знаков, пробелы, выделение через
// строки, снятие и настройка; индексная вкладка — hugeRowMode, резидентная —
// с переносом строк.
// ---------------------------------------------------------------------------
using Spans = QVector<QPair<int, int>>;

// Эталон: вхождения слева направо без перекрытий, кроме выделенного участка.
static Spans expectedOccurrences(const QString& text, const QString& word, int skipAt)
{
    Spans spans;
    if (word.isEmpty())
        return spans;
    int pos = 0;
    while (pos + word.size() <= text.size()) {
        if (QStringView(text).mid(pos, word.size()) == word) {
            if (pos != skipAt)
                spans.append({pos, int(word.size())});
            pos += word.size();
        } else {
            ++pos;
        }
    }
    return spans;
}

static QList<int> rowsOnScreen(LogListView& view)
{
    QList<int> rows;
    const QRect vp = view.viewport()->rect();
    for (int r = 0; r < view.model()->rowCount(); ++r)
        if (view.visualRect(view.model()->index(r, 0)).intersects(vp))
            rows << r;
    return rows;
}

// Все строки экрана: спаны view = эталон; число строк с вхождениями.
static bool occurrencesMatch(LogListView& view, const QString& word, int selRow, int selAt,
                             int* rowsWithSpans, QString* why)
{
    *rowsWithSpans = 0;
    for (int r : rowsOnScreen(view)) {
        const QString text = view.model()->index(r, 0).data(Qt::DisplayRole).toString();
        const Spans want = expectedOccurrences(text, word, r == selRow ? selAt : -1);
        const Spans got = view.occurrenceSpans(r);
        if (got != want) {
            *why = QStringLiteral("row %1: %2 spans, want %3").arg(r).arg(got.size()).arg(want.size());
            return false;
        }
        *rowsWithSpans += !got.isEmpty();
    }
    return true;
}

static bool noOccurrences(LogListView& view)
{
    if (!view.highlightedOccurrence().isEmpty())
        return false;
    for (int r : rowsOnScreen(view))
        if (!view.occurrenceSpans(r).isEmpty())
            return false;
    return true;
}

// Двойной щелчок по символу pos строки row: x подбирается по ширине текста
// (отступ текста — несколько пикселей), пока не выделится ожидаемое слово.
static bool doubleClickWord(LogListView& view, int row, int pos, const QString& word)
{
    const QString text = view.model()->index(row, 0).data(Qt::DisplayRole).toString();
    const QRect r = view.visualRect(view.model()->index(row, 0));
    const int base = view.textLeft() + view.fontMetrics().horizontalAdvance(text.left(pos + 1));
    for (int dx = 0; dx <= 16; dx += 2) {
        const QPoint p(base + dx, r.top() + qMin(r.height(), view.fontMetrics().height()) / 2);
        QTest::mouseDClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, p);
        testdocs::pump(10);
        if (view.highlightedOccurrence() == word)
            return true;
    }
    return false;
}

static void checkOccurrences(const QDir& dir, bool indexed)
{
    const QString label = indexed ? QStringLiteral("occurrences, indexed") : QStringLiteral("occurrences, resident");
    section(indexed ? "selected text in visible lines, indexed" : "selected text in visible lines, resident");
    AppSettings& settings = AppSettings::instance();
    CHECK(settings.highlightOccurrences(), label + ": on by default");
    settings.setIndexedThresholdMB(indexed ? 0 : 512);
    QStringList lines;
    for (int i = 0; i < 60; ++i) {
        QString tail;
        switch (i % 5) {
        case 0: tail = QStringLiteral("requestId=req7f3a done req7f3a again"); break;
        case 1: tail = QStringLiteral("REQ7F3A upper case only"); break;
        case 2: tail = QStringLiteral("other requestId=req9 x"); break;
        case 3: tail = QStringLiteral("long ") + words(260) + QStringLiteral(" req7f3a"); break;
        default: tail = QStringLiteral("plain   spaced   text"); break;
        }
        lines << prefix(i) + tail;
    }
    const QString path = writeLines(dir, QStringLiteral("occurrences-%1.log").arg(indexed), lines);
    LogViewWidget tab;
    tab.setParserPattern(testdocs::buildSchema());
    tab.resize(900, 500);
    tab.show();
    tab.addLogFile(path);
    CHECK(settledTab(tab), label + ": loads");
    LogListView& view = *tab.view();
    LogModel& model = *tab.model();
    CHECK(model.isIndexedBackend() == indexed, label + ": backend");
    if (!indexed) {
        view.setWordWrap(true);
        testdocs::waitFor([&] { return !view.hasPendingLayout(); }, 5000);
    }
    testdocs::pump(30);
    CHECK(noOccurrences(view), label + ": nothing without a selection");

    const auto textOf = [&](int r) { return model.index(r, 0).data(Qt::DisplayRole).toString(); };
    const QString word = QStringLiteral("req7f3a");
    const int row = 5;   // i % 5 == 0
    const int at = int(textOf(row).indexOf(QStringLiteral(" req7f3a again"))) + 1;
    int withSpans = 0;
    QString why;

    // Двойной щелчок по слову.
    CHECK(doubleClickWord(view, row, at + 2, word), label + ": a double click selects the word");
    CHECK(occurrencesMatch(view, word, row, at, &withSpans, &why), label + ": double click — " + why);
    CHECK(withSpans >= 6, QStringLiteral("%1: occurrences on several lines (%2)").arg(label).arg(withSpans));
    CHECK(!view.occurrenceSpans(row).contains(qMakePair(at, int(word.size())))
              && view.occurrenceSpans(row).size() == 1,
          label + ": in the selected line the other occurrence, not the selection itself");
    CHECK(view.occurrenceSpans(6).isEmpty(), label + ": case-sensitive (REQ7F3A is not req7f3a)");

    // Выделение мышью внутри строки: «requestId» строки 2.
    {
        const int r2 = 2;
        const int from = int(textOf(r2).indexOf(QStringLiteral("requestId")));
        view.clearTextSelection();
        const QRect rr = view.visualRect(model.index(r2, 0));
        const int y = rr.top() + qMin(rr.height(), view.fontMetrics().height()) / 2;
        const int x1 = view.textLeft() + view.fontMetrics().horizontalAdvance(textOf(r2).left(from)) + 2;
        const int x2 = view.textLeft() + view.fontMetrics().horizontalAdvance(textOf(r2).left(from + 9)) + 2;
        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(x1, y));
        QTest::mouseMove(view.viewport(), QPoint(x2, y));
        CHECK(view.highlightedOccurrence().isEmpty(), label + ": no highlight while dragging");
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(x2, y));
        testdocs::pump(10);
        const QString dragged = view.highlightedOccurrence();
        CHECK(dragged.size() >= 7 && textOf(r2).contains(dragged),
              QStringLiteral("%1: a mouse selection inside a line ('%2')").arg(label, dragged));
        const int selAt = int(textOf(r2).indexOf(dragged, from - 2));
        CHECK(occurrencesMatch(view, dragged, r2, selAt, &withSpans, &why), label + ": mouse selection — " + why);
        CHECK(withSpans >= 4, QStringLiteral("%1: mouse selection found on several lines (%2)").arg(label).arg(withSpans));
    }

    // Пороги и границы — программным выделением.
    view.setTextSelection(row, at, row, at + 1);
    CHECK(noOccurrences(view), label + ": one character — no highlight");
    view.setTextSelection(row, at, row, at + 2);
    CHECK(view.highlightedOccurrence() == QStringLiteral("re")
              && occurrencesMatch(view, QStringLiteral("re"), row, at, &withSpans, &why) && withSpans > 0,
          label + ": two characters — highlighted " + why);
    {
        const int r4 = 4;   // «plain   spaced   text»
        const int sp = int(textOf(r4).indexOf(QStringLiteral("   ")));
        view.setTextSelection(r4, sp, r4, sp + 3);
        CHECK(noOccurrences(view), label + ": spaces only — no highlight");
    }
    {
        const int r3 = 3;   // длинная строка
        const QString t = textOf(r3);
        const int s = int(t.indexOf(QStringLiteral("long ")));
        view.setTextSelection(r3, s, r3, s + 200);
        CHECK(view.highlightedOccurrence().size() == 200
                  && occurrencesMatch(view, t.mid(s, 200), r3, s, &withSpans, &why),
              label + ": 200 characters — highlighted " + why);
        view.setTextSelection(r3, s, r3, s + 201);
        CHECK(noOccurrences(view), label + ": 201 characters — no highlight");
    }
    view.setTextSelection(row, at, row + 1, 3);
    CHECK(noOccurrences(view), label + ": a selection across lines — no highlight");

    view.setTextSelection(row, at, row, at + int(word.size()));
    CHECK(view.highlightedOccurrence() == word, label + ": selected again");
    view.clearTextSelection();
    CHECK(noOccurrences(view), label + ": clearing the selection clears the highlight");

    view.setTextSelection(row, at, row, at + int(word.size()));
    settings.setHighlightOccurrences(false);
    CHECK(!view.occurrenceHighlightEnabled() && noOccurrences(view), label + ": the setting turns it off");
    settings.setHighlightOccurrences(true);
    CHECK(view.occurrenceHighlightEnabled() && view.highlightedOccurrence() == word,
          label + ": and back on");

    // Отрисовка: заливка рамкой видна в строках экрана и гаснет со снятием —
    // без сброса растров строк (подсветка поверх них).
    {
        const QColor border = AppTheme::occurrenceBorder(view.palette());
        const auto borderPixels = [&] {
            const QImage image = view.viewport()->grab().toImage();
            int n = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    n += image.pixelColor(x, y) == border;
            return n;
        };
        // Сглаженные буквы дают тот же цвет в отдельных пикселях — эталон
        // числа — тот же вид без выделения.
        const int on = borderPixels();
        view.clearTextSelection();
        testdocs::pump(10);
        const int off = borderPixels();
        view.setTextSelection(row, at, row, at + int(word.size()));
        testdocs::pump(10);
        const int again = borderPixels();
        view.clearTextSelection();
        testdocs::pump(10);
        CHECK(on > off + 40 && again == on && borderPixels() == off,
              QStringLiteral("%1: the frame is painted (%2 px, without a selection %3, again %4)")
                  .arg(label).arg(on).arg(off).arg(again));
    }
    settings.setIndexedThresholdMB(512);
}

// ---------------------------------------------------------------------------
// Легенда при десятках файлов (U-58): не выше двух рядов чипов на любой
// ширине; не поместившиеся файлы — чип «+N more ▾», скрытые среди них
// названы на нём; щелчок — список всех файлов с фильтром по имени, где
// щелчок по строке — то же, что по чипу, и список остаётся открытым.
// ---------------------------------------------------------------------------
static void checkLegendOverflow(const QDir& dir)
{
    section("legend with fifty files: two rows and +N more");
    AppSettings& settings = AppSettings::instance();
    settings.setIndexedThresholdMB(512);
    settings.setFileLabelMode(FileLabelMode::Name);
    const bool rememberBefore = settings.rememberFileState();
    settings.setRememberFileState(false);
    const auto restore = qScopeGuard([&] { settings.setRememberFileState(rememberBefore); });

    const QStringList kinds = {QStringLiteral("api"), QStringLiteral("worker-alpha"), QStringLiteral("db"),
                               QStringLiteral("gateway-service"), QStringLiteral("auth")};
    constexpr int kFiles = 50;
    QStringList paths;
    for (int i = 0; i < kFiles; ++i)
        paths << testdocs::writeFile(dir, QStringLiteral("ov-%1-%2.log").arg(kinds[i % kinds.size()])
                                              .arg(i, 2, 10, QLatin1Char('0')),
                                     numberedLines(i * 7, 4));
    LogViewWidget tab;
    tab.setParserPattern(testdocs::buildSchema());
    tab.resize(1200, 700);
    tab.show();
    for (const QString& p : paths)
        tab.addLogFile(p);
    CHECK(settledTab(tab) && tab.model()->rowCount() == kFiles * 4,
          QStringLiteral("overflow: %1 files load (%2 rows)").arg(kFiles).arg(tab.model()->rowCount()));
    LogModel& model = *tab.model();
    FileLegend* legend = tab.fileLegend();
    CHECK(legend->isVisible() && legend->chipCount() == kFiles,
          QStringLiteral("overflow: a chip per file (%1)").arg(legend->chipCount()));

    const auto settleWidth = [&](int w) {
        tab.resize(w, 700);
        return testdocs::waitFor([&] {
            return legend->width() > 0 && legend->width() <= w && legend->width() >= w - 40
                && legend->height() == legend->heightForWidth(legend->width());
        }, 5000);
    };
    // Чипы и чип переполнения: первые по порядку, не перекрываются, не
    // вылезают, не больше двух рядов.
    const auto checkGeometry = [&](const QString& what) {
        const int shown = legend->shownChipCount();
        const int chipH = legend->chipRect(0).height();
        QVector<QRect> rects;
        QSet<int> rows;
        bool firstOnly = true;
        for (int i = 0; i < legend->chipCount(); ++i) {
            const QRect r = legend->chipRect(i);
            firstOnly = firstOnly && (i < shown) == !r.isEmpty();
            if (!r.isEmpty()) {
                rects << r;
                rows.insert(r.top());
            }
        }
        const QRect more = legend->overflowRect();
        if (!more.isEmpty()) {
            rects << more;
            rows.insert(more.top());
        }
        bool inside = true, apart = true;
        for (int i = 0; i < rects.size(); ++i) {
            inside = inside && legend->rect().contains(rects[i]);
            for (int j = i + 1; j < rects.size(); ++j)
                apart = apart && !rects[i].intersects(rects[j]);
        }
        CHECK(chipH > 0 && rows.size() <= 2 && legend->height() <= 2 * chipH + 4 * 3,
              QStringLiteral("%1: legend %2 px high, %3 row(s) of %4 px chips (width %5)")
                  .arg(what).arg(legend->height()).arg(rows.size()).arg(chipH).arg(legend->width()));
        CHECK(firstOnly && shown > 0 && inside && apart,
              QStringLiteral("%1: %2 first chips shown, inside %3, apart %4").arg(what).arg(shown).arg(inside).arg(apart));
        CHECK((shown < legend->chipCount()) == !more.isEmpty()
                  && legend->overflowCount() == legend->chipCount() - shown
                  && legend->overflowText().startsWith(QStringLiteral("+%1 more").arg(legend->chipCount() - shown)),
              QStringLiteral("%1: overflow '%2' for %3 of %4 shown").arg(what, legend->overflowText())
                  .arg(shown).arg(legend->chipCount()));
    };
    for (const int w : {400, 600, 900, 1200, 1600}) {
        CHECK(settleWidth(w), QStringLiteral("overflow: legend settles at %1 px (%2 px)").arg(w).arg(legend->width()));
        checkGeometry(QStringLiteral("overflow at %1 px").arg(w));
    }
    CHECK(settleWidth(900), "overflow: back to 900 px");
    const int shown = legend->shownChipCount();
    CHECK(shown >= 2 && shown < kFiles, QStringLiteral("overflow: %1 chips shown at 900 px").arg(shown));

    // Скрытый файл среди не показанных — назван на чипе переполнения.
    CHECK(!legend->overflowText().contains(QStringLiteral("hidden")), "overflow: no hidden files yet");
    CHECK(legend->toggleFile(kFiles - 1, false) && legend->overflowText().contains(QStringLiteral("· 1 hidden")),
          QStringLiteral("overflow: a hidden file among the rest is named: '%1'").arg(legend->overflowText()));
    CHECK(legend->toggleFile(kFiles - 1, false) && legend->toggleFile(0, false)
              && !legend->overflowText().contains(QStringLiteral("hidden")),
          QStringLiteral("overflow: a hidden shown chip is not counted: '%1'").arg(legend->overflowText()));
    CHECK(legend->toggleFile(0, false) && model.hiddenFiles().isEmpty(), "overflow: file filter back to none");
    CHECK(settledTab(tab), "overflow: filter settles");

    // Дозапись: набор показанных чипов и чип переполнения не меняются.
    {
        QVector<QRect> before;
        for (int i = 0; i < legend->chipCount(); ++i)
            before << legend->chipRect(i);
        const QRect moreBefore = legend->overflowRect();
        const QString textBefore = legend->overflowText();
        testdocs::appendToFile(paths[3], numberedLines(5000, 120000));
        tab.reloadChangedFiles(false);
        CHECK(settledTab(tab) && model.rowCount() == kFiles * 4 + 120000,
              QStringLiteral("overflow: append loads (%1 rows)").arg(model.rowCount()));
        QVector<QRect> after;
        for (int i = 0; i < legend->chipCount(); ++i)
            after << legend->chipRect(i);
        CHECK(after == before && legend->overflowRect() == moreBefore && legend->overflowText() == textBefore
                  && legend->chipText(3).endsWith(QStringLiteral("120K")),
              QStringLiteral("overflow: an append keeps the chips in place ('%1', '%2')")
                  .arg(legend->overflowText(), legend->chipText(3)));
    }

    // Список всех файлов.
    FileListPopup* popup = legend->openFileList();
    CHECK(popup && popup->isVisible() && popup->rowCount() == kFiles && popup->shownRowCount() == kFiles,
          QStringLiteral("file list: a row per file (%1)").arg(popup ? popup->rowCount() : -1));
    if (!popup)
        return;
    CHECK(popup->height() <= tab.height() * 0.6 + 1,
          QStringLiteral("file list: %1 px high in a %2 px tab").arg(popup->height()).arg(tab.height()));
    QLineEdit* filter = popup->filterEdit();
    // По подстроке имени, без учёта регистра.
    filter->setText(QStringLiteral("ALPHA"));
    int expected = 0;
    for (int i = 0; i < kFiles; ++i)
        expected += legend->chipText(i).contains(QStringLiteral("alpha"));
    CHECK(expected == 10 && popup->shownRowCount() == expected,
          QStringLiteral("file list: the name filter narrows to %1 (expected %2)").arg(popup->shownRowCount()).arg(expected));
    filter->setText(QStringLiteral("db-07"));
    CHECK(popup->shownRowCount() == 1, QStringLiteral("file list: 'db-07' — %1 row(s)").arg(popup->shownRowCount()));
    filter->clear();
    CHECK(popup->shownRowCount() == kFiles, "file list: an empty filter shows all");

    QListView* list = popup->listView();
    const auto clickRow = [&](int row, Qt::KeyboardModifiers mods) {
        list->scrollTo(list->model()->index(row, 0));
        QCoreApplication::processEvents();
        const QRect r = list->visualRect(list->model()->index(row, 0));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, mods, r.center());
        QCoreApplication::processEvents();
    };
    clickRow(30, Qt::NoModifier);
    CHECK(model.hiddenFiles() == QSet<QString>{legend->chipFile(30)->filePath} && popup->isVisible(),
          QStringLiteral("file list: a click hides the file and the list stays open (%1 hidden)").arg(model.hiddenFiles().size()));
    clickRow(31, Qt::NoModifier);
    CHECK(model.hiddenFiles().size() == 2 && popup->isVisible(), "file list: a second click hides one more");
    CHECK(legend->overflowText().contains(QStringLiteral("· 2 hidden")),
          QStringLiteral("file list: the overflow chip counts them: '%1'").arg(legend->overflowText()));
    clickRow(30, Qt::NoModifier);
    CHECK(model.hiddenFiles() == QSet<QString>{legend->chipFile(31)->filePath}, "file list: clicking again shows it");
    clickRow(12, Qt::ControlModifier);
    CHECK(model.hiddenFiles().size() == kFiles - 1 && !model.hiddenFiles().contains(legend->chipFile(12)->filePath),
          QStringLiteral("file list: Ctrl+click shows only that file (%1 hidden)").arg(model.hiddenFiles().size()));
    CHECK(settledTab(tab), "file list: filter settles");
    QPushButton* showAll = popup->showAllButton();
    CHECK(showAll && showAll->isEnabled(), "file list: Show All Files is enabled");
    if (showAll)
        showAll->click();
    CHECK(model.hiddenFiles().isEmpty() && settledTab(tab) && model.rowCount() == kFiles * 4 + 120000
              && popup->isVisible() && !showAll->isEnabled(),
          QStringLiteral("file list: Show All Files clears the file filter (%1 rows)").arg(model.rowCount()));
    // Меню строки — меню чипа.
    {
        std::unique_ptr<QMenu> menu(legend->createChipMenu(5, popup));
        bool next = false, copy = false;
        for (QAction* act : menu->actions()) {
            next = next || act->text() == FileLegend::tr("Go to Next Line of This File");
            copy = copy || act->text() == FileLegend::tr("Copy Path");
        }
        CHECK(next && copy, "file list: the row menu is the chip menu");
    }
    QTest::keyClick(filter, Qt::Key_Escape);
    QCoreApplication::processEvents();
    CHECK(!popup->isVisible(), "file list: Esc closes it");
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    AppSettings::instance().load();
    QTemporaryDir tmp;
    CHECK(tmp.isValid(), "temporary directory");
    const QDir dir(tmp.path());

    checkStickyTop();
    checkShortCount();
    checkTallRow(dir);
    checkHiddenCounts(dir);
    checkHugeRowMode(dir);
    checkScrollRepaint(dir);
    checkFileLabelWrap();
    checkFileLabelColors();
    checkFileLabelsTable();
    checkReversedPortions(dir);
    checkAddOrder(dir, false);
    checkAddOrder(dir, true);
    checkMergedTab(dir, false);
    checkMergedTab(dir, true);
    checkMergedTab(dir, false, 16);
    checkLineNumbers(dir, false);
    checkLineNumbers(dir, true);
    checkFileFilter(dir, false);
    checkFileFilter(dir, true);
    checkLegendOverflow(dir);
    checkColumnMenus(dir, false);
    checkColumnMenus(dir, true);
    checkOccurrences(dir, false);
    checkOccurrences(dir, true);

    if (failures) {
        std::fprintf(stderr, "row_chrome: %d failure(s)\n", failures);
        return 1;
    }
    std::fprintf(stderr, "row_chrome: OK\n");
    return 0;
}
