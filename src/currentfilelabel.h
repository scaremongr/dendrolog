#ifndef CURRENTFILELABEL_H
#define CURRENTFILELABEL_H

#include "logfile.h"

#include <QLabel>
#include <QList>
#include <QPointer>

class LogViewWidget;

// ============================================================================
// CurrentFileLabel — имя файла текущей строки слитой вкладки в строке статуса
// (U-61), перед индикаторами формата строк и кодировки.
//
// Индикаторы показывают состояние файла ТЕКУЩЕЙ строки и прежде называли
// его сами — у слитой вкладки имя стояло дважды. Теперь имя одно, здесь, а
// индикаторы — без имени, как у одно-файловой вкладки. Файл — один источник
// на всех: LogViewWidget::currentRowFile.
//
// Видна только у вкладки из нескольких файлов. Длинное имя сокращается
// посередине (Qt::ElideMiddle) до kMaxChars средних знаков шрифта; путь
// (displayPath) — в подсказке. Только вид, без своего style sheet;
// проверяется без окна (tests/encoding_ui).
// ============================================================================
class CurrentFileLabel : public QLabel {
    Q_OBJECT
public:
    static constexpr int kMaxChars = 28;

    explicit CurrentFileLabel(QWidget* parent = nullptr);

    // Активная вкладка; nullptr — подпись скрыта.
    void setTab(LogViewWidget* tab);
    // Файл, чьё имя показано (nullptr — подпись скрыта).
    LogFilePtr file() const { return m_file; }
    // Имя целиком (текст подписи может быть сокращён).
    QString fullName() const { return m_name; }

public slots:
    void refresh();

protected:
    void changeEvent(QEvent* event) override;

private:
    void applyText();

    QPointer<LogViewWidget> m_tab;
    QList<QMetaObject::Connection> m_connections;
    LogFilePtr m_file;
    QString m_name;
};

#endif // CURRENTFILELABEL_H
