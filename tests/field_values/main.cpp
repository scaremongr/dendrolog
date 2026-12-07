// Значения поля (F-20): ядро FieldValues и секция Values дока Log Fields.
//
//   1. collect на обоих бэкендах, одна и слитая вкладка (у второго файла своя
//      схема без колонки Thread — его записи «(no value)»), против перебора
//      записей модели: поля первой строки каждой показанной записи через
//      LogModel::fieldsOf (FieldSource, GUI-поток) — числа значений,
//      «(empty)», «(no value)», записи; многострочная запись — один раз;
//      порядок (по убыванию, равные — по первой встрече) и повтор — тот же
//      список; под фильтрами уровней и по полю — только показанные; бэкенды
//      согласны; отмена; колонки нет во вкладке — все «(no value)».
//   2. Пустое значение; предел словаря — «other» и capped.
//   3. FieldValuesPanel: скрытая не считает, показанная считает, поиск,
//      следует за фильтром и дозаписью, Show Only / Hide — правило по полю с
//      регексом ровно значения оставляет (убирает) ровно записи с ним,
//      Highlight и Copy, служебные строки без действий, смена поля, без
//      модели — пусто.
//   4. Background-извлекатель (подставной, шлагбаум): секция считает в пуле,
//      на GUI-потоке ни одного extract; итог = тот же шаблон Inline.

#include "blockingextractor.h"
#include "fieldsource.h"
#include "fieldvalues.h"
#include "fieldvaluespanel.h"
#include "filterruleset.h"
#include "logmodel.h"
#include "logscan.h"
#include "testdocuments.h"

#include <QApplication>
#include <QClipboard>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QMenu>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTreeView>

#include <cstdio>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const QString& what)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "[FAIL] %s\n", qPrintable(what));
        std::fflush(stderr);
    }
}

struct Expected {
    QHash<QString, qint64> counts;
    QHash<QString, qint64> firstRecord;   // номер записи первой встречи
    qint64 records = 0;
    qint64 empty = 0;
    qint64 noValue = 0;
};

// Перебор записей модели обычным API (entryAt, logicalRecordLines, fieldsOf),
// без снапшота и без FieldScanner.
Expected bruteForce(LogModel& model, const QString& field)
{
    Expected out;
    const int column = int(model.availableFields().indexOf(field));
    int prevId = 0;
    const LogFile* prevFile = nullptr;
    bool first = true;
    for (int r = 0; r < model.rowCount(); ++r) {
        const auto entry = model.entryAt(r);
        const LogFile* file = entry->sourceFile().get();
        const bool newRecord = entry->isPlainText() || first || entry->logicalEntryId() != prevId || file != prevFile;
        first = false;
        prevId = entry->logicalEntryId();
        prevFile = file;
        if (!newRecord)
            continue;
        ++out.records;
        const auto lines = model.logicalRecordLines(entry);
        const auto head = lines.isEmpty() ? entry : lines.constFirst();
        const LogEntryFields fields = model.fieldsOf(*head);
        if (column < 0 || !fields.has(column)) {
            ++out.noValue;
            continue;
        }
        const QString value = fields.value(column, head->message());
        if (value.isEmpty()) {
            ++out.empty;
            continue;
        }
        if (!out.counts.contains(value))
            out.firstRecord.insert(value, out.records);
        ++out.counts[value];
    }
    return out;
}

bool agrees(const FieldValues::Result& got, const Expected& want, QString* why)
{
    if (got.records != want.records || got.empty != want.empty || got.noValue != want.noValue
        || got.values.size() != want.counts.size() || got.other != 0 || got.capped || got.cancelled) {
        *why = QStringLiteral("записей %1 / %2, пустых %3 / %4, без поля %5 / %6, значений %7 / %8, other %9")
                   .arg(got.records).arg(want.records).arg(got.empty).arg(want.empty).arg(got.noValue)
                   .arg(want.noValue).arg(got.values.size()).arg(want.counts.size()).arg(got.other);
        return false;
    }
    for (int i = 0; i < got.values.size(); ++i) {
        const FieldValues::Value& v = got.values[i];
        if (want.counts.value(v.text, -1) != v.count) {
            *why = QStringLiteral("значение «%1»: %2 / %3").arg(v.text).arg(v.count).arg(want.counts.value(v.text, -1));
            return false;
        }
        if (i > 0) {
            const FieldValues::Value& p = got.values[i - 1];
            if (p.count < v.count || (p.count == v.count && p.firstRow >= v.firstRow)) {
                *why = QStringLiteral("порядок: «%1» (%2) перед «%3» (%4)").arg(p.text).arg(p.count).arg(v.text).arg(v.count);
                return false;
            }
        }
    }
    return true;
}

