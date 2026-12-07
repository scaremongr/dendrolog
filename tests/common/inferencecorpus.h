#ifndef INFERENCECORPUS_H
#define INFERENCECORPUS_H

// Общий корпус 30 форматов для тестов вывода структуры (F-17, шаг 4 и F-28).

#include "builtinsamples.h"
#include "linetemplate.h"
#include "schemainference.h"

#include <QRandomGenerator>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

namespace inferencecorpus {

using Kind = LineTemplateElement::Kind;
using SchemaInference::Note;

// ---------------------------------------------------------------------------
// Генератор правдоподобных строк.
// ---------------------------------------------------------------------------

class Gen {
public:
    explicit Gen(quint32 seed) : m_rng(seed) {}

    int num(int lo, int hi) { return lo + int(m_rng.bounded(quint32(hi - lo + 1))); }
    bool chance(double p) { return m_rng.generateDouble() < p; }
    template <typename T>
    const T& pick(const QVector<T>& v) { return v[num(0, int(v.size()) - 1)]; }
    QString pickS(const QStringList& v) { return v[num(0, int(v.size()) - 1)]; }

    // Время: секунды от начала суток 2026-11-18, идут вперёд.
    void tick() { m_sec += num(0, 3); m_ms = num(0, 999); }
    int hh() const { return 9 + (m_sec / 3600) % 12; }
    int mm() const { return (m_sec / 60) % 60; }
    int ss() const { return m_sec % 60; }
    int ms() const { return m_ms; }
    QString clock() const
    {
        return QStringLiteral("%1:%2:%3").arg(hh(), 2, 10, QLatin1Char('0'))
            .arg(mm(), 2, 10, QLatin1Char('0')).arg(ss(), 2, 10, QLatin1Char('0'));
    }
    QString msPart() const { return QStringLiteral("%1").arg(m_ms, 3, 10, QLatin1Char('0')); }
    QString isoDate() const { return QStringLiteral("2026-11-18"); }

    QString ip()
    {
        return QStringLiteral("%1.%2.%3.%4").arg(pickS({ "10", "192", "172", "203" }))
            .arg(num(0, 255)).arg(num(0, 255)).arg(num(1, 254));
    }
    QString hex(int len)
    {
        QString s;
        for (int i = 0; i < len; ++i)
            s += QLatin1Char("0123456789abcdef"[num(0, 15)]);
        return s;
    }
    QString user() { return pickS({ "alice", "bob", "carol", "dave", "erin", "frank", "grace", "heidi", "ivan", "judy" }); }
    QString word() { return pickS({ "orders", "users", "billing", "catalog", "search", "reports", "inventory", "audit", "metrics", "sessions", "uploads", "events" }); }
    QString path() { return QStringLiteral("/var/lib/app/%1/%2.dat").arg(word()).arg(num(1, 999)); }

