#include "mainwindow.h"
#include "appsettings.h"
#include "cardframe.h"
#include "colorschemecontroller.h"
#include "compactstyle.h"
#include "singleinstance.h"
#include <QApplication>
#include "openrouting.h"
#include <QElapsedTimer>
#include <QIcon>
#include <QStyle>
#include <QStyleFactory>
#include <QThread>

#include <cstdio>

// ---------------------------------------------------------------------------
// Env-gated атрибуция фризов GUI: DENDRO_SLOW_EVENTS=<файл> — каждая доставка
// события на GUI-потоке дольше 100 мс пишется строкой «ms;класс;тип события».
// Меряется только внешняя доставка (вложенные sendEvent входят во время
// родителя) — атрибуция указывает на конкретного получателя-блокировщика.
// В обычных запусках недостижимо (env не задан — нулевые накладные расходы).
// ---------------------------------------------------------------------------
class TracingApplication : public QApplication {
public:
    using QApplication::QApplication;
    FILE* slowEventLog = nullptr;

    bool notify(QObject* receiver, QEvent* event) override
    {
        if (!slowEventLog || QThread::currentThread() != thread())
            return QApplication::notify(receiver, event);
        static thread_local int depth = 0;
        if (depth > 0)
            return QApplication::notify(receiver, event);
        ++depth;
        QElapsedTimer t;
        t.start();
        const bool res = QApplication::notify(receiver, event);
        const qint64 ms = t.elapsed();
        --depth;
        if (ms >= 100) {
            std::fprintf(slowEventLog, "%lld;%s;%d\n", static_cast<long long>(ms),
                         receiver->metaObject()->className(), int(event->type()));
            std::fflush(slowEventLog);
        }
        return res;
    }
};

int main(int argc, char *argv[])
{
    TracingApplication a(argc, argv);
    if (const QByteArray slowLog = qgetenv("DENDRO_SLOW_EVENTS"); !slowLog.isEmpty())
        a.slowEventLog = std::fopen(slowLog.constData(), "w");

    QApplication::setOrganizationName(QStringLiteral("DendroLog"));
    QApplication::setApplicationName(QStringLiteral("DendroLog"));
    QApplication::setApplicationVersion(QStringLiteral(DENDROLOG_VERSION));
    CardFrame::ensureIconResources();
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/dendrolog.svg")));

    // Разбираем аргументы (OpenRouting::parseCommandLine): файлы логов,
    // --new-instance (принудительно отдельное окно), «-»/«--stdin» — чтение
    // потокового ввода (program | DendroLog -), --encoding <имя> — кодировка
    // файлов этой командной строки и stdin.
    const OpenRouting::CommandLine commandLine =
        OpenRouting::parseCommandLine(a.arguments().mid(1));
    if (!commandLine.error.isEmpty()) {
        std::fprintf(stderr, "DendroLog: %s\n", qPrintable(commandLine.error));
        std::fflush(stderr);
    }

    // Один экземпляр на пользователя (правило «кто первичный» —
    // SingleInstance): обычный запуск рядом с первичным окном (например,
    // двойной клик по ассоциированному .log) передаёт файлы ему и выходит.
    // --new-instance и stdin ключ не занимают — открывают своё окно, а обычный
    // запуск рядом с ними сам становится первичным (Q-20).
    SingleInstance guard(QStringLiteral("DendroLog"), commandLine);
    if (guard.role() == SingleInstance::Role::Forward) {
        // Пути разрешаем здесь: у первичного экземпляра другой текущий каталог.
        // --encoding едет вместе с ними (ошибку имени покажет окно первичного).
        if (guard.sendToPrimary(OpenRouting::forwardedArguments(commandLine)))
            return 0;
        // Первичный экземпляр не ответил (завис/умер) — открываемся отдельным
        // окном: ключ не держим, прошлую сессию не трогаем.
    }

    // Fusion honours the QPalette consistently on every platform, unlike the
    // native Windows styles which (on Windows 10) ignore the dark colour scheme.
    // CompactStyle keeps Fusion's look but with one dense set of margins and
    // spacings for the whole window (see compactstyle.h).
    QApplication::setStyle(new CompactStyle(QStyleFactory::create(QStringLiteral("Fusion"))));

    // Тема окна: «как в системе» (следит за сменой темы ОС) либо выбранная в
    // Settings → Appearance. Настройки читаются здесь, раньше окна: иначе оно
    // успело бы показаться не в той теме.
    AppSettings::instance().load();
    ColorSchemeController colorScheme;

    MainWindow w;
    w.show();

    // Файлы от вторичных запусков (с их --encoding) принимает только
    // первичное окно: открыть и поднять поверх остальных.
    if (guard.isPrimary())
        w.attachSingleInstance(&guard);

    // Пути из командной строки: файлы открываются как обычные, папка — в
    // Directory Scanner; stdin спулится во временный файл и открывается
    // вкладкой-растущим логом (auto-reload + follow-tail). Первичное окно
    // (держит ключ) перед ними восстанавливает прошлый сеанс, если так
    // настроено (R-5); отдельное его не читает и не пишет.
    w.startUp(commandLine, guard.isPrimary());

    return a.exec();
}