bool sameList(const FieldValues::Result& a, const FieldValues::Result& b)
{
    if (a.values.size() != b.values.size() || a.records != b.records || a.noValue != b.noValue || a.empty != b.empty)
        return false;
    for (int i = 0; i < a.values.size(); ++i) {
        if (a.values[i].text != b.values[i].text || a.values[i].count != b.values[i].count)
            return false;
    }
    return true;
}

QHash<QString, qint64> asMap(const FieldValues::Result& r)
{
    QHash<QString, qint64> out;
    for (const auto& v : r.values)
        out.insert(v.text, v.count);
    out.insert(QStringLiteral("\x01empty"), r.empty);
    out.insert(QStringLiteral("\x01none"), r.noValue);
    return out;
}

const QString kWorkerSchema = LineTemplateSchema::definition(
    QStringLiteral("{Timestamp:time} [{Worker}] {Level:level} {?- ?}{Message}"));

testdocs::Document load(int backend, const QStringList& paths)
{
    testdocs::Document doc = backend == 0 ? testdocs::buildResident(paths, testdocs::buildSchema())
                                          : testdocs::buildIndexed(paths, testdocs::buildSchema());
    // Второй файл слитой вкладки — своя схема с другой колонкой (Worker):
    // Thread у него нет, раскладка вкладки — объединение.
    if (paths.size() > 1)
        testdocs::fileSchema(doc, paths[1], kWorkerSchema);
    doc.model->setAvailableFields(doc.layout.columns);
    return doc;
}

FieldValues::Result collectNow(LogModel& model, const QString& field, const std::atomic_bool* cancel = nullptr)
{
    return FieldValues::collect(model.scanSnapshot(true), model.fieldSource().scanner(),
                                int(model.availableFields().indexOf(field)), cancel);
}

// ---------------------------------------------------------------------------
// 1. collect против перебора
// ---------------------------------------------------------------------------

void testCollect(const QDir& tmp)
{
    const QString path = testdocs::writeFile(
        tmp, QStringLiteral("values.log"),
        testdocs::makeLogBytes(4000, 41, "\n", testdocs::fixtureBaseTime(), /*withPreamble=*/true,
                               /*trailingNewline=*/true, /*monotonic=*/false));
    const QString other = testdocs::writeFile(
        tmp, QStringLiteral("values-other.log"),
        testdocs::makeLogBytes(700, 9, "\n", testdocs::fixtureBaseTime().addSecs(60), false, true, true));
    QVector<QHash<QString, qint64>> perBackend;
    for (int backend = 0; backend < 2; ++backend) {
        const QString label = backend == 0 ? QStringLiteral("резидентный") : QStringLiteral("индексный");
        for (int merged = 0; merged < 2; ++merged) {
            const QString name = label + (merged ? QStringLiteral(", слитая вкладка") : QString());
            testdocs::Document doc = load(backend, merged ? QStringList{path, other} : QStringList{path});
            check(doc.errors.isEmpty(), name + QStringLiteral(": загрузка ") + doc.errors.join(QLatin1Char(';')));
            LogModel& model = *doc.model;
            check(model.availableFields().contains(QStringLiteral("Thread"))
                      && (merged == 0) != model.availableFields().contains(QStringLiteral("Worker")),
                  name + QStringLiteral(": колонки вкладки %1").arg(model.availableFields().join(QLatin1Char(','))));
            QString why;
            for (const QString& field : {QStringLiteral("Thread"), QStringLiteral("Level"), QStringLiteral("Message")}) {
                const Expected want = bruteForce(model, field);
                const FieldValues::Result got = collectNow(model, field);
                check(agrees(got, want, &why) && !got.values.isEmpty(),
                      name + QStringLiteral(": %1 = перебор (%2 значений, %3 записей, без поля %4) %5")
                                 .arg(field).arg(got.values.size()).arg(want.records).arg(want.noValue).arg(why));
                // Многострочные записи — один раз: записей меньше строк.
                check(got.records < model.rowCount(),
                      name + QStringLiteral(": %1 — запись считается один раз (%2 записей, %3 строк)")
                                 .arg(field).arg(got.records).arg(model.rowCount()));
                check(sameList(got, collectNow(model, field)), name + QStringLiteral(": %1 — повтор даёт тот же список").arg(field));
                if (merged && field == QStringLiteral("Thread"))
                    check(got.noValue >= 700, name + QStringLiteral(": строки файла без колонки — «(no value)» (%1)").arg(got.noValue));
                if (!merged && field == QStringLiteral("Thread"))
                    check(got.noValue == 3 && got.values.size() == 4,
                          name + QStringLiteral(": Thread — четыре потока и три строки преамбулы без поля (%1, %2)")
                                     .arg(got.values.size()).arg(got.noValue));
            }
            if (merged) {
                const FieldValues::Result worker = collectNow(model, QStringLiteral("Worker"));
                check(agrees(worker, bruteForce(model, QStringLiteral("Worker")), &why),
                      name + QStringLiteral(": колонка второго файла (Worker) = перебор ") + why);
            } else {
                perBackend.append(asMap(collectNow(model, QStringLiteral("Thread"))));
            }
            // Колонки нет во вкладке — все записи «(no value)».
            const FieldValues::Result none = FieldValues::collect(model.scanSnapshot(true), model.fieldSource().scanner(), 99);
            check(none.values.isEmpty() && none.noValue == none.records && none.records > 0,
                  name + QStringLiteral(": колонки нет — все без значения"));

            // Фильтр уровней — только показанные строки.
            model.setLogLevelFilter(QSet<LogLevel>{LogLevel::Error, LogLevel::Warn});
            check(testdocs::settle(model, 0), name + QStringLiteral(": фильтр уровней"));
            Expected want = bruteForce(model, QStringLiteral("Thread"));
            FieldValues::Result got = collectNow(model, QStringLiteral("Thread"));
            check(agrees(got, want, &why) && want.records > 0 && want.records < 4000,
                  name + QStringLiteral(": под фильтром уровней — показанные (%1 записей) %2").arg(want.records).arg(why));
            model.setLogLevelFilter(QSet<LogLevel>());
            // Правило по полю: Thread содержит «worker» — записи целиком.
            FilterRule rule;
            rule.text = QStringLiteral("worker");
            rule.fieldName = QStringLiteral("Thread");
            FilterRuleSet rules;
            rules.rules << rule;
            rules.bindFields(model.availableFields());
            model.setFilterRules(rules);
            check(testdocs::settle(model, 0), name + QStringLiteral(": правило по полю"));
            want = bruteForce(model, QStringLiteral("Thread"));
            got = collectNow(model, QStringLiteral("Thread"));
            check(agrees(got, want, &why) && got.values.size() == 2 && got.noValue == 0,
                  name + QStringLiteral(": под правилом по полю — два потока worker-* (%1) %2").arg(got.values.size()).arg(why));
            model.setFilterRules(FilterRuleSet());
            check(testdocs::settle(model, 0), name + QStringLiteral(": фильтр снят"));

            std::atomic_bool cancel{true};
            check(collectNow(model, QStringLiteral("Thread"), &cancel).cancelled, name + QStringLiteral(": отмена"));
        }
    }
    check(perBackend.size() == 2 && perBackend[0] == perBackend[1], QStringLiteral("бэкенды дают одни и те же значения"));
}

