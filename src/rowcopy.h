#ifndef ROWCOPY_H
#define ROWCOPY_H

// Копирование строк лога в буфер обмена, когда поля считаются в фоне (S-28).
//
// Показанный текст строки в режиме «Selected fields» — колонки полей. У
// схемы с Background-извлекателем (шаблон с /регексом/, F-17, шаг 6) поля
// строки на GUI-потоке не считаются (инвариант 12): строка, чьих полей ещё
// нет, показана сырой. Копирование по DisplayRole давало бы в буфере смесь
// сырых строк и колонок и ставило бы в очередь показа FieldSource все
// копируемые строки, выталкивая из неё строки экрана. Поэтому такое
// копирование считает текст в воркере, как Save View As (ViewExportJob):
// снимок видимых строк и схем (FieldScanner), формат — formatDisplayText;
// очередь показа и кэш FieldSource не трогаются.
//
// needsBackground — нужен ли этот путь: показ выбранных полей и у вкладки
// есть схема с Background-извлекателем. Иначе (Inline, «Whole line»)
// копирование синхронное и прежнее — DisplayRole.

#include <QFuture>
#include <QHash>
#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

class LogModel;

namespace RowCopy {
bool needsBackground(const LogModel& model);
}

class RowCopyJob : public QObject {
    Q_OBJECT

public:
    explicit RowCopyJob(QObject* parent = nullptr);
    // Отменяет, не ждёт: воркер держит только копии (снимок строк и схем),
    // его итог отбрасывается вместе с наблюдателем.
    ~RowCopyJob() override;

    // Видимые строки firstRow..lastRow текстом показа с посчитанными полями,
    // через '\n'. fixed — строки с уже готовым текстом (фрагмент выделения
    // мышью у края: как показан). Идущее задание заменяется: его итог не
    // придёт.
    void start(const LogModel& model, int firstRow, int lastRow,
               const QHash<int, QString>& fixed = {});
    void cancel();
    // Задание идёт до ДОСТАВКИ finished, а не до конца воркера (Q-25, S-32).
    bool isRunning() const { return m_cancel != nullptr; }
    int rowCount() const { return m_rows; }

signals:
    // Только итог текущего задания; отменённое и заменённое молчат.
    void finished(const QString& text, int rows);

private:
    QFuture<QString> m_future;
    std::shared_ptr<std::atomic_bool> m_cancel;
    int m_generation = 0;
    int m_rows = 0;
};

#endif // ROWCOPY_H