    // Сообщение приложения: ~45 шаблонов, разные первые слова.
    QString message()
    {
        switch (num(0, 44)) {
        case 0: return QStringLiteral("Started application in %1.%2 seconds").arg(num(1, 9)).arg(num(100, 999));
        case 1: return QStringLiteral("Stopping scheduler gracefully");
        case 2: return QStringLiteral("Received request from %1").arg(ip());
        case 3: return QStringLiteral("Cache miss for key %1").arg(word());
        case 4: return QStringLiteral("Connection pool resized to %1").arg(num(5, 50));
        case 5: return QStringLiteral("User %1 logged in").arg(user());
        case 6: return QStringLiteral("User %1 logged out after %2 minutes").arg(user()).arg(num(1, 90));
        case 7: return QStringLiteral("Failed to send invoice 2026-%1 - retrying").arg(num(1000, 9999));
        case 8: return QStringLiteral("Retry %1 of 5 for job %2").arg(num(1, 5)).arg(word());
        case 9: return QStringLiteral("Order %1 processed in %2 ms").arg(num(1000, 99999)).arg(num(1, 900));
        case 10: return QStringLiteral("Payment declined for order %1").arg(num(1000, 99999));
        case 11: return QStringLiteral("Scheduled task cleanup completed");
        case 12: return QStringLiteral("Loading configuration from %1").arg(path());
        case 13: return QStringLiteral("Listening on port %1").arg(num(1024, 9999));
        case 14: return QStringLiteral("Shutting down executor service");
        case 15: return QStringLiteral("Database migration finished");
        case 16: return QStringLiteral("Health check passed");
        case 17: return QStringLiteral("Slow query detected, took %1 ms").arg(num(500, 9000));
        case 18: return QStringLiteral("Session %1 expired").arg(hex(16));
        case 19: return QStringLiteral("Token refreshed for client %1").arg(word());
        case 20: return QStringLiteral("Request timed out after %1 seconds").arg(num(5, 60));
        case 21: return QStringLiteral("Invalid input rejected: %1").arg(word());
        case 22: return QStringLiteral("File %1 not found").arg(path());
        case 23: return QStringLiteral("Disk usage at %1 percent").arg(num(50, 99));
        case 24: return QStringLiteral("New connection accepted");
        case 25: return QStringLiteral("Worker thread %1 started").arg(num(1, 32));
        case 26: return QStringLiteral("Message queue depth is %1").arg(num(0, 5000));
        case 27: return QStringLiteral("Sent %1 notifications").arg(num(1, 500));
        case 28: return QStringLiteral("Cleaning up temporary files");
        case 29: return QStringLiteral("Reindexing collection %1").arg(word());
        case 30: return QStringLiteral("Backup written to %1").arg(path());
        case 31: return QStringLiteral("Authentication succeeded for %1").arg(user());
        case 32: return QStringLiteral("Rate limit exceeded by %1").arg(ip());
        case 33: return QStringLiteral("Feature flag %1 enabled").arg(word());
        case 34: return QStringLiteral("Exported %1 records to CSV").arg(num(1, 100000));
        case 35: return QStringLiteral("Garbage collection took %1 ms").arg(num(1, 400));
        case 36: return QStringLiteral("Certificate expires in %1 days").arg(num(1, 365));
        case 37: return QStringLiteral("Unable to reach upstream %1").arg(ip());
        case 38: return QStringLiteral("Processing batch %1 of %2").arg(num(1, 20)).arg(num(20, 40));
        case 39: return QStringLiteral("Metrics flushed");
        case 40: return QStringLiteral("Transaction %1 committed").arg(hex(12));
        case 41: return QStringLiteral("Index rebuilt successfully");
        case 42: return QStringLiteral("Webhook delivered to %1").arg(word());
        case 43: return QStringLiteral("Lock acquired on resource %1").arg(word());
        default: return QStringLiteral("Heartbeat from node %1").arg(word());
        }
    }