// ---------------------------------------------------------------------------
// 2. Пустое значение и предел словаря
// ---------------------------------------------------------------------------

void testEmptyAndCap(const QDir& tmp)
{
    QByteArray bytes;
    for (int i = 0; i < 30; ++i)
        bytes += "2026-03-05 10:00:0" + QByteArray::number(i % 10) + ".000 [main] INFO - "
                 + (i % 3 == 0 ? QByteArray() : QByteArray("text ") + QByteArray::number(i % 2)) + "\n";
    const QString path = testdocs::writeFile(tmp, QStringLiteral("empty.log"), bytes);
    for (int backend = 0; backend < 2; ++backend) {
        testdocs::Document doc = load(backend, {path});
        const Expected want = bruteForce(*doc.model, QStringLiteral("Message"));
        const FieldValues::Result got = collectNow(*doc.model, QStringLiteral("Message"));
        QString why;
        check(agrees(got, want, &why) && got.records == 30,
              QStringLiteral("пустое значение, бэкенд %1: = перебор (пустых %2, без поля %3) %4")
                  .arg(backend).arg(got.empty).arg(got.noValue).arg(why));
        check(got.empty + got.noValue == 10 && got.values.size() == 2 && got.values[0].count == 10,
              QStringLiteral("пустое значение, бэкенд %1: 10 пустых, два значения по 10 (%2 + %3)")
                  .arg(backend).arg(got.empty).arg(got.noValue));
    }

    // Предел словаря: 10 500 разных потоков — 10 000 значений и 500 «other».
    QByteArray many;
    const int distinct = FieldValues::kMaxValues + 500;
    for (int i = 0; i < distinct; ++i)
        many += "2026-03-05 10:00:00.000 [t" + QByteArray::number(i) + "] INFO - m\n";
    for (int i = 0; i < 20; ++i)
        many += "2026-03-05 10:00:01.000 [t7] INFO - m\n";
    const QString manyPath = testdocs::writeFile(tmp, QStringLiteral("many.log"), many);
    testdocs::Document doc = load(0, {manyPath});
    const FieldValues::Result got = collectNow(*doc.model, QStringLiteral("Thread"));
    check(got.capped && got.values.size() == FieldValues::kMaxValues && got.other == 500
              && got.records == distinct + 20 && got.values.first().text == QStringLiteral("t7")
              && got.values.first().count == 21,
          QStringLiteral("предел словаря: %1 значений, other %2, первое «%3» %4")
              .arg(got.values.size()).arg(got.other).arg(got.values.value(0).text).arg(got.values.value(0).count));
}

