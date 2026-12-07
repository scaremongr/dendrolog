// ============================================================================
// theme_mode — ручной выбор темы (Settings → Appearance):
//   • правило выбора: какая схема действует при таком-то значении настройки
//     и такой-то теме ОС — таблицей;
//   • настройка хранится строкой и переживает save()/load(); мусор в ini
//     читается как «как в системе»;
//   • контроллер: «как в системе» следует за темой ОС, ручной режим её
//     игнорирует, смена настройки применяется сразу — палитрой приложения;
//   • светлая палитра светлая и тогда, когда стиль под тёмной ОС отдал бы
//     тёмную (запасной путь без QStyleHints::setColorScheme);
//   • открытый LogListView перекрашивается: в кэше отрисовки строк не
//     остаётся текста цветом прежней темы;
//   • плашка «↓ N new lines» рисуется цветами текущей палитры и
//     перекрашивается вместе с темой.
//   • тёмная палитра задаёт все роли сама и не зависит от прежней палитры
//     приложения; её вид при обычном старте закреплён значениями;
//   • отметки на полосе прокрутки (R-6) нарисованы цветами AppTheme, а
//     скроллбар с ними после смены темы выглядит как созданный в новой теме;
//   • открытые панели (Text Filters, Search, Row Highlighters, Entry Details,
//     Statistics, сканер каталога, стартовый экран, чипы тулбара Filters и
//     надпись «все строки скрыты» — U-46) после смены темы выглядят так же, как
//     созданные сразу в новой теме, — сравнением картинок;
//   • таймлайн слитой вкладки (U-45): столбики в цветах файлов легенды,
//     скрытый фильтром файл и режим меток Hidden — без его цвета, подсказка
//     колонки называет файлы, после смены темы — как созданный в новой.
// ============================================================================

#include "LogListView.h"
#include "appsettings.h"
#include "schemacandidateswindow.h"
#include "schemaeditorwindow.h"
#include "fieldschemacontroller.h"
#include "apptheme.h"
#include "cardframe.h"
#include "colorschemecontroller.h"
#include "compactstyle.h"
#include "newlinesindicator.h"
#include "directoryscannerpanel.h"
#include "entrydetailspanel.h"
#include "filelegend.h"
#include "levelbuttons.h"
#include <QToolBar>
#include <QAction>
#include "filterchipstrip.h"
#include "filteremptynotice.h"
#include <QListView>
#include "filterpanelwidget.h"
#include "markerpanelwidget.h"
#include "bookmarkpanelwidget.h"
#include "logfieldslist.h"
#include "fieldvaluespanel.h"
#include "patternspanel.h"
#include "logviewwidget.h"
#include "statisticspanel.h"
#include "timelinehistogramwidget.h"
#include "gotolocation.h"
#include "welcomewidget.h"
#include "logtabwidget.h"
#include "logtabbar.h"
#include "scrollbarmarks.h"
#include "scrollbarmarksoverlay.h"
#include <QScrollBar>
#include "testdocuments.h"

#include <QApplication>
#include <QTreeView>
#include <QClipboard>
#include <QMenu>
#include <QTest>
#include <functional>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QToolButton>
#include <QSettings>
#include <QSplitter>
#include <QVBoxLayout>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QTemporaryDir>
#include <cstdio>
#include <functional>
#include <memory>

static int failures = 0;
#define CHECK(condition, label) do { \
    if (!(condition)) { ++failures; std::fprintf(stderr, "FAIL: %s (line %d)\n", qPrintable(QString(label)), __LINE__); } \
} while (0)

static bool isDark(const QPalette& p)
{
    return p.color(QPalette::Base).lightness() < 128
        && p.color(QPalette::Window).lightness() < 128
        && p.color(QPalette::Text).lightness() > 128;
}

static bool isLight(const QPalette& p)
{
    return p.color(QPalette::Base).lightness() > 128
        && p.color(QPalette::Window).lightness() > 128
        && p.color(QPalette::Text).lightness() < 128;
}

static void checkRule()
{
    using S = Qt::ColorScheme;
    struct Case { ThemeMode mode; S system; S expected; const char* name; };
    const Case cases[] = {
        {ThemeMode::System, S::Light,   S::Light, "system/light"},
        {ThemeMode::System, S::Dark,    S::Dark,  "system/dark"},
        {ThemeMode::System, S::Unknown, S::Light, "system/unknown is light, as before"},
        {ThemeMode::Light,  S::Light,   S::Light, "light/light"},
        {ThemeMode::Light,  S::Dark,    S::Light, "light ignores a dark OS"},
        {ThemeMode::Light,  S::Unknown, S::Light, "light/unknown"},
        {ThemeMode::Dark,   S::Light,   S::Dark,  "dark ignores a light OS"},
        {ThemeMode::Dark,   S::Dark,    S::Dark,  "dark/dark"},
        {ThemeMode::Dark,   S::Unknown, S::Dark,  "dark/unknown"},
    };
    for (const Case& c : cases)
        CHECK(effectiveColorScheme(c.mode, c.system) == c.expected, QStringLiteral("rule: ") + c.name);
}

static void checkPersistence()
{
    CHECK(AppSettings::themeModeFromString(QStringLiteral("dark")) == ThemeMode::Dark, "parse dark");
    CHECK(AppSettings::themeModeFromString(QStringLiteral("Light")) == ThemeMode::Light, "parse is case-insensitive");
    CHECK(AppSettings::themeModeFromString(QStringLiteral("system")) == ThemeMode::System, "parse system");
    CHECK(AppSettings::themeModeFromString(QStringLiteral("solarized")) == ThemeMode::System, "garbage is system");
    CHECK(AppSettings::themeModeFromString(QString()) == ThemeMode::System, "missing key is system");
    for (ThemeMode m : {ThemeMode::System, ThemeMode::Light, ThemeMode::Dark})
        CHECK(AppSettings::themeModeFromString(AppSettings::themeModeToString(m)) == m, "string round trip");

    AppSettings& s = AppSettings::instance();
    s.load();
    CHECK(s.themeMode() == ThemeMode::System, "default is system");

    int changed = 0;
    const auto counter = QObject::connect(&s, &AppSettings::settingsChanged, [&changed] { ++changed; });
    s.setThemeMode(ThemeMode::Dark);
    CHECK(changed == 1, "setter notifies");
    s.setThemeMode(ThemeMode::Dark);
    CHECK(changed == 1, "same value does not notify");
    QObject::disconnect(counter);
    s.save();
    {
        QSettings ini(AppSettings::iniFilePath(), QSettings::IniFormat);
        CHECK(ini.value(QStringLiteral("App/theme")).toString() == QLatin1String("dark"), "stored as a word");
    }
    s.setThemeMode(ThemeMode::Light);
    s.load();
    CHECK(s.themeMode() == ThemeMode::Dark, "load restores the saved choice");

    // Пользовательские цвета — один набор на обе темы: выбор темы их не трогает.
    const QColor custom(12, 34, 56);
    const QColor before = AppTheme::instance().logWarn;
    AppTheme::instance().logWarn = custom;
    s.setThemeMode(ThemeMode::Light);
    s.save();
    s.setThemeMode(ThemeMode::Dark);
    s.save();
    AppTheme::instance().logWarn = before;
    s.load();
    CHECK(AppTheme::instance().logWarn == custom, "custom colours survive a theme switch");
    AppTheme::instance().logWarn = before;

    s.setThemeMode(ThemeMode::System);
    s.save();
}

static void checkController()
{
    AppSettings& s = AppSettings::instance();
    s.setThemeMode(ThemeMode::System);

    Qt::ColorScheme os = Qt::ColorScheme::Light;
    ColorSchemeController controller;
    controller.setSystemSchemeSource([&os] { return os; });
    int changed = 0;
    QObject::connect(&controller, &ColorSchemeController::schemeChanged, [&changed] { ++changed; });

    CHECK(controller.effectiveScheme() == Qt::ColorScheme::Light, "starts light");
    CHECK(isLight(QApplication::palette()), "light palette applied");

    // «Как в системе»: смена темы ОС подхватывается.
    os = Qt::ColorScheme::Dark;
    controller.refresh();
    CHECK(controller.effectiveScheme() == Qt::ColorScheme::Dark, "system mode follows the OS to dark");
    CHECK(isDark(QApplication::palette()), "dark palette applied");
    CHECK(changed == 1, "one change reported");

    // Ручной выбор применяется сразу, по сигналу настроек.
    s.setThemeMode(ThemeMode::Light);
    CHECK(controller.effectiveScheme() == Qt::ColorScheme::Light, "manual light under a dark OS");
    CHECK(isLight(QApplication::palette()), "light palette under a dark OS");
    CHECK(changed == 2, "manual choice reported");

    // Ручной режим: тема ОС игнорируется.
    os = Qt::ColorScheme::Light;
    controller.refresh();
    os = Qt::ColorScheme::Dark;
    controller.refresh();
    CHECK(controller.effectiveScheme() == Qt::ColorScheme::Light, "manual light ignores OS changes");
    CHECK(isLight(QApplication::palette()), "palette unchanged by OS changes");
    CHECK(changed == 2, "no change reported in manual mode");

    os = Qt::ColorScheme::Light;
    controller.refresh();
    s.setThemeMode(ThemeMode::Dark);
    CHECK(isDark(QApplication::palette()), "manual dark under a light OS");
    controller.refresh();
    CHECK(isDark(QApplication::palette()), "manual dark ignores a light OS");

    // Возврат к «как в системе» берёт текущую тему ОС.
    s.setThemeMode(ThemeMode::System);
    CHECK(controller.effectiveScheme() == Qt::ColorScheme::Light, "back to system: light OS");
    CHECK(isLight(QApplication::palette()), "back to system: light palette");
    os = Qt::ColorScheme::Dark;
    controller.refresh();
    CHECK(isDark(QApplication::palette()), "system mode follows the OS again");

    os = Qt::ColorScheme::Light;
    controller.refresh();
}

static void checkPalettes()
{
    CHECK(isDark(ColorSchemeController::darkPalette()), "dark palette is dark");
    CHECK(isLight(ColorSchemeController::lightPalette()), "own light palette is light");
    CHECK(isLight(ColorSchemeController::paletteFor(Qt::ColorScheme::Light)), "paletteFor(light)");
    CHECK(isDark(ColorSchemeController::paletteFor(Qt::ColorScheme::Dark)), "paletteFor(dark)");
    CHECK(isLight(ColorSchemeController::paletteFor(Qt::ColorScheme::Unknown)), "paletteFor(unknown)");
    // Стиль под тёмной ОС отдаёт тёмную стандартную палитру (Fusion с Qt 6.5):
    // для светлой темы она не годится, берётся собственная.
    CHECK(isLight(ColorSchemeController::lightPaletteFrom(ColorSchemeController::darkPalette())),
          "a dark standard palette is replaced");
    QPalette lightStandard = ColorSchemeController::lightPalette();
    lightStandard.setColor(QPalette::Highlight, QColor(1, 2, 3));
    CHECK(ColorSchemeController::lightPaletteFrom(lightStandard) == lightStandard,
          "a light standard palette is kept as is");
}

// Число «чёрных» пикселей — текст, нарисованный цветом светлой темы.
static int blackPixels(const QImage& image)
{
    int n = 0;
    for (int y = 0; y < image.height(); ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x)
            if (qRed(row[x]) < 16 && qGreen(row[x]) < 16 && qBlue(row[x]) < 16)
                ++n;
    }
    return n;
}

static void checkOpenView(const QDir& dir)
{
    AppSettings& s = AppSettings::instance();
    s.setThemeMode(ThemeMode::Light);
    ColorSchemeController controller;

    QByteArray bytes;
    for (int i = 0; i < 40; ++i)
        bytes += "plain words without any markup at all, row " + QByteArray(i % 2 ? "odd" : "even") + '\n';
    const QString path = testdocs::writeFile(dir, QStringLiteral("plain.log"), bytes);
    testdocs::Document doc = testdocs::buildResident({path}, testdocs::buildSchema());
    CHECK(doc.errors.isEmpty(), "fixture loads");

    LogListView view;
    view.resize(900, 400);
    view.setModel(doc.model.get());
    view.show();
    testdocs::pump(300);

    const QImage light = view.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
    CHECK(blackPixels(light) > 20, "light theme draws dark text");

    s.setThemeMode(ThemeMode::Dark);
    testdocs::pump(50);
    const QImage dark = view.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
    CHECK(dark.pixelColor(dark.width() - 5, dark.height() - 5).lightness() < 128
          || dark.pixelColor(dark.width() - 5, 5).lightness() < 128, "open view gets the dark background");
    CHECK(blackPixels(dark) == 0,
          QStringLiteral("no row is left painted with the light theme's text colour: %1 px").arg(blackPixels(dark)));

    s.setThemeMode(ThemeMode::Light);
    testdocs::pump(50);
    const QImage again = view.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB32);
    CHECK(blackPixels(again) > 20, "and back to light");

    // Плашка новых строк: фон — Highlight палитры, текст — HighlightedText.
    auto* indicator = view.findChild<NewLinesIndicator*>(QStringLiteral("newLinesIndicator"));
    CHECK(indicator, "the view has a new-lines indicator");
    if (indicator) {
        indicator->setCount(12345);
        indicator->resize(indicator->sizeHint());
        indicator->show();
        CHECK(indicator->text().contains(QStringLiteral("12,345 new lines")), "indicator text");
        CHECK(NewLinesIndicator::label(1) == QStringLiteral("\u2193 1 new line")
                  && NewLinesIndicator::label(99999).contains(QStringLiteral("99,999 "))
                  && NewLinesIndicator::label(120500).contains(QStringLiteral(" 120K "))
                  && NewLinesIndicator::label(3456789).contains(QStringLiteral(" 3.4M "))
                  && NewLinesIndicator::label(25000000).contains(QStringLiteral(" 25M ")),
              "large counts are shortened");
        const auto fillAndText = [&](const char* theme) {
            const QImage image = indicator->grab().toImage().convertToFormat(QImage::Format_RGB32);
            const QPalette& pal = indicator->palette();
            // Точка у левого скругления: внутри плашки, левее текста.
            const QColor fill = image.pixelColor(image.height() / 2 + 2, image.height() / 2);
            const QColor expected = pal.color(QPalette::Highlight);
            const auto near = [](const QColor& a, const QColor& b) {
                return qAbs(a.red() - b.red()) < 12 && qAbs(a.green() - b.green()) < 12
                    && qAbs(a.blue() - b.blue()) < 12;
            };
            CHECK(near(fill, expected),
                  QStringLiteral("%1: indicator fill is the palette highlight (%2 vs %3)")
                      .arg(theme, fill.name(), expected.name()));
            const QColor ink = pal.color(QPalette::HighlightedText);
            int inked = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (near(image.pixelColor(x, y), ink))
                        ++inked;
            CHECK(inked > 10, QStringLiteral("%1: indicator text uses the highlighted-text colour").arg(theme));
            return fill;
        };
        const QColor lightFill = fillAndText("light");
        s.setThemeMode(ThemeMode::Dark);
        testdocs::pump(50);
        const QColor darkFill = fillAndText("dark");
        CHECK(isDark(indicator->palette()), "the indicator follows the theme change");
        Q_UNUSED(lightFill);
        Q_UNUSED(darkFill);
        s.setThemeMode(ThemeMode::Light);
        testdocs::pump(50);
        fillAndText("light again");
    }

    s.setThemeMode(ThemeMode::System);
}

// ---------------------------------------------------------------------------
// Тёмная палитра задаёт все роли сама: какая палитра была у приложения до
// неё — неважно. Раньше незаданные роли (Light, Mid, Dark, Shadow…)
// наследовались от текущей палитры приложения.
// ---------------------------------------------------------------------------
static QString describeDifference(const QPalette& a, const QPalette& b)
{
    for (int g = 0; g < QPalette::NColorGroups; ++g) {
        for (int r = 0; r < QPalette::NColorRoles; ++r) {
            const QBrush x = a.brush(QPalette::ColorGroup(g), QPalette::ColorRole(r));
            const QBrush y = b.brush(QPalette::ColorGroup(g), QPalette::ColorRole(r));
            if (x != y)
                return QStringLiteral("group %1 role %2: %3 vs %4")
                    .arg(g).arg(r).arg(x.color().name(QColor::HexArgb), y.color().name(QColor::HexArgb));
        }
    }
    return QString();
}

static void checkDarkPaletteIsSelfContained()
{
    const QPalette before = QApplication::palette();

    QApplication::setPalette(ColorSchemeController::lightPalette());
    const QPalette afterLight = ColorSchemeController::darkPalette();

    // «Чистый старт» под тёмной ОС: стиль отдаёт тёмную палитру.
    QApplication::setPalette(afterLight);
    const QPalette afterDark = ColorSchemeController::darkPalette();

    // И заведомо чужая палитра — каждая роль своего цвета.
    QPalette garish;
    for (int g = 0; g < QPalette::NColorGroups; ++g)
        for (int r = 0; r < QPalette::NColorRoles; ++r)
            garish.setColor(QPalette::ColorGroup(g), QPalette::ColorRole(r),
                            QColor(200, 10 * g, 10 * r));
    QApplication::setPalette(garish);
    const QPalette afterGarish = ColorSchemeController::darkPalette();

    CHECK(describeDifference(afterLight, afterDark).isEmpty(),
          QStringLiteral("dark after light == dark after dark: ") + describeDifference(afterLight, afterDark));
    CHECK(describeDifference(afterLight, afterGarish).isEmpty(),
          QStringLiteral("dark does not inherit from the previous palette: ")
              + describeDifference(afterLight, afterGarish));
    CHECK(afterLight == afterDark && afterLight == afterGarish, "palettes compare equal");

    // Вид тёмной темы при обычном старте (под светлой темой) закреплён:
    // роли, которые раньше доставались от светлой палитры Fusion.
    struct Pin { QPalette::ColorGroup group; QPalette::ColorRole role; QColor color; const char* name; };
    const Pin pins[] = {
        {QPalette::Active,   QPalette::Window,     QColor(0x2d, 0x2d, 0x2d), "Window"},
        {QPalette::Active,   QPalette::Base,       QColor(0x1e, 0x1e, 0x1e), "Base"},
        {QPalette::Active,   QPalette::Text,       QColor(0xdd, 0xdd, 0xdd), "Text"},
        {QPalette::Active,   QPalette::Highlight,  QColor(0x2a, 0x7a, 0xda), "Highlight"},
        {QPalette::Active,   QPalette::Light,      QColor(255, 255, 255),    "Light"},
        {QPalette::Active,   QPalette::Midlight,   QColor(202, 202, 202),    "Midlight"},
        {QPalette::Active,   QPalette::Mid,        QColor(184, 184, 184),    "Mid"},
        {QPalette::Active,   QPalette::Dark,       QColor(159, 159, 159),    "Dark"},
        {QPalette::Active,   QPalette::Shadow,     QColor(118, 118, 118),    "Shadow"},
        {QPalette::Active,   QPalette::LinkVisited, QColor(255, 0, 255),     "LinkVisited"},
        {QPalette::Active,   QPalette::BrightText, QColor(255, 0, 0),        "BrightText"},
        {QPalette::Active,   QPalette::AlternateBase, QColor(0x2a, 0x2a, 0x2a), "AlternateBase"},
        {QPalette::Active,   QPalette::Button,     QColor(0x35, 0x35, 0x35), "Button"},
        {QPalette::Active,   QPalette::ToolTipBase, QColor(0x2d, 0x2d, 0x2d), "ToolTipBase"},
        {QPalette::Active,   QPalette::PlaceholderText, QColor(0x7f, 0x7f, 0x7f), "PlaceholderText"},
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        {QPalette::Active,   QPalette::Accent,     QColor(48, 140, 198),     "Accent"},
        {QPalette::Disabled, QPalette::Accent,     QColor(145, 145, 145),    "Disabled Accent"},
#endif
        {QPalette::Disabled, QPalette::Highlight,  QColor(0x45, 0x45, 0x45), "Disabled Highlight"},
        {QPalette::Inactive, QPalette::Mid,        QColor(184, 184, 184),    "Inactive Mid"},
        {QPalette::Disabled, QPalette::Dark,       QColor(190, 190, 190),    "Disabled Dark"},
        {QPalette::Disabled, QPalette::Shadow,     QColor(177, 177, 177),    "Disabled Shadow"},
        {QPalette::Disabled, QPalette::Base,       QColor(0x1e, 0x1e, 0x1e), "Disabled Base"},
        {QPalette::Disabled, QPalette::Text,       QColor(0x7f, 0x7f, 0x7f), "Disabled Text"},
    };
    for (const Pin& pin : pins) {
        const QColor got = afterLight.color(pin.group, pin.role);
        CHECK(got.rgba() == pin.color.rgba(), QStringLiteral("dark palette %1: %2, expected %3")
                                    .arg(QLatin1String(pin.name), got.name(), pin.color.name()));
    }

    QApplication::setPalette(before);
}