    QString level() { return pickS({ "INFO", "INFO", "INFO", "INFO", "DEBUG", "DEBUG", "WARN", "ERROR", "TRACE" }); }
    QString javaLogger()
    {
        return pickS({ "com.example.demo.Application", "o.s.web.servlet.DispatcherServlet",
                       "org.hibernate.orm.deprecation", "c.e.billing.InvoiceService",
                       "com.zaxxer.hikari.HikariPool", "o.a.catalina.core.StandardService",
                       "c.e.orders.OrderController", "io.netty.channel.EventLoop" });
    }

private:
    QRandomGenerator m_rng;
    int m_sec = 1000;
    int m_ms = 0;
};

inline QString pad(const QString& s, int width) { return s.leftJustified(width, QLatin1Char(' ')); }
inline QString rpad(const QString& s, int width) { return s.rightJustified(width, QLatin1Char(' ')); }

// Строки формата: n записей (генератор строки), иногда — продолжения.
using LineFn = std::function<QString(Gen&)>;
inline QStringList generate(quint32 seed, int n, const LineFn& fn, const QStringList& continuation = {},
                     double contChance = 0.0)
{
    Gen g(seed);
    QStringList out;
    for (int i = 0; i < n; ++i) {
        g.tick();
        out.append(fn(g));
        if (!continuation.isEmpty() && g.chance(contChance)) {
            for (const QString& c : continuation)
                out.append(c);
        }
    }
    return out;
}

inline const QStringList kJavaTrace = {
    QStringLiteral("java.lang.IllegalStateException: SMTP server did not respond"),
    QStringLiteral("\tat com.example.billing.MailGateway.send(MailGateway.java:88)"),
    QStringLiteral("\tat com.example.billing.InvoiceService.sendInvoice(InvoiceService.java:131)"),
    QStringLiteral("Caused by: java.net.SocketTimeoutException: Read timed out"),
    QStringLiteral("\t... 12 common frames omitted"),
};
inline const QStringList kPyTrace = {
    QStringLiteral("Traceback (most recent call last):"),
    QStringLiteral("  File \"/srv/app/worker.py\", line 42, in run"),
    QStringLiteral("    result = job.execute()"),
    QStringLiteral("TimeoutError: job did not finish in 30 s"),
};
inline const QStringList kDotnetTrace = {
    QStringLiteral("System.InvalidOperationException: Sequence contains no elements"),
    QStringLiteral("   at System.Linq.ThrowHelper.ThrowNoElementsException()"),
    QStringLiteral("   at MyApp.Services.OrderService.GetLatest() in /src/OrderService.cs:line 57"),
};

inline QStringList builtinSampleLines(const QString& file)
{
    QStringList out;
    for (const builtinsamples::SchemaCase& c : builtinsamples::cases()) {
        if (c.file == file) {
            for (const builtinsamples::Sample& s : c.samples)
                out.append(s.line);
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Корпус.
// ---------------------------------------------------------------------------

enum class Group { Builtin, Hard, Wild };

struct Format {
    QString name;
    Group group;
    QStringList lines;
    QString builtinFile;            // Builtin: шаблон resources/templates
    QVector<Kind> expectKinds;      // Wild: виды, которые обязаны быть в шаблоне
    // Hard: ожидаемый вид поля и значения по строкам (пусто — «не разбито»).
    Kind hardKind = Kind::Text;
    int hardCount = 0;              // Width / Words — N
    QStringList hardValues;         // значение поля в строке i (по строкам lines)
    QStringList hardOf;             // Of — ожидаемый набор
    bool expectSplit = true;
};

inline const QStringList kComponents6 = { QStringLiteral("Order Service"), QStringLiteral("Payment Gateway"),
                             QStringLiteral("DB"), QStringLiteral("Inventory Sync Worker"),
                             QStringLiteral("Auth"), QStringLiteral("Mail Sender") };

inline QVector<Format> corpus()
{
    QVector<Format> fs;
    const int N = 300;

    // ---- 9 встроенных ----------------------------------------------------
    {
        Format f{ QStringLiteral("Logback / Log4j"), Group::Builtin };
        f.builtinFile = QStringLiteral("logback.json");
        f.lines = generate(101, N, [](Gen& g) {
            const QString lvl = g.level();
            const QString thread = g.pickS({ QStringLiteral("main"), QStringLiteral("http-nio-8080-exec-%1").arg(g.num(1, 10)),
                                             QStringLiteral("pool-3-thread-%1").arg(g.num(1, 8)),
                                             QStringLiteral("RMI TCP Connection(2)-127.0.0.1"), QStringLiteral("scheduling-1") });
            return QStringLiteral("%1 %2.%3 [%4] %5 %6 -%7 %8").arg(g.isoDate(), g.clock(), g.msPart(), thread,
                pad(lvl, 5), g.javaLogger(), g.chance(0.02) ? QStringLiteral("-") : QString(), g.message());
        }, kJavaTrace, 0.05) + builtinSampleLines(QStringLiteral("logback.json"));
        fs.append(f);
    }
    {
        Format f{ QStringLiteral("Spring Boot"), Group::Builtin };
        f.builtinFile = QStringLiteral("spring-boot.json");
        f.lines = generate(102, N, [](Gen& g) {
            const QString thread = g.pickS({ QStringLiteral("main"), QStringLiteral("nio-8080-exec-%1").arg(g.num(1, 9)),
                                             QStringLiteral("scheduling-1"), QStringLiteral("task-%1").arg(g.num(1, 4)) });
            const QString app = g.chance(0.6) ? QStringLiteral("[myapp] ") : QString();
            return QStringLiteral("%1T%2.%3Z %4 %5 --- %6[%7] %8 : %9").arg(g.isoDate(), g.clock(), g.msPart(),
                rpad(g.pickS({ "INFO", "INFO", "WARN", "ERROR", "DEBUG" }), 5)).arg(g.num(30000, 30003))
                .arg(app, rpad(thread, 15), pad(g.javaLogger(), 40), g.message());
        }, kJavaTrace, 0.04) + builtinSampleLines(QStringLiteral("spring-boot.json"));
        fs.append(f);
    }
    {
        Format f{ QStringLiteral("nginx / Apache access"), Group::Builtin };
        f.builtinFile = QStringLiteral("access-combined.json");
        f.lines = generate(103, N, [](Gen& g) {
            const QString req = QStringLiteral("%1 /%2/%3 HTTP/1.1").arg(g.pickS({ "GET", "GET", "POST", "PUT", "DELETE" }), g.word()).arg(g.num(1, 999));
            const QString head = QStringLiteral("%1 - %2 [18/Nov/2026:%3 +0000] \"%4\" %5 %6").arg(g.ip(),
                g.chance(0.9) ? QStringLiteral("-") : g.user(), g.clock(), req)
                .arg(g.pickS({ "200", "200", "200", "304", "404", "500" }))
                .arg(g.chance(0.1) ? QStringLiteral("-") : QString::number(g.num(0, 90000)));
            if (g.chance(0.03))
                return head;
            return head + QStringLiteral(" \"%1\" \"%2\"").arg(g.chance(0.5) ? QStringLiteral("-") : QStringLiteral("https://example.org/%1").arg(g.word()),
                g.pickS({ "curl/8.5.0", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36",
                          "Go-http-client/1.1", "Mozilla/5.0 (Windows NT 10.0; Win64; x64; rv:121.0) Gecko/20100101 Firefox/121.0" }));
        }) + builtinSampleLines(QStringLiteral("access-combined.json"));
        fs.append(f);
    }
    {
        Format f{ QStringLiteral("nginx error"), Group::Builtin };
        f.builtinFile = QStringLiteral("nginx-error.json");
        f.lines = generate(104, N, [](Gen& g) {
            const QString msg = g.pickS({
                QStringLiteral("open() \"/usr/share/nginx/html/%1.ico\" failed (2: No such file or directory), client: %2, server: localhost").arg(g.word(), g.ip()),
                QStringLiteral("upstream timed out (110: Connection timed out) while reading response header from upstream, client: %1").arg(g.ip()),
                QStringLiteral("connect() failed (111: Connection refused) while connecting to upstream, client: %1").arg(g.ip()),
                QStringLiteral("client intended to send too large body: %1 bytes").arg(g.num(100000, 9000000)),
                QStringLiteral("signal process started"),
                QStringLiteral("using inherited sockets from \"6;\""),
                QStringLiteral("worker process %1 exited with code 0").arg(g.num(100, 9999)) });
            const QString conn = g.chance(0.8) ? QStringLiteral("*%1 ").arg(g.num(1, 99999)) : QString();
            const int pid = g.num(1000, 1003);
            return QStringLiteral("2026/11/18 %1 [%2] %3#%4: %5%6").arg(g.clock(), g.pickS({ "error", "error", "warn", "notice", "info", "crit" }))
                .arg(pid).arg(pid).arg(conn, msg);
        }) + builtinSampleLines(QStringLiteral("nginx-error.json"));
        fs.append(f);
    }
    {
        Format f{ QStringLiteral("Syslog"), Group::Builtin };
        f.builtinFile = QStringLiteral("syslog.json");
        f.lines = generate(105, N, [](Gen& g) {
            const QString prog = g.pickS({ "sshd", "sshd", "CRON", "systemd", "kernel", "postfix/smtpd", "dhclient" });
            const QString pid = prog == QLatin1String("kernel") ? QString() : QStringLiteral("[%1]").arg(g.num(200, 30000));
            const QString msg = g.pickS({
                QStringLiteral("Accepted publickey for %1 from %2 port %3 ssh2").arg(g.user(), g.ip()).arg(g.num(1024, 65000)),
                QStringLiteral("pam_unix(cron:session): session opened for user root(uid=0) by (uid=0)"),
                QStringLiteral("Started Daily apt download activities."),
                QStringLiteral("[%1.%2] usb 1-1: new high-speed USB device number %3 using xhci_hcd").arg(g.num(1, 9999)).arg(g.num(100000, 999999)).arg(g.num(2, 9)),
                QStringLiteral("connect from unknown[%1]").arg(g.ip()),
                QStringLiteral("DHCPREQUEST for %1 on eth0 to %2 port 67").arg(g.ip(), g.ip()),
                QStringLiteral("Disconnected from user %1 %2 port %3").arg(g.user(), g.ip()).arg(g.num(1024, 65000)) });
            return QStringLiteral("Nov 18 %1 %2 %3%4: %5").arg(g.clock(), g.pickS({ "web01", "web02", "db01" }), prog, pid, msg);
        }) + builtinSampleLines(QStringLiteral("syslog-rfc3164.json"));
        fs.append(f);
    }
    {
        Format f{ QStringLiteral("Serilog console"), Group::Builtin };
        f.builtinFile = QStringLiteral("serilog-console.json");
        f.lines = generate(106, N, [](Gen& g) {
            return QStringLiteral("[%1 %2] %3").arg(g.clock(), g.pickS({ "INF", "INF", "INF", "DBG", "WRN", "ERR", "FTL", "VRB" }), g.message());
        }, kDotnetTrace, 0.04) + builtinSampleLines(QStringLiteral("serilog-console.json"));
        fs.append(f);
    }
    {
        Format f{ QStringLiteral("Serilog file"), Group::Builtin };
        f.builtinFile = QStringLiteral("serilog-file.json");
        f.lines = generate(107, N, [](Gen& g) {
            return QStringLiteral("%1 %2.%3 +01:00 [%4] %5").arg(g.isoDate(), g.clock(), g.msPart(),
                g.pickS({ "INF", "INF", "INF", "DBG", "WRN", "ERR" }), g.message());
        }, kDotnetTrace, 0.04) + builtinSampleLines(QStringLiteral("serilog-file.json"));
        fs.append(f);
    }
    {
        Format f{ QStringLiteral("Python logging"), Group::Builtin };
        f.builtinFile = QStringLiteral("python-logging.json");
        f.lines = generate(108, N, [](Gen& g) {
            return QStringLiteral("%1 %2,%3 - %4 - %5 - %6").arg(g.isoDate(), g.clock(), g.msPart(),
                g.pickS({ "root", "app.db", "app.api", "urllib3.connectionpool", "celery.worker" }),
                g.pickS({ "INFO", "INFO", "DEBUG", "WARNING", "ERROR", "CRITICAL" }), g.message());
        }, kPyTrace, 0.04) + builtinSampleLines(QStringLiteral("python-logging.json"));
        fs.append(f);
    }
    {
        Format f{ QStringLiteral("Python basicConfig"), Group::Builtin };
        f.builtinFile = QStringLiteral("python-basicconfig.json");
        f.lines = generate(109, N, [](Gen& g) {
            return QStringLiteral("%1:%2:%3").arg(g.pickS({ "INFO", "INFO", "DEBUG", "WARNING", "ERROR", "CRITICAL" }),
                g.pickS({ "root", "app.db", "app.api", "urllib3.connectionpool", "celery.worker" }), g.message());
        }, kPyTrace, 0.04) + builtinSampleLines(QStringLiteral("python-basicconfig.json"));
        fs.append(f);
    }

    // ---- 6 трудных границ ------------------------------------------------
    const auto hard = [&](const QString& name, quint32 seed, const QStringList& comps,
                          const std::function<QString(Gen&, const QString&)>& line) {
        Format f{ name, Group::Hard };
        Gen g(seed);
        for (int i = 0; i < N; ++i) {
            g.tick();
            const QString comp = comps.isEmpty() ? QString() : g.pickS(comps);
            QString c = comp;
            if (comps.isEmpty()) {
                // Открытый набор: названия не повторяются.
                c = QStringLiteral("%1-%2 %3").arg(g.pickS({ "node", "svc", "edge", "relay" })).arg(g.num(1000, 9999))
                        .arg(g.pickS({ "east", "west", "north", "south", "central" }) + QString::number(g.num(1, 99)));
            }
            f.lines.append(line(g, c));
            f.hardValues.append(c);
        }
        return f;
    };
    const auto ts = [](Gen& g) { return QStringLiteral("%1 %2.%3").arg(g.isoDate(), g.clock(), g.msPart()); };
    {
        Format f = hard(QStringLiteral("Hard: form follows"), 201, kComponents6, [&](Gen& g, const QString& c) {
            return QStringLiteral("%1 %2 %3 %4").arg(ts(g), c, g.level(), g.message());
        });
        f.hardKind = Kind::Text;
        fs.append(f);
    }
    {
        Format f = hard(QStringLiteral("Hard: padded"), 202, kComponents6, [&](Gen& g, const QString& c) {
            return QStringLiteral("%1 %2 %3%4").arg(ts(g), pad(g.level(), 5), pad(c, 24), g.message());
        });
        f.hardKind = Kind::Padded;
        fs.append(f);
    }
    {
        // Ширина 15: «Payment Gateway» — ровно 15 знаков, за ним один пробел.
        QStringList comps = { QStringLiteral("Order Service"), QStringLiteral("Payment Gateway"), QStringLiteral("DB"),
                              QStringLiteral("Inventory Sync"), QStringLiteral("Auth"), QStringLiteral("Mail Sender"),
                              QStringLiteral("Payment Gateway"), QStringLiteral("Payment Gateway") };
        Format f = hard(QStringLiteral("Hard: width"), 203, comps, [&](Gen& g, const QString& c) {
            return QStringLiteral("%1 %2 %3 %4").arg(ts(g), pad(g.level(), 5), pad(c, 15), g.message());
        });
        f.hardKind = Kind::Width;
        f.hardCount = 15;
        fs.append(f);
    }
    {
        const QStringList two = { QStringLiteral("Order Service"), QStringLiteral("Payment Gateway"),
                                  QStringLiteral("Auth Provider"), QStringLiteral("Cache Manager"),
                                  QStringLiteral("Mail Sender"), QStringLiteral("Report Builder") };
        Format f = hard(QStringLiteral("Hard: constant words"), 204, two, [&](Gen& g, const QString& c) {
            return QStringLiteral("%1 %2 %3 %4").arg(ts(g), g.level(), c, g.message());
        });
        f.hardKind = Kind::Words;
        f.hardCount = 2;
        fs.append(f);
    }
    {
        Format f = hard(QStringLiteral("Hard: closed set"), 205, kComponents6, [&](Gen& g, const QString& c) {
            return QStringLiteral("%1 %2 %3 %4").arg(ts(g), g.level(), c, g.message());
        });
        f.hardKind = Kind::Of;
        f.hardOf = kComponents6;
        fs.append(f);
    }
    {
        Format f = hard(QStringLiteral("Hard: open set"), 206, {}, [&](Gen& g, const QString& c) {
            return QStringLiteral("%1 %2 %3 %4").arg(ts(g), g.level(), c, g.message());
        });
        f.expectSplit = false;
        fs.append(f);
    }

    // ---- 15 диких --------------------------------------------------------
    const auto wild = [&](const QString& name, quint32 seed, const QVector<Kind>& kinds, const LineFn& fn,
                          const QStringList& cont = {}, double contChance = 0) {
        Format f{ name, Group::Wild };
        f.expectKinds = kinds;
        f.lines = generate(seed, N, fn, cont, contChance);
        fs.append(f);
    };
    wild(QStringLiteral("Android logcat"), 301, { Kind::Time, Kind::Int }, [](Gen& g) {
        return QStringLiteral("11-18 %1.%2 %3 %4 %5 %6: %7").arg(g.clock(), g.msPart(), rpad(QString::number(g.num(100, 4000)), 5),
            rpad(QString::number(g.num(100, 9000)), 5), g.pickS({ "I", "I", "D", "W", "E", "V" }),
            g.pickS({ "ActivityManager", "PackageManager", "WifiService", "chromium", "OkHttp" }), g.message());
    });
    wild(QStringLiteral("glog / klog"), 302, { Kind::Time, Kind::Int }, [](Gen& g) {
        return QStringLiteral("%1%2 %3.%4%5 %6 %7:%8] %9").arg(g.pickS({ "I", "I", "I", "W", "E" }), QStringLiteral("1118"), g.clock(),
            g.msPart(), QString::number(g.num(100, 999)), rpad(QString::number(g.num(1, 99999)), 7),
            g.pickS({ "server.go", "controller.go", "reflector.go", "main.cc" })).arg(g.num(10, 900)).arg(g.message());
    });
    wild(QStringLiteral("zap console"), 303, { Kind::Time, Kind::Level, Kind::Path }, [](Gen& g) {
        QString line = QStringLiteral("%1T%2.%3Z\t%4\t%5:%6\t%7").arg(g.isoDate(), g.clock(), g.msPart(),
            g.pickS({ "info", "info", "debug", "warn", "error" }), g.pickS({ "server/main.go", "api/handler.go", "store/db.go" }))
            .arg(g.num(10, 400)).arg(g.message());
        if (g.chance(0.5))
            line += QStringLiteral("\t{\"port\": %1}").arg(g.num(1000, 9000));
        return line;
    });
    wild(QStringLiteral("PostgreSQL"), 304, { Kind::Time, Kind::Int }, [](Gen& g) {
        return QStringLiteral("%1 %2.%3 UTC [%4] %5:  %6").arg(g.isoDate(), g.clock(), g.msPart()).arg(g.num(1000, 30000))
            .arg(g.pickS({ "LOG", "LOG", "LOG", "ERROR", "WARNING", "FATAL", "STATEMENT" }),
                 g.pickS({ QStringLiteral("database system is ready to accept connections"),
                          QStringLiteral("checkpoint starting: time"),
                          QStringLiteral("duration: %1.%2 ms  statement: SELECT * FROM orders").arg(g.num(1, 999)).arg(g.num(100, 999)),
                          QStringLiteral("relation \"%1\" does not exist at character %2").arg(g.word()).arg(g.num(10, 99)),
                          QStringLiteral("connection received: host=%1 port=%2").arg(g.ip()).arg(g.num(1024, 65000)),
                          QStringLiteral("automatic vacuum of table \"app.public.%1\"").arg(g.word()) }));
    });
    wild(QStringLiteral("MySQL error"), 305, { Kind::Time, Kind::Int }, [](Gen& g) {
        return QStringLiteral("%1T%2.%3%4Z %5 [%6] [MY-0%7] [%8] %9").arg(g.isoDate(), g.clock(), g.msPart(), QString::number(g.num(100, 999)))
            .arg(g.num(0, 12)).arg(g.pickS({ "System", "Warning", "Note", "ERROR" })).arg(g.num(10000, 13999))
            .arg(g.pickS({ "Server", "InnoDB", "Repl" }), g.message());
    });
    wild(QStringLiteral("Redis"), 306, { Kind::Int, Kind::Time }, [](Gen& g) {
        return QStringLiteral("%1:%2 18 Nov 2026 %3.%4 %5 %6").arg(g.num(1, 9999)).arg(g.pickS({ "M", "M", "S", "C" }), g.clock(),
            g.msPart(), g.pickS({ "*", "*", "#", "-", "." }),
            g.pickS({ QStringLiteral("Ready to accept connections tcp"), QStringLiteral("DB saved on disk"),
                      QStringLiteral("Background saving started by pid %1").arg(g.num(100, 9999)),
                      QStringLiteral("%1 changes in 60 seconds. Saving...").arg(g.num(1, 10000)),
                      QStringLiteral("Connection with replica %1:6379 lost.").arg(g.ip()),
                      QStringLiteral("WARNING overcommit_memory is set to 0!") }));
    });
    wild(QStringLiteral("HAProxy"), 307, { Kind::Time, Kind::Ip, Kind::Int }, [](Gen& g) {
        return QStringLiteral("Nov 18 %1 lb01 haproxy[%2]: %3:%4 [18/Nov/2026:%5.%6] %7 %8/%9 ").arg(g.clock()).arg(g.num(1000, 1003))
            .arg(g.ip()).arg(g.num(1024, 65000)).arg(g.clock(), g.msPart(), g.pickS({ "http-in", "https-in" }),
                 g.pickS({ "app", "static" }), g.pickS({ "web01", "web02" }))
            + QStringLiteral("%1/%2/%3/%4/%5 %6 %7 - - ---- %8/%8/0/0/0 0/0 \"%9\"").arg(g.num(0, 9)).arg(g.num(0, 9)).arg(g.num(0, 9))
                  .arg(g.num(0, 99)).arg(g.num(0, 999)).arg(g.pickS({ "200", "200", "302", "404", "503" })).arg(g.num(100, 90000))
                  .arg(g.num(1, 99)).arg(QStringLiteral("GET /%1 HTTP/1.1").arg(g.word()));
    });
    wild(QStringLiteral("dmesg"), 308, { Kind::Num }, [](Gen& g) {
        const QString t = QStringLiteral("%1.%2").arg(g.num(0, 99999)).arg(g.num(0, 999999), 6, 10, QLatin1Char('0'));
        return QStringLiteral("[%1] %2").arg(rpad(t, 12), g.pickS({
            QStringLiteral("usb 1-1: new high-speed USB device number %1 using xhci_hcd").arg(g.num(2, 9)),
            QStringLiteral("EXT4-fs (sda1): mounted filesystem with ordered data mode"),
            QStringLiteral("Linux version 6.1.0-13-amd64 (debian-kernel@lists.debian.org)"),
            QStringLiteral("e1000e 0000:00:1f.6 eth0: NIC Link is Up 1000 Mbps Full Duplex"),
            QStringLiteral("audit: type=1400 audit(1700315736.%1:%2): apparmor=\"STATUS\"").arg(g.num(100, 999)).arg(g.num(2, 99)),
            QStringLiteral("Out of memory: Killed process %1 (java)").arg(g.num(100, 9999)) }));
    });
    wild(QStringLiteral("log4net"), 309, { Kind::Time, Kind::Int, Kind::Level }, [](Gen& g) {
        return QStringLiteral("%1 %2,%3 [%4] %5 %6 - %7").arg(g.isoDate(), g.clock(), g.msPart()).arg(g.num(1, 40))
            .arg(pad(g.pickS({ "INFO", "INFO", "DEBUG", "WARN", "ERROR", "FATAL" }), 5),
                 g.pickS({ "MyApp.Program", "MyApp.Data.Repository", "MyApp.Web.Startup" }), g.message());
    }, kDotnetTrace, 0.03);
    wild(QStringLiteral("NLog"), 310, { Kind::Time, Kind::Level }, [](Gen& g) {
        return QStringLiteral("%1 %2.%3%4|%5|%6|%7").arg(g.isoDate(), g.clock(), g.msPart(), QString::number(g.num(0, 9)),
            g.pickS({ "INFO", "INFO", "DEBUG", "WARN", "ERROR", "TRACE" }),
            g.pickS({ "MyApp.Program", "MyApp.Data.Repository", "MyApp.Web.Startup" }), g.message());
    }, kDotnetTrace, 0.03);
    wild(QStringLiteral("Apache error"), 311, { Kind::Time }, [](Gen& g) {
        const QString client = g.chance(0.7) ? QStringLiteral("[client %1:%2] ").arg(g.ip()).arg(g.num(1024, 65000)) : QString();
        return QStringLiteral("[Wed Nov 18 %1.%2%3 2026] [%4] [pid %5:tid %6] %7%8").arg(g.clock(), g.msPart(), QString::number(g.num(100, 999)),
            g.pickS({ "core:error", "ssl:warn", "mpm_event:notice", "authz_core:error" })).arg(g.num(1000, 9999)).arg(g.num(100000, 999999))
            .arg(client, g.pickS({ QStringLiteral("AH00037: Symbolic link not allowed or link target not accessible: /var/www/html/%1").arg(g.word()),
                                   QStringLiteral("AH00489: Apache/2.4.58 (Unix) configured -- resuming normal operations"),
                                   QStringLiteral("AH01630: client denied by server configuration: /srv/%1").arg(g.word()) }));
    });
    wild(QStringLiteral("Windows CBS"), 312, { Kind::Time, Kind::Level }, [](Gen& g) {
        return QStringLiteral("%1 %2, %3 %4 %5").arg(g.isoDate(), g.clock(), pad(g.pickS({ "Info", "Info", "Info", "Warning", "Error" }), 21),
            pad(g.pickS({ "CBS", "CSI", "DPX" }), 6), g.message());
    });
    wild(QStringLiteral("Tomcat catalina"), 313, { Kind::Time, Kind::Level }, [](Gen& g) {
        return QStringLiteral("18-Nov-2026 %1.%2 %3 [%4] %5 %6").arg(g.clock(), g.msPart(), g.pickS({ "INFO", "INFO", "WARNING", "SEVERE" }),
            g.pickS({ "main", "http-nio-8080-exec-1", "Catalina-utility-2" }),
            g.pickS({ "org.apache.catalina.startup.Catalina.start", "org.apache.coyote.AbstractProtocol.init",
                      "org.apache.catalina.core.StandardService.startInternal" }), g.message());
    });
    wild(QStringLiteral("Squid access"), 314, { Kind::Num, Kind::Int, Kind::Ip }, [](Gen& g) {
        return QStringLiteral("17003%1.%2 %3 %4 %5/%6 %7 %8 http://%9.example.com/ - HIER_DIRECT/93.184.216.34 text/html")
            .arg(g.num(10000, 99999)).arg(g.msPart()).arg(rpad(QString::number(g.num(1, 9999)), 6)).arg(g.ip(),
                 g.pickS({ "TCP_MISS", "TCP_HIT", "TCP_REFRESH_MODIFIED" }), g.pickS({ "200", "200", "304" }))
            .arg(g.num(100, 90000)).arg(g.pickS({ "GET", "GET", "POST" }), g.word());
    });
    wild(QStringLiteral("RabbitMQ"), 315, { Kind::Time }, [](Gen& g) {
        return QStringLiteral("%1 %2.%3%4+00:00 [%5] <0.%6.0> %7").arg(g.isoDate(), g.clock(), g.msPart(), QString::number(g.num(100, 999)),
            g.pickS({ "info", "info", "warning", "error", "debug" })).arg(g.num(100, 999)).arg(g.message());
    });
    return fs;
}

} // namespace inferencecorpus

#endif // INFERENCECORPUS_H