// ---------------------------------------------------------------------------
// 3. Секция Values
// ---------------------------------------------------------------------------

// Строк модели, у первой строки записи которых поле равно value.
qint64 recordsWithValue(LogModel& model, const QString& field, const QString& value)
{
    const Expected e = bruteForce(model, field);
    return e.counts.value(value, 0);
}

void testPanel(const QDir& tmp)
{
    for (int backend = 0; backend < 2; ++backend) {
        const QString name = backend == 0 ? QStringLiteral("секция, резидентный") : QStringLiteral("секция, индексный");
        const QString path = testdocs::writeFile(
            tmp, QStringLiteral("panel-%1.log").arg(backend),
            testdocs::makeLogBytes(3000, 77, "\n", testdocs::fixtureBaseTime(), false, true, true));
        testdocs::Document doc = load(backend, {path});
        LogModel& model = *doc.model;
        FieldValuesPanel panel;
        panel.resize(420, 360);
        int collected = 0, filters = 0, highlights = 0;
        QString filterField, filterRegex, highlightValue;
        bool filterExclude = false;
        QObject::connect(&panel, &FieldValuesPanel::collected, [&collected]() { ++collected; });
        QObject::connect(&panel, &FieldValuesPanel::filterRequested,
                         [&](const QString& field, const QString& regex, bool exclude) {
                             ++filters;
                             filterField = field;
                             filterRegex = regex;
                             filterExclude = exclude;
                         });
        QObject::connect(&panel, &FieldValuesPanel::highlightRequested, [&](const QString& value) {
            ++highlights;
            highlightValue = value;
        });
        // Скрытая секция не считает.
        panel.setModel(&model);
        panel.setField(1, QStringLiteral("Thread"));
        check(!panel.isComputing() && !panel.hasResult(), name + QStringLiteral(": скрытая секция не считает"));
        panel.show();
        check(testdocs::waitFor([&]() { return collected == 1 && !panel.isComputing(); }),
              name + QStringLiteral(": показанная — считает"));
        Expected want = bruteForce(model, QStringLiteral("Thread"));
        QString why;
        check(agrees(panel.result(), want, &why) && panel.rowCount() == want.counts.size(),
              name + QStringLiteral(": таблица — значения показанных строк (%1 строк) %2").arg(panel.rowCount()).arg(why));
        check(panel.statusText().startsWith(QStringLiteral("4 values · ")) && panel.statusText().contains(QStringLiteral("entries")),
              name + QStringLiteral(": подпись «%1»").arg(panel.statusText()));
        for (int r = 0; r < panel.rowCount(); ++r)
            check(panel.rowKind(r) == FieldValuesPanel::RowKind::Value
                      && panel.countAt(r) == want.counts.value(panel.valueAt(r)),
                  name + QStringLiteral(": строка %1 «%2» %3").arg(r).arg(panel.valueAt(r)).arg(panel.countAt(r)));
        // Поиск по значению.
        panel.setSearchText(QStringLiteral("WORKER"));
        check(panel.rowCount() == 2, name + QStringLiteral(": поиск без регистра (%1)").arg(panel.rowCount()));
        panel.setSearchText(QString());

        // Show Only: правило по полю с регексом ровно значения.
        const QString top = panel.valueAt(0);
        const qint64 topCount = panel.countAt(0);
        panel.requestAction(0, FieldValuesPanel::Action::ShowOnly);
        check(filters == 1 && !filterExclude && filterField == QStringLiteral("Thread")
                  && filterRegex == FieldValues::exactRegex(top),
              name + QStringLiteral(": Show Only — правило по полю Thread «%1»").arg(filterRegex));
        const auto applyRule = [&](bool exclude) {
            FilterRule rule;
            rule.text = filterRegex;
            rule.fieldName = filterField;
            rule.isRegex = true;
            rule.caseSensitive = true;
            rule.action = exclude ? FilterRule::Action::Exclude : FilterRule::Action::Include;
            FilterRuleSet rules;
            rules.rules << rule;
            rules.bindFields(model.availableFields());
            model.setFilterRules(rules);
            return testdocs::settle(model, 0);
        };
        check(applyRule(false), name + QStringLiteral(": правило Show Only применено"));
        want = bruteForce(model, QStringLiteral("Thread"));
        check(want.records == topCount && want.counts.size() == 1 && want.counts.value(top) == topCount,
              name + QStringLiteral(": Show Only оставляет ровно записи с «%1» (%2 / %3)").arg(top).arg(want.records).arg(topCount));
        // Секция следует за фильтром.
        check(testdocs::waitFor([&]() { return collected >= 2 && !panel.isComputing(); }) && panel.rowCount() == 1
                  && panel.valueAt(0) == top && panel.countAt(0) == topCount,
              name + QStringLiteral(": секция следует за фильтром (%1 строк)").arg(panel.rowCount()));
        check(panel.statusText().startsWith(QStringLiteral("1 value · %1 entries").arg(topCount)),
              name + QStringLiteral(": одно значение — «1 value» (%1)").arg(panel.statusText()));
        panel.requestAction(0, FieldValuesPanel::Action::Hide);
        check(filters == 2 && filterExclude, name + QStringLiteral(": Hide — то же правило исключением"));
        check(applyRule(true), name + QStringLiteral(": правило Hide применено"));
        want = bruteForce(model, QStringLiteral("Thread"));
        check(!want.counts.contains(top) && recordsWithValue(model, QStringLiteral("Thread"), top) == 0
                  && want.counts.size() == 3,
              name + QStringLiteral(": Hide убирает ровно записи с «%1» (%2 значений)").arg(top).arg(want.counts.size()));
        model.setFilterRules(FilterRuleSet());
        check(testdocs::settle(model, 0), name + QStringLiteral(": фильтр снят"));
        check(testdocs::waitFor([&]() { return !panel.isComputing() && panel.rowCount() == 4; }),
              name + QStringLiteral(": фильтр снят — снова все значения"));
        panel.requestAction(0, FieldValuesPanel::Action::Highlight);
        check(highlights == 1 && highlightValue == top, name + QStringLiteral(": Highlight — значением"));
        panel.requestAction(0, FieldValuesPanel::Action::Copy);
        check(QGuiApplication::clipboard()->text() == top, name + QStringLiteral(": Copy Value"));
        {
            std::unique_ptr<QMenu> menu(panel.createMenu(0));
            QStringList names;
            for (QAction* a : menu->actions())
                if (!a->isSeparator())
                    names << a->objectName();
            check(names == QStringList{QStringLiteral("fieldValueShowOnly"), QStringLiteral("fieldValueHide"),
                                       QStringLiteral("fieldValueHighlight"), QStringLiteral("fieldValueCopy"),
                                       QStringLiteral("fieldValueCopyRow"), QStringLiteral("fieldValueCopyTable")},
                  name + QStringLiteral(": меню значения %1").arg(names.join(QLatin1Char(','))));
        }

        // Дозапись: секция пересчитывает.
        const int before = collected;
        QByteArray tail;
        for (int i = 0; i < 50; ++i)
            tail += "2026-03-05 23:00:00.000 [appended] INFO - tail " + QByteArray::number(i) + "\n";
        const bool appended = backend == 0 ? testdocs::appendResidentTail(doc, 0, tail, testdocs::buildSchema())
                                           : testdocs::appendIndexedTail(doc, 0, tail, testdocs::buildSchema());
        check(appended && testdocs::settle(model, 0), name + QStringLiteral(": дозапись"));
        check(testdocs::waitFor([&]() { return collected > before && !panel.isComputing(); })
                  && panel.rowCount() == 5 && panel.result().records == bruteForce(model, QStringLiteral("Thread")).records,
              name + QStringLiteral(": секция следует за дозаписью (%1 строк)").arg(panel.rowCount()));
        bool appendedRow = false;
        for (int r = 0; r < panel.rowCount(); ++r)
            appendedRow = appendedRow || (panel.valueAt(r) == QStringLiteral("appended") && panel.countAt(r) == 50);
        check(appendedRow, name + QStringLiteral(": дописанное значение — 50 записей"));

        // Скрытая — на фильтр не пересчитывает; показанная — досчитывает.
        panel.hide();
        const int hiddenBefore = collected;
        model.setLogLevelFilter(QSet<LogLevel>{LogLevel::Error});
        check(testdocs::settle(model, 0), name + QStringLiteral(": фильтр уровней"));
        QCoreApplication::processEvents();
        check(!panel.isComputing() && collected == hiddenBefore, name + QStringLiteral(": скрытая не пересчитывает"));
        panel.show();
        want = bruteForce(model, QStringLiteral("Thread"));
        check(testdocs::waitFor([&]() { return collected > hiddenBefore && !panel.isComputing(); })
                  && agrees(panel.result(), want, &why),
              name + QStringLiteral(": после показа — значения показанных строк ") + why);

        // Другое поле.
        panel.setField(2, QStringLiteral("Level"));
        check(testdocs::waitFor([&]() { return panel.hasResult() && !panel.isComputing(); })
                  && panel.rowCount() == 1 && panel.valueAt(0) == QStringLiteral("ERROR"),
              name + QStringLiteral(": поле Level под фильтром Error — одно значение"));
        // Поля нет во вкладке.
        panel.setField(0, QStringLiteral("Nope"));
        QCoreApplication::processEvents();
        check(!panel.hasResult() && panel.rowCount() == 0, name + QStringLiteral(": поля нет — пусто"));
        // Служебная строка: колонка Message у пустой модели не нужна — проверим
        // «(no value)» на преамбуле нет; модель ушла — пусто.
        panel.setModel(nullptr);
        check(panel.rowCount() == 0 && !panel.hasResult() && !panel.isComputing(),
              name + QStringLiteral(": без модели — пусто"));
    }
}