// ---------------------------------------------------------------------------
// Открытые панели перекрашиваются при смене темы. Проверка общая, а не по
// одному свойству на виджет: панель, созданная в одной теме и пережившая
// смену, обязана выглядеть ровно как панель, созданная сразу в новой теме.
// Всё, что посчитано из палитры один раз (стиль, HTML, иконка), даёт
// отличающиеся пиксели.
// ---------------------------------------------------------------------------
static QImage grabOf(QWidget& w)
{
    // Рамка фокуса зависит от того, какое окно активно, а не от темы.
    if (QWidget* focused = QApplication::focusWidget())
        focused->clearFocus();
    return w.grab().toImage().convertToFormat(QImage::Format_RGB32);
}

// Число отличающихся пикселей и описание первого из них.
static int differingPixels(const QImage& a, const QImage& b, QString* where, QPoint* first = nullptr)
{
    if (a.size() != b.size()) {
        *where = QStringLiteral("sizes differ: %1x%2 vs %3x%4")
                     .arg(a.width()).arg(a.height()).arg(b.width()).arg(b.height());
        return -1;
    }
    int n = 0;
    QRect box;
    for (int y = 0; y < a.height(); ++y) {
        for (int x = 0; x < a.width(); ++x) {
            if (a.pixel(x, y) == b.pixel(x, y))
                continue;
            if (n == 0) {
                *where = QStringLiteral("first at (%1,%2): %3, a fresh widget has %4")
                             .arg(x).arg(y).arg(a.pixelColor(x, y).name(), b.pixelColor(x, y).name());
                if (first)
                    *first = QPoint(x, y);
            }
            box |= QRect(x, y, 1, 1);
            ++n;
        }
    }
    if (n)
        *where += QStringLiteral("; box %1,%2 %3x%4").arg(box.x()).arg(box.y()).arg(box.width()).arg(box.height());
    return n;
}

using WidgetFactory = std::function<std::unique_ptr<QWidget>()>;

static std::unique_ptr<QWidget> shown(const WidgetFactory& make)
{
    std::unique_ptr<QWidget> w = make();
    w->setAttribute(Qt::WA_ShowWithoutActivating);
    w->resize(520, 360);
    w->move(300, 300); // не под указателем: наведение — тоже не тема
    w->show();
    testdocs::pump(80);
    return w;
}

static void checkRepaintsOnThemeChange(const char* name, const WidgetFactory& make)
{
    AppSettings& s = AppSettings::instance();
    const struct { ThemeMode from; ThemeMode to; const char* name; } directions[] = {
        {ThemeMode::Light, ThemeMode::Dark, "light -> dark"},
        {ThemeMode::Dark, ThemeMode::Light, "dark -> light"},
    };
    for (const auto& d : directions) {
        s.setThemeMode(d.from);
        testdocs::pump(20);
        std::unique_ptr<QWidget> survivor = shown(make);
        const QImage before = grabOf(*survivor);

        s.setThemeMode(d.to);
        testdocs::pump(80);
        const QImage switched = grabOf(*survivor);
        std::unique_ptr<QWidget> fresh = shown(make);
        const QImage reference = grabOf(*fresh);

        QString where;
        CHECK(differingPixels(before, reference, &where) != 0,
              QStringLiteral("%1, %2: the themes look different at all").arg(QLatin1String(name), QLatin1String(d.name)));
        QPoint firstAt;
        const int n = differingPixels(switched, reference, &where, &firstAt);
        // Отказ сам называет виджет под первым разным пикселем (снимок —
        // в координатах виджета; у HiDPI — с учётом масштаба).
        if (n > 0) {
            const qreal dpr = switched.devicePixelRatio() > 0 ? switched.devicePixelRatio() : 1.0;
            const QPoint at(int(firstAt.x() / dpr), int(firstAt.y() / dpr));
            // С геометрией в координатах окна: разная раскладка двух окон
            // (ширина панели, высота страницы) видна из самого отказа.
            const auto describe = [](const QWidget* top, const QWidget* w) {
                if (!w)
                    return QStringLiteral("the widget itself");
                const QPoint origin = w->mapTo(top, QPoint(0, 0));
                return QStringLiteral("%1 '%2' at %3,%4 %5x%6")
                    .arg(QLatin1String(w->metaObject()->className()), w->objectName())
                    .arg(origin.x()).arg(origin.y()).arg(w->width()).arg(w->height());
            };
            where += QStringLiteral("; under it: %1, in the fresh widget: %2")
                         .arg(describe(survivor.get(), survivor->childAt(at)),
                              describe(fresh.get(), fresh->childAt(at)));
        }
        CHECK(n == 0, QStringLiteral("%1, %2: %3 px keep the previous theme (%4)")
                          .arg(QLatin1String(name), QLatin1String(d.name)).arg(n).arg(where));
    }
    s.setThemeMode(ThemeMode::System);
}

// ---------------------------------------------------------------------------
// Отметки на полосе прокрутки (R-6): цвета — AppTheme; скроллбар открытого
// view после смены темы — как у view, созданного в новой теме.
// ---------------------------------------------------------------------------
static void checkScrollbarMarks(const QDir& dir)
{
    AppSettings& s = AppSettings::instance();
    ColorSchemeController controller;
    QByteArray bytes;
    for (int i = 0; i < 400; ++i) {
        const char* level = i % 37 == 5 ? "ERROR" : i % 23 == 3 ? "WARN" : "INFO";
        bytes += QStringLiteral("2026-03-05 10:%1:%2.000 [w] %3 - row %4\n")
                     .arg(i / 60, 2, 10, QLatin1Char('0')).arg(i % 60, 2, 10, QLatin1Char('0'))
                     .arg(QLatin1String(level)).arg(i).toUtf8();
    }
    const QString path = testdocs::writeFile(dir, QStringLiteral("marks.log"), bytes);
    testdocs::Document doc = testdocs::buildResident({path}, testdocs::buildSchema());
    CHECK(doc.errors.isEmpty(), "marks fixture loads");

    const auto makeView = [&]() {
        auto view = std::make_unique<LogListView>();
        view->setAttribute(Qt::WA_ShowWithoutActivating);
        view->resize(600, 300);
        view->move(300, 300);
        view->setModel(doc.model.get());
        view->show();
        testdocs::waitFor([&] { return view->scrollbarMarks()->isUpToDate(); });
        testdocs::pump(50);
        return view;
    };
    const auto barImage = [](LogListView& view) {
        return view.verticalScrollBar()->grab().toImage().convertToFormat(QImage::Format_RGB32);
    };
    const auto countColour = [](const QImage& image, const QColor& colour) {
        int n = 0;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                if (image.pixelColor(x, y) == colour)
                    ++n;
        return n;
    };
    const AppTheme& theme = AppTheme::instance();
    const struct { ThemeMode from; ThemeMode to; const char* name; } directions[] = {
        {ThemeMode::Light, ThemeMode::Dark, "light -> dark"},
        {ThemeMode::Dark, ThemeMode::Light, "dark -> light"},
    };
    for (const auto& d : directions) {
        s.setThemeMode(d.from);
        testdocs::pump(20);
        std::unique_ptr<LogListView> survivor = makeView();
        const QImage before = barImage(*survivor);
        CHECK(!survivor->scrollbarMarksOverlay()->pixels(ScrollbarMarkSet::Error).isEmpty(),
              QStringLiteral("%1: error marks computed").arg(QLatin1String(d.name)));
        CHECK(countColour(before, theme.forLevel(LogLevel::Error)) > 0
                  && countColour(before, theme.forLevel(LogLevel::Warn)) > 0,
              QStringLiteral("%1: marks are drawn in the AppTheme level colours").arg(QLatin1String(d.name)));

        s.setThemeMode(d.to);
        testdocs::pump(80);
        const QImage switched = barImage(*survivor);
        std::unique_ptr<LogListView> fresh = makeView();
        const QImage reference = barImage(*fresh);
        QString where;
        CHECK(differingPixels(before, reference, &where) != 0,
              QStringLiteral("scrollbar marks, %1: the themes look different at all").arg(QLatin1String(d.name)));
        QPoint firstAt;
        const int n = differingPixels(switched, reference, &where, &firstAt);
        // Отказ сам называет виджет под первым разным пикселем (снимок —
        // в координатах виджета; у HiDPI — с учётом масштаба).
        if (n > 0) {
            const qreal dpr = switched.devicePixelRatio() > 0 ? switched.devicePixelRatio() : 1.0;
            const QPoint at(int(firstAt.x() / dpr), int(firstAt.y() / dpr));
            const auto describe = [](const QWidget* w) {
                return w ? QStringLiteral("%1 '%2'").arg(QLatin1String(w->metaObject()->className()),
                                                         w->objectName())
                         : QStringLiteral("the widget itself");
            };
            where += QStringLiteral("; under it: %1, in the fresh widget: %2")
                         .arg(describe(survivor->childAt(at)), describe(fresh->childAt(at)));
        }
        CHECK(n == 0, QStringLiteral("scrollbar marks, %1: %2 px keep the previous theme (%3)")
                          .arg(QLatin1String(d.name)).arg(n).arg(where));
        CHECK(countColour(switched, theme.forLevel(LogLevel::Error)) > 0,
              QStringLiteral("%1: marks are repainted after the switch").arg(QLatin1String(d.name)));
    }
    s.setThemeMode(ThemeMode::System);
}

// Тулбар кнопок уровней (U-48) для сравнения картинок: перекрашивается на
// PaletteChange, как MainWindow::changeEvent.
class LevelBar : public QWidget {
public:
    LevelBar()
    {
        auto* layout = new QVBoxLayout(this);
        m_bar = new QToolBar(this);
        m_bar->setIconSize(QSize(10, 10));
        m_bar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        layout->addWidget(m_bar);
        layout->addStretch(1);
        for (const auto& b : kButtons) {
            auto* a = new QAction(QLatin1String(b.name), this);
            a->setCheckable(true);
            a->setChecked(b.active);
            m_bar->addAction(a);
            m_actions.append(a);
        }
        dress();
    }

protected:
    void changeEvent(QEvent* e) override
    {
        QWidget::changeEvent(e);
        if (e->type() == QEvent::PaletteChange && m_bar)
            dress();
    }

private:
    struct Button { const char* name; LogLevel level; bool active; qint64 count; };
    static constexpr Button kButtons[] = {
        {"Fatal", LogLevel::Fatal, false, 0}, {"Error", LogLevel::Error, true, 127},
        {"Warn", LogLevel::Warn, true, 0},    {"Info", LogLevel::Info, false, 12345},
    };
    void dress()
    {
        for (int i = 0; i < m_actions.size(); ++i)
            LevelButtons::dress(m_actions[i],
                                qobject_cast<QToolButton*>(m_bar->widgetForAction(m_actions[i])),
                                kButtons[i].level, QLatin1String(kButtons[i].name),
                                kButtons[i].active, true, kButtons[i].count, palette());
    }
    QToolBar* m_bar = nullptr;
    QList<QAction*> m_actions;
};

