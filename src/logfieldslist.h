#ifndef LOGFIELDSLIST_H
#define LOGFIELDSLIST_H

#include <QStringList>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QLabel;
class QMenu;
class QVBoxLayout;

// ============================================================================
// LogFieldsList — список полей дока Log Fields (U-31): строка на поле вместо
// голой галочки.
//
//   ▇ ☑ Level      ERROR                    ⋯
//   ▇ ☑ Component  Payment Gateway          ⋯
//
//   • цвет поля — тот же, что у его блока в редакторе схем
//     (SchemaFieldStrip::fieldColor): панель и редактор говорят об одном;
//   • галочка с именем — показывать ли поле в логе (режим «Selected fields»;
//     в режиме «Whole line» галочки недоступны, остальное работает);
//   • значение поля у ВЫБРАННОЙ строки лога (setValues) — видно, что именно
//     схема считает полем, не открывая Entry Details; длинное обрезается,
//     целиком — в подсказке;
//   • «⋯» и правый щелчок по строке — действия над этим значением: показать
//     только такие строки, скрыть их, подсветить, скопировать значение,
//     открыть поле в редакторе схем; «Values…» — что встречается в поле и
//     сколько (F-20, секция Values дока — FieldValuesPanel).
//
// Только вид: действия выполняет окно (valueActionRequested, editRequested).
// Цвета — из палитры при отрисовке, кэша нет (смена темы — перерисовка).
// ============================================================================
class LogFieldsList : public QWidget {
    Q_OBJECT
public:
    enum class ValueAction { ShowOnly, Hide, Highlight, Copy };
    Q_ENUM(ValueAction)

    explicit LogFieldsList(QWidget* parent = nullptr);

    /// Поля (колонки вкладки) по порядку. Строки перестраиваются только при
    /// смене списка имён.
    void setFields(const QStringList& names);
    QStringList fields() const { return m_names; }
    /// Какие поля отмечены.
    void setChecked(const QStringList& names);
    QStringList checked() const;
    /// Галочки доступны (режим «Selected fields»).
    void setCheckable(bool on);
    bool isCheckable() const { return m_checkable; }
    /// Значения полей выбранной строки лога, по колонке. hasLine = false —
    /// строка не выбрана; pending — поля считаются в фоне.
    void setValues(const QStringList& values, bool hasLine, bool pending = false);
    QString valueOf(int column) const { return m_values.value(column); }
    bool hasLine() const { return m_hasLine; }
    /// Текст вместо списка, когда полей нет (у вкладки нет схемы).
    void setPlaceholder(const QString& text);

    /// Галочка поля (тест).
    QCheckBox* checkBox(int column) const;
    /// Меню действий над значением поля column (тест и клавиатура); владеет
    /// вызывающий.
    QMenu* createMenu(int column);
    /// Запросить действие над значением поля (то же, что пункт меню).
    void requestValueAction(int column, ValueAction action);

signals:
    void checkedChanged();
    void valueActionRequested(const QString& field, const QString& value, LogFieldsList::ValueAction action);
    void editRequested(int column);
    /// «Values…» (F-20): значения поля среди показанных строк.
    void valuesRequested(int column);

private:
    class Row;
    void rebuild(const QStringList& wasChecked);
    void updateHint();

    QStringList m_names;
    QStringList m_values;
    bool m_hasLine = false;
    bool m_pending = false;
    bool m_checkable = true;
    QString m_placeholderText;
    QVBoxLayout* m_rowsLayout = nullptr;
    QVector<Row*> m_rows;
    QLabel* m_placeholder = nullptr;
    QLabel* m_hint = nullptr;
};

#endif // LOGFIELDSLIST_H