// Служебные строки «(empty)» и «(no value)» — в конце и без действий.
void testSpecialRows(const QDir& tmp)
{
    QByteArray bytes = "preamble without fields\n";
    for (int i = 0; i < 30; ++i)
        bytes += "2026-03-05 10:00:0" + QByteArray::number(i % 10) + ".000 [main] INFO - "
                 + (i % 3 == 0 ? QByteArray() : QByteArray("text")) + "\n";
    const QString path = testdocs::writeFile(tmp, QStringLiteral("special.log"), bytes);
    testdocs::Document doc = load(0, {path});
    FieldValuesPanel panel;
    panel.setModel(doc.model.get());
    panel.setField(3, QStringLiteral("Message"));
    panel.show();
    check(testdocs::waitFor([&]() { return panel.hasResult() && !panel.isComputing(); }), QStringLiteral("служебные: посчитано"));
    int emptyRow = -1, noneRow = -1;
    for (int r = 0; r < panel.rowCount(); ++r) {
        if (panel.rowKind(r) == FieldValuesPanel::RowKind::Empty)
            emptyRow = r;
        if (panel.rowKind(r) == FieldValuesPanel::RowKind::NoValue)
            noneRow = r;
    }
    check(noneRow >= 0 && noneRow == panel.rowCount() - 1 && panel.countAt(noneRow) == panel.result().noValue,
          QStringLiteral("служебные: «(no value)» — последней (%1 из %2)").arg(noneRow).arg(panel.rowCount()));
    int filters = 0;
    QString regex;
    QObject::connect(&panel, &FieldValuesPanel::filterRequested, [&](const QString&, const QString& re, bool) {
        ++filters;
        regex = re;
    });
    panel.requestAction(noneRow, FieldValuesPanel::Action::ShowOnly);
    panel.requestAction(noneRow, FieldValuesPanel::Action::Copy);
    check(filters == 0, QStringLiteral("служебные: у «(no value)» действий нет"));
    // У «(empty)» тоже нет: правило фильтра в пустом поле не ищет.
    check(emptyRow >= 0 && emptyRow < noneRow && panel.countAt(emptyRow) == panel.result().empty,
          QStringLiteral("служебные: «(empty)» перед «(no value)» (%1)").arg(emptyRow));
    panel.requestAction(emptyRow, FieldValuesPanel::Action::ShowOnly);
    check(filters == 0, QStringLiteral("служебные: у «(empty)» действий нет"));
    (void)regex;
}