static void checkOpenPanels(const QDir& dir)
{
    ColorSchemeController controller;

    // Цвета правил и маркеров — данные пользователя, от темы не зависят;
    // задаём их явно, чтобы сравнивать только «хром» панели.
    const auto filterPanel = [](FilterPanelWidget::Mode mode, bool applied) {
        return [mode, applied]() -> std::unique_ptr<QWidget> {
            auto panel = std::make_unique<FilterPanelWidget>(mode);
            FilterRuleSet set;
            FilterRule shown;
            shown.text = QStringLiteral("timeout");
            shown.highlightColor = QColor(0x33, 0x99, 0x66);
            FilterRule hollow = shown;
            hollow.text = QStringLiteral("retry");
            hollow.highlightEnabled = false;
            FilterRule broken = shown;
            broken.text = QStringLiteral("(unclosed");
            broken.isRegex = true;
            // Правило шаблона (U-68): подпись «Pattern: …» и «Edit as Regex».
            FilterRule pattern = shown;
            pattern.text = QStringLiteral("^\\[main\\]\\ ERROR\\ Failed\\ to\\ reserve\\ stock\\ \\w*\\d\\w*$");
            pattern.isRegex = true;
            pattern.caseSensitive = true;
            pattern.wholeEntry = true;
            pattern.action = FilterRule::Action::Exclude;
            pattern.setLabel(QStringLiteral("[main] ERROR Failed to reserve stock #"));
            set.rules = {shown, hollow, broken, pattern};
            panel->setRuleSet(set);
            if (applied)
                panel->setAppliedRuleSet(set);
            return panel;
        };
    };
    checkRepaintsOnThemeChange("Text Filters", filterPanel(FilterPanelWidget::Mode::Filter, false));
    checkRepaintsOnThemeChange("Text Filters, applied", filterPanel(FilterPanelWidget::Mode::Filter, true));
    checkRepaintsOnThemeChange("Search query", filterPanel(FilterPanelWidget::Mode::Search, false));
    // Пустая панель Text Filters не сравнивается: в ней заготовка правила, а
    // её цвет подсветки — данные правила, выбранные по теме в момент создания.

    checkRepaintsOnThemeChange("Row Highlighters", []() -> std::unique_ptr<QWidget> {
        auto panel = std::make_unique<MarkerPanelWidget>();
        HighlightPattern marker;
        marker.text = QStringLiteral("ERROR");
        marker.color = QColor(0x99, 0x33, 0x66);
        panel->setMarkers({marker});
        return panel;
    });
    checkRepaintsOnThemeChange("Row Highlighters, applied", []() -> std::unique_ptr<QWidget> {
        auto panel = std::make_unique<MarkerPanelWidget>();
        HighlightPattern marker;
        marker.text = QStringLiteral("ERROR");
        marker.color = QColor(0x99, 0x33, 0x66);
        panel->setMarkers({marker});
        panel->setAppliedMarkers({marker});
        return panel;
    });
    checkRepaintsOnThemeChange("Row Highlighters, empty", []() -> std::unique_ptr<QWidget> {
        return std::make_unique<MarkerPanelWidget>();
    });

    // Закладки: живая с заметкой и скрытая фильтром (приглушённый акцент).
    // Вкладка одна на все экземпляры панели — данные не зависят от темы.
    {
        const QString path = testdocs::writeFile(dir, QStringLiteral("bookmarks.log"),
            "2026-03-05 10:00:00.000 [w] INFO - first\n"
            "2026-03-05 10:00:01.000 [w] ERROR - second\n"
            "2026-03-05 10:00:02.000 [w] INFO - third\n");
        LogViewWidget tab;
        tab.addLogFile(path);
        testdocs::waitFor([&tab] { return !tab.isLoading() && tab.model()->rowCount() == 3; });
        const int live = tab.bookmarks().add(1);
        tab.bookmarks().setNote(live, QStringLiteral("connection lost"));
        tab.bookmarks().add(2);
        tab.model()->setLogLevelFilter({ LogLevel::Error });
        testdocs::settle(*tab.model());
        LogViewWidget* source = &tab;
        checkRepaintsOnThemeChange("Bookmarks", [source]() -> std::unique_ptr<QWidget> {
            auto panel = std::make_unique<BookmarkPanelWidget>();
            panel->setLogView(source);
            return panel;
        });
    }
    checkRepaintsOnThemeChange("Bookmarks, empty", []() -> std::unique_ptr<QWidget> {
        return std::make_unique<BookmarkPanelWidget>();
    });

    checkRepaintsOnThemeChange("Entry Details", []() -> std::unique_ptr<QWidget> {
        return std::make_unique<EntryDetailsPanel>();
    });
    checkRepaintsOnThemeChange("Entry Details, a section off", []() -> std::unique_ptr<QWidget> {
        auto panel = std::make_unique<EntryDetailsPanel>();
        const auto toggles = panel->findChildren<QToolButton*>();
        if (!toggles.isEmpty())
            toggles.first()->setChecked(false);
        return panel;
    });

    // Переключатель переноса (U-23): «+N» у длинных строк и «−» с рейкой у
    // развёрнутой — приглушённые цвета AppTheme из палитры; вид, переживший
    // смену темы, — как созданный в новой.
    {
        QByteArray bytes;
        // Весь документ — в высоту вида и без прокрутки: у пережившего смену
        // темы вида высоты строк уже уточнены отрисовкой, у свежего могут быть
        // ещё оценками, и ползунок скроллбара отличался бы не из-за темы.
        for (int i = 0; i < 6; ++i) {
            bytes += "2026-03-05 10:00:" + QByteArray::number(10 + i) + ".000 [w] INFO - row "
                   + QByteArray::number(i) + ' ';
            bytes += QByteArray(i % 3 == 0 ? 120 : 10, 'w') + '\n';
        }
        const QString path = testdocs::writeFile(dir, QStringLiteral("wrap-toggles.log"), bytes);
        auto doc = std::make_shared<testdocs::Document>(testdocs::buildResident({path}, testdocs::buildSchema()));
        const auto makeView = [doc](bool wrap) {
            return [doc, wrap]() -> std::unique_ptr<QWidget> {
                auto view = std::make_unique<LogListView>();
                view->setModel(doc->model.get());
                view->setWordWrap(wrap);   // перенос: «−» и рейка; без — «+N»
                return view;
            };
        };
        checkRepaintsOnThemeChange("Log view, +N toggles", makeView(false));
        checkRepaintsOnThemeChange("Log view, wrapped rows with rails", makeView(true));
        for (const bool wrap : {false, true}) {
            AppSettings::instance().setThemeMode(ThemeMode::Dark);
            testdocs::pump(20);
            std::unique_ptr<QWidget> w = shown(makeView(wrap));
            auto* view = static_cast<LogListView*>(w.get());
            testdocs::waitFor([&] { return !view->hasPendingLayout(); }, 5000);
            const QImage image = grabOf(*view->viewport());
            const LogListView::RowWrapInfo info = view->rowWrapInfo(3);
            CHECK(info.hasToggle && info.expanded == wrap
                      && info.toggleText == (wrap ? QString(QChar(0x2212)) : QStringLiteral("+")
                                                       + QString::number(info.hiddenChars)),
                  QStringLiteral("row 3 toggle: %1 (rows %2, len %3, vp %4)").arg(info.toggleText).arg(view->model()->rowCount()).arg(info.length).arg(view->viewport()->width()));
            const QColor toggleBg = AppTheme::wrapToggleBg(view->viewport()->palette());
            int toggled = 0;
            int saturated = 0;
            const QRect r = info.toggleRect.intersected(image.rect());
            for (int y = r.top(); y <= r.bottom(); ++y)
                for (int x = r.left(); x <= r.right(); ++x) {
                    const QColor c = image.pixelColor(x, y);
                    toggled += c == toggleBg;
                    saturated += c == AppTheme::instance().badgeBg;
                }
            CHECK(toggled > 20, QStringLiteral("wrap toggle uses AppTheme::wrapToggleBg (%1 px)").arg(toggled));
            CHECK(saturated == 0, QStringLiteral("no saturated badge fill on the wrap toggle (%1 px)").arg(saturated));
        }
        AppSettings::instance().setThemeMode(ThemeMode::System);
    }

    // Цвета ANSI (F-3): палитра 16 цветов своя у каждой темы
    // (AppTheme::ansiColor); вид, переживший смену темы, — как созданный в
    // новой, фон ANSI — цветом палитры текущей темы, а не прежней.
    {
        QByteArray bytes;
        for (int i = 0; i < 5; ++i)
            bytes += "\x1b[2m2026-03-05 10:02:1" + QByteArray::number(i) + ".000\x1b[0m [w] "
                   + "\x1b[41m ERROR \x1b[0m \x1b[30mblack\x1b[0m \x1b[97mbright white\x1b[0m "
                   + "\x1b[38;5;208morange\x1b[0m \x1b[1;4mbold\x1b[0m " + QByteArray::number(i) + '\n';
        const QString path = testdocs::writeFile(dir, QStringLiteral("ansi-colors.log"), bytes);
        auto doc = std::make_shared<testdocs::Document>(testdocs::buildResident({path}, testdocs::buildSchema()));
        const auto makeView = [doc]() -> std::unique_ptr<QWidget> {
            auto view = std::make_unique<LogListView>();
            view->setModel(doc->model.get());
            return view;
        };
        checkRepaintsOnThemeChange("Log view, ANSI colors", makeView);
        for (const ThemeMode mode : {ThemeMode::Light, ThemeMode::Dark}) {
            AppSettings::instance().setThemeMode(mode);
            testdocs::pump(20);
            std::unique_ptr<QWidget> w = shown(makeView);
            auto* view = static_cast<LogListView*>(w.get());
            testdocs::waitFor([&] { return !view->hasPendingLayout(); }, 5000);
            const QImage image = grabOf(*view->viewport());
            const QPalette pal = view->viewport()->palette();
            QPalette other = pal;
            other.setColor(QPalette::Base, pal.color(QPalette::Base).lightness() < 128 ? Qt::white : Qt::black);
            int mine = 0, foreign = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x) {
                    const QColor c = image.pixelColor(x, y);
                    mine += c == AppTheme::ansiColor(1, pal);
                    foreign += c == AppTheme::ansiColor(1, other);
                }
            const char* name = mode == ThemeMode::Dark ? "dark" : "light";
            CHECK(mine > 50, QStringLiteral("%1: ANSI background in this theme's palette (%2 px)").arg(name).arg(mine));
            CHECK(foreign == 0, QStringLiteral("%1: no ANSI background of the other theme (%2 px)").arg(name).arg(foreign));
        }
        AppSettings::instance().setThemeMode(ThemeMode::System);
    }

    // Выделенное слово во всех видимых строках (U-49): подложка и рамка —
    // AppTheme::occurrenceFill / occurrenceBorder из палитры при отрисовке;
    // вид с выделением, переживший смену темы, — как созданный в новой.
    {
        // Слово — в начале короткой строки: вид здесь 520 px, а ширина знака
        // зависит от машины. На раннере Windows строка в 67 знаков со словом
        // с 45-й позиции уходила в скрытую часть свёрнутой строки — рамок не
        // было вовсе (то же даёт Linux без шрифтов, пустой FONTCONFIG_FILE:
        // знаки шириной в кегль).
        QByteArray bytes;
        for (int i = 0; i < 6; ++i)
            bytes += "10:03:1" + QByteArray::number(i) + " req7f3a " + (i % 2 ? "ERROR" : "INFO")
                   + " step " + QByteArray::number(i) + " req7f3a\n";
        const QString path = testdocs::writeFile(dir, QStringLiteral("occurrences.log"), bytes);
        auto doc = std::make_shared<testdocs::Document>(testdocs::buildResident({path}, testdocs::buildSchema()));
        const QString word = QStringLiteral("req7f3a");
        const int at = int(doc->model->index(1, 0).data(Qt::DisplayRole).toString().indexOf(word));
        CHECK(at >= 0 && at < 12, "occurrences: the word is at the start of the line");
        const auto makeView = [doc, at, word]() -> std::unique_ptr<QWidget> {
            auto view = std::make_unique<LogListView>();
            view->setModel(doc->model.get());
            view->selectionModel()->setCurrentIndex(doc->model->index(1, 0),
                                                    QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
            view->setTextSelection(1, at, 1, at + int(word.size()));
            return view;
        };
        checkRepaintsOnThemeChange("Log view, selected text occurrences", makeView);
        for (const ThemeMode mode : {ThemeMode::Light, ThemeMode::Dark}) {
            AppSettings::instance().setThemeMode(mode);
            testdocs::pump(20);
            std::unique_ptr<QWidget> w = shown(makeView);
            auto* view = static_cast<LogListView*>(w.get());
            testdocs::waitFor([&] { return !view->hasPendingLayout(); }, 5000);
            CHECK(view->highlightedOccurrence() == word, "occurrences: the word is selected");
            // Рамки рисуются только в видимой части строки: слово обязано в
            // неё попадать при любом шрифте, иначе счёт пикселей ни о чём.
            const LogListView::RowWrapInfo wrap = view->rowWrapInfo(0);
            const int spans = int(view->occurrenceSpans(0).size());
            const QString where = QStringLiteral("visible %1 of %2 chars, %3 span(s) in row 0, viewport %4 px")
                                      .arg(wrap.visibleChars).arg(wrap.length).arg(spans).arg(view->viewport()->width());
            CHECK(spans >= 1 && wrap.visibleChars >= at + int(word.size()),
                  QStringLiteral("occurrences: the word is in the visible part of the row (%1)").arg(where));
            const QImage image = grabOf(*view->viewport());
            // Палитра самого view: ею рисуется подсветка.
            const QPalette pal = view->palette();
            QPalette other = pal;
            const bool dark = pal.color(QPalette::Base).lightness() < 128;
            other.setColor(QPalette::Base, dark ? Qt::white : Qt::black);
            other.setColor(QPalette::Text, dark ? Qt::black : Qt::white);
            const QColor mineColor = AppTheme::occurrenceBorder(pal);
            const QColor foreignColor = AppTheme::occurrenceBorder(other);
            CHECK(mineColor != AppTheme::instance().searchMatch && mineColor != AppTheme::instance().bracketMatch
                      && AppTheme::occurrenceFill(pal).alpha() < 128,
                  "occurrences: a soft colour of its own");
            int mine = 0, foreign = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x) {
                    const QColor c = image.pixelColor(x, y);
                    mine += c == mineColor;
                    foreign += c == foreignColor;
                }
            const char* name = dark ? "dark" : "light";
            CHECK(mine > 100, QStringLiteral("%1: occurrence frames in this theme's colour (%2 px; %3)")
                                  .arg(name).arg(mine).arg(where));
            CHECK(foreign < mine / 10,
                  QStringLiteral("%1: no frames of the other theme (%2 px of %3)").arg(name).arg(foreign).arg(mine));
        }
        AppSettings::instance().setThemeMode(ThemeMode::System);
    }

    // Разрывы во времени (U-25): черта и подпись — AppTheme::timeGapLine /
    // timeGapText из палитры при отрисовке; вид после смены темы — как
    // созданный в новой, черта — цветом своей темы.
    {
        QByteArray bytes;
        const char* times[] = {"10:00:00", "10:00:01", "10:00:02", "10:07:00", "10:07:01", "10:07:02"};
        for (int i = 0; i < 6; ++i)
            bytes += QByteArray("2026-03-05 ") + times[i] + ".000 [w] INFO - step " + QByteArray::number(i) + '\n';
        const QString path = testdocs::writeFile(dir, QStringLiteral("gaps.log"), bytes);
        auto doc = std::make_shared<testdocs::Document>(testdocs::buildResident({path}, testdocs::buildSchema()));
        const auto makeView = [doc]() -> std::unique_ptr<QWidget> {
            auto view = std::make_unique<LogListView>();
            view->setModel(doc->model.get());
            view->setTimeGapsAllowed(true);
            return view;
        };
        AppSettings::instance().setTimeGaps(true);
        checkRepaintsOnThemeChange("Log view, time gaps", makeView);
        for (const ThemeMode mode : {ThemeMode::Light, ThemeMode::Dark}) {
            AppSettings::instance().setThemeMode(mode);
            testdocs::pump(20);
            std::unique_ptr<QWidget> w = shown(makeView);
            auto* view = static_cast<LogListView*>(w.get());
            testdocs::waitFor([&] { return !view->hasPendingLayout(); }, 5000);
            const QVector<TimeDelta::TimeGap> gaps = view->timeGapsOnScreen();
            CHECK(gaps.size() == 1 && gaps[0].row == 3 && gaps[0].ms == 418000,
                  QStringLiteral("time gaps: one gap over row 3 (%1)").arg(gaps.size()));
            if (gaps.size() != 1)
                continue;
            const QImage image = grabOf(*view->viewport());
            const QPalette pal = view->palette();
            QPalette other = pal;
            const bool dark = pal.color(QPalette::Base).lightness() < 128;
            other.setColor(QPalette::Base, dark ? Qt::white : Qt::black);
            other.setColor(QPalette::Text, dark ? Qt::black : Qt::white);
            const int y = view->visualRect(doc->model->index(3, 0)).top();
            int mine = 0, foreign = 0, text = 0;
            for (int x = 0; x < image.width(); ++x) {
                const QColor c = image.pixelColor(x, y);
                mine += c == AppTheme::timeGapLine(pal);
                foreign += c == AppTheme::timeGapLine(other);
            }
            const QRect label = view->timeGapLabelRect(3, 418000);
            for (int yy = qMax(0, label.top()); yy <= qMin(image.height() - 1, label.bottom()); ++yy)
                for (int xx = qMax(0, label.left()); xx <= qMin(image.width() - 1, label.right()); ++xx)
                    text += image.pixelColor(xx, yy) != pal.color(QPalette::Base);
            const char* name = dark ? "dark" : "light";
            CHECK(mine > image.width() / 2 && foreign == 0,
                  QStringLiteral("%1: the gap line in this theme's colour at y=%2 (%3 px, other theme %4, width %5)")
                      .arg(name).arg(y).arg(mine).arg(foreign).arg(image.width()));
            CHECK(text > 10, QStringLiteral("%1: the gap label has text (%2 px)").arg(name).arg(text));
        }
        AppSettings::instance().setThemeMode(ThemeMode::System);
    }

    // Метки файлов слитой вкладки (U-23): полоса и метка — AppTheme::fileColor
    // из палитры; вид и легенда после смены темы — как созданные в новой.
    {
        QByteArray a, b;
        for (int i = 0; i < 5; ++i) {   // без прокрутки, как у переключателей выше
            a += "2026-03-05 10:01:" + QByteArray::number(10 + 2 * i) + ".000 [w] INFO - alpha " + QByteArray::number(i) + '\n';
            b += "2026-03-05 10:01:" + QByteArray::number(11 + 2 * i) + ".000 [w] WARN - beta " + QByteArray::number(i) + '\n';
        }
        const QString pa = testdocs::writeFile(dir, QStringLiteral("labels-alpha.log"), a);
        const QString pb = testdocs::writeFile(dir, QStringLiteral("labels-beta.log"), b);
        auto doc = std::make_shared<testdocs::Document>(testdocs::buildResident({pa, pb}, testdocs::buildSchema()));
        checkRepaintsOnThemeChange("Log view, file labels", [doc]() -> std::unique_ptr<QWidget> {
            auto view = std::make_unique<LogListView>();
            view->setModel(doc->model.get());
            return view;
        });
        // Метка спокойная (U-54): у метки нет насыщенной заливки цветом файла
        // — фон строки с его примесью, а полоса у края — цвет файла.
        for (const ThemeMode mode : {ThemeMode::Light, ThemeMode::Dark}) {
            AppSettings::instance().setThemeMode(mode);
            testdocs::pump(20);
            std::unique_ptr<QWidget> w = shown([doc]() -> std::unique_ptr<QWidget> {
                auto view = std::make_unique<LogListView>();
                view->setModel(doc->model.get());
                return view;
            });
            auto* view = static_cast<LogListView*>(w.get());
            testdocs::waitFor([&] { return !view->hasPendingLayout(); }, 5000);
            const QImage image = grabOf(*view->viewport());
            const QPalette pal = view->viewport()->palette();
            const char* name = mode == ThemeMode::Dark ? "dark" : "light";
            int rows = 0, stripes = 0, calm = 0;
            QStringList wrong;
            for (int r = 0; r < doc->model->rowCount(); ++r) {
                const QRect lr = view->fileLabelRect(r);
                const QRect vr = view->visualRect(doc->model->index(r, 0));
                if (lr.isEmpty() || vr.bottom() >= image.height())
                    break;
                ++rows;
                const LogModel::LabeledFile* f = doc->model->labeledFile(doc->model->keyAt(r).file.get());
                const QColor fc = AppTheme::fileColor(f ? f->colorOrdinal : -1, pal);
                const QColor stripe = image.pixelColor(view->textLeft() - view->fileColumnWidth() + 1, vr.center().y());
                const QColor label = image.pixelColor(lr.left() + 1, lr.center().y());
                int saturated = 0;
                for (int y = lr.top(); y <= lr.bottom(); ++y)
                    for (int x = lr.left(); x <= lr.right(); ++x)
                        saturated += image.pixel(x, y) == fc.rgb();
                stripes += stripe.rgb() == fc.rgb();   // rgb(): у lighter() 16-битные доли
                const bool ok = label.rgb() != fc.rgb()
                             && label.rgb() == AppTheme::fileLabelBg(fc, pal.color(QPalette::Base)).rgb()
                             && saturated * 3 < lr.width() * lr.height();
                calm += ok;
                if (!ok)
                    wrong << QStringLiteral("row %1: label %2, file %3, %4 of %5 px in the file colour")
                                 .arg(r).arg(label.name(), fc.name()).arg(saturated).arg(lr.width() * lr.height());
            }
            CHECK(rows >= 4 && stripes == rows,
                  QStringLiteral("%1: file labels — stripes in the file colour (%2 of %3 rows)").arg(name).arg(stripes).arg(rows));
            CHECK(rows >= 4 && calm == rows,
                  QStringLiteral("%1: file labels — no saturated fill in the file colour (%2 of %3 rows) %4")
                      .arg(name).arg(calm).arg(rows).arg(wrong.join(QLatin1String("; "))));
        }
        AppSettings::instance().setThemeMode(ThemeMode::System);
        // Номера строк — общая настройка: view следует ей и при смене темы.
        AppSettings::instance().setLineNumbers(true);
        checkRepaintsOnThemeChange("Log view, line numbers", [doc]() -> std::unique_ptr<QWidget> {
            auto view = std::make_unique<LogListView>();
            view->setModel(doc->model.get());
            return view;
        });
        AppSettings::instance().setLineNumbers(false);
        checkRepaintsOnThemeChange("File legend", [doc]() -> std::unique_ptr<QWidget> {
            auto legend = std::make_unique<FileLegend>();
            legend->setModel(doc->model.get());
            return legend;
        });
        // Десятки файлов (U-58): чип «+N more ▾» (со скрытым файлом среди
        // не показанных) и список всех файлов — после смены темы как
        // созданные в новой.
        {
            QStringList many;
            for (int f = 0; f < 30; ++f)
                many << testdocs::writeFile(dir, QStringLiteral("many-%1.log").arg(f, 2, 10, QLatin1Char('0')),
                                            "2026-03-05 10:01:" + QByteArray::number(10 + f) + ".000 [w] INFO - m\n");
            auto manyDoc = std::make_shared<testdocs::Document>(testdocs::buildResident(many, testdocs::buildSchema()));
            CHECK(manyDoc->errors.isEmpty(), "many files fixture loads");
            manyDoc->model->setHiddenFiles({many.last(), many[1]});
            checkRepaintsOnThemeChange("File legend, +N more", [manyDoc]() -> std::unique_ptr<QWidget> {
                auto legend = std::make_unique<FileLegend>();
                legend->setModel(manyDoc->model.get());
                return legend;
            });
            {
                FileLegend probe;
                probe.setModel(manyDoc->model.get());
                probe.setAttribute(Qt::WA_ShowWithoutActivating);
                probe.resize(520, 60);
                probe.show();
                testdocs::pump(20);
                CHECK(probe.overflowCount() > 0 && probe.overflowText().contains(QStringLiteral("hidden")),
                      QStringLiteral("legend at 520 px overflows: '%1'").arg(probe.overflowText()));
            }
            auto owner = std::make_shared<FileLegend>();
            owner->setModel(manyDoc->model.get());
            checkRepaintsOnThemeChange("File list popup", [owner]() -> std::unique_ptr<QWidget> {
                auto popup = std::make_unique<FileListPopup>(owner.get());
                popup->refresh();
                return popup;
            });
        }
        // Док Patterns (F-15): шаблоны посчитаны; столбики «Over time», подписи
        // диапазона под заголовком (F-19) и цвет уровня — из палитры и темы при
        // отрисовке. Время сбора в подписи у
        // двух панелей разное — подпись в сравнение не идёт.
        checkRepaintsOnThemeChange("Patterns", [doc]() -> std::unique_ptr<QWidget> {
            auto panel = std::make_unique<PatternsPanel>();
            panel->setAttribute(Qt::WA_ShowWithoutActivating);
            panel->resize(520, 360);
            panel->move(300, 300);
            panel->show();   // скрытая панель не считает
            panel->setModel(doc->model.get());
            PatternsPanel* p = panel.get();
            testdocs::waitFor([p]() { return p->hasResult() && !p->isComputing(); }, 30000);
            // Под заголовком «Over time» — начало и конец диапазона (F-19).
            CHECK(p->rangeLabels().size() == 2,
                  QStringLiteral("Patterns: range labels under Over time: '%1'").arg(p->rangeLabels().join(QLatin1Char('|'))));
            if (auto* status = panel->findChild<QLabel*>(QStringLiteral("patternsStatus")))
                status->setText(QStringLiteral("patterns"));
            return panel;
        });
        // Узкий док Patterns (U-67): «Over time» в половину ширины или скрыта,
        // шаблон — всё оставшееся с «…», без полосы вбок.
        checkRepaintsOnThemeChange("Patterns, narrow", [doc]() -> std::unique_ptr<QWidget> {
            auto panel = std::make_unique<PatternsPanel>();
            panel->setAttribute(Qt::WA_ShowWithoutActivating);
            panel->resize(300, 360);
            panel->move(300, 300);
            panel->show();
            panel->setModel(doc->model.get());
            PatternsPanel* p = panel.get();
            testdocs::waitFor([p]() { return p->hasResult() && !p->isComputing(); }, 30000);
            auto* view = panel->findChild<QTreeView*>(QStringLiteral("patternsView"));
            CHECK(view && p->timeWidth() != PatternsPanel::TimeWidth::Full
                      && !view->horizontalScrollBar()->isVisible(),
                  QStringLiteral("Patterns, narrow: Over time %1, viewport %2 px")
                      .arg(int(p->timeWidth())).arg(view ? view->viewport()->width() : -1));
            if (auto* status = panel->findChild<QLabel*>(QStringLiteral("patternsStatus")))
                status->setText(QStringLiteral("patterns"));
            return panel;
        });
        checkRepaintsOnThemeChange("Patterns, empty", []() -> std::unique_ptr<QWidget> {
            return std::make_unique<PatternsPanel>();
        });
        // Док Patterns в режиме сравнения (F-24): заголовок «стало vs было»,
        // таблица изменений (New, Up, Down, Gone; цвет уровня у шаблона).
        {
            QByteArray bytes;
            const auto line = [&bytes](const char* time, const char* rest) {
                bytes += QByteArray("2026-03-05 ") + time + ' ' + rest + '\n';
            };
            for (int i = 0; i < 12; ++i) {
                const QByteArray s = QByteArray::number(10 + i * 4);
                line(QByteArray("08:5" + QByteArray::number(i % 9) + ":" + s + ".000").constData(),
                     i < 8 ? "[w] INFO - slow query on shard 4" : "[w] WARN - queue drained after 30 ms");
                line(QByteArray("09:0" + QByteArray::number(i % 9) + ":" + s + ".000").constData(),
                     i < 4 ? "[w] ERROR - cache rebuilt for tenant 7" : "[w] INFO - timeout on node 12");
                line(QByteArray("09:0" + QByteArray::number(i % 9) + ":" + s + ".500").constData(),
                     i < 2 ? "[w] INFO - slow query on shard 5" : "[w] INFO - timeout on node 13");
            }
            const QString path = testdocs::writeFile(dir, QStringLiteral("patterns-compare.log"), bytes);
            auto compareDoc = std::make_shared<testdocs::Document>(testdocs::buildResident({path}, testdocs::buildSchema()));
            compareDoc->model->setTimeRangeFilter(
                QDateTime::fromString(QStringLiteral("2026-03-05 09:00:00.000"), QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")),
                QDateTime::fromString(QStringLiteral("2026-03-05 09:09:59.999"), QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")));
            testdocs::settle(*compareDoc->model, 0);
            checkRepaintsOnThemeChange("Patterns, compare", [compareDoc]() -> std::unique_ptr<QWidget> {
                auto panel = std::make_unique<PatternsPanel>();
                panel->setAttribute(Qt::WA_ShowWithoutActivating);
                panel->resize(560, 360);
                panel->move(300, 300);
                panel->show();
                panel->setModel(compareDoc->model.get());
                PatternsPanel* p = panel.get();
                p->setCompareMode(true);
                testdocs::waitFor([p]() { return p->hasComparison() && !p->isComputing(); }, 30000);
                CHECK(p->isCompareMode() && p->changeRowCount() >= 3 && p->placeholderText().isEmpty(),
                      QStringLiteral("Patterns, compare: %1 change row(s), title '%2', placeholder '%3'")
                          .arg(p->changeRowCount()).arg(p->compareTitle(), p->placeholderText()));
                if (auto* status = panel->findChild<QLabel*>(QStringLiteral("patternsStatus")))
                    status->setText(QStringLiteral("patterns"));
                return panel;
            });
        }
        // Секция Values дока Log Fields (F-20): отметка поля, полоски доли и
        // приглушённые служебные строки — из палитры при отрисовке.
        doc->model->setAvailableFields(doc->layout.columns);
        checkRepaintsOnThemeChange("Field values", [doc]() -> std::unique_ptr<QWidget> {
            auto panel = std::make_unique<FieldValuesPanel>();
            panel->setAttribute(Qt::WA_ShowWithoutActivating);
            panel->resize(360, 260);
            panel->move(300, 300);
            panel->show();   // скрытая секция не считает
            panel->setModel(doc->model.get());
            panel->setField(2, QStringLiteral("Level"));
            FieldValuesPanel* p = panel.get();
            testdocs::waitFor([p]() { return p->hasResult() && !p->isComputing(); }, 30000);
            return panel;
        });
        checkRepaintsOnThemeChange("Field values, no field", []() -> std::unique_ptr<QWidget> {
            return std::make_unique<FieldValuesPanel>();
        });
        // Полоска доли читается (приёмка F-20): заливка без дорожки, контраст
        // к фону ячейки не меньше 3:1, закрашенная ширина — доля записей
        // значения от ширины колонки, у меньшего числа — меньше. Обе темы.
        // Потоки C ×5, A ×3, B ×1: доли 5/9, 1/3 и 1/9.
        QString shares;
        const char* threads[] = {"C", "A", "C", "B", "C", "A", "C", "A", "C"};
        for (int i = 0; i < 9; ++i)
            shares += QStringLiteral("2026-03-05 10:00:%1.000 [%2] INFO - row %3\n")
                          .arg(i, 2, 10, QLatin1Char('0')).arg(QLatin1String(threads[i])).arg(i);
        const QString sharesPath = testdocs::writeFile(dir, QStringLiteral("value-shares.log"), shares.toUtf8());
        auto sharesDoc = std::make_shared<testdocs::Document>(
            testdocs::buildResident({sharesPath}, testdocs::buildSchema()));
        sharesDoc->model->setAvailableFields(sharesDoc->layout.columns);
        for (const ThemeMode mode : {ThemeMode::Light, ThemeMode::Dark}) {
            const char* themeName = mode == ThemeMode::Dark ? "dark" : "light";
            AppSettings::instance().setThemeMode(mode);
            testdocs::pump(40);
            FieldValuesPanel panel;
            panel.setAttribute(Qt::WA_ShowWithoutActivating);
            panel.resize(360, 260);
            panel.move(300, 300);
            panel.show();
            panel.setModel(sharesDoc->model.get());
            panel.setField(1, QStringLiteral("Thread"));
            testdocs::waitFor([&panel]() { return panel.hasResult() && !panel.isComputing(); }, 30000);
            testdocs::pump(20);
            CHECK(panel.rowCount() == 3 && panel.valueAt(1) == QStringLiteral("A") && panel.countAt(1) == 3,
                  QStringLiteral("Field values, %1: threads C, A, B (%2 rows, second '%3' x%4)")
                      .arg(QLatin1String(themeName)).arg(panel.rowCount()).arg(panel.valueAt(1)).arg(panel.countAt(1)));
            auto* view = panel.findChild<QTreeView*>(QStringLiteral("fieldValuesView"));
            const QPalette palette = view ? view->palette() : panel.palette();
            const QColor bar = FieldValuesPanel::shareBarColor(palette);
            const double contrast = AppTheme::contrastRatio(bar, palette.color(QPalette::Base));
            CHECK(contrast >= FieldValuesPanel::kShareContrast,
                  QStringLiteral("Field values, %1: share bar %2 on %3 — contrast %4 (want >= 3)")
                      .arg(QLatin1String(themeName), bar.name(), palette.color(QPalette::Base).name())
                      .arg(contrast, 0, 'f', 2));
            const qint64 records = panel.result().records;
            int lastValue = -1;
            for (int r = 0; r < panel.rowCount(); ++r)
                if (panel.rowKind(r) == FieldValuesPanel::RowKind::Value)
                    lastValue = r;
            CHECK(view && records > 0 && lastValue > 0 && panel.countAt(lastValue) < panel.countAt(0),
                  QStringLiteral("Field values, %1: two values with different counts (%2 rows)")
                      .arg(QLatin1String(themeName)).arg(panel.rowCount()));
            if (!view || records <= 0 || lastValue <= 0)
                continue;
            const QImage image = panel.grab().toImage();
            const auto painted = [&](int row, int* columnWidth) {
                const QRect cell = view->visualRect(view->model()->index(row, 2));
                const QPoint origin = view->viewport()->mapTo(&panel, cell.topLeft());
                *columnWidth = cell.width();
                const int y = origin.y() + cell.height() / 2;
                int n = 0;
                for (int x = origin.x(); x < origin.x() + cell.width(); ++x) {
                    if (x < 0 || x >= image.width() || y < 0 || y >= image.height())
                        continue;
                    const QColor c = image.pixelColor(x, y);
                    if (qAbs(c.red() - bar.red()) <= 6 && qAbs(c.green() - bar.green()) <= 6
                        && qAbs(c.blue() - bar.blue()) <= 6)
                        ++n;
                }
                return n;
            };
            int width0 = 0, widthLast = 0;
            const int top = painted(1, &width0);   // A — треть записей
            const int low = painted(lastValue, &widthLast);
            const int area = width0 - 6;   // поля полоски — по 3 px
            const double share0 = double(panel.countAt(1)) / double(records);
            const double shareLast = double(panel.countAt(lastValue)) / double(records);
            CHECK(qAbs(top - int(share0 * area + 0.5)) <= 2,
                  QStringLiteral("Field values, %1: value A, %2 of %3 records, paints %4 of %5 px (want %6)")
                      .arg(QLatin1String(themeName)).arg(panel.countAt(1)).arg(records).arg(top).arg(area)
                      .arg(share0 * area, 0, 'f', 1));
            CHECK(qAbs(low - int(shareLast * area + 0.5)) <= 2 && low < top,
                  QStringLiteral("Field values, %1: smaller value %2 paints %3 px (want %4, less than %5)")
                      .arg(QLatin1String(themeName)).arg(panel.countAt(lastValue)).arg(low)
                      .arg(shareLast * area, 0, 'f', 1).arg(top));
        }
        // Окно «Find a Schema» (F-17, шаг 5): варианты посчитаны, таблица образцов.
        checkRepaintsOnThemeChange("Find a Schema", [doc]() -> std::unique_ptr<QWidget> {
            auto window = std::make_unique<SchemaCandidatesWindow>(nullptr);
            window->setSourceModel(doc->model.get(), nullptr);
            SchemaCandidates* candidates = window->candidates();
            testdocs::waitFor([candidates]() { return !candidates->isComputing(); }, 30000);
            return window;
        });
        // Редактор схем (F-17, шаг 9): вкладка-источник, таблица образцов,
        // не подошедшие строки и покрытие файла посчитаны.
        auto schemas = std::make_shared<FieldSchemaController>();
        auto tab = std::make_shared<LogViewWidget>();
        tab->addLogFile(pa);
        testdocs::waitFor([tab]() { return !tab->isLoading() && tab->model()->rowCount() > 0; }, 30000);
        checkRepaintsOnThemeChange("Schema editor", [schemas, tab]() -> std::unique_ptr<QWidget> {
            auto window = std::make_unique<SchemaEditorWindow>(schemas.get());
            SchemaFit::Budget noLimit;
            noLimit.maxMs = 0;
            window->setFitBudget(noLimit);
            window->setView(tab.get());
            window->newFromTemplate(QStringLiteral("{Timestamp:time} [{Thread}] {Level:level} {?- ?}{Message}"),
                                    QStringLiteral("Fixture"));
            SchemaEditorWindow* w = window.get();
            testdocs::waitFor([w]() { return !w->isComputing() && w->fileFitReady(); }, 30000);
            // Графическая правка (U-28): выбранное поле — рамка блока, участки
            // строк гуще, карточка с именем, «где кончается» и значениями.
            w->selectColumn(2);
            testdocs::waitFor([w]() { return !w->isComputing() && w->fileFitReady() && w->endOptionsReady(); },
                              30000);
            return window;
        });
        // Страница «разбить поле на два» (U-28): пункты, поле своего
        // разделителя, пример; и текст между полями.
        checkRepaintsOnThemeChange("Schema editor: split", [schemas, tab]() -> std::unique_ptr<QWidget> {
            auto window = std::make_unique<SchemaEditorWindow>(schemas.get());
            SchemaFit::Budget noLimit;
            noLimit.maxMs = 0;
            window->setFitBudget(noLimit);
            window->setView(tab.get());
            window->newFromTemplate(QStringLiteral("{Timestamp:time} [{Thread}] {Level:level} {?- ?}{Message}"),
                                    QStringLiteral("Fixture"));
            SchemaEditorWindow* w = window.get();
            testdocs::waitFor([w]() { return !w->isComputing() && w->fileFitReady(); }, 30000);
            w->beginSplit(3);
            testdocs::waitFor([w]() { return !w->isComputing() && w->fileFitReady() && w->splitOptionsReady(); },
                              30000);
            return window;
        });
        checkRepaintsOnThemeChange("Schema editor: text between fields", [schemas, tab]() -> std::unique_ptr<QWidget> {
            auto window = std::make_unique<SchemaEditorWindow>(schemas.get());
            SchemaFit::Budget noLimit;
            noLimit.maxMs = 0;
            window->setFitBudget(noLimit);
            window->setView(tab.get());
            window->newFromTemplate(QStringLiteral("{Timestamp:time} [{Thread}] {Level:level} {?- ?}{Message}"),
                                    QStringLiteral("Fixture"));
            SchemaEditorWindow* w = window.get();
            testdocs::waitFor([w]() { return !w->isComputing() && w->fileFitReady(); }, 30000);
            const QVector<SchemaEdit::Piece> pieces =
                SchemaEdit::piecesOf(LineTemplate(w->templateText()));
            for (int i = 0; i < pieces.size(); ++i) {
                if (pieces[i].type == LineTemplateElement::Type::Literal) {
                    w->selectLiteral(i);
                    break;
                }
            }
            testdocs::waitFor([w]() { return !w->isComputing() && w->fileFitReady(); }, 30000);
            return window;
        });
    }

    // Список полей дока Log Fields (U-31): цвет поля, значения выбранной
    // строки и подсказка — из палитры при отрисовке.
    checkRepaintsOnThemeChange("Log Fields list", []() -> std::unique_ptr<QWidget> {
        auto list = std::make_unique<LogFieldsList>();
        list->setFields({QStringLiteral("Timestamp"), QStringLiteral("Level"), QStringLiteral("Component"),
                         QStringLiteral("Message")});
        list->setChecked({QStringLiteral("Level"), QStringLiteral("Message")});
        list->setValues({QStringLiteral("2026-11-18 09:00:02"), QStringLiteral("ERROR"), QStringLiteral("Payment Gateway"),
                         QStringLiteral("connection refused after 3 retries, giving up on the request")},
                        true);
        return list;
    });
    checkRepaintsOnThemeChange("Log Fields list, no line", []() -> std::unique_ptr<QWidget> {
        auto list = std::make_unique<LogFieldsList>();
        list->setFields({QStringLiteral("Timestamp"), QStringLiteral("Level")});
        list->setCheckable(false);
        list->setValues({}, false);
        return list;
    });

    checkRepaintsOnThemeChange("Statistics placeholder", []() -> std::unique_ptr<QWidget> {
        return std::make_unique<StatisticsPanel>();
    });

    checkRepaintsOnThemeChange("Directory scanner", []() -> std::unique_ptr<QWidget> {
        return std::make_unique<DirectoryScannerPanel>();
    });

    checkRepaintsOnThemeChange("Welcome screen", []() -> std::unique_ptr<QWidget> {
        auto welcome = std::make_unique<WelcomeWidget>();
        welcome->setRecentFiles({QStringLiteral("/var/log/app/server.log"),
                                 QStringLiteral("/var/log/app/worker.log")});
        return welcome;
    });

    // Тулбар Filters и надпись «все строки скрыты» (U-46): чипы с акцентом,
    // нейтральный, приглушённые. Подсветку панели (PanelFlash, 1,2 с) не
    // сравниваем: под санитайзером она могла бы погаснуть между снимками.
    const auto busy = []() {
        FilterSummary s = FilterSummary::of(nullptr);
        s.shown = 5000;
        s.total = 116384;
        for (FilterSummary::Kind k : {FilterSummary::Kind::Levels, FilterSummary::Kind::Text,
                                      FilterSummary::Kind::Fields, FilterSummary::Kind::Markers}) {
            FilterSummary::Chip& c = s.chips[int(k)];
            c.active = true;
            c.value = QStringLiteral("2");
            c.count = 2;
        }
        s.chips[int(FilterSummary::Kind::Levels)].hidesLines = true;
        s.chips[int(FilterSummary::Kind::Text)].hidesLines = true;
        s.chips[int(FilterSummary::Kind::Fields)].hidesText = true;
        return s;
    };
    checkRepaintsOnThemeChange("Filters toolbar chips", [busy]() -> std::unique_ptr<QWidget> {
        auto box = std::make_unique<QWidget>();
        auto* layout = new QVBoxLayout(box.get());
        auto* loud = new FilterChipStrip(FilterChipStrip::Mode::Toolbar, box.get());
        loud->setSummary(busy());
        layout->addWidget(loud);
        auto* calm = new FilterChipStrip(FilterChipStrip::Mode::Toolbar, box.get());
        FilterSummary quiet = FilterSummary::of(nullptr);
        quiet.shown = quiet.total = 42;
        calm->setSummary(quiet);
        layout->addWidget(calm);
        layout->addStretch(1);
        return box;
    });
    checkRepaintsOnThemeChange("All lines hidden notice", [busy]() -> std::unique_ptr<QWidget> {
        auto list = std::make_unique<QListView>();
        auto* notice = new FilterEmptyNotice(list.get());
        FilterSummary s = busy();
        s.shown = 0;
        notice->setSummary(s);
        notice->show();
        return list;
    });

    // Кнопки уровней с числами (U-48): активная и неактивная, с записями и
    // без (приглушённая). Окно перекрашивает их на PaletteChange тем же
    // LevelButtons::dress — после смены темы как созданные в новой.
    checkRepaintsOnThemeChange("Level buttons with counts", []() -> std::unique_ptr<QWidget> {
        return std::make_unique<LevelBar>();
    });

    checkRepaintsOnThemeChange("Empty card list", []() -> std::unique_ptr<QWidget> {
        auto list = std::make_unique<CardListArea>();
        list->setEmptyText(QStringLiteral("Nothing here yet"));
        list->cardsChanged();
        return list;
    });
}

// ---------------------------------------------------------------------------
// MutedLabel внутри QSplitter (U-27): подпись в половине сплиттера, прямо
// в нём и во вложенном сплиттере после смены темы выглядит как созданная
// сразу в новой теме. Раскладка — как у окна «Find a Schema» до обхода
// ролью палитры: в нём эти подписи оставались цветом прежней темы. Падала
// и подпись прямо в окне: причина не в сплиттере, а в палитре окна верхнего
// уровня, приходящей posted-событием (ColorSchemeController::
// repolishStyledWidgets).
// ---------------------------------------------------------------------------
static void checkMutedLabelInSplitter()
{
    ColorSchemeController controller;
    checkRepaintsOnThemeChange("MutedLabel in QSplitter", []() -> std::unique_ptr<QWidget> {
        auto window = std::make_unique<QWidget>();
        auto* root = new QVBoxLayout(window.get());
        auto* outside = new MutedLabel(QStringLiteral("Outside the splitter"), window.get());
        outside->setObjectName(QStringLiteral("outsideLabel"));
        root->addWidget(outside);

        auto* splitter = new QSplitter(Qt::Horizontal, window.get());
        root->addWidget(splitter, 1);

        auto* left = new QWidget(splitter);
        auto* leftLayout = new QVBoxLayout(left);
        leftLayout->setContentsMargins(0, 0, 0, 0);
        auto* inPane = new MutedLabel(QStringLiteral("In a pane of the splitter"), left);
        inPane->setObjectName(QStringLiteral("paneLabel"));
        inPane->setWordWrap(true);
        inPane->setTextInteractionFlags(Qt::TextSelectableByMouse);
        leftLayout->addWidget(inPane);
        leftLayout->addStretch(1);

        auto* direct = new MutedLabel(QStringLiteral("Directly in the splitter"), splitter);
        direct->setObjectName(QStringLiteral("directLabel"));

        auto* nested = new QSplitter(Qt::Vertical, splitter);
        auto* deep = new MutedLabel(QStringLiteral("In a nested splitter"), nested);
        deep->setObjectName(QStringLiteral("nestedLabel"));
        auto* later = new QWidget();
        auto* laterLayout = new QVBoxLayout(later);
        auto* added = new MutedLabel(QStringLiteral("Added with addWidget"), later);
        added->setObjectName(QStringLiteral("addedLabel"));
        laterLayout->addWidget(added);
        nested->addWidget(later);
        return window;
    });
}

// Фон поля быстрого поиска «не найдено» считается из палитры на момент
// вызова — MainWindow пересчитывает его на PaletteChange.
static void checkNotFoundColour()
{
    const QColor error = AppTheme::instance().logError;
    const QColor onLight = AppTheme::searchNotFoundBackground(ColorSchemeController::lightPalette());
    const QColor onDark = AppTheme::searchNotFoundBackground(ColorSchemeController::darkPalette());
    CHECK(onLight.lightness() > 128, "not-found tint on the light theme is light");
    CHECK(onDark.lightness() < 128, "not-found tint on the dark theme is dark");
    CHECK(onLight == CardFrame::mixedColor(error, QColor(Qt::white), 0.72), "light value unchanged");
    CHECK(onDark == CardFrame::mixedColor(error, QColor(0x1e, 0x1e, 0x1e), 0.72), "dark value unchanged");
}

// ---------------------------------------------------------------------------
// Отметка активности на ярлыке (U-50): точка цветом уровня Error или акцента
// палитры, ширина вкладки от неё не меняется; после смены темы — как
// созданная в новой.
// ---------------------------------------------------------------------------
static std::unique_ptr<QWidget> markedTabs()
{
    auto tabs = std::make_unique<LogTabWidget>();
    tabs->addTab(new QWidget, QStringLiteral("app.log"));
    tabs->addTab(new QWidget, QStringLiteral("worker.log"));
    tabs->addTab(new QWidget, QStringLiteral("db.log"));
    tabs->addTab(new QWidget, QStringLiteral("live.log"));
    // Значок вкладки — как у авто-обновления (16 px).
    QPixmap icon(16, 16);
    icon.fill(Qt::darkCyan);
    tabs->setTabIcon(3, QIcon(icon));
    tabs->logTabBar()->setTabActivity(1, LogTabBar::Activity::Errors);
    tabs->logTabBar()->setTabActivity(2, LogTabBar::Activity::Lines);
    tabs->logTabBar()->setTabActivity(3, LogTabBar::Activity::Errors);
    return tabs;
}

// Геометрия и вид точки вкладки index по условиям, а не по числам одного
// шрифта: внутри ярлыка, не на тексте и не на значке, по центру строки
// текста, диаметр не меньше 7 px, цветом точки закрашено не меньше 60 %
// площади круга.
static void checkTabMarkShape(LogTabBar* bar, const QImage& image, int index, const QString& what)
{
    const QRect mark = bar->activityMarkRect(index);
    const QRect tab = bar->tabRect(index);
    const QRect text = bar->tabTextRect(index);
    const QRect icon = bar->tabIconRect(index);
    const QString geometry = QStringLiteral("mark %1,%2 %3x%4, tab %5,%6 %7x%8, text %9,%10 %11x%12, icon %13,%14 %15x%16")
        .arg(mark.x()).arg(mark.y()).arg(mark.width()).arg(mark.height())
        .arg(tab.x()).arg(tab.y()).arg(tab.width()).arg(tab.height())
        .arg(text.x()).arg(text.y()).arg(text.width()).arg(text.height())
        .arg(icon.x()).arg(icon.y()).arg(icon.width()).arg(icon.height());
    CHECK(!mark.isEmpty() && tab.contains(mark), QStringLiteral("tab mark, %1: inside the tab (%2)").arg(what, geometry));
    CHECK(!mark.intersects(text), QStringLiteral("tab mark, %1: not on the text (%2)").arg(what, geometry));
    CHECK(icon.isEmpty() || !mark.intersects(icon), QStringLiteral("tab mark, %1: not on the icon (%2)").arg(what, geometry));
    CHECK(qAbs(mark.center().y() - text.center().y()) <= 1,
          QStringLiteral("tab mark, %1: centred on the text line (%2)").arg(what, geometry));
    CHECK(mark.width() >= 7 && mark.height() == mark.width(),
          QStringLiteral("tab mark, %1: diameter at least 7 px (%2)").arg(what, geometry));
    // Поле слева — от края до значка или текста; точка по его центру.
    const int contentLeft = icon.isEmpty() ? text.left() : icon.left();
    const int leftGap = mark.left() - tab.left();
    const int rightGap = contentLeft - (mark.right() + 1);
    CHECK(leftGap >= 1 && rightGap >= 1 && qAbs(leftGap - rightGap) <= 1,
          QStringLiteral("tab mark, %1: centred in the left margin, gaps %2 and %3 (%4)")
              .arg(what).arg(leftGap).arg(rightGap).arg(geometry));
    const QColor colour = bar->activityColor(bar->tabActivity(index));
    int painted = 0;
    for (int y = mark.top(); y <= mark.bottom(); ++y) {
        for (int x = mark.left(); x <= mark.right(); ++x) {
            const QColor c = image.pixelColor(x, y);
            if (qAbs(c.red() - colour.red()) <= 24 && qAbs(c.green() - colour.green()) <= 24
                && qAbs(c.blue() - colour.blue()) <= 24)
                ++painted;
        }
    }
    const double circle = 3.14159265 * mark.width() * mark.width() / 4.0;
    CHECK(painted >= 0.6 * circle,
          QStringLiteral("tab mark, %1: %2 px of the mark colour, circle %3 px (%4)")
              .arg(what).arg(painted).arg(circle, 0, 'f', 1).arg(geometry));
}

static void checkTabActivityMarks()
{
    ColorSchemeController controller;
    AppSettings& s = AppSettings::instance();
    for (const ThemeMode mode : {ThemeMode::Light, ThemeMode::Dark}) {
        s.setThemeMode(mode);
        testdocs::pump(20);
        std::unique_ptr<QWidget> w = shown(markedTabs);
        auto* tabs = static_cast<LogTabWidget*>(w.get());
        LogTabBar* bar = tabs->logTabBar();
        const QString theme = mode == ThemeMode::Dark ? QStringLiteral("dark") : QStringLiteral("light");
        const int widthBefore = bar->tabRect(1).width();
        bar->setTabActivity(1, LogTabBar::Activity::None);
        CHECK(bar->tabRect(1).width() == widthBefore && bar->activityMarkRect(1).isEmpty(),
              QStringLiteral("tab mark, %1: the mark does not change the tab width (%2 vs %3)")
                  .arg(theme).arg(bar->tabRect(1).width()).arg(widthBefore));
        bar->setTabActivity(1, LogTabBar::Activity::Errors);
        testdocs::pump(20);
        const QImage image = bar->grab().toImage().convertToFormat(QImage::Format_RGB32);
        CHECK(bar->activityColor(LogTabBar::Activity::Errors) == AppTheme::instance().logError,
              QStringLiteral("tab mark, %1: errors use the Error level colour").arg(theme));
        CHECK(bar->activityColor(LogTabBar::Activity::Lines) == bar->palette().color(QPalette::Highlight),
              QStringLiteral("tab mark, %1: new lines use the accent").arg(theme));
        CHECK(bar->tabIconRect(1).isEmpty() && !bar->tabIconRect(3).isEmpty(),
              QStringLiteral("tab mark, %1: only the last tab has an icon").arg(theme));
        checkTabMarkShape(bar, image, 1, theme + QStringLiteral(" error dot"));
        checkTabMarkShape(bar, image, 2, theme + QStringLiteral(" calm dot"));
        checkTabMarkShape(bar, image, 3, theme + QStringLiteral(" error dot beside the icon"));
        CHECK(bar->activityMarkRect(0).isEmpty(), QStringLiteral("tab mark, %1: no mark, no dot").arg(theme));
    }
    checkRepaintsOnThemeChange("Tab activity marks", markedTabs);
}

// ---------------------------------------------------------------------------
// Таймлайн слитой вкладки (U-45): верхний график — части по файлам цветами
// легенды (AppTheme::fileColor), у одного файла и в режиме меток Hidden —
// одна серия; файл, скрытый фильтром по файлу, не рисуется; плашка колонки
// называет файлы; после смены темы — как созданный в новой.
// ---------------------------------------------------------------------------
static int pixelsOfColor(const QImage& image, const QColor& color)
{
    const QRgb want = color.rgb();
    int n = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            n += image.pixel(x, y) == want ? 1 : 0;
    return n;
}

// Действия со столбиком (U-53): двойной щелчок и «Show Only This Interval» —
// фильтр времени границами корзины под курсором (запись ровно на границе
// следующей корзины в фильтр не попадает), «Copy Interval» — текст плашки,
// «Reset Time Filter» — только при фильтре; вне графика и без данных
// пункты интервала недоступны; Esc и правая кнопка отменяют протяжку.
static void checkTimelineBarActions(TimelineHistogramWidget& timeline, LogModel* model,
                                    const std::function<void()>& settled)
{
    const TimeBins::Grid grid = timeline.grid();
    QVector<QPair<QDateTime, QDateTime>> ranges;
    int clicks = 0;
    const QMetaObject::Connection c1 = QObject::connect(
        &timeline, &TimelineHistogramWidget::timeRangeSelected,
        [&](const QDateTime& from, const QDateTime& to) { ranges.append({ from, to }); });
    const QMetaObject::Connection c2 = QObject::connect(
        &timeline, &TimelineHistogramWidget::timeClicked, [&](const QDateTime&, bool) { ++clicks; });

    // Корзина с записью alpha (метки :00 — начало корзины; beta в :30 — начало
    // следующей): одна запись в корзине, одна — ровно на её правой границе.
    int bin = -1;
    for (int b = 0; b < grid.count && bin < 0; ++b) {
        const QDateTime start = QDateTime::fromMSecsSinceEpoch(grid.binStartMs(b));
        if (start.time().second() == 0
            && timeline.hoverText(timeline.binRect(b).center().x() - 8).value(0).endsWith(QStringLiteral("· 1 entry"))
            && b > 0 && b + 2 < grid.count)
            bin = b;
    }
    CHECK(bin >= 0, QStringLiteral("timeline actions: no :00 bin with one entry"));
    if (bin < 0)
        return;
    const QRect r = timeline.binRect(bin);
    const QPoint at(r.center().x(), r.top() + 4);
    const QString interval = timeline.hoverText(at.x() - 8).value(0).section(QStringLiteral(" · "), 0, 0);
    const qint64 binFrom = grid.binStartMs(bin);
    const qint64 binTo = binFrom + grid.stepMs - 1;
    const auto hhmm = [](qint64 ms) {
        return QDateTime::fromMSecsSinceEpoch(ms).toString(QStringLiteral("HH:mm:ss.zzz"));
    };

    // Двойной щелчок по верхней дорожке, затем по нижней (дорожка ошибок).
    for (const QPoint p : { at, QPoint(r.center().x(), r.bottom() - 2) }) {
        ranges.clear();
        clicks = 0;
        // Как от оконной системы: щелчок, затем нажатие-двойной щелчок
        // (QTest::mouseDClick шлёт нажатие и MouseButtonDblClick без
        // отпускания между ними).
        QTest::mouseClick(&timeline, Qt::LeftButton, {}, p);
        QTest::mouseDClick(&timeline, Qt::LeftButton, {}, p);
        CHECK(ranges.size() == 1 && ranges[0].first.toMSecsSinceEpoch() == binFrom
                  && ranges[0].second.toMSecsSinceEpoch() == binTo,
              QStringLiteral("timeline actions: double click at (%1, %2) gave %3 range(s) %4 – %5, expected the bin %6 – %7")
                  .arg(p.x()).arg(p.y()).arg(ranges.size())
                  .arg(ranges.isEmpty() ? QString() : hhmm(ranges[0].first.toMSecsSinceEpoch()),
                       ranges.isEmpty() ? QString() : hhmm(ranges[0].second.toMSecsSinceEpoch()),
                       hhmm(binFrom), hhmm(binTo)));
        CHECK(clicks == 1, QStringLiteral("timeline actions: the double click made %1 jump(s), expected the first click's one")
                               .arg(clicks));
        CHECK(timeline.binAtColumn(p.x() - 8) == bin, QStringLiteral("timeline actions: the bin under the cursor"));
    }
    CHECK(!timeline.isDragging(),
          QStringLiteral("timeline actions: a double click leaves a drag"));

    // Меню без фильтра: интервал доступен, Reset — нет.
    {
        std::unique_ptr<QMenu> menu(timeline.createContextMenu(at));
        auto* show = menu->findChild<QAction*>(QStringLiteral("timelineShowInterval"));
        auto* copy = menu->findChild<QAction*>(QStringLiteral("timelineCopyInterval"));
        auto* reset = menu->findChild<QAction*>(QStringLiteral("timelineResetTimeFilter"));
        auto* compare = menu->findChild<QAction*>(QStringLiteral("timelineCompareInterval"));
        auto* compareFilter = menu->findChild<QAction*>(QStringLiteral("timelineCompareFilter"));
        auto* q5 = menu->findChild<QAction*>(QStringLiteral("timelineQuickLast5m"));
        auto* q15 = menu->findChild<QAction*>(QStringLiteral("timelineQuickLast15m"));
        auto* q1h = menu->findChild<QAction*>(QStringLiteral("timelineQuickLast1h"));
        auto* q24h = menu->findChild<QAction*>(QStringLiteral("timelineQuickLast24h"));
        CHECK(show && copy && reset && compare && compareFilter && q5 && q15 && q1h && q24h,
              QStringLiteral("timeline menu: all nine actions"));
        if (show && copy && reset && compare && compareFilter && q5 && q15 && q1h && q24h) {
            const QList<QAction*> order = menu->actions();
            CHECK(order.size() == 12 && order[0] == show && order[1] == copy && order[2]->isSeparator()
                      && order[3] == compare && order[4] == compareFilter && order[5]->isSeparator()
                      && order[6] == q5 && order[7] == q15 && order[8] == q1h && order[9] == q24h
                      && order[10]->isSeparator() && order[11] == reset,
                  QStringLiteral("timeline menu: order Show, Copy, —, Compare, Compare Filter, —, Quick 4, —, Reset"));
            CHECK(show->isEnabled() && copy->isEnabled() && !reset->isEnabled() && compare->isEnabled()
                      && !compareFilter->isEnabled() && q5->isEnabled() && q15->isEnabled()
                      && q1h->isEnabled() && q24h->isEnabled(),
                  QStringLiteral("timeline menu without a time filter: show %1, copy %2, reset %3, compare %4/%5, quick %6")
                      .arg(show->isEnabled()).arg(copy->isEnabled()).arg(reset->isEnabled())
                      .arg(compare->isEnabled()).arg(compareFilter->isEnabled()).arg(q15->isEnabled()));
            QVector<QPair<QDateTime, QDateTime>> quickRanges;
            QObject::connect(&timeline, &TimelineHistogramWidget::quickRangeRequested, menu.get(),
                             [&](const QDateTime& from, const QDateTime& to) { quickRanges.append({from, to}); });
            q15->trigger();
            const auto expected15m = GoToLocation::lastTimeWindow(model->fullTimeRange(), 15LL * 60 * 1000);
            CHECK(quickRanges.size() == 1 && quickRanges[0].first == expected15m.first
                      && quickRanges[0].second == expected15m.second,
                  QStringLiteral("timeline menu: Last 15 min emits exact quickRangeRequested"));
            // F-24: сравнение корзины — её границы.
            QVector<QPair<QDateTime, QDateTime>> compared;
            QObject::connect(&timeline, &TimelineHistogramWidget::compareRequested, menu.get(),
                             [&](const QDateTime& from, const QDateTime& to) { compared.append({from, to}); });
            compare->trigger();
            CHECK(compare->text().contains(interval) && compared.size() == 1
                      && compared[0].first.toMSecsSinceEpoch() == binFrom
                      && compared[0].second.toMSecsSinceEpoch() == binTo,
                  QStringLiteral("timeline menu: Compare with Previous Interval — the bin's range («%1»)")
                      .arg(compare->text()));
            CHECK(show->text().contains(interval) && reset->text() == QStringLiteral("Reset Time Filter"),
                  QStringLiteral("timeline menu texts «%1», «%2»; interval «%3»").arg(show->text(), reset->text(), interval));
            QGuiApplication::clipboard()->clear();
            copy->trigger();
            CHECK(QGuiApplication::clipboard()->text() == interval,
                  QStringLiteral("timeline menu: copied «%1», expected «%2»")
                      .arg(QGuiApplication::clipboard()->text(), interval));
            ranges.clear();
            show->trigger();
            CHECK(ranges.size() == 1 && ranges[0].first.toMSecsSinceEpoch() == binFrom
                      && ranges[0].second.toMSecsSinceEpoch() == binTo,
                  QStringLiteral("timeline menu: Show Only This Interval — the bin's range"));
        }
    }

    // Фильтр границами корзины: ровно запись корзины, запись на границе
    // следующей (beta в :30) — нет.
    if (!ranges.isEmpty()) {
        model->setTimeRangeFilter(ranges[0].first, ranges[0].second);
        settled();
        const auto entry = model->rowCount() == 1 ? model->entryAt(0) : nullptr;
        CHECK(entry && entry->timestampMs() == binFrom,
              QStringLiteral("timeline actions: the bin filter shows %1 row(s), expected only the entry at the bin start")
                  .arg(model->rowCount()));
        std::unique_ptr<QMenu> menu(timeline.createContextMenu(at));
        auto* reset = menu->findChild<QAction*>(QStringLiteral("timelineResetTimeFilter"));
        int resets = 0;
        QObject::connect(&timeline, &TimelineHistogramWidget::resetRequested, menu.get(), [&]() { ++resets; });
        CHECK(reset && reset->isEnabled(), QStringLiteral("timeline menu: Reset with a time filter"));
        // F-24: сравнение фильтра времени — его границы.
        auto* compareFilter = menu->findChild<QAction*>(QStringLiteral("timelineCompareFilter"));
        QVector<QPair<QDateTime, QDateTime>> compared;
        QObject::connect(&timeline, &TimelineHistogramWidget::compareRequested, menu.get(),
                         [&](const QDateTime& from, const QDateTime& to) { compared.append({from, to}); });
        if (compareFilter)
            compareFilter->trigger();
        CHECK(compareFilter && compareFilter->isEnabled() && compared.size() == 1
                  && compared[0].first == ranges[0].first && compared[0].second == ranges[0].second,
              QStringLiteral("timeline menu: Compare Time Filter — the filter's range"));
        if (reset)
            reset->trigger();
        CHECK(resets == 1, QStringLiteral("timeline menu: Reset asks for the reset"));
        model->setTimeRangeFilter(QDateTime(), QDateTime());
        settled();
    }

    // Вне графика (поле слева, ось) — пункты интервала недоступны.
    for (const QPoint p : { QPoint(2, at.y()), QPoint(at.x(), timeline.height() - 2) }) {
        std::unique_ptr<QMenu> menu(timeline.createContextMenu(p));
        auto* show = menu->findChild<QAction*>(QStringLiteral("timelineShowInterval"));
        auto* copy = menu->findChild<QAction*>(QStringLiteral("timelineCopyInterval"));
        CHECK(show && copy && !show->isEnabled() && !copy->isEnabled(),
              QStringLiteral("timeline menu outside the plot at (%1, %2): interval actions enabled")
                  .arg(p.x()).arg(p.y()));
    }
    // Без модели — тоже, и Reset недоступен.
    {
        TimelineHistogramWidget empty;
        empty.resize(520, 160);
        std::unique_ptr<QMenu> menu(empty.createContextMenu(at));
        const QList<QAction*> actions = menu->actions();
        bool anyEnabled = false;
        for (QAction* a : actions)
            anyEnabled = anyEnabled || (!a->isSeparator() && a->isEnabled());
        CHECK(actions.size() == 12 && !anyEnabled, QStringLiteral("timeline menu without a model has enabled actions"));
    }

    // Esc во время протяжки: фильтр не меняется, выделение исчезает.
    const auto send = [&](QEvent::Type type, const QPoint& p, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent e(type, QPointF(p), timeline.mapToGlobal(QPointF(p)), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(&timeline, &e);
    };
    QEvent leave(QEvent::Leave);
    QCoreApplication::sendEvent(&timeline, &leave);
    const QImage before = grabOf(timeline);
    ranges.clear();
    clicks = 0;
    send(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, at + QPoint(60, 0), Qt::NoButton, Qt::LeftButton);
    CHECK(timeline.isDragging(), QStringLiteral("timeline actions: the drag did not start"));
    const QImage dragged = grabOf(timeline);
    // Клавиатура — у другого виджета (фокус у лога, а не у графика).
    QLineEdit elsewhere;
    QTest::keyClick(&elsewhere, Qt::Key_Escape);
    CHECK(!timeline.isDragging(), QStringLiteral("timeline actions: Esc leaves the drag"));
    send(QEvent::MouseMove, at + QPoint(80, 0), Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, at + QPoint(80, 0), Qt::LeftButton, Qt::NoButton);
    QCoreApplication::sendEvent(&timeline, &leave);
    QString where;
    CHECK(differingPixels(dragged, before, &where) > 0, QStringLiteral("timeline actions: the drag is not drawn"));
    CHECK(differingPixels(grabOf(timeline), before, &where) == 0,
          QStringLiteral("timeline actions: the selection stays after Esc: ") + where);
    CHECK(ranges.isEmpty() && clicks == 0,
          QStringLiteral("timeline actions: after Esc the release sent %1 range(s), %2 click(s)").arg(ranges.size()).arg(clicks));

    // Правая кнопка по-прежнему отменяет протяжку; следующая протяжка работает.
    send(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, at + QPoint(60, 0), Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonPress, at + QPoint(60, 0), Qt::RightButton, Qt::LeftButton | Qt::RightButton);
    send(QEvent::MouseButtonRelease, at + QPoint(60, 0), Qt::LeftButton, Qt::RightButton);
    CHECK(ranges.isEmpty() && !timeline.isDragging(),
          QStringLiteral("timeline actions: the right button no longer cancels a drag"));
    send(QEvent::MouseButtonRelease, at + QPoint(60, 0), Qt::RightButton, Qt::NoButton);
    QContextMenuEvent swallowed(QContextMenuEvent::Mouse, at + QPoint(60, 0));
    QCoreApplication::sendEvent(&timeline, &swallowed); // подавлено — меню не показывается
    send(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, at + QPoint(60, 0), Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, at + QPoint(60, 0), Qt::LeftButton, Qt::NoButton);
    CHECK(ranges.size() == 1,
          QStringLiteral("timeline actions: a drag after Esc sent %1 range(s)").arg(ranges.size()));
    QCoreApplication::sendEvent(&timeline, &leave);

    QObject::disconnect(c1);
    QObject::disconnect(c2);
    settled();
}

static void checkTimelineFileColors(const QDir& dir)
{
    ColorSchemeController controller;
    AppSettings& s = AppSettings::instance();
    s.setThemeMode(ThemeMode::Light);
    testdocs::pump(20);

    QByteArray alpha, beta;
    for (int i = 0; i < 40; ++i) {
        alpha += "2026-03-05 10:" + QByteArray::number(10 + i) + ":00.000 [w] INFO - alpha "
               + QByteArray::number(i) + '\n';
        beta += "2026-03-05 10:" + QByteArray::number(10 + i) + ":30.000 [w] "
              + (i % 5 == 0 ? "ERROR" : "INFO") + " - beta " + QByteArray::number(i) + '\n';
    }
    const QString alphaPath = testdocs::writeFile(dir, QStringLiteral("timeline-alpha.log"), alpha);
    const QString betaPath = testdocs::writeFile(dir, QStringLiteral("timeline-beta.log"), beta);
    LogViewWidget tab;
    tab.addLogFile(alphaPath);
    tab.addLogFile(betaPath);
    testdocs::waitFor([&tab] { return !tab.isLoading() && tab.model()->rowCount() == 80; });
    LogModel* model = tab.model();
    const QVector<LogModel::LabeledFile> files = model->labeledFiles();
    CHECK(files.size() == 2, QStringLiteral("timeline: merged tab has %1 labeled files").arg(files.size()));
    if (files.size() != 2)
        return;

    TimelineHistogramWidget timeline;
    timeline.setAttribute(Qt::WA_ShowWithoutActivating);
    timeline.resize(520, 160);
    timeline.move(300, 300);
    timeline.show();
    timeline.setModel(model);
    const auto settled = [&]() {
        testdocs::waitFor([&] { return !model->isFiltering() && !timeline.isRebuildPending(); });
        testdocs::pump(20);
    };
    settled();

    const auto colorOf = [&](int i) { return AppTheme::fileColor(files[i].colorOrdinal, timeline.palette()); };
    CHECK(colorOf(0).rgb() != colorOf(1).rgb(), QStringLiteral("timeline: the two files share a colour"));
    {
        const QImage image = grabOf(timeline);
        CHECK(timeline.filePartLabels() == QStringList({ files[0].label, files[1].label }),
              QStringLiteral("timeline: parts %1, expected the legend order %2, %3")
                  .arg(timeline.filePartLabels().join(QLatin1Char(',')), files[0].label, files[1].label));
        CHECK(pixelsOfColor(image, colorOf(0)) > 0 && pixelsOfColor(image, colorOf(1)) > 0,
              QStringLiteral("timeline: bars are not drawn in the file colours (%1, %2 px)")
                  .arg(pixelsOfColor(image, colorOf(0))).arg(pixelsOfColor(image, colorOf(1))));
    }

    // Плашка колонки: файлы и их числа; сумма — «Records».
    {
        bool named[2] = { false, false };
        for (int col = 0; col < 520; ++col) {
            const QStringList lines = timeline.hoverText(col);
            for (int i = 0; i < 2; ++i)
                named[i] = named[i] || lines.contains(files[i].label + QStringLiteral(": 1"));
        }
        CHECK(named[0] && named[1], QStringLiteral("timeline: column hovers do not name the files with their counts (%1, %2)")
                                        .arg(named[0]).arg(named[1]));
    }

    // Столбики шире пикселя (U-52): 40 минут на 504 px графика — корзины по
    // 30 с (меньшие из ряда дали бы больше 100 корзин), границы — :00 и :30;
    // столбик — от края корзины до следующей за вычетом зазора в 1 px;
    // плашка — «интервал · N entries»; столбик под курсором подсвечен.
    {
        const TimeBins::Grid grid = timeline.grid();
        CHECK(grid.stepMs == 30000 && grid.count > 50 && grid.count <= 100
                  && QDateTime::fromMSecsSinceEpoch(grid.startMs).time().second() % 30 == 0
                  && QDateTime::fromMSecsSinceEpoch(grid.startMs).time().msec() == 0,
              QStringLiteral("timeline: grid %1 × %2 ms from %3, expected 30 s bins on :00/:30")
                  .arg(grid.count).arg(grid.stepMs)
                  .arg(QDateTime::fromMSecsSinceEpoch(grid.startMs).toString(QStringLiteral("HH:mm:ss.zzz"))));

        const QImage image = grabOf(timeline);
        const QRgb background = timeline.palette().color(QPalette::Base).rgb();
        int measured = 0;
        for (int b = 0; b < grid.count && measured < 6; ++b) {
            const QRect r = timeline.binRect(b);
            // Строка, где у столбика корзины есть цвет файла.
            int y = -1;
            QRgb bar = 0;
            for (int yy = r.bottom(); yy >= r.top() && y < 0; --yy) {
                for (int i = 0; i < 2 && y < 0; ++i) {
                    if (image.pixel(r.left(), yy) == colorOf(i).rgb()) {
                        y = yy;
                        bar = colorOf(i).rgb();
                    }
                }
            }
            if (y < 0)
                continue;
            int run = 0;
            while (r.left() + run < image.width() && image.pixel(r.left() + run, y) == bar)
                ++run;
            ++measured;
            CHECK(run >= 4 && run == r.width() - 1 && image.pixel(r.right(), y) == background,
                  QStringLiteral("timeline: bin %1 is %2 px wide, its bar %3 px, expected the bin minus a 1 px gap")
                      .arg(b).arg(r.width()).arg(run));
        }
        CHECK(measured > 0, QStringLiteral("timeline: no bar measured"));

        const QRegularExpression rx(QStringLiteral("^(\\d\\d:\\d\\d:\\d\\d) – (\\d\\d:\\d\\d:\\d\\d) · (\\d+) entr(y|ies)$"));
        int checked = 0;
        for (int b = 0; b < grid.count; ++b) {
            const QRect r = timeline.binRect(b);
            const QStringList lines = timeline.hoverText(r.left() - 8 + r.width() / 2);
            const QRegularExpressionMatch m = rx.match(lines.value(0));
            const QTime from = QTime::fromString(m.captured(1), QStringLiteral("HH:mm:ss"));
            const QTime to = QTime::fromString(m.captured(2), QStringLiteral("HH:mm:ss"));
            const QDateTime start = QDateTime::fromMSecsSinceEpoch(grid.binStartMs(b));
            CHECK(m.hasMatch() && from == start.time() && from.secsTo(to) == 30,
                  QStringLiteral("timeline: bin %1 hover «%2», expected «%3 – … · N entries»")
                      .arg(b).arg(lines.value(0), start.toString(QStringLiteral("HH:mm:ss"))));
            checked += m.hasMatch() && m.captured(3).toInt() > 0 ? 1 : 0;
        }
        CHECK(checked >= 40, QStringLiteral("timeline: %1 bins with entries in hovers").arg(checked));

        // Подсветка столбика под курсором: пиксель столбика другой, пока
        // курсор над ним; ушёл — картинка прежняя.
        int b = 0;
        QPoint at;
        for (; b < grid.count; ++b) {
            const QRect r = timeline.binRect(b);
            for (int yy = r.bottom(); yy >= r.top() && at.isNull(); --yy)
                if (image.pixel(r.left(), yy) == colorOf(0).rgb())
                    at = QPoint(r.left(), yy);
            if (!at.isNull())
                break;
        }
        QMouseEvent move(QEvent::MouseMove, QPointF(at), timeline.mapToGlobal(QPointF(at)),
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&timeline, &move);
        const QImage hovered = grabOf(timeline);
        CHECK(!at.isNull() && hovered.pixel(at) != image.pixel(at),
              QStringLiteral("timeline: the bar under the cursor is not highlighted"));
        QEvent leave(QEvent::Leave);
        QCoreApplication::sendEvent(&timeline, &leave);
        QString where;
        CHECK(differingPixels(grabOf(timeline), image, &where) == 0,
              QStringLiteral("timeline: highlight stays after the cursor left: ") + where);

        // Ширина: пересчёт только при смене длительности корзины.
        timeline.resize(515, 160);
        CHECK(!timeline.isRebuildPending() && timeline.grid() == grid,
              QStringLiteral("timeline: a 5 px resize rebuilds the bins"));
        timeline.resize(260, 160);
        CHECK(timeline.isRebuildPending(), QStringLiteral("timeline: a narrow dock keeps 30 s bins"));
        settled();
        CHECK(timeline.grid().stepMs == 60000 && timeline.grid().count <= 244 / 5,
              QStringLiteral("timeline: narrow dock — %1 × %2 ms").arg(timeline.grid().count).arg(timeline.grid().stepMs));
        timeline.resize(520, 160);
        settled();
        CHECK(timeline.grid() == grid, QStringLiteral("timeline: the grid after widening back"));
    }

    checkTimelineBarActions(timeline, model, settled);

    // Файл скрыт фильтром по файлу: его цвета нет, часть одна.
    model->setHiddenFiles({ files[1].file->filePath });
    settled();
    {
        const QImage image = grabOf(timeline);
        CHECK(timeline.filePartLabels() == QStringList({ files[0].label }),
              QStringLiteral("timeline: with a hidden file parts are %1").arg(timeline.filePartLabels().join(QLatin1Char(','))));
        CHECK(pixelsOfColor(image, colorOf(1)) == 0 && pixelsOfColor(image, colorOf(0)) > 0,
              QStringLiteral("timeline: the hidden file is drawn (%1 px)").arg(pixelsOfColor(image, colorOf(1))));
    }
    model->setHiddenFiles({});
    settled();

    // Смена темы: таймлайн слитой вкладки — как созданный в новой.
    checkRepaintsOnThemeChange("Timeline, merged tab", [model]() -> std::unique_ptr<QWidget> {
        auto w = std::make_unique<TimelineHistogramWidget>();
        w->setModel(model);
        return w;
    });
    s.setThemeMode(ThemeMode::Light);
    testdocs::pump(40);

    // Режим меток Hidden: легенды нет — одна серия.
    const FileLabelMode mode = s.fileLabelMode();
    s.setFileLabelMode(FileLabelMode::Hidden);
    settled();
    {
        const QImage image = grabOf(timeline);
        CHECK(timeline.filePartLabels().isEmpty()
                  && pixelsOfColor(image, colorOf(0)) == 0 && pixelsOfColor(image, colorOf(1)) == 0,
              QStringLiteral("timeline: file colours in the Hidden label mode"));
    }
    s.setFileLabelMode(mode);
    settled();
    CHECK(timeline.filePartLabels().size() == 2, QStringLiteral("timeline: parts after leaving the Hidden mode"));

    // Вкладка из одного файла — вид прежний, одна серия.
    {
        LogViewWidget single;
        single.addLogFile(alphaPath);
        testdocs::waitFor([&single] { return !single.isLoading() && single.model()->rowCount() == 40; });
        timeline.setModel(single.model());
        testdocs::waitFor([&] { return !timeline.isRebuildPending(); });
        testdocs::pump(20);
        CHECK(timeline.filePartLabels().isEmpty(), QStringLiteral("timeline: a single-file tab has parts"));
        timeline.setModel(nullptr);
    }
    s.setThemeMode(ThemeMode::System);
}

// Закладки на шкале (U-55): флажок над корзиной метки закладки, цветом
// отметки закладки полосы прокрутки; закладка без метки — без флажка;
// скрытая фильтром — приглушённый; две одной корзины — один флажок с обеими
// в подсказке; постановка, снятие и заметка гистограмму не пересчитывают;
// щелчок по флажку — сигнал закладки (повторный — следующая той же корзины),
// без перехода по времени и без протяжки; меню над флажком; вид после смены
// темы — как созданный в новой.
static void checkTimelineBookmarks(const QDir& dir)
{
    ColorSchemeController controller;
    AppSettings& s = AppSettings::instance();
    s.setThemeMode(ThemeMode::Light);
    testdocs::pump(20);

    QByteArray text = "header line without a timestamp\n";
    for (int i = 0; i < 40; ++i) {
        text += "2026-03-05 10:" + QByteArray::number(10 + i) + ":00.000 [w] "
              + (i % 7 == 2 ? "ERROR" : "INFO") + " - mark " + QByteArray::number(i) + '\n';
        if (i == 10)
            text += "2026-03-05 10:20:10.000 [w] INFO - twin of mark 10\n";
    }
    const QString path = testdocs::writeFile(dir, QStringLiteral("timeline-bookmarks.log"), text);
    LogViewWidget tab;
    tab.addLogFile(path);
    testdocs::waitFor([&tab] { return !tab.isLoading() && tab.model()->rowCount() == 42; });
    LogModel* model = tab.model();
    BookmarkStore& store = model->bookmarks();

    const auto rowOf = [model](const QString& needle) {
        for (int r = 0; r < model->rowCount(); ++r)
            if (model->entryAt(r)->message().contains(needle))
                return r;
        return -1;
    };
    const auto msOf = [](const char* hms) {
        return QDateTime(QDate(2026, 3, 5), QTime::fromString(QLatin1String(hms), QStringLiteral("HH:mm:ss")))
            .toMSecsSinceEpoch();
    };

    TimelineHistogramWidget timeline;
    timeline.setAttribute(Qt::WA_ShowWithoutActivating);
    timeline.resize(520, 160);
    timeline.move(300, 300);
    timeline.show();
    timeline.setModel(model);
    const auto settled = [&]() {
        testdocs::waitFor([&] { return !model->isFiltering() && !timeline.isRebuildPending(); });
        testdocs::pump(20);
    };
    settled();
    QVector<int> activated;
    int clicks = 0, ranges = 0;
    QObject::connect(&timeline, &TimelineHistogramWidget::bookmarkActivated, &timeline,
                     [&](int id) { activated.append(id); });
    QObject::connect(&timeline, &TimelineHistogramWidget::timeClicked, &timeline,
                     [&](const QDateTime&, bool) { ++clicks; });
    QObject::connect(&timeline, &TimelineHistogramWidget::timeRangeSelected, &timeline,
                     [&](const QDateTime&, const QDateTime&) { ++ranges; });

    CHECK(timeline.bookmarkFlagBins().isEmpty(), QStringLiteral("timeline bookmarks: flags without bookmarks"));
    const QImage plain = grabOf(timeline);
    const QRect plotBand = timeline.binRect(0);
    const int builds = timeline.histogramBuildCount();

    // Закладка на 10:20:00 — флажок над её корзиной, выше графика.
    const int first = store.add(rowOf(QStringLiteral("mark 10")), QStringLiteral("deploy started"));
    testdocs::pump(20);
    const int bin = timeline.grid().binOf(msOf("10:20:00"));
    CHECK(timeline.bookmarkFlagBins() == QVector<int>({ bin }),
          QStringLiteral("timeline bookmarks: flag bins %1, expected the bin %2 of 10:20:00")
              .arg(timeline.bookmarkFlagBins().size()).arg(bin));
    const QRect flag = timeline.bookmarkFlagRect(bin);
    const QRect band = timeline.binRect(bin);
    CHECK(!flag.isEmpty() && flag.center().x() >= band.left() && flag.center().x() <= band.right()
              && flag.bottom() < plotBand.top() && flag.top() >= 0 && flag.height() >= 6,
          QStringLiteral("timeline bookmarks: flag %1,%2 %3x%4 over the bin %5..%6 (plot top %7)")
              .arg(flag.x()).arg(flag.y()).arg(flag.width()).arg(flag.height())
              .arg(band.left()).arg(band.right()).arg(plotBand.top()));
    const auto flagPixels = [&](const QImage& image, const QRect& r, const QColor& color) {
        int n = 0;
        for (int y = r.top(); y <= r.bottom(); ++y)
            for (int x = r.left(); x <= r.right(); ++x)
                n += image.pixel(x, y) == color.rgb() ? 1 : 0;
        return n;
    };
    {
        const QImage image = grabOf(timeline);
        const int n = flagPixels(image, flag, timeline.bookmarkFlagColor(false));
        CHECK(n >= flag.width() * flag.height() / 3,
              QStringLiteral("timeline bookmarks: the flag has %1 px of the bookmark colour in %2x%3")
                  .arg(n).arg(flag.width()).arg(flag.height()));
        CHECK(timeline.bookmarkFlagColor(false).rgb() == AppTheme::instance().gutterBookmark.rgb(),
              QStringLiteral("timeline bookmarks: the flag colour is not the scrollbar bookmark mark's"));
        // Флажок — только над корзиной: остальная картинка прежняя.
        QImage masked = image;
        for (int y = flag.top(); y <= flag.bottom(); ++y)
            for (int x = flag.left(); x <= flag.right(); ++x)
                masked.setPixel(x, y, plain.pixel(x, y));
        QString where;
        CHECK(differingPixels(masked, plain, &where) == 0,
              QStringLiteral("timeline bookmarks: the flag changes pixels outside its rect: ") + where);
    }
    const QStringList tip = timeline.bookmarkFlagText(bin);
    CHECK(tip.size() == 1 && tip[0].contains(QStringLiteral("deploy started"))
              && tip[0].contains(QStringLiteral("mark 10")) && tip[0].contains(QStringLiteral("10:20:00")),
          QStringLiteral("timeline bookmarks: tooltip «%1»").arg(tip.join(QLatin1Char('|'))));

    // Вторая закладка той же корзины — тот же флажок, в подсказке обе (по времени).
    const int second = store.add(rowOf(QStringLiteral("twin of mark 10")));
    // Закладка на строке без метки — флажка нет.
    const int untimed = store.add(rowOf(QStringLiteral("header line")));
    const int third = store.add(rowOf(QStringLiteral("mark 30")));
    testdocs::pump(20);
    CHECK(first >= 0 && second >= 0 && untimed >= 0 && third >= 0,
          QStringLiteral("timeline bookmarks: bookmarks were not set"));
    const int bin30 = timeline.grid().binOf(msOf("10:40:00"));
    CHECK(timeline.bookmarkFlagBins() == QVector<int>({ bin, bin30 }),
          QStringLiteral("timeline bookmarks: %1 flag(s) with two bookmarks in one bin, one untimed and one more")
              .arg(timeline.bookmarkFlagBins().size()));
    CHECK(timeline.bookmarkFlagIds(bin) == QVector<int>({ first, second }),
          QStringLiteral("timeline bookmarks: the bin's bookmarks are not in time order"));
    {
        const QStringList both = timeline.bookmarkFlagText(bin);
        CHECK(both.size() == 2 && both[0].contains(QStringLiteral("deploy started"))
                  && both[1].contains(QStringLiteral("twin of mark 10")),
              QStringLiteral("timeline bookmarks: two-bookmark tooltip «%1»").arg(both.join(QLatin1Char('|'))));
    }
    store.setNote(second, QStringLiteral("rollback"));
    testdocs::pump(20);
    CHECK(timeline.bookmarkFlagText(bin).value(1).contains(QStringLiteral("rollback")),
          QStringLiteral("timeline bookmarks: a note edit is not in the tooltip"));
    store.remove(third);
    testdocs::pump(20);
    CHECK(timeline.bookmarkFlagBins() == QVector<int>({ bin }),
          QStringLiteral("timeline bookmarks: a removed bookmark keeps its flag"));
    CHECK(timeline.histogramBuildCount() == builds && !timeline.isRebuildPending(),
          QStringLiteral("timeline bookmarks: bookmark edits rebuilt the histogram %1 time(s)")
              .arg(timeline.histogramBuildCount() - builds));

    // Щелчок по флажку — к первой по времени, повторный — к следующей;
    // ни перехода по времени, ни протяжки.
    const QPoint at = timeline.bookmarkFlagRect(bin).center();
    QTest::mouseClick(&timeline, Qt::LeftButton, {}, at);
    QTest::mouseClick(&timeline, Qt::LeftButton, {}, at, 400);
    QTest::mouseClick(&timeline, Qt::LeftButton, {}, at, 400);
    CHECK(activated == QVector<int>({ first, second, first }),
          QStringLiteral("timeline bookmarks: clicks activated %1 bookmark(s), expected first, second, first")
              .arg(activated.size()));
    CHECK(clicks == 0 && ranges == 0 && !timeline.isDragging(),
          QStringLiteral("timeline bookmarks: a flag click also made %1 jump(s), %2 range(s)").arg(clicks).arg(ranges));
    {
        const auto cursorAt = [&](const QPoint& p) {
            QMouseEvent move(QEvent::MouseMove, QPointF(p), timeline.mapToGlobal(QPointF(p)),
                             Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&timeline, &move);
            return timeline.cursor().shape();
        };
        const Qt::CursorShape overFlag = cursorAt(at);
        const Qt::CursorShape overBar = cursorAt(band.center());
        QEvent leave(QEvent::Leave);
        QCoreApplication::sendEvent(&timeline, &leave);
        CHECK(overFlag == Qt::PointingHandCursor && overBar != Qt::PointingHandCursor,
              QStringLiteral("timeline bookmarks: cursor %1 over a flag, %2 over a bar").arg(overFlag).arg(overBar));
    }

    // Меню над флажком — Go to и Remove; над столбиком — их нет.
    {
        std::unique_ptr<QMenu> menu(timeline.createContextMenu(at));
        auto* go = menu->findChild<QAction*>(QStringLiteral("timelineGoToBookmark"));
        auto* remove = menu->findChild<QAction*>(QStringLiteral("timelineRemoveBookmark"));
        CHECK(go && remove && go->isEnabled() && remove->isEnabled(),
              QStringLiteral("timeline bookmarks: the flag menu has no Go to / Remove"));
        if (go) {
            activated.clear();
            go->trigger();
            CHECK(activated == QVector<int>({ first }), QStringLiteral("timeline bookmarks: Go to Bookmark"));
        }
        std::unique_ptr<QMenu> barMenu(timeline.createContextMenu(band.center()));
        CHECK(!barMenu->findChild<QAction*>(QStringLiteral("timelineGoToBookmark")),
              QStringLiteral("timeline bookmarks: bookmark actions over a bar"));
    }

    // Скрытая фильтром (уровни без Info) — приглушённый флажок.
    model->setLogLevelFilter({ LogLevel::Error });
    settled();
    {
        const QImage image = grabOf(timeline);
        const int hiddenBin = timeline.grid().binOf(msOf("10:20:00"));
        const QRect r = timeline.bookmarkFlagRect(hiddenBin);
        CHECK(timeline.bookmarkFlagBins().contains(hiddenBin) && timeline.bookmarkFlagMuted(hiddenBin)
                  && flagPixels(image, r, timeline.bookmarkFlagColor(true)) > 0
                  && flagPixels(image, r, timeline.bookmarkFlagColor(false)) == 0,
              QStringLiteral("timeline bookmarks: a hidden bookmark — muted %1, muted px %2, bright px %3")
                  .arg(timeline.bookmarkFlagMuted(hiddenBin))
                  .arg(flagPixels(image, r, timeline.bookmarkFlagColor(true)))
                  .arg(flagPixels(image, r, timeline.bookmarkFlagColor(false))));
        CHECK(timeline.bookmarkFlagColor(true).rgb() != timeline.bookmarkFlagColor(false).rgb(),
              QStringLiteral("timeline bookmarks: the muted flag colour is the bright one"));
    }
    model->setLogLevelFilter({});
    settled();

    // Снятие — флажка нет, гистограмма та же.
    const int before = timeline.histogramBuildCount();
    store.remove(second);
    store.remove(first);
    testdocs::pump(20);
    CHECK(timeline.bookmarkFlagBins().isEmpty() && timeline.histogramBuildCount() == before,
          QStringLiteral("timeline bookmarks: after removal %1 flag(s), %2 rebuild(s)")
              .arg(timeline.bookmarkFlagBins().size()).arg(timeline.histogramBuildCount() - before));
    {
        QString where;
        CHECK(differingPixels(grabOf(timeline), plain, &where) == 0,
              QStringLiteral("timeline bookmarks: the view without bookmarks differs: ") + where);
    }

    // Обе темы: флажок цветом закладки темы; после смены — как созданный в новой.
    store.add(rowOf(QStringLiteral("mark 5")), QStringLiteral("note"));
    store.add(rowOf(QStringLiteral("mark 25")));
    testdocs::pump(20);
    for (const ThemeMode mode : { ThemeMode::Light, ThemeMode::Dark }) {
        s.setThemeMode(mode);
        testdocs::pump(40);
        const QImage image = grabOf(timeline);
        int n = 0;
        for (int b : timeline.bookmarkFlagBins())
            n += flagPixels(image, timeline.bookmarkFlagRect(b), timeline.bookmarkFlagColor(false));
        CHECK(timeline.bookmarkFlagBins().size() == 2 && n > 0
                  && timeline.bookmarkFlagColor(false).rgb() == AppTheme::instance().gutterBookmark.rgb(),
              QStringLiteral("timeline bookmarks: %1 theme — %2 flag(s), %3 px")
                  .arg(mode == ThemeMode::Dark ? QStringLiteral("dark") : QStringLiteral("light"))
                  .arg(timeline.bookmarkFlagBins().size()).arg(n));
    }
    checkRepaintsOnThemeChange("Timeline with bookmarks", [model]() -> std::unique_ptr<QWidget> {
        auto w = std::make_unique<TimelineHistogramWidget>();
        w->setModel(model);
        return w;
    });
    timeline.setModel(nullptr);
    s.setThemeMode(ThemeMode::System);
}

static void checkHiDpiAndUnifiedIcons()
{
    CHECK(CompactStyle::kToolIconSize == 18,
          QStringLiteral("U-11: main toolbar logical icon size is 18 DIP (got %1)")
              .arg(CompactStyle::kToolIconSize));

    // HiDPI rasterization: SVG renders directly into size * devicePixelRatio.
    const QIcon open2x = CardFrame::tintedIcon(QStringLiteral(":/icons/open.svg"), Qt::white);
    const QPixmap pm2x = open2x.pixmap(QSize(18, 18), 2.0);
    CHECK(!pm2x.isNull() && pm2x.size() == QSize(36, 36) && qFuzzyCompare(pm2x.devicePixelRatio(), 2.0),
          QStringLiteral("U-11: open.svg @2x expected 36x36 dpr 2.0, got %1x%2 dpr %3")
              .arg(pm2x.width()).arg(pm2x.height()).arg(pm2x.devicePixelRatio()));

    const QIcon gear15x = CardFrame::tintedIcon(QStringLiteral(":/icons/settings.svg"), Qt::black);
    const QPixmap pm15x = gear15x.pixmap(QSize(16, 16), 1.5);
    CHECK(!pm15x.isNull() && pm15x.size() == QSize(24, 24) && qFuzzyCompare(pm15x.devicePixelRatio(), 1.5),
          QStringLiteral("U-11: settings.svg @1.5x expected 24x24 dpr 1.5, got %1x%2 dpr %3")
              .arg(pm15x.width()).arg(pm15x.height()).arg(pm15x.devicePixelRatio()));

    const QIcon dot = LevelButtons::dotIcon(QColor(220, 60, 60), false);
    const QPixmap dot2x = dot.pixmap(QSize(10, 10), 2.0);
    CHECK(!dot2x.isNull() && dot2x.size() == QSize(20, 20) && qFuzzyCompare(dot2x.devicePixelRatio(), 2.0),
          QStringLiteral("U-11: level dot @2x expected 20x20 dpr 2.0, got %1x%2 dpr %3")
              .arg(dot2x.width()).arg(dot2x.height()).arg(dot2x.devicePixelRatio()));

    // Palette-reactive themedIcon switches glyph color automatically on Light <-> Dark.
    AppSettings& s = AppSettings::instance();
    ColorSchemeController controller;
    controller.setSystemSchemeSource([]() { return Qt::ColorScheme::Light; });
    const QIcon themedGear = CardFrame::themedIcon(QStringLiteral(":/icons/settings.svg"));

    auto opaqueSampleColor = [](const QPixmap& pm) -> QColor {
        const QImage img = pm.toImage().convertToFormat(QImage::Format_ARGB32);
        for (int y = 0; y < img.height(); ++y) {
            for (int x = 0; x < img.width(); ++x) {
                const QColor c = img.pixelColor(x, y);
                if (c.alpha() == 255)
                    return c;
            }
        }
        return QColor();
    };

    s.setThemeMode(ThemeMode::Light);
    const QColor expectedLight = QApplication::palette().color(QPalette::Active, QPalette::ButtonText);
    const QColor actualLight = opaqueSampleColor(themedGear.pixmap(QSize(24, 24), 2.0));
    CHECK(actualLight.isValid() && actualLight.rgb() == expectedLight.rgb(),
          QStringLiteral("U-11: themedIcon Light tint mismatch"));

    s.setThemeMode(ThemeMode::Dark);
    const QColor expectedDark = QApplication::palette().color(QPalette::Active, QPalette::ButtonText);
    const QColor actualDark = opaqueSampleColor(themedGear.pixmap(QSize(24, 24), 2.0));
    CHECK(actualDark.isValid() && actualDark.rgb() == expectedDark.rgb() && expectedDark != expectedLight,
          QStringLiteral("U-11: themedIcon Dark tint mismatch"));

    s.setThemeMode(ThemeMode::System);

    // No legacy Unicode glyph buttons left in panels; SVG icons present instead.
    const QString legacyGlyphs = QStringLiteral("⚙✕⟲▶＋⋯⟳↺");
    auto checkPanelButtons = [&](QWidget& w, const char* name) {
        const auto buttons = w.findChildren<QToolButton*>();
        CHECK(!buttons.isEmpty(), QStringLiteral("U-11: %1 has tool buttons").arg(QLatin1String(name)));
        for (const QToolButton* btn : buttons) {
            for (const QChar ch : btn->text()) {
                CHECK(!legacyGlyphs.contains(ch),
                      QStringLiteral("U-11: %1 button '%2' still uses Unicode glyph '%3'")
                          .arg(QLatin1String(name), btn->objectName(), ch));
            }
        }
    };

    DirectoryScannerPanel scanner;
    FilterPanelWidget filterPanel(FilterPanelWidget::Mode::Filter);
    MarkerPanelWidget markerPanel;
    BookmarkPanelWidget bookmarkPanel;
    PatternsPanel patternsPanel;
    StatisticsPanel statsPanel;

    checkPanelButtons(scanner, "DirectoryScannerPanel");
    checkPanelButtons(filterPanel, "FilterPanelWidget");
    checkPanelButtons(markerPanel, "MarkerPanelWidget");
    checkPanelButtons(bookmarkPanel, "BookmarkPanelWidget");
    checkPanelButtons(patternsPanel, "PatternsPanel");
    checkPanelButtons(statsPanel, "StatisticsPanel");

    for (const char* obj : { "scannerScanButton", "scannerBackButton", "scannerFiltersToggle",
                             "scannerExtensionsButton", "scannerDateResetButton" }) {
        auto* btn = scanner.findChild<QToolButton*>(QLatin1String(obj));
        CHECK(btn && !btn->icon().isNull(), QStringLiteral("U-11: scanner %1 has vector icon").arg(QLatin1String(obj)));
    }
    auto* patternsRefresh = patternsPanel.findChild<QToolButton*>(QStringLiteral("patternsRefresh"));
    CHECK(patternsRefresh && !patternsRefresh->icon().isNull(), QStringLiteral("U-11: patternsRefresh has icon"));
    auto* statsRefresh = statsPanel.findChild<QToolButton*>(QStringLiteral("statisticsRefreshButton"));
    CHECK(statsRefresh && !statsRefresh->icon().isNull(), QStringLiteral("U-11: statisticsRefresh has icon"));
}

static void checkUnappliedIndicator()
{
    AppSettings& s = AppSettings::instance();
    ColorSchemeController controller;

    const auto findApply = [](QWidget& panel, const char* label) -> AccentToolButton* {
        for (QToolButton* btn : panel.findChildren<QToolButton*>())
            if (btn->text() == QLatin1String(label))
                return qobject_cast<AccentToolButton*>(btn);
        return nullptr;
    };

    const auto countHighlightPixels = [](const QImage& img, const QColor& highlight) {
        int n = 0;
        for (int y = 0; y < img.height(); ++y) {
            for (int x = 0; x < img.width(); ++x) {
                const QColor c = img.pixelColor(x, y);
                if (qAbs(c.red() - highlight.red()) <= 3
                    && qAbs(c.green() - highlight.green()) <= 3
                    && qAbs(c.blue() - highlight.blue()) <= 3) {
                    ++n;
                }
            }
        }
        return n;
    };

    const auto grabButton = [](QToolButton& btn) {
        return btn.grab().toImage().convertToFormat(QImage::Format_RGB32);
    };

    const struct { ThemeMode mode; const char* name; } modes[] = {
        {ThemeMode::Light, "Light"},
        {ThemeMode::Dark,  "Dark"},
    };
    for (const auto& tm : modes) {
        s.setThemeMode(tm.mode);
        testdocs::pump(30);
        const QString modeName = QLatin1String(tm.name);

        {
            FilterPanelWidget panel(FilterPanelWidget::Mode::Filter);
            panel.setAttribute(Qt::WA_ShowWithoutActivating);
            panel.resize(360, 420);
            panel.move(300, 300);
            panel.show();
            testdocs::pump(50);

            AccentToolButton* applyBtn = findApply(panel, "Apply");
            CHECK(applyBtn != nullptr, modeName + QStringLiteral(": U-74: FilterPanelWidget has AccentToolButton Apply"));
            CHECK(!panel.hasUnappliedChanges(), modeName + QStringLiteral(": U-74: empty FilterPanelWidget starts clean"));
            if (applyBtn) {
                CHECK(!applyBtn->isAccented() && applyBtn->styleSheet().isEmpty(),
                      modeName + QStringLiteral(": U-74: clean Filter Apply has no QSS and is not accented"));
                const QSize cleanHint = applyBtn->sizeHint();
                const QSize cleanSize = applyBtn->size();
                const QString cleanTip = applyBtn->toolTip();
                CHECK(!cleanTip.startsWith(QLatin1String("Unapplied changes")),
                      modeName + QStringLiteral(": U-74: clean Filter Apply tooltip has no dirty prefix"));

                QTest::mouseMove(&panel, QPoint(1, 1));
                testdocs::pump(20);
                const QImage cleanIdle = grabButton(*applyBtn);
                const QColor highlight = applyBtn->palette().color(QPalette::Highlight);
                CHECK(countHighlightPixels(cleanIdle, highlight) == 0,
                      modeName + QStringLiteral(": U-74: clean Filter Apply has 0 Highlight fill pixels"));

                QTest::mouseMove(applyBtn, applyBtn->rect().center());
                testdocs::pump(20);
                const QImage cleanHover = grabButton(*applyBtn);
                QString where;
                CHECK(differingPixels(cleanIdle, cleanHover, &where) > 0,
                      modeName + QStringLiteral(": U-74: clean Filter Apply shows native hover border"));

                QTest::mousePress(applyBtn, Qt::LeftButton, Qt::NoModifier, applyBtn->rect().center());
                testdocs::pump(20);
                const QImage cleanPress = grabButton(*applyBtn);
                CHECK(differingPixels(cleanHover, cleanPress, &where) > 0,
                      modeName + QStringLiteral(": U-74: clean Filter Apply shows native press animation"));
                QTest::mouseRelease(applyBtn, Qt::LeftButton, Qt::NoModifier, applyBtn->rect().center());
                applyBtn->clearFocus();
                QTest::mouseMove(&panel, QPoint(1, 1));
                testdocs::pump(20);

                auto* edit = panel.findChild<QLineEdit*>(QStringLiteral("filterRuleText"));
                CHECK(edit != nullptr, modeName + QStringLiteral(": U-74: initial FilterRuleCard QLineEdit exists"));
                if (edit) {
                    edit->setText(QStringLiteral("ERROR"));
                    testdocs::pump(20);
                    CHECK(panel.hasUnappliedChanges() && applyBtn->isAccented(),
                          modeName + QStringLiteral(": U-74: first-input typing lights up Filter Apply"));
                    CHECK(applyBtn->styleSheet().isEmpty(),
                          modeName + QStringLiteral(": U-74: dirty Filter Apply keeps empty QSS"));
                    CHECK(applyBtn->sizeHint() == cleanHint && applyBtn->size() == cleanSize,
                          modeName + QStringLiteral(": U-74: Filter Apply geometry invariant on dirty"));
                    CHECK(applyBtn->toolTip().startsWith(QLatin1String("Unapplied changes")),
                          modeName + QStringLiteral(": U-74: dirty Filter Apply tooltip notes unapplied changes"));

                    const QImage dirtyIdle = grabButton(*applyBtn);
                    const int area = applyBtn->width() * applyBtn->height();
                    const int hlPx = countHighlightPixels(dirtyIdle, highlight);
                    CHECK(hlPx >= area / 3,
                          modeName + QStringLiteral(": U-74: dirty Filter Apply fills >= 1/3 with Highlight (%1/%2)")
                                       .arg(hlPx).arg(area));
                    CHECK(differingPixels(cleanIdle, dirtyIdle, &where) > area / 2,
                          modeName + QStringLiteral(": U-74: dirty Filter Apply clearly differs from clean"));

                    QTest::mouseMove(applyBtn, applyBtn->rect().center());
                    testdocs::pump(20);
                    const QImage dirtyHover = grabButton(*applyBtn);
                    CHECK(differingPixels(dirtyIdle, dirtyHover, &where) > 0,
                          modeName + QStringLiteral(": U-74: dirty Filter Apply shows hover highlight"));

                    QTest::mousePress(applyBtn, Qt::LeftButton, Qt::NoModifier, applyBtn->rect().center());
                    testdocs::pump(20);
                    const QImage dirtyPress = grabButton(*applyBtn);
                    CHECK(differingPixels(dirtyHover, dirtyPress, &where) > 0,
                          modeName + QStringLiteral(": U-74: dirty Filter Apply shows press animation"));
                    QTest::mouseRelease(applyBtn, Qt::LeftButton, Qt::NoModifier, applyBtn->rect().center());
                    applyBtn->clearFocus();
                    QTest::mouseMove(&panel, QPoint(1, 1));
                    testdocs::pump(20);

                    edit->clear();
                    testdocs::pump(20);
                    CHECK(!panel.hasUnappliedChanges() && !applyBtn->isAccented(),
                          modeName + QStringLiteral(": U-74: clearing first-input Filter text returns to clean"));
                    CHECK(applyBtn->toolTip() == cleanTip,
                          modeName + QStringLiteral(": U-74: clearing Filter text restores clean tooltip"));

                    edit->setText(QStringLiteral("ERROR"));
                    testdocs::pump(20);
                    CHECK(panel.hasUnappliedChanges() && applyBtn->isAccented(),
                          modeName + QStringLiteral(": U-74: retyping lights up Filter Apply"));

                    panel.setAppliedRuleSet(FilterRuleSet{}, /*hasActiveTab=*/false);
                    testdocs::pump(20);
                    CHECK(!panel.hasUnappliedChanges() && !applyBtn->isAccented(),
                          modeName + QStringLiteral(": U-74: hasActiveTab=false keeps Filter Apply unaccented"));

                    panel.setAppliedRuleSet(FilterRuleSet{}, /*hasActiveTab=*/true);
                    testdocs::pump(20);
                    CHECK(panel.hasUnappliedChanges() && applyBtn->isAccented(),
                          modeName + QStringLiteral(": U-74: hasActiveTab=true lights up Filter Apply"));

                    panel.setAppliedRuleSet(panel.ruleSet(), /*hasActiveTab=*/true);
                    testdocs::pump(20);
                    CHECK(!panel.hasUnappliedChanges() && !applyBtn->isAccented(),
                          modeName + QStringLiteral(": U-74: setAppliedRuleSet clears FilterPanelWidget"));
                    CHECK(applyBtn->sizeHint() == cleanHint && applyBtn->size() == cleanSize,
                          modeName + QStringLiteral(": U-74: Filter Apply geometry invariant on clean"));
                    CHECK(applyBtn->toolTip() == cleanTip,
                          modeName + QStringLiteral(": U-74: clean Filter Apply tooltip restored"));
                }
            }
        }

        {
            FilterPanelWidget searchPanel(FilterPanelWidget::Mode::Search);
            AccentToolButton* searchBtn = findApply(searchPanel, "Search");
            CHECK(searchBtn != nullptr && !searchBtn->isAccented() && searchBtn->styleSheet().isEmpty(),
                  modeName + QStringLiteral(": U-74: Search button starts unaccented"));
            FilterRule r;
            r.text = QStringLiteral("needle");
            FilterRuleSet set;
            set.rules.append(r);
            searchPanel.setRuleSet(set);
            CHECK(!searchPanel.hasUnappliedChanges() && (!searchBtn || !searchBtn->isAccented()),
                  modeName + QStringLiteral(": U-74: Search mode never reports unapplied filter changes"));
        }

        {
            MarkerPanelWidget panel;
            panel.setAttribute(Qt::WA_ShowWithoutActivating);
            panel.resize(360, 380);
            panel.move(300, 300);
            panel.show();
            testdocs::pump(50);

            AccentToolButton* applyBtn = findApply(panel, "Apply");
            QToolButton* addBtn = nullptr;
            for (QToolButton* btn : panel.findChildren<QToolButton*>())
                if (btn->text() == QLatin1String("Add marker"))
                    addBtn = btn;
            CHECK(applyBtn != nullptr && addBtn != nullptr,
                  modeName + QStringLiteral(": U-74: MarkerPanelWidget has AccentToolButton Apply and Add marker"));
            CHECK(!panel.hasUnappliedChanges(), modeName + QStringLiteral(": U-74: empty MarkerPanelWidget starts clean"));
            if (applyBtn && addBtn) {
                CHECK(!applyBtn->isAccented() && applyBtn->styleSheet().isEmpty(),
                      modeName + QStringLiteral(": U-74: clean Marker Apply has no QSS and is not accented"));
                const QSize cleanHint = applyBtn->sizeHint();
                const QSize cleanSize = applyBtn->size();
                const QString cleanTip = applyBtn->toolTip();

                QTest::mouseMove(&panel, QPoint(1, 1));
                testdocs::pump(20);
                const QImage cleanIdle = grabButton(*applyBtn);
                const QColor highlight = applyBtn->palette().color(QPalette::Highlight);
                CHECK(countHighlightPixels(cleanIdle, highlight) == 0,
                      modeName + QStringLiteral(": U-74: clean Marker Apply has 0 Highlight fill pixels"));

                QTest::mouseMove(applyBtn, applyBtn->rect().center());
                testdocs::pump(20);
                const QImage cleanHover = grabButton(*applyBtn);
                QString where;
                CHECK(differingPixels(cleanIdle, cleanHover, &where) > 0,
                      modeName + QStringLiteral(": U-74: clean Marker Apply shows native hover border"));

                QTest::mousePress(applyBtn, Qt::LeftButton, Qt::NoModifier, applyBtn->rect().center());
                testdocs::pump(20);
                const QImage cleanPress = grabButton(*applyBtn);
                CHECK(differingPixels(cleanHover, cleanPress, &where) > 0,
                      modeName + QStringLiteral(": U-74: clean Marker Apply shows native press animation"));
                QTest::mouseRelease(applyBtn, Qt::LeftButton, Qt::NoModifier, applyBtn->rect().center());
                applyBtn->clearFocus();
                QTest::mouseMove(&panel, QPoint(1, 1));
                testdocs::pump(20);

                addBtn->click();
                testdocs::pump(20);
                auto* edit = panel.findChild<QLineEdit*>();
                CHECK(edit != nullptr, modeName + QStringLiteral(": U-74: added MarkerCard QLineEdit exists"));
                if (edit) {
                    edit->setText(QStringLiteral("WARN"));
                    testdocs::pump(20);
                    CHECK(panel.hasUnappliedChanges() && applyBtn->isAccented(),
                          modeName + QStringLiteral(": U-74: typing marker lights up Marker Apply"));
                    CHECK(applyBtn->styleSheet().isEmpty(),
                          modeName + QStringLiteral(": U-74: dirty Marker Apply keeps empty QSS"));
                    CHECK(applyBtn->sizeHint() == cleanHint && applyBtn->size() == cleanSize,
                          modeName + QStringLiteral(": U-74: Marker Apply geometry invariant on dirty"));
                    CHECK(applyBtn->toolTip().startsWith(QLatin1String("Unapplied changes")),
                          modeName + QStringLiteral(": U-74: dirty Marker Apply tooltip notes unapplied changes"));

                    const QImage dirtyIdle = grabButton(*applyBtn);
                    const int area = applyBtn->width() * applyBtn->height();
                    const int hlPx = countHighlightPixels(dirtyIdle, highlight);
                    CHECK(hlPx >= area / 3,
                          modeName + QStringLiteral(": U-74: dirty Marker Apply fills >= 1/3 with Highlight (%1/%2)")
                                       .arg(hlPx).arg(area));
                    CHECK(differingPixels(cleanIdle, dirtyIdle, &where) > area / 2,
                          modeName + QStringLiteral(": U-74: dirty Marker Apply clearly differs from clean"));

                    QTest::mouseMove(applyBtn, applyBtn->rect().center());
                    testdocs::pump(20);
                    const QImage dirtyHover = grabButton(*applyBtn);
                    CHECK(differingPixels(dirtyIdle, dirtyHover, &where) > 0,
                          modeName + QStringLiteral(": U-74: dirty Marker Apply shows hover highlight"));

                    QTest::mousePress(applyBtn, Qt::LeftButton, Qt::NoModifier, applyBtn->rect().center());
                    testdocs::pump(20);
                    const QImage dirtyPress = grabButton(*applyBtn);
                    CHECK(differingPixels(dirtyHover, dirtyPress, &where) > 0,
                          modeName + QStringLiteral(": U-74: dirty Marker Apply shows press animation"));
                    QTest::mouseRelease(applyBtn, Qt::LeftButton, Qt::NoModifier, applyBtn->rect().center());
                    applyBtn->clearFocus();
                    QTest::mouseMove(&panel, QPoint(1, 1));
                    testdocs::pump(20);

                    edit->clear();
                    testdocs::pump(20);
                    CHECK(!panel.hasUnappliedChanges() && !applyBtn->isAccented(),
                          modeName + QStringLiteral(": U-74: clearing marker text returns to clean"));

                    edit->setText(QStringLiteral("WARN"));
                    testdocs::pump(20);
                    panel.setAppliedMarkers({}, /*hasActiveTab=*/false);
                    testdocs::pump(20);
                    CHECK(!panel.hasUnappliedChanges() && !applyBtn->isAccented(),
                          modeName + QStringLiteral(": U-74: hasActiveTab=false keeps Marker Apply unaccented"));

                    panel.setAppliedMarkers({}, /*hasActiveTab=*/true);
                    testdocs::pump(20);
                    CHECK(panel.hasUnappliedChanges() && applyBtn->isAccented(),
                          modeName + QStringLiteral(": U-74: hasActiveTab=true lights up Marker Apply"));

                    panel.setAppliedMarkers(panel.markers(), /*hasActiveTab=*/true);
                    testdocs::pump(20);
                    CHECK(!panel.hasUnappliedChanges() && !applyBtn->isAccented(),
                          modeName + QStringLiteral(": U-74: setAppliedMarkers clears MarkerPanelWidget"));
                    CHECK(applyBtn->sizeHint() == cleanHint && applyBtn->size() == cleanSize,
                          modeName + QStringLiteral(": U-74: Marker Apply geometry invariant on clean"));
                    CHECK(applyBtn->toolTip() == cleanTip,
                          modeName + QStringLiteral(": U-74: clean Marker Apply tooltip restored"));
                }
            }
        }
    }
    s.setThemeMode(ThemeMode::System);
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("DendroLogTest"));
    QApplication::setApplicationName(QStringLiteral("theme_mode"));
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QApplication::setCursorFlashTime(0); // мигающий курсор — шум для сравнения картинок
    QFile::remove(AppSettings::iniFilePath());

    QTemporaryDir temporary;
    if (!temporary.isValid())
        return 1;

    checkRule();
    checkPersistence();
    checkPalettes();
    checkDarkPaletteIsSelfContained();
    checkNotFoundColour();
    checkController();
    checkOpenView(QDir(temporary.path()));
    checkOpenPanels(QDir(temporary.path()));
    checkScrollbarMarks(QDir(temporary.path()));
    checkTimelineFileColors(QDir(temporary.path()));
    checkTimelineBookmarks(QDir(temporary.path()));
    checkMutedLabelInSplitter();
    checkTabActivityMarks();
    checkHiDpiAndUnifiedIcons();
    checkUnappliedIndicator();

    QFile::remove(AppSettings::iniFilePath());
    if (failures) {
        std::fprintf(stderr, "theme_mode: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("theme_mode: OK\n");
    return 0;
}