// ---------------------------------------------------------------------------
// 4. Background-извлекатель
// ---------------------------------------------------------------------------

void testBackground(const QDir& tmp)
{
    const QString path = testdocs::writeFile(
        tmp, QStringLiteral("slow.log"),
        testdocs::makeLogBytes(2000, 5, "\n", testdocs::fixtureBaseTime(), false, true, true));
    for (int backend = 0; backend < 2; ++backend) {
        const QString name = backend == 0 ? QStringLiteral("фоновый, резидентный") : QStringLiteral("фоновый, индексный");
        testdocs::Document doc = backend == 0 ? testdocs::buildResident({path}, QString())
                                              : testdocs::buildIndexed({path}, QString());
        LogModel& model = *doc.model;
        auto gate = std::make_shared<testdocs::Gate>();
        const FileSchemaPtr slow = testdocs::blockingSchema(doc.layout, gate);
        const FileSchemaPtr fast = doc.layout.schemaFor(LineTemplateSchema::definition(testdocs::fixtureTemplate()));
        model.setAvailableFields(doc.layout.columns);
        // Эталон — тот же шаблон Inline.
        FileSchemaSet fastSet;
        fastSet.fallback = fast;
        model.setFileSchemas(fastSet);
        const FieldValues::Result reference = collectNow(model, QStringLiteral("Thread"));
        FileSchemaSet slowSet;
        slowSet.fallback = slow;
        model.setFileSchemas(slowSet);
        check(model.fieldSource().hasBackgroundSchema(), name + QStringLiteral(": схема Background"));

        gate->close();
        FieldValuesPanel panel;
        panel.setModel(&model);
        panel.setField(1, QStringLiteral("Thread"));
        panel.show();
        check(testdocs::waitFor([&]() { return gate->waiting.load() >= 1; }, 20000) && panel.isComputing()
                  && !panel.hasResult(),
              name + QStringLiteral(": расчёт стоит у шлагбаума, секция «считает»"));
        QCoreApplication::processEvents();
        check(gate->guiCalls.load() == 0, name + QStringLiteral(": на GUI-потоке ни одного extract"));
        gate->release();
        check(testdocs::waitFor([&]() { return panel.hasResult() && !panel.isComputing(); })
                  && sameList(panel.result(), reference) && reference.values.size() == 4,
              name + QStringLiteral(": итог = тот же шаблон Inline (%1 значений)").arg(panel.result().values.size()));
        check(gate->guiCalls.load() == 0 && gate->calls.load() > 0,
              name + QStringLiteral(": extract — только в воркере (%1 вызовов, на GUI %2)")
                         .arg(gate->calls.load()).arg(gate->guiCalls.load()));
        // Закрытие посреди расчёта: деструктор отменяет и ждёт.
        gate->close();
        model.setLogLevelFilter(QSet<LogLevel>{LogLevel::Error});
        check(testdocs::settle(model, 0), name + QStringLiteral(": фильтр"));
        testdocs::waitFor([&]() { return gate->waiting.load() >= 1 || !panel.isComputing(); }, 5000);
        gate->release();
    }
}

void testTableTsvCopy(const QDir& tmp)
{
    QByteArray bytes = "preamble line without fields\n"
                       "another preamble line\n";
    for (int i = 0; i < 1234; ++i)
        bytes += "2026-03-05 10:00:00.000 [alpha] INFO - msg\n";
    for (int i = 0; i < 12; ++i)
        bytes += "2026-03-05 10:00:01.000 [alpha-sub] INFO - msg\n";
    for (int i = 0; i < FieldValues::kMaxValues + 3; ++i)
        bytes += "2026-03-05 10:00:02.000 [cap" + QByteArray::number(i) + "] INFO - msg\n";

    const QString path = testdocs::writeFile(tmp, QStringLiteral("tsv-copy.log"), bytes);
    testdocs::Document doc = load(0, {path});

    FieldValuesPanel panel;
    panel.resize(480, 420);
    int collected = 0;
    QObject::connect(&panel, &FieldValuesPanel::collected, [&collected]() { ++collected; });
    panel.setModel(doc.model.get());
    panel.setField(1, QStringLiteral("Thread"));
    panel.show();
    check(testdocs::waitFor([&]() { return collected == 1 && !panel.isComputing(); }),
          QStringLiteral("TSV copy: panel finished collecting"));

    QTreeView* tree = panel.findChild<QTreeView*>();
    check(tree != nullptr && tree->selectionMode() == QAbstractItemView::ExtendedSelection,
          QStringLiteral("TSV copy: QTreeView uses ExtendedSelection"));

    // 1. Copy Table on full unfiltered view (includes >= 1000 ungrouped count + (other values) + (no value)).
    int noValueRow = -1;
    int otherRow = -1;
    for (int r = 0; r < panel.rowCount(); ++r) {
        if (panel.rowKind(r) == FieldValuesPanel::RowKind::NoValue)
            noValueRow = r;
        else if (panel.rowKind(r) == FieldValuesPanel::RowKind::Other)
            otherRow = r;
    }
    check(noValueRow >= 0 && otherRow >= 0,
          QStringLiteral("TSV copy: service rows present (noValue=%1, other=%2)").arg(noValueRow).arg(otherRow));

    {
        std::unique_ptr<QMenu> menu(panel.createMenu(0));
        QAction* copyTable = menu->findChild<QAction*>(QStringLiteral("fieldValueCopyTable"));
        check(copyTable && copyTable->isEnabled(), QStringLiteral("TSV copy: fieldValueCopyTable enabled"));
        copyTable->trigger();
    }
    const QString fullTsv = QApplication::clipboard()->text();
    const QStringList fullLines = fullTsv.split(QLatin1Char('\n'));
    check(fullLines.size() == panel.rowCount() + 1,
          QStringLiteral("TSV copy: Copy Table emitted %1 lines for %2 rows")
              .arg(fullLines.size()).arg(panel.rowCount()));
    check(fullLines.value(0) == QStringLiteral("Value\tCount\tShare"),
          QStringLiteral("TSV copy: header '%1'").arg(fullLines.value(0)));
    const QStringList alphaCells = fullLines.value(1).split(QLatin1Char('\t'));
    check(alphaCells.size() == 3 && alphaCells[0] == QStringLiteral("alpha")
              && alphaCells[1] == QStringLiteral("1234") && alphaCells[2].endsWith(QLatin1Char('%')),
          QStringLiteral("TSV copy: first row ungrouped count '%1'").arg(fullLines.value(1)));

    // 2. Service rows: Copy Row & Copy Table are enabled and copy TSV cleanly (no header).
    if (noValueRow >= 0) {
        std::unique_ptr<QMenu> menu(panel.createMenu(noValueRow));
        QAction* copyRow = menu->findChild<QAction*>(QStringLiteral("fieldValueCopyRow"));
        QAction* copyTable = menu->findChild<QAction*>(QStringLiteral("fieldValueCopyTable"));
        check(copyRow && copyRow->isEnabled() && copyTable && copyTable->isEnabled(),
              QStringLiteral("TSV copy: Copy Row & Copy Table enabled on (no value)"));
        copyRow->trigger();
        const QStringList lines = QApplication::clipboard()->text().split(QLatin1Char('\n'));
        const QStringList cells = lines.value(0).split(QLatin1Char('\t'));
        check(lines.size() == 1 && cells.size() == 3
                  && cells[0] == QStringLiteral("(no value)") && cells[1] == QStringLiteral("2"),
              QStringLiteral("TSV copy: (no value) Copy Row '%1'").arg(lines.value(0)));
    }
    if (otherRow >= 0) {
        std::unique_ptr<QMenu> menu(panel.createMenu(otherRow));
        QAction* copyRow = menu->findChild<QAction*>(QStringLiteral("fieldValueCopyRow"));
        check(copyRow && copyRow->isEnabled(), QStringLiteral("TSV copy: Copy Row enabled on (other values)"));
        copyRow->trigger();
        const QStringList lines = QApplication::clipboard()->text().split(QLatin1Char('\n'));
        const QStringList cells = lines.value(0).split(QLatin1Char('\t'));
        check(lines.size() == 1 && cells.size() == 3
                  && cells[0] == QStringLiteral("(other values)") && cells[1] == QStringLiteral("5"),
              QStringLiteral("TSV copy: (other values) Copy Row '%1'").arg(lines.value(0)));
    }

    // 3. Search filtering + multi-row Ctrl+C TSV round-trip.
    panel.setSearchText(QStringLiteral("alpha"));
    check(panel.rowCount() == 2, QStringLiteral("TSV copy: search filtered to %1 rows").arg(panel.rowCount()));
    {
        std::unique_ptr<QMenu> menu(panel.createMenu(0));
        QAction* copyTable = menu->findChild<QAction*>(QStringLiteral("fieldValueCopyTable"));
        copyTable->trigger();
    }
    const QString filteredTsv = QApplication::clipboard()->text();
    const QStringList filteredLines = filteredTsv.split(QLatin1Char('\n'));
    check(filteredLines.size() == 3
              && filteredLines[0] == QStringLiteral("Value\tCount\tShare")
              && filteredLines[1].startsWith(QStringLiteral("alpha\t1234\t"))
              && filteredLines[2].startsWith(QStringLiteral("alpha-sub\t12\t")),
          QStringLiteral("TSV copy: filtered Copy Table '%1'").arg(filteredTsv));

    if (tree && tree->model()) {
        QApplication::clipboard()->clear();
        tree->selectionModel()->clearSelection();
        const QModelIndex first = tree->model()->index(0, 0);
        const QModelIndex second = tree->model()->index(1, 0);
        tree->selectionModel()->select(first, QItemSelectionModel::Select | QItemSelectionModel::Rows);
        tree->selectionModel()->select(second, QItemSelectionModel::Select | QItemSelectionModel::Rows);
        tree->setFocus();
        QKeyEvent copyKey(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
        QApplication::sendEvent(tree, &copyKey);
        check(QApplication::clipboard()->text() == filteredLines.mid(1).join(QLatin1Char('\n')),
              QStringLiteral("TSV copy: Ctrl+C multi-row matches filtered rows without header '%1'")
                  .arg(QApplication::clipboard()->text()));
    }

    QApplication::clipboard()->clear();
}

} // namespace

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QTemporaryDir tmpDir;
    const QDir tmp(tmpDir.path());
    testCollect(tmp);
    testEmptyAndCap(tmp);
    testPanel(tmp);
    testSpecialRows(tmp);
    testBackground(tmp);
    testTableTsvCopy(tmp);
    std::fprintf(stderr, "field_values: %d проверок, %d провалов\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
