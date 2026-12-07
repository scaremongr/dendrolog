#include "schemaeditorwindow.h"

#include "gotolocation.h"
#include "navhistory.h"

#include "fieldlayout.h"
#include "fieldschemacontroller.h"
#include "linetemplate.h"
#include "LogListView.h"
#include "logmodel.h"
#include "logviewwidget.h"
#include "schemacandidateswindow.h"
#include "cardframe.h"
#include "schemaconverter.h"
#include "schemafieldcard.h"
#include "schemafieldstrip.h"
#include "schemainference.h"
#include "schemalinepreview.h"
#include "schemasamplemodel.h"
#include "shortcount.h"

#include <QAction>
#include <QCloseEvent>
#include <QResizeEvent>
#include <QShowEvent>
#include <QStyledItemDelegate>
#include <QtConcurrent/QtConcurrentRun>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTextBlock>
#include <QTimer>
#include <QToolButton>
#include <QUndoStack>
#include <QUrl>
#include <QVBoxLayout>

namespace {

constexpr int kSampleLines = 200;
constexpr int kCardMinWidth = 270;
// Ширина панели карточки по умолчанию: в неё помещаются обычные пункты «где
// кончается» с итогом, так что панель не меняет ширину от поля к полю.
constexpr int kCardDefaultWidth = 340;
constexpr int kSplitTextMs = 200;   // пауза набора своего разделителя
constexpr int kRecomputeMs = 300;

enum Field { NameField = 1, DescriptionField = 2, TemplateField = 3, AllFields = 4 };

QLabel* mutedLabel(QWidget* parent)
{
    // Роль палитры, а не строка стиля: следует за темой сама (theme_mode).
    auto* label = new QLabel(parent);
    label->setForegroundRole(QPalette::PlaceholderText);
    label->setWordWrap(true);
    return label;
}

QString templateOf(const QString& definition)
{
    QString text;
    LineTemplateSchema::templateOf(definition, &text);
    return text;
}

QStringList columnsOf(const QString& templateText)
{
    if (templateText.isEmpty())
        return {};
    const LineTemplate tpl(templateText);
    return tpl.isValid() ? tpl.columns() : QStringList();
}

// «Где кончается поле» словами — подпись блока и карточки (без синтаксиса
// шаблона). next — что стоит в шаблоне за полем (пробелы пропущены).
QString endCaption(const QVector<SchemaEdit::Piece>& pieces, int index)
{
    using Kind = LineTemplateElement::Kind;
    using Type = LineTemplateElement::Type;
    const SchemaEdit::Piece& p = pieces[index];
    const SchemaEdit::Piece* next = nullptr;
    for (int i = index + 1; i < pieces.size() && !next; ++i) {
        if (pieces[i].type != Type::Space)
            next = &pieces[i];
    }
    const QString literal = next && next->type == Type::Literal ? next->text.trimmed() : QString();
    switch (p.kind) {
    case Kind::Time: return QObject::tr("date and time");
    case Kind::Level: return QObject::tr("level");
    case Kind::Int: return QObject::tr("whole number");
    case Kind::Num: return QObject::tr("number");
    case Kind::Hex: return QObject::tr("hex number");
    case Kind::Uuid: return QObject::tr("UUID");
    case Kind::Ip: return QObject::tr("IP address");
    case Kind::Path: return QObject::tr("path");
    case Kind::Quoted: return QObject::tr("text in quotes");
    case Kind::Of:
        return p.values.size() == 1 ? QObject::tr("always “%1”").arg(p.values.first())
                                    : QObject::tr("one of %1 values").arg(p.values.size());
    case Kind::Regex: return QObject::tr("regular expression");
    case Kind::Word: return QObject::tr("one word");
    case Kind::Text:
        if (!literal.isEmpty())
            return QObject::tr("up to “%1”").arg(literal);
        if (next && next->isField() && !next->name.isEmpty())
            return QObject::tr("up to %1").arg(next->name);
        return QObject::tr("text");
    case Kind::Greedy:
        return literal.isEmpty() ? QObject::tr("as much as fits") : QObject::tr("up to the last “%1”").arg(literal);
    case Kind::Padded: return QObject::tr("up to a wide gap");
    case Kind::Width: return p.count == 1 ? QObject::tr("1 character") : QObject::tr("%1 characters").arg(p.count);
    case Kind::Words: return p.count == 1 ? QObject::tr("1 word") : QObject::tr("%1 words").arg(p.count);
    case Kind::Rest: return QObject::tr("to the end of the line");
    }
    return QString();
}

QString partOf(SchemaEdit::Piece piece)
{
    piece.opt = -1;
    return SchemaEdit::render({piece});
}

// Панель карточки не уже её содержимого (и полосы прокрутки, когда карточка
// выше панели): пункт с итогом не обрезается.
int cardPaneWidth(const QScrollArea* scroll, const QWidget* card)
{
    return qMax(kCardMinWidth, card->minimumSizeHint().width() + scroll->verticalScrollBar()->sizeHint().width() + 6);
}

QString valuesText(int n)
{
    return n == 1 ? QObject::tr("1 value")
         : n > SchemaFit::kDistinctCap ? QObject::tr("%1+ values").arg(SchemaFit::kDistinctCap)
                                        : QObject::tr("%1 values").arg(n);
}

// Строка Template: одна строка текста, ошибка компиляции подчёркнута на месте.
class TemplateEdit : public QPlainTextEdit {
public:
    explicit TemplateEdit(QWidget* parent)
        : QPlainTextEdit(parent)
    {
        setLineWrapMode(QPlainTextEdit::NoWrap);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setTabChangesFocus(true);
        setUndoRedoEnabled(false);   // правки ведёт QUndoStack окна
        QFont mono = font();
        mono.setFamily(QStringLiteral("monospace"));
        mono.setStyleHint(QFont::Monospace);
        setFont(mono);
        const int line = fontMetrics().lineSpacing();
        setFixedHeight(line + 2 * int(document()->documentMargin()) + frameWidth() * 2
                       + horizontalScrollBar()->sizeHint().height());
    }

    void setErrorAt(int position)
    {
        QList<QTextEdit::ExtraSelection> selections;
        if (position >= 0) {
            QTextEdit::ExtraSelection sel;
            sel.format.setUnderlineStyle(QTextCharFormat::SpellCheckUnderline);
            sel.format.setUnderlineColor(QColor(0xd0, 0x30, 0x30));
            QTextCursor c(document());
            const int length = document()->characterCount() - 1;
            const int from = qBound(0, position, qMax(0, length - 1));
            c.setPosition(from);
            c.setPosition(qMin(length, from + 1), QTextCursor::KeepAnchor);
            if (length == 0) {
                c.setPosition(0);
            }
            sel.cursor = c;
            selections << sel;
        }
        setExtraSelections(selections);
    }

protected:
    void keyPressEvent(QKeyEvent* e) override
    {
        // Одна строка: Enter не переносит.
        if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
            e->ignore();
            return;
        }
        QPlainTextEdit::keyPressEvent(e);
    }
    void insertFromMimeData(const QMimeData* source) override
    {
        QString text = source->text();
        text.replace(QLatin1Char('\n'), QLatin1Char(' ')).remove(QLatin1Char('\r'));
        insertPlainText(text);
    }
};

// Плашка подсказки: тонированный фон и рамка из палитры при отрисовке (без
// строки стиля — смена темы ничего не кэширует).
class GuideFrame : public QFrame {
public:
    using QFrame::QFrame;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QPalette pal = palette();
        const QColor accent = pal.color(QPalette::Highlight);
        p.setPen(CardFrame::mixedColor(pal.color(QPalette::Window), accent, 0.45));
        p.setBrush(CardFrame::mixedColor(pal.color(QPalette::Window), accent, 0.10));
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
    }
};

// «Редактор» ячейки таблицы образцов — только для выделения текста (Make
// Field): поле только для чтения, значение как в строке.
class CellSelectDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    std::function<void(QLineEdit*, const QModelIndex&)> onCreate;

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const override
    {
        auto* e = new QLineEdit(parent);
        e->setObjectName(QStringLiteral("cellSelectEdit"));
        e->setReadOnly(true);
        e->setFrame(false);
        e->setToolTip(QObject::tr("Select part of the value and press Make Field (Ctrl+M)"));
        if (onCreate)
            onCreate(e, index);
        return e;
    }
    void setEditorData(QWidget* editor, const QModelIndex& index) const override
    {
        auto* e = static_cast<QLineEdit*>(editor);
        e->setText(index.data(Qt::EditRole).toString());
        e->selectAll();
    }
    void setModelData(QWidget*, QAbstractItemModel*, const QModelIndex&) const override {}
};

} // namespace

// ---------------------------------------------------------------------------
// Команда правки: снимок «имя, описание, шаблон» до и после; подряд идущие
// правки одного поля сливаются (набор текста — одна отмена на серию).
// ---------------------------------------------------------------------------
class SchemaEditorWindow::EditCommand : public QUndoCommand {
public:
    EditCommand(SchemaEditorWindow* w, int field, EditState before, EditState after)
        : m_window(w), m_field(field), m_before(std::move(before)), m_after(std::move(after))
    {
        setText(field == TemplateField ? QObject::tr("Edit template")
                : field == NameField   ? QObject::tr("Rename schema")
                : field == DescriptionField ? QObject::tr("Edit description")
                                            : QObject::tr("Replace schema"));
    }
    int id() const override { return m_field == AllFields ? -1 : m_field; }
    /// Номер команды за время жизни окна (Other Variant узнаёт «свою»
    /// команду Make Field по нему, а не по адресу: удалённую сменит новая).
    quint64 serial() const { return m_serial; }
    bool mergeWith(const QUndoCommand* other) override
    {
        const auto* o = static_cast<const EditCommand*>(other);
        if (o->m_field != m_field)
            return false;
        m_after = o->m_after;
        return true;
    }
    void undo() override { m_window->setState(m_before); }
    void redo() override
    {
        if (m_first) {   // уже в полях: пользователь только что ввёл
            m_first = false;
            return;
        }
        m_window->setState(m_after);
    }

private:
    SchemaEditorWindow* m_window;
    int m_field;
    EditState m_before;
    EditState m_after;
    bool m_first = true;
    quint64 m_serial = nextSerial();
    static quint64 nextSerial()
    {
        static quint64 n = 0;
        return ++n;
    }
};

SchemaEditorWindow::SchemaEditorWindow(FieldSchemaController* schemas, QWidget* parent)
    : QWidget(parent, Qt::Window)
    , m_schemas(schemas)
    , m_undo(new QUndoStack(this))
    , m_samples(new SchemaSampleModel(this))
    , m_fileJob(new SchemaFitJob(this))
    , m_catalogueJob(new SchemaFitJob(this))
    , m_wholeJob(new SchemaFitJob(this))
    , m_wholeEndsJob(new SchemaFitJob(this))
    , m_wholeSplitJob(new SchemaFitJob(this))
    , m_recompute(new QTimer(this))
    , m_opWatcher(new QFutureWatcher<OpOutcome>(this))
    , m_endsWatcher(new QFutureWatcher<EndsOutcome>(this))
    , m_splitWatcher(new QFutureWatcher<SplitOutcome>(this))
    , m_splitTextWatcher(new QFutureWatcher<SplitTextOutcome>(this))
    , m_splitTextTimer(new QTimer(this))
    , m_detectWatcher(new QFutureWatcher<DetectOutcome>(this))
{
    setObjectName(QStringLiteral("schemaEditorWindow"));
    setWindowTitle(tr("Field Schemas"));
    resize(1200, 760);
    m_recompute->setSingleShot(true);
    m_recompute->setInterval(kRecomputeMs);
    m_splitTextTimer->setSingleShot(true);
    m_splitTextTimer->setInterval(kSplitTextMs);

    auto* root = new QVBoxLayout(this);
    m_mainSplitter = new QSplitter(Qt::Horizontal, this);
    root->addWidget(m_mainSplitter, 1);

    // ---- Слева: каталог ------------------------------------------------------
    auto* left = new QWidget(m_mainSplitter);
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    m_list = new QListWidget(left);
    m_list->setObjectName(QStringLiteral("schemaList"));
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    leftLayout->addWidget(m_list, 1);
    auto* listButtons = new QHBoxLayout();
    m_newButton = new QToolButton(left);
    m_newButton->setObjectName(QStringLiteral("newSchemaBtn"));
    m_newButton->setText(tr("New"));
    m_newButton->setPopupMode(QToolButton::InstantPopup);
    auto* newMenu = new QMenu(m_newButton);
    QAction* emptyAction = newMenu->addAction(tr("Empty"));
    emptyAction->setObjectName(QStringLiteral("newEmptyAction"));
    QAction* samplesAction = newMenu->addAction(tr("From Sample Lines"));
    samplesAction->setObjectName(QStringLiteral("newFromSamplesAction"));
    QAction* templateAction = newMenu->addAction(tr("From Template…"));
    templateAction->setObjectName(QStringLiteral("newFromTemplateAction"));
    QAction* grokAction = newMenu->addAction(tr("Import Grok…"));
    grokAction->setObjectName(QStringLiteral("importGrokAction"));
    m_newButton->setMenu(newMenu);
    m_moreButton = new QToolButton(left);
    m_moreButton->setObjectName(QStringLiteral("schemaMenuBtn"));
    m_moreButton->setIcon(CardFrame::themedIcon(QStringLiteral(":/icons/more.svg")));
    m_moreButton->setIconSize(QSize(16, 16));
    m_moreButton->setPopupMode(QToolButton::InstantPopup);
    auto* moreMenu = new QMenu(m_moreButton);
    QAction* deleteAction = moreMenu->addAction(tr("Delete Schema…"));
    deleteAction->setObjectName(QStringLiteral("deleteSchemaAction"));
    QAction* importAction = moreMenu->addAction(tr("Import File…"));
    QAction* exportAction = moreMenu->addAction(tr("Export…"));
    QAction* folderAction = moreMenu->addAction(tr("Open Schemas Folder"));
    m_moreButton->setMenu(moreMenu);
    listButtons->addWidget(m_newButton);
    listButtons->addWidget(m_moreButton);
    listButtons->addStretch(1);
    leftLayout->addLayout(listButtons);

    // ---- Справа: схема -------------------------------------------------------
    auto* right = new QWidget(m_mainSplitter);
    auto* rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    auto* nameRow = new QHBoxLayout();
    nameRow->addWidget(new QLabel(tr("Name"), right));
    m_name = new QLineEdit(right);
    m_name->setObjectName(QStringLiteral("nameEdit"));
    nameRow->addWidget(m_name, 2);
    nameRow->addWidget(new QLabel(tr("Description"), right));
    m_descriptionEdit = new QLineEdit(right);
    m_descriptionEdit->setObjectName(QStringLiteral("descriptionEdit"));
    m_descriptionEdit->setPlaceholderText(tr("What logs this schema is for (optional)"));
    nameRow->addWidget(m_descriptionEdit, 3);
    rightLayout->addLayout(nameRow);

    // Подсказка «что делать сейчас» и два главных действия.
    auto* guide = new GuideFrame(right);
    guide->setObjectName(QStringLiteral("guideFrame"));
    auto* guideLayout = new QHBoxLayout(guide);
    m_guide = new QLabel(guide);
    m_guide->setObjectName(QStringLiteral("guideLabel"));
    m_guide->setWordWrap(true);
    m_guide->setTextFormat(Qt::PlainText);
    guideLayout->addWidget(m_guide, 1);
    m_detectButton = new QPushButton(tr("Detect Fields"), guide);
    m_detectButton->setObjectName(QStringLiteral("detectFieldsBtn"));
    m_detectButton->setToolTip(tr("Let DendroLog split the lines of the log into fields by itself. "
                                  "You can correct the result afterwards."));
    guideLayout->addWidget(m_detectButton, 0, Qt::AlignVCenter);
    m_findButton = new QPushButton(tr("Find a Schema"), guide);
    m_findButton->setObjectName(QStringLiteral("findSchemaBtn"));
    m_findButton->setCheckable(true);
    m_findButton->setToolTip(tr("Show the schemas of the catalogue, the inferred ones and the AI suggestion "
                                "for the lines of the tab"));
    guideLayout->addWidget(m_findButton, 0, Qt::AlignVCenter);
    rightLayout->addWidget(guide);

    // Поля схемы цветными блоками.
    m_strip = new SchemaFieldStrip(right);
    m_strip->setObjectName(QStringLiteral("fieldStrip"));
    m_strip->setPlaceholderText(tr("The fields of the schema appear here as coloured blocks."));
    rightLayout->addWidget(m_strip);

    // Строки лога (раскрашенные и таблицей) и карточка выбранного поля.
    auto* work = new QSplitter(Qt::Horizontal, right);
    work->setObjectName(QStringLiteral("workSplitter"));
    work->setChildrenCollapsible(false);
    m_sampleTabs = new QTabWidget(work);
    m_sampleTabs->setObjectName(QStringLiteral("sampleTabs"));
    m_sampleTabs->setDocumentMode(true);
    m_preview = new SchemaLinePreview(m_sampleTabs);
    m_preview->setObjectName(QStringLiteral("linePreview"));
    m_preview->setPlaceholderText(tr("Open a log: its lines are shown here, coloured by field."));
    m_sampleTabs->addTab(m_preview, tr("Lines"));
    m_sampleTabs->setTabToolTip(0, tr("The lines of the log, coloured by field: click a field to select it, "
                                      "select text to make it a field"));
    m_table = new QTableView(m_sampleTabs);
    m_table->setObjectName(QStringLiteral("sampleTable"));
    m_table->setModel(m_samples);
    {
        auto* delegate = new CellSelectDelegate(m_table);
        delegate->onCreate = [this](QLineEdit* e, const QModelIndex& index) {
            m_cellEditor = e;
            m_cellEditorIndex = index;
            // Выделение запоминается: щелчок по кнопке или правый щелчок
            // уводит фокус, и поле теряет выделение (и закрывается).
            m_cellSelection = CellSelection();
            const QPersistentModelIndex cell(index);
            connect(e, &QLineEdit::selectionChanged, this, [this, e, cell]() {
                if (!e->hasSelectedText() || !cell.isValid())
                    return;
                m_cellSelection = CellSelection{cell.row(), cell.column(), e->selectionStart(),
                                                int(e->selectedText().size())};
            });
        };
        m_table->setItemDelegate(delegate);
    }
    m_table->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    m_table->horizontalHeader()->setContextMenuPolicy(Qt::CustomContextMenu);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setWordWrap(false);
    m_table->verticalHeader()->setVisible(false);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_sampleTabs->addTab(m_table, tr("Table"));
    m_sampleTabs->setTabToolTip(1, tr("The same lines as a table: a column per field, as the tab will show them"));

    auto* cardScroll = new QScrollArea(work);
    m_cardScroll = cardScroll;
    cardScroll->setObjectName(QStringLiteral("fieldCardScroll"));
    cardScroll->setFrameShape(QFrame::NoFrame);
    cardScroll->setWidgetResizable(true);
    cardScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    cardScroll->setMinimumWidth(kCardMinWidth);
    m_card = new SchemaFieldCard(cardScroll);
    m_card->setObjectName(QStringLiteral("fieldCardPanel"));
    cardScroll->setWidget(m_card);
    work->setStretchFactor(0, 1);
    work->setStretchFactor(1, 0);
    work->setSizes({600, kCardDefaultWidth});
    m_workSplitter = work;
    m_cardPaneWidth = kCardDefaultWidth;
    // Ширину панели карточки меняет только пользователь (ручка сплиттера):
    // setSizes этот сигнал не шлёт.
    connect(work, &QSplitter::splitterMoved, this, [this]() {
        const QList<int> sizes = m_workSplitter->sizes();
        if (sizes.size() == 2 && sizes[1] > 0)
            m_cardPaneWidth = sizes[1];
    });
    rightLayout->addWidget(work, 1);

    // Правка на строке (шаг 10): кнопки и что получилось.
    auto* editRow = new QHBoxLayout();
    m_makeFieldButton = new QPushButton(tr("Make Field"), right);
    m_makeFieldButton->setObjectName(QStringLiteral("makeFieldBtn"));
    m_makeFieldButton->setFocusPolicy(Qt::NoFocus);   // щелчок не снимает выделение
    m_makeFieldButton->setToolTip(tr("Select a piece of text in a line (drag over it or double-click a word) "
                                     "and make it a field of its own (Ctrl+M)"));
    m_otherVariantButton = new QPushButton(tr("Other Variant"), right);
    m_otherVariantButton->setObjectName(QStringLiteral("otherVariantBtn"));
    m_otherVariantButton->setFocusPolicy(Qt::NoFocus);
    m_otherVariantButton->setToolTip(tr("The next way to end the new field (Ctrl+Shift+M)"));
    m_editLabel = mutedLabel(right);
    m_editLabel->setObjectName(QStringLiteral("editMessage"));
    editRow->addWidget(m_makeFieldButton);
    editRow->addWidget(m_otherVariantButton);
    editRow->addWidget(m_editLabel, 1);
    // Отмена на виду (U-32): каждое действие редактора — шаг отмены, и не
    // всякий знает про Ctrl+Z. Действия ставятся ниже, когда созданы.
    m_undoButton = new QToolButton(right);
    m_undoButton->setObjectName(QStringLiteral("undoBtn"));
    m_undoButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_undoButton->setFocusPolicy(Qt::NoFocus);
    m_redoButton = new QToolButton(right);
    m_redoButton->setObjectName(QStringLiteral("redoBtn"));
    m_redoButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_redoButton->setFocusPolicy(Qt::NoFocus);
    editRow->addWidget(m_undoButton);
    editRow->addWidget(m_redoButton);
    rightLayout->addLayout(editRow);

    // Покрытие файла и, по кнопке, строки, которые схема не приняла.
    auto* fitRow = new QHBoxLayout();
    m_fileLabel = mutedLabel(right);
    m_fileLabel->setObjectName(QStringLiteral("fileFitLabel"));
    fitRow->addWidget(m_fileLabel, 1);
    m_wholeButton = new QToolButton(right);
    m_wholeButton->setObjectName(QStringLiteral("wholeFileBtn"));
    m_wholeButton->setText(tr("Check the Whole File"));
    m_wholeButton->setAutoRaise(true);
    m_wholeButton->setToolTip(tr("The numbers are counted on a sample of the file: its first lines and lines "
                                 "spread over it. Check every line of the file — in the background, the window "
                                 "stays usable."));
    m_wholeButton->hide();   // у небольшого файла проход идёт сам
    fitRow->addWidget(m_wholeButton);
    m_missesToggle = new QToolButton(right);
    m_missesToggle->setObjectName(QStringLiteral("missesToggle"));
    m_missesToggle->setCheckable(true);
    m_missesToggle->setAutoRaise(true);
    m_missesToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_missesToggle->setArrowType(Qt::RightArrow);
    m_missesToggle->setToolTip(tr("Show the lines the schema does not read, with the reason for each"));
    m_missesToggle->hide();   // появляется, когда такие строки есть
    fitRow->addWidget(m_missesToggle);
    rightLayout->addLayout(fitRow);
    m_missesBox = new QWidget(right);
    auto* missLayout = new QVBoxLayout(m_missesBox);
    missLayout->setContentsMargins(0, 0, 0, 0);
    m_missesLabel = new QLabel(m_missesBox);
    m_missesLabel->setObjectName(QStringLiteral("missesLabel"));
    m_missesLabel->hide();   // число — на кнопке
    m_misses = new QTableWidget(m_missesBox);
    m_misses->setObjectName(QStringLiteral("missesTable"));
    m_misses->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_misses->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_misses->verticalHeader()->setVisible(false);
    m_misses->setWordWrap(false);
    m_misses->setColumnCount(3);
    m_misses->setHorizontalHeaderLabels({tr("Line"), tr("Why"), tr("Text")});
    m_misses->horizontalHeader()->setStretchLastSection(true);
    m_misses->setMaximumHeight(170);
    m_misses->setToolTip(tr("Double-click a line to see it in the log"));
    missLayout->addWidget(m_misses, 1);
    m_missesBox->hide();
    rightLayout->addWidget(m_missesBox);

    // Advanced: текст шаблона — тем, кому он нужен.
    m_advancedToggle = new QToolButton(right);
    m_advancedToggle->setObjectName(QStringLiteral("advancedToggle"));
    m_advancedToggle->setText(tr("Advanced: the schema as a text template"));
    m_advancedToggle->setCheckable(true);
    m_advancedToggle->setAutoRaise(true);
    m_advancedToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_advancedToggle->setArrowType(Qt::RightArrow);
    m_advancedToggle->setToolTip(tr("The same schema as one line of text. You do not need it to set up the "
                                    "fields — it is here for fine tuning and for copying a schema."));
    rightLayout->addWidget(m_advancedToggle, 0, Qt::AlignLeft);
    m_advancedBox = new QWidget(right);
    m_advancedBox->setObjectName(QStringLiteral("advancedBox"));
    auto* advancedLayout = new QVBoxLayout(m_advancedBox);
    advancedLayout->setContentsMargins(0, 0, 0, 0);
    m_template = new TemplateEdit(m_advancedBox);
    m_template->setObjectName(QStringLiteral("templateEdit"));
    advancedLayout->addWidget(m_template);
    m_error = new QLabel(m_advancedBox);
    m_error->setObjectName(QStringLiteral("templateError"));
    m_error->setWordWrap(true);
    {
        QPalette p = m_error->palette();
        p.setColor(QPalette::WindowText, QColor(0xc0, 0x30, 0x30));
        m_error->setPalette(p);
    }
    m_error->hide();
    advancedLayout->addWidget(m_error);
    auto* syntax = mutedLabel(m_advancedBox);
    syntax->setObjectName(QStringLiteral("templateSyntaxHelp"));
    syntax->setText(tr(
        "Text stays as it is in the line; {Name:kind} is a field. Kinds: time, level, int, num, hex, uuid, ip, "
        "path, quoted — the field ends where its form ends; word — at a space; text — at what follows it in the "
        "template; greedy — at the last occurrence of what follows; padded — at two or more spaces; width(N); "
        "words(N); of(a|b|c) — one of the values; rest — at the end of the line; /regex/ — a regular expression "
        "(slow: such fields come in the background). {? … ?} is an optional part; {_} is read, but is not a "
        "column."));
    advancedLayout->addWidget(syntax);
    m_advancedBox->hide();
    rightLayout->addWidget(m_advancedBox);

    m_mainSplitter->setStretchFactor(0, 1);
    m_mainSplitter->setStretchFactor(1, 5);
    m_mainSplitter->setSizes({220, 980});

    // ---- Кнопки --------------------------------------------------------------
    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    m_apply = new QPushButton(tr("Apply to Tab"), this);
    m_apply->setObjectName(QStringLiteral("applyToTabBtn"));
    m_save = new QPushButton(tr("Save"), this);
    m_save->setObjectName(QStringLiteral("saveBtn"));
    m_saveAs = new QPushButton(tr("Save As…"), this);
    m_saveAs->setObjectName(QStringLiteral("saveAsBtn"));
    auto* close = new QPushButton(tr("Close"), this);
    close->setObjectName(QStringLiteral("closeBtn"));
    buttons->addWidget(m_apply);
    buttons->addWidget(m_save);
    buttons->addWidget(m_saveAs);
    buttons->addWidget(close);
    root->addLayout(buttons);

    // ---- Отмена правок -------------------------------------------------------
    QAction* undo = m_undo->createUndoAction(this, tr("Undo"));
    undo->setShortcut(QKeySequence::Undo);
    QAction* redo = m_undo->createRedoAction(this, tr("Redo"));
    redo->setShortcut(QKeySequence::Redo);
    addAction(undo);
    addAction(redo);
    undo->setToolTip(tr("Undo the last change of the schema (Ctrl+Z)"));
    redo->setToolTip(tr("Redo the undone change (Ctrl+Y)"));
    m_undoButton->setDefaultAction(undo);
    m_redoButton->setDefaultAction(redo);
    // Правка на строке: клавиатура (колонка — текущая ячейка таблицы).
    m_makeFieldAction = new QAction(tr("Make Field"), this);
    m_makeFieldAction->setObjectName(QStringLiteral("makeFieldAction"));
    m_makeFieldAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_M));
    m_otherVariantAction = new QAction(tr("Other Variant"), this);
    m_otherVariantAction->setObjectName(QStringLiteral("otherVariantAction"));
    m_otherVariantAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M));
    auto* columnMenuAction = new QAction(tr("Column Menu"), this);
    columnMenuAction->setObjectName(QStringLiteral("columnMenuAction"));
    columnMenuAction->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F10));
    auto* mergeAction = new QAction(tr("Merge with Next"), this);
    mergeAction->setObjectName(QStringLiteral("mergeFieldShortcut"));
    mergeAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_J));
    auto* renameAction = new QAction(tr("Rename Field…"), this);
    renameAction->setObjectName(QStringLiteral("renameFieldShortcut"));
    renameAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_R));
    auto* hideAction = new QAction(tr("Hide Field"), this);
    hideAction->setObjectName(QStringLiteral("hideFieldShortcut"));
    hideAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_H));
    auto* removeAction = new QAction(tr("Remove Field"), this);
    removeAction->setObjectName(QStringLiteral("removeFieldShortcut"));
    removeAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D));
    auto* addValueAction = new QAction(tr("Add Value…"), this);
    addValueAction->setObjectName(QStringLiteral("addValueShortcut"));
    addValueAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_A));
    // Действия над полем — в строках, таблице (и её поле выделения) и ряду
    // блоков: в полях имени и шаблона Shift+F10 и Ctrl+R… остаются их
    // собственными.
    addAction(m_otherVariantAction);
    for (QAction* a : {m_makeFieldAction, columnMenuAction, mergeAction, renameAction, hideAction, removeAction,
                       addValueAction}) {
        a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        m_table->addAction(a);
        m_preview->addAction(a);
        m_strip->addAction(a);
    }
    connect(m_makeFieldAction, &QAction::triggered, this, &SchemaEditorWindow::makeFieldFromSelection);
    connect(m_makeFieldButton, &QPushButton::clicked, this, &SchemaEditorWindow::makeFieldFromSelection);
    connect(m_otherVariantAction, &QAction::triggered, this, &SchemaEditorWindow::otherVariant);
    connect(m_otherVariantButton, &QPushButton::clicked, this, &SchemaEditorWindow::otherVariant);
    connect(columnMenuAction, &QAction::triggered, this, [this]() {
        const int column = currentColumn();
        if (column < 0)
            return;
        QMenu* menu = columnMenu(column);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        if (m_sampleTabs->currentWidget() == m_table && m_table->currentIndex().isValid()) {
            const QRect r = m_table->visualRect(m_table->currentIndex());
            menu->popup(m_table->viewport()->mapToGlobal(r.isValid() ? r.bottomLeft() : QPoint()));
        } else {
            menu->popup(m_strip->mapToGlobal(m_strip->columnRect(column).bottomLeft()));
        }
    });
    connect(mergeAction, &QAction::triggered, this, [this]() { mergeWithNext(currentColumn()); });
    connect(hideAction, &QAction::triggered, this, [this]() { hideField(currentColumn()); });
    connect(removeAction, &QAction::triggered, this, [this]() { removeField(currentColumn()); });
    connect(renameAction, &QAction::triggered, this, [this]() {
        const int column = currentColumn();
        const QStringList columns = columnsOf(m_state.templateText.trimmed());
        if (column < 0 || column >= columns.size())
            return;
        const QString name = askText(tr("Rename Field"), tr("Name:"), columns[column]);
        if (!name.isEmpty())
            renameField(column, name);
    });
    connect(addValueAction, &QAction::triggered, this, [this]() {
        const int column = currentColumn();
        if (column < 0)
            return;
        const QStringList items = suggestedValues(column);
        const QString value = askText(tr("Add Value"), tr("Value:"), items.value(0), items);
        if (!value.isEmpty())
            addValue(column, value);
    });
    connect(m_table->horizontalHeader(), &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const int column = m_table->horizontalHeader()->logicalIndexAt(pos);
        if (column < 0)
            return;
        QMenu* menu = columnMenu(column);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(m_table->horizontalHeader()->mapToGlobal(pos));
    });
    connect(m_table, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QModelIndex index = m_table->indexAt(pos);
        if (!index.isValid())
            index = m_table->currentIndex();
        if (!index.isValid())
            return;
        QMenu* menu = columnMenu(index.column());
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(m_table->viewport()->mapToGlobal(pos));
    });
    connect(m_opWatcher, &QFutureWatcher<OpOutcome>::finished, this, &SchemaEditorWindow::onOperationFinished);
    connect(m_endsWatcher, &QFutureWatcher<EndsOutcome>::finished, this, &SchemaEditorWindow::onEndsFinished);
    connect(m_detectWatcher, &QFutureWatcher<DetectOutcome>::finished, this, &SchemaEditorWindow::onDetectFinished);

    // ---- Графическая правка (U-28): блоки, строки, карточка -------------------
    connect(m_detectButton, &QPushButton::clicked, this, &SchemaEditorWindow::detectFields);
    connect(m_strip, &SchemaFieldStrip::columnActivated, this, &SchemaEditorWindow::selectColumn);
    connect(m_strip, &SchemaFieldStrip::pieceActivated, this, &SchemaEditorWindow::selectHiddenPiece);
    // Двойной щелчок по блоку или F2 — имя поля в карточке, выделенным.
    connect(m_strip, &SchemaFieldStrip::renameRequested, this, [this](int column) {
        selectColumn(column);
        m_card->focusName();
    });
    connect(m_strip, &SchemaFieldStrip::menuRequested, this, [this](int column, const QPoint& globalPos) {
        QMenu* menu = columnMenu(column);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(globalPos);
    });
    connect(m_preview, &SchemaLinePreview::columnClicked, this, &SchemaEditorWindow::selectColumn);
    connect(m_preview, &SchemaLinePreview::makeFieldRequested, this, &SchemaEditorWindow::makeFieldFromSelection);
    connect(m_table->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex& current, const QModelIndex&) {
                if (current.isValid() && !m_selecting)
                    selectColumn(current.column());
            });
    connect(m_card, &SchemaFieldCard::renameRequested, this, [this](int column, const QString& name) {
        if (!renameField(column, name))
            updateCard();   // имя в карточке — назад
    });
    connect(m_card, &SchemaFieldCard::endRequested, this, [this](int column, int option) {
        if (!setFieldEnd(column, option))
            updateCard();
    });
    connect(m_card, &SchemaFieldCard::hideRequested, this, &SchemaEditorWindow::hideField);
    connect(m_card, &SchemaFieldCard::mergeRequested, this, &SchemaEditorWindow::mergeWithNext);
    connect(m_card, &SchemaFieldCard::removeRequested, this, &SchemaEditorWindow::removeField);
    connect(m_card, &SchemaFieldCard::showRequested, this, &SchemaEditorWindow::showHiddenField);
    connect(m_card, &SchemaFieldCard::neededWidthChanged, this, [this]() {
        fitCardPane();
    });
    // Создание и правка блоков: «+ Add field», разбиение, свой разделитель,
    // текст между полями.
    connect(m_strip, &SchemaFieldStrip::addRequested, this, [this]() {
        beginSplit(int(columnsOf(m_state.templateText.trimmed()).size()) - 1);
    });
    connect(m_strip, &SchemaFieldStrip::literalActivated, this, &SchemaEditorWindow::selectLiteral);
    connect(m_card, &SchemaFieldCard::splitRequested, this, &SchemaEditorWindow::beginSplit);
    connect(m_card, &SchemaFieldCard::splitCancelled, this, &SchemaEditorWindow::cancelSplit);
    connect(m_card, &SchemaFieldCard::splitConfirmed, this,
            [this](const SchemaEdit::SplitOption& option, const QString& first, const QString& second) {
                applySplit(option, first, second);
            });
    connect(m_card, &SchemaFieldCard::splitTextEdited, this, [this](const QString& text) {
        m_splitTextWanted = text;
        ++m_splitTextGeneration;   // прежний итог — не про этот текст
        if (text.trimmed().isEmpty())
            m_splitTextTimer->stop();
        else
            m_splitTextTimer->start();
    });
    connect(m_splitTextTimer, &QTimer::timeout, this, &SchemaEditorWindow::startSplitText);
    connect(m_splitWatcher, &QFutureWatcher<SplitOutcome>::finished, this, &SchemaEditorWindow::onSplitFinished);
    connect(m_splitTextWatcher, &QFutureWatcher<SplitTextOutcome>::finished, this,
            &SchemaEditorWindow::onSplitTextFinished);
    connect(m_card, &SchemaFieldCard::textEndEdited, this, &SchemaEditorWindow::updateTextEndHint);
    connect(m_card, &SchemaFieldCard::textEndRequested, this, &SchemaEditorWindow::endFieldAtText);
    connect(m_card, &SchemaFieldCard::literalChangeRequested, this, &SchemaEditorWindow::setLiteralText);
    connect(m_card, &SchemaFieldCard::addValueRequested, this, [this](int column) {
        const QStringList items = suggestedValues(column);
        const QString value = askText(tr("Add Value"), tr("Value:"), items.value(0), items);
        if (!value.isEmpty())
            addValue(column, value);
    });
    connect(m_missesToggle, &QToolButton::toggled, this, [this](bool on) {
        m_missesToggle->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        m_missesBox->setVisible(on);
    });
    connect(m_advancedToggle, &QToolButton::toggled, this, [this](bool on) {
        m_advancedToggle->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        m_advancedBox->setVisible(on);
    });
    for (QWidget* w : {static_cast<QWidget*>(m_name), static_cast<QWidget*>(m_descriptionEdit),
                       static_cast<QWidget*>(m_template)})
        w->installEventFilter(this);

    // ---- Связи ---------------------------------------------------------------
    connect(m_name, &QLineEdit::textEdited, this, [this](const QString& text) {
        EditState next = m_state;
        next.name = text;
        pushEdit(NameField, next);
    });
    connect(m_descriptionEdit, &QLineEdit::textEdited, this, [this](const QString& text) {
        EditState next = m_state;
        next.description = text;
        pushEdit(DescriptionField, next);
    });
    connect(m_template, &QPlainTextEdit::textChanged, this, [this]() {
        if (m_syncing)
            return;
        EditState next = m_state;
        next.templateText = m_template->toPlainText();
        pushEdit(TemplateField, next);
    });
    connect(m_undo, &QUndoStack::cleanChanged, this, &SchemaEditorWindow::updateChrome);
    connect(m_undo, &QUndoStack::indexChanged, this, &SchemaEditorWindow::updateChrome);
    connect(m_list, &QListWidget::currentRowChanged, this, &SchemaEditorWindow::onListRowChanged);
    connect(m_recompute, &QTimer::timeout, this, &SchemaEditorWindow::recompute);
    // Таблица пересчитана — прежнее выделение указывает на другие ячейки.
    connect(m_samples, &QAbstractItemModel::modelReset, this, [this]() { m_cellSelection = CellSelection(); });
    connect(m_samples, &SchemaSampleModel::computed, this, [this]() {
        fitTableColumns();
        showMisses();
        rebuildPreview();
        // Сброс модели снял текущую ячейку таблицы — вернуть её к выбранному полю.
        if (m_selectedColumn >= 0 && m_selectedColumn < m_samples->columnCount() && m_samples->rowCount() > 0) {
            m_selecting = true;
            m_table->setCurrentIndex(m_samples->index(0, m_selectedColumn));
            m_selecting = false;
        }
        updateCard();
        updateGuide();
    });
    connect(m_fileJob, &SchemaFitJob::finished, this, [this]() {
        const auto& out = m_fileJob->outcome();
        m_fileFit = out.results.value(0);
        m_fileFitReady = true;
        m_fileSamples = out.samples;
        if (!m_checkTabSchema.isEmpty()) {
            // Схема вкладки, с которой открылся редактор, её лог не читает:
            // показать разбиение строк, а не стену красных строк.
            const bool untouched = m_checkTabSchema == definition() && !isModified();
            m_checkTabSchema.clear();
            if (untouched && m_fileFit.valid && m_fileFit.candidates > 0
                && SchemaFit::verdict(m_fileFit) == SchemaFit::Verdict::NoFit
                && !(m_schemas && m_schemas->keyedFile()) && !m_samples->lines().isEmpty()) {
                startDetect(DetectAutoReplace, definition(), schemaName(),
                            SchemaFit::percent(m_fileFit.coverage()));
                updateGuide();
                updateChrome();
                return;
            }
        }
        startEndOptions();
        if (m_splitColumn >= 0)
            startSplitOptions();   // образцы оценки — теперь выборка файла
        m_samples->setMissLines(m_fileFit.misses);
        startWholeFit();           // точные числа — по всему файлу, в фоне
        updateChrome();
    });
    connect(m_fileJob, &SchemaFitJob::invalidated, this, [this]() {
        m_fileFitReady = false;
        m_recompute->start();
    });
    connect(m_wholeJob, &SchemaFitJob::finished, this, [this]() {
        const auto& out = m_wholeJob->outcome();
        m_wholeFit = out.results.value(0);
        m_wholeLines = out.lines;
        m_wholeFitReady = true;
        // Список не прочитанных строк — по всему файлу (если он другой).
        const auto same = [](const QVector<SchemaFit::Miss>& a, const QVector<SchemaFit::Miss>& b) {
            if (a.size() != b.size())
                return false;
            for (int i = 0; i < a.size(); ++i) {
                if (a[i].line != b[i].line || a[i].partial != b[i].partial || a[i].text != b[i].text)
                    return false;
            }
            return true;
        };
        if (m_wholeFit.valid && !same(m_wholeFit.misses, m_fileFit.misses))
            m_samples->setMissLines(m_wholeFit.misses);
        else
            showMisses();   // число в подписи — уже по всему файлу
        updateChrome();
    });
    connect(m_wholeJob, &SchemaFitJob::progressChanged, this, &SchemaEditorWindow::updateFitLabel);
    connect(m_wholeEndsJob, &SchemaFitJob::finished, this, [this]() {
        const auto& out = m_wholeEndsJob->outcome();
        for (int i = 0; i < out.results.size() && i < m_wholeEnds.index.size(); ++i)
            m_wholeEnds.fits[m_wholeEnds.index[i]] = out.results[i];
        m_wholeEnds.ready = true;
        if (!m_card->isSplitShown() && !m_card->isLiteralShown() && m_wholeEnds.column == m_selectedColumn
            && endOptionsReady() && m_wholeEnds.base == m_ends.base)
            m_card->setEndResults(m_wholeEnds.fits);
    });
    connect(m_wholeSplitJob, &SchemaFitJob::finished, this, [this]() {
        const auto& out = m_wholeSplitJob->outcome();
        for (int i = 0; i < out.results.size() && i < m_wholeSplit.index.size(); ++i)
            m_wholeSplit.fits[m_wholeSplit.index[i]] = out.results[i];
        m_wholeSplit.ready = true;
        if (m_card->isSplitShown() && splitOptionsReady() && m_wholeSplit.column == m_splitColumn
            && m_wholeSplit.base == m_split.base)
            m_card->setSplitResults(m_wholeSplit.fits);
    });
    connect(m_wholeButton, &QToolButton::clicked, this, &SchemaEditorWindow::checkWholeFile);
    connect(m_misses, &QTableWidget::cellDoubleClicked, this, [this](int row, int) { showMissInLog(row); });
    connect(m_catalogueJob, &SchemaFitJob::finished, this, [this]() {
        m_catalogueFits = m_catalogueJob->outcome().results;
        rebuildList();
        preferCatalogueSchema();
    });
    connect(m_catalogueJob, &SchemaFitJob::invalidated, this, &SchemaEditorWindow::startCatalogueFit);

    connect(emptyAction, &QAction::triggered, this, &SchemaEditorWindow::newEmpty);
    connect(samplesAction, &QAction::triggered, this, &SchemaEditorWindow::newFromSampleLines);
    connect(templateAction, &QAction::triggered, this, [this]() {
        bool ok = false;
        const QString text = QInputDialog::getText(this, tr("New Schema from Template"),
            tr("Line template, e.g. {Timestamp:time} [{Thread}] {Level:level} {Message}:"),
            QLineEdit::Normal, templateText(), &ok);
        if (ok && !text.trimmed().isEmpty())
            newFromTemplate(text.trimmed());
    });
    connect(grokAction, &QAction::triggered, this, [this]() {
        bool ok = false;
        const QString grok = QInputDialog::getMultiLineText(this, tr("Import Grok"),
            tr("Grok expression, e.g. %{TIMESTAMP_ISO8601:time} %{LOGLEVEL:level} %{GREEDYDATA:message}:"),
            QString(), &ok);
        if (!ok || grok.trimmed().isEmpty())
            return;
        QString error;
        if (!importGrok(grok.trimmed(), &error))
            warn(tr("Import Grok"), error);
    });
    connect(deleteAction, &QAction::triggered, this, [this]() {
        if (m_isNew || !m_schemas)
            return;
        if (ask(tr("Delete the schema “%1”? Its file is removed from the schemas folder.").arg(m_original.name),
                false) != Answer::Yes)
            return;
        SchemaStore::SchemaList list = m_schemas->schemas();
        for (int i = 0; i < list.size(); ++i) {
            if (list[i].name == m_original.name) {
                list.removeAt(i);
                break;
            }
        }
        const QString error = m_schemas->replaceCatalogue(list, QString(), -1);
        if (!error.isEmpty())
            warn(tr("Field Schemas"), error);
        m_undo->clear();
        if (!list.isEmpty())
            loadEntry(list.first(), false);
        else
            newEmpty();
    });
    connect(importAction, &QAction::triggered, this, [this]() {
        if (!m_schemas || !resolveModified())
            return;
        const QString path = QFileDialog::getOpenFileName(this, tr("Import Schema"), QString(),
                                                          tr("Schemas (*.json)"));
        if (path.isEmpty())
            return;
        QString error;
        const SchemaStore::SchemaEntry entry = SchemaStore::importFile(path, &error);
        if (entry.isEmpty()) {
            warn(tr("Import Schema"), error);
            return;
        }
        m_schemas->reloadCatalogue();
        openSchema(entry.name);
    });
    connect(exportAction, &QAction::triggered, this, [this]() {
        const QString def = definition();
        if (def.isEmpty())
            return;
        const QString path = QFileDialog::getSaveFileName(this, tr("Export Schema"),
            SchemaStore::suggestedFileName(schemaName()), tr("Schemas (*.json)"));
        if (path.isEmpty())
            return;
        SchemaStore::SchemaEntry entry = m_original;
        entry.name = schemaName();
        entry.schema = def;
        entry.setDescription(description());
        QString error;
        if (!SchemaStore::exportToFile(entry, path, &error))
            warn(tr("Export Schema"), error);
    });
    connect(folderAction, &QAction::triggered, this, []() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(SchemaStore::patternsDir()));
    });
    connect(m_findButton, &QPushButton::toggled, this, [this](bool on) {
        if (on && !m_find) {
            m_find = new SchemaCandidatesWindow(m_schemas, m_mainSplitter);
            m_find->setEmbedded(true);
            m_mainSplitter->addWidget(m_find);
            connect(m_find, &SchemaCandidatesWindow::settingsRequested, this,
                    &SchemaEditorWindow::settingsRequested);
            connect(m_find, &SchemaCandidatesWindow::editRequested, this,
                    [this](const QString& text, const QString& title) { newFromTemplate(text, title); });
        }
        if (m_find) {
            if (on)
                m_find->setView(m_view);
            m_find->setVisible(on);
        }
    });
    connect(m_apply, &QPushButton::clicked, this, &SchemaEditorWindow::applyToTab);
    connect(m_save, &QPushButton::clicked, this, &SchemaEditorWindow::save);
    connect(m_saveAs, &QPushButton::clicked, this, [this]() {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Save Schema As"), tr("Name:"),
                                                   QLineEdit::Normal, tr("%1 (copy)").arg(schemaName()), &ok);
        if (ok && !name.trimmed().isEmpty())
            saveAs(name.trimmed());
    });
    connect(close, &QPushButton::clicked, this, &QWidget::close);
    if (m_schemas)
        connect(m_schemas, &FieldSchemaController::catalogueChanged, this, [this]() {
            rebuildList();
            startCatalogueFit();
        });

    rebuildList();
    newEmpty();
    m_undo->clear();
    setEditMessage(QString());
    updateCard();
}

SchemaEditorWindow::~SchemaEditorWindow()
{
    // Задания держат только свои копии (шаблон, строки, флаг), но пул
    // переживает окно — дождаться, чтобы не держать работу после закрытия.
    if (m_opCancel)
        m_opCancel->store(true, std::memory_order_relaxed);
    if (m_endsCancel)
        m_endsCancel->store(true, std::memory_order_relaxed);
    if (m_splitCancel)
        m_splitCancel->store(true, std::memory_order_relaxed);
    if (m_splitTextCancel)
        m_splitTextCancel->store(true, std::memory_order_relaxed);
    if (m_detectCancel)
        m_detectCancel->store(true, std::memory_order_relaxed);
    m_opWatcher->waitForFinished();
    m_endsWatcher->waitForFinished();
    m_splitWatcher->waitForFinished();
    m_splitTextWatcher->waitForFinished();
    m_detectWatcher->waitForFinished();
}

// ---------------------------------------------------------------------------
// Состояние
// ---------------------------------------------------------------------------

QString SchemaEditorWindow::schemaName() const { return m_state.name.trimmed(); }
QString SchemaEditorWindow::description() const { return m_state.description.trimmed(); }
QString SchemaEditorWindow::templateText() const { return m_state.templateText; }

QString SchemaEditorWindow::definition() const
{
    const QString text = m_state.templateText.trimmed();
    if (text.isEmpty() || !LineTemplate(text).isValid())
        return QString();
    return LineTemplateSchema::definition(text);
}

QString SchemaEditorWindow::templateError() const
{
    const QString text = m_state.templateText.trimmed();
    if (text.isEmpty())
        return tr("The template is empty.");
    const LineTemplate tpl(text);
    return tpl.isValid() ? QString() : tpl.error().message;
}

bool SchemaEditorWindow::isModified() const
{
    // Новая схема из образцов, шаблона, Grok или Find a Schema — уже работа
    // пользователя; пустая новая — нет, пока её не правили.
    return m_state != stateOf(m_original) || (m_isNew && m_newIsWork);
}

QString SchemaEditorWindow::savedName() const
{
    return m_isNew ? QString() : m_original.name;
}

bool SchemaEditorWindow::isComputing() const
{
    return m_recompute->isActive() || m_samples->isComputing() || m_fileJob->isRunning()
        || m_catalogueJob->isRunning() || m_opPending || m_endsPending || m_splitPending || m_splitTextPending
        || m_splitTextTimer->isActive() || m_wholeJob->isRunning() || m_wholeEndsJob->isRunning()
        || m_wholeSplitJob->isRunning() || m_detectPending;
}

SchemaEditorWindow::EditState SchemaEditorWindow::stateOf(const SchemaStore::SchemaEntry& entry)
{
    return EditState{entry.name, entry.description(), templateOf(entry.schema)};
}

void SchemaEditorWindow::pushEdit(int field, const EditState& next)
{
    if (m_syncing || next == m_state)
        return;
    const bool wasDetecting = m_detectPending;
    cancelDetect();
    const EditState before = m_state;
    m_state = next;
    m_undo->push(new EditCommand(this, field, before, next));
    if (field == TemplateField || field == AllFields)
        onTemplateChanged();
    else if (wasDetecting)
        updateGuide();
    updateChrome();
}

void SchemaEditorWindow::setState(const EditState& state)
{
    const bool templateChanged = state.templateText != m_state.templateText;
    m_state = state;
    m_syncing = true;
    if (m_name->text() != state.name)
        m_name->setText(state.name);
    if (m_descriptionEdit->text() != state.description)
        m_descriptionEdit->setText(state.description);
    if (m_template->toPlainText() != state.templateText)
        m_template->setPlainText(state.templateText);
    m_syncing = false;
    if (templateChanged)
        onTemplateChanged();
    updateChrome();
}

void SchemaEditorWindow::setTemplateText(const QString& text)
{
    if (m_detectPending) {
        cancelDetect();
        updateGuide();
    }
    EditState next = m_state;
    next.templateText = text;
    pushEdit(TemplateField, next);
    if (m_template->toPlainText() != text) {
        m_syncing = true;
        m_template->setPlainText(text);
        m_syncing = false;
    }
}

void SchemaEditorWindow::setSchemaName(const QString& name)
{
    if (m_detectPending) {
        cancelDetect();
        updateGuide();
    }
    EditState next = m_state;
    next.name = name;
    pushEdit(NameField, next);
    if (m_name->text() != name)
        m_name->setText(name);
}

void SchemaEditorWindow::setDescription(const QString& text)
{
    if (m_detectPending) {
        cancelDetect();
        updateGuide();
    }
    EditState next = m_state;
    next.description = text;
    pushEdit(DescriptionField, next);
    if (m_descriptionEdit->text() != text)
        m_descriptionEdit->setText(text);
}

void SchemaEditorWindow::loadEntry(const SchemaStore::SchemaEntry& entry, bool isNew)
{
    cancelDetect();
    m_original = entry;
    m_isNew = isNew;
    m_undo->clear();
    resetMakeField();
    m_selectedColumn = -1;
    m_selectedPiece = -1;
    m_selectedLiteral = -1;
    m_splitColumn = -1;
    m_detectedTemplate.clear();
    m_detectFailure.clear();
    m_checkTabSchema.clear();
    m_replacedSchema.clear();
    m_detectedOnOpen = false;
    m_offeredSchema.clear();
    m_state = EditState{QStringLiteral("\x01"), QString(), QStringLiteral("\x01")};   // всё — заново
    m_newIsWork = false;
    setState(stateOf(entry));
    rebuildList();
}

// ---------------------------------------------------------------------------
// Источник
// ---------------------------------------------------------------------------

void SchemaEditorWindow::setView(LogViewWidget* view)
{
    cancelDetect();
    m_view = view;
    m_fileJob->setModel(view ? view->model() : nullptr);
    m_catalogueJob->setModel(view ? view->model() : nullptr);
    m_wholeJob->setModel(view ? view->model() : nullptr);
    m_wholeEndsJob->setModel(view ? view->model() : nullptr);
    m_wholeSplitJob->setModel(view ? view->model() : nullptr);
    m_wholeFitReady = false;
    m_wholeRequested = false;
    m_wholeFit = SchemaFit::Result();
    m_wholeEnds = WholeOptions();
    m_wholeSplit = WholeOptions();
    m_fitFile.reset();
    m_fileFitReady = false;
    m_fileFit = SchemaFit::Result();
    m_fileSamples.clear();
    m_catalogueFits.clear();
    refreshSamples();
    if (m_schemas && !isModified()) {
        // Схема вкладки — её пункт каталога, иначе — как есть, новой.
        const QString shown = m_schemas->shownSchema();
        bool found = false;
        for (const auto& e : m_schemas->schemas()) {
            if (!shown.isEmpty() && e.schema == shown) {
                loadEntry(e, false);
                found = true;
                break;
            }
        }
        if (!found && FieldLayout::isTemplateDefinition(shown)) {
            SchemaStore::SchemaEntry e;
            e.name = m_schemas->shownSettings().schemaName;
            e.schema = shown;
            loadEntry(e, true);
            found = true;
        }
        if (found && view) {
            // Схема вкладки может её лог не читать — это решит проверка файла
            // (обработчик m_fileJob): тогда вместо неё — разбиение строк.
            m_checkTabSchema = definition();
        } else if (!found && view && shown.isEmpty()) {
            // У вкладки нет схемы: показываем заготовку сразу, а разбиение
            // строк считаем в фоновом пуле без задержки GUI-потока.
            SchemaStore::SchemaEntry e;
            e.name = suggestedName();
            e.schema = LineTemplateSchema::definition(QStringLiteral("{Message}"));
            loadEntry(e, true);
            if (!(m_schemas && m_schemas->keyedFile()) && !m_samples->lines().isEmpty())
                startDetect(DetectAutoOpen);
        }
    }
    if (m_find && m_find->isVisible())
        m_find->setView(view);
    startCatalogueFit();
    m_recompute->start();
    updateGuide();
    updateChrome();
}

QString SchemaEditorWindow::suggestedName() const
{
    // Имя файла вкладки без расширения — понятнее, чем «New schema»; занятое
    // в каталоге — с номером.
    QString base;
    if (LogModel* model = m_view ? m_view->model() : nullptr) {
        int row = m_view->view() ? m_view->view()->currentIndex().row() : -1;
        if (row < 0 && model->rowCount() > 0)
            row = 0;
        if (row >= 0) {
            if (const auto key = model->keyAt(row); key.file)
                base = QFileInfo(key.file->displayPath()).completeBaseName();
        }
    }
    if (base.trimmed().isEmpty())
        return tr("New schema");
    QString name = base;
    if (m_schemas) {
        const auto taken = [this](const QString& n) {
            for (const auto& e : m_schemas->schemas()) {
                if (e.name == n)
                    return true;
            }
            return false;
        };
        for (int n = 2; taken(name); ++n)
            name = tr("%1 %2").arg(base).arg(n);
    }
    return name;
}

void SchemaEditorWindow::cancelDetect()
{
    if (m_detectCancel)
        m_detectCancel->store(true, std::memory_order_relaxed);
    ++m_detectGeneration;
    m_detectPending = false;
}

void SchemaEditorWindow::startDetect(int kind, const QString& expectedDef,
                                     const QString& replacedName,
                                     const QString& replacedPercent)
{
    cancelDetect();
    const int generation = m_detectGeneration;
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_detectCancel = cancel;
    const QVector<SchemaFit::Sample> lines = m_samples->lines();
    SchemaInference::Options options;
    options.budget = m_fitBudget;
    // На GUI-потоке стоял предел 150 мс: в пуле ставим щедрый бюджет 5 с
    // (если тест сам не задал свой бюджет), не зависящий от случайного скачка.
    if (options.budget.maxMs == SchemaFit::kDefaultBudgetMs)
        options.budget.maxMs = 5000;
    options.budget.cancel = cancel.get();
    options.cancel = cancel.get();
    m_detectPending = true;
    m_detectWatcher->setFuture(QtConcurrent::run(
        [lines, options, cancel, generation, kind, expectedDef, replacedName, replacedPercent]() {
            DetectOutcome out;
            out.generation = generation;
            out.kind = kind;
            out.expectedDef = expectedDef;
            out.replacedName = replacedName;
            out.replacedPercent = replacedPercent;
            out.inferred = SchemaInference::infer(lines, options);
            out.cancelled = cancel->load(std::memory_order_relaxed)
                || out.inferred.failure == SchemaInference::Failure::Cancelled;
            return out;
        }));
}

void SchemaEditorWindow::onDetectFinished()
{
    const QFuture<DetectOutcome> future = m_detectWatcher->future();
    if (future.resultCount() == 0) {
        if (m_detectPending) {
            m_detectPending = false;
            updateGuide();
            updateChrome();
        }
        return;
    }
    const DetectOutcome out = future.result();
    if (out.generation != m_detectGeneration)
        return;
    m_detectPending = false;
    if (out.cancelled) {
        updateGuide();
        updateChrome();
        return;
    }

    if (out.kind == DetectAutoOpen || out.kind == DetectAutoReplace) {
        const bool ok = out.inferred.ok();
        const QString first = ok ? out.inferred.variants.first().templateText : QString();
        const bool detected = ok && columnsOf(first).size() >= 2;
        const bool validTarget = (out.kind == DetectAutoOpen && !isModified())
            || (out.kind == DetectAutoReplace && !isModified() && definition() == out.expectedDef);
        if (detected && validTarget) {
            SchemaStore::SchemaEntry e;
            e.name = suggestedName();
            e.schema = LineTemplateSchema::definition(first);
            loadEntry(e, true);
            m_detectedTemplate = first;
            m_detectedOnOpen = true;
            if (out.kind == DetectAutoReplace) {
                m_replacedSchema = out.replacedName;
                m_replacedPercent = out.replacedPercent;
                m_fileFitReady = false;
            }
            updateChrome();
            preferCatalogueSchema();
            return;
        }
        if (out.kind == DetectAutoReplace && definition() == out.expectedDef) {
            startEndOptions();
            if (m_splitColumn >= 0)
                startSplitOptions();
            m_samples->setMissLines(m_fileFit.misses);
            startWholeFit();
        }
        updateChrome();
        return;
    }

    if (!out.inferred.ok()) {
        m_detectFailure = out.inferred.failureText.isEmpty()
            ? SchemaInference::failureText(out.inferred.failure)
            : out.inferred.failureText;
        setEditMessage(m_detectFailure);
        updateGuide();
        updateChrome();
        return;
    }
    const QString text = out.inferred.variants.first().templateText;
    const int fields = int(columnsOf(text).size());
    if (m_isNew) {
        // Новая схема: шаг отмены — Ctrl+Z вернёт прежнее.
        if (text != m_state.templateText.trimmed()) {
            applyOperation(text, tr("Detect Fields"));
            m_newIsWork = true;
        }
    } else {
        SchemaStore::SchemaEntry e;
        e.name = suggestedName();
        e.schema = LineTemplateSchema::definition(text);
        loadEntry(e, true);
        m_newIsWork = true;
    }
    m_detectedTemplate = text;
    selectColumn(-1);
    setEditMessage(fields == 1 ? tr("Detect Fields found no fields in these lines — select text in a line and "
                                    "press Make Field.")
                               : tr("Detected %1 fields in the lines of the log.").arg(fields));
    updateChrome();
}

void SchemaEditorWindow::preferCatalogueSchema()
{
    // Разбиение показано само, а в каталоге есть схема, которая этот лог
    // читает: проверенная схема главнее догадки. Решается один раз, по
    // свежей проверке каталога.
    if (!m_detectedOnOpen || !m_schemas || !isDetected() || isModified())
        return;
    const auto& list = m_schemas->schemas();
    if (m_catalogueJob->isRunning() || m_catalogueFits.size() != list.size())
        return;   // проверка каталога ещё идёт — решит её итог
    m_detectedOnOpen = false;
    int best = -1;
    for (int i = 0; i < list.size(); ++i) {
        const SchemaFit::Result& fit = m_catalogueFits[i];
        if (!fit.valid || fit.candidates <= 0 || SchemaFit::verdict(fit) != SchemaFit::Verdict::Fits)
            continue;
        if (best < 0 || SchemaFit::better(fit, m_catalogueFits[best]))
            best = i;
    }
    if (best < 0)
        return;
    const QString name = list[best].name;
    const QString percent = SchemaFit::percent(m_catalogueFits[best].coverage());
    loadEntry(list[best], false);
    m_offeredSchema = name;
    m_offeredPercent = percent;
    m_fileFitReady = false;
    updateChrome();
}

bool SchemaEditorWindow::isDetected() const
{
    return !m_detectedTemplate.isEmpty() && m_detectedTemplate == m_state.templateText.trimmed();
}

bool SchemaEditorWindow::detectFields()
{
    m_detectFailure.clear();
    if (!m_view || m_samples->lines().isEmpty()) {
        setEditMessage(tr("Open a log first: Detect Fields works on its lines."));
        return false;
    }
    if (m_schemas && m_schemas->keyedFile()) {
        updateGuide();
        return false;
    }
    if (!m_isNew && !resolveModified())
        return false;
    startDetect(DetectManual);
    setEditMessage(tr("Detecting fields…"));
    updateGuide();
    updateChrome();
    return true;
}

void SchemaEditorWindow::refreshSamples()
{
    QVector<SchemaFit::Sample> lines;
    LogModel* model = m_view ? m_view->model() : nullptr;
    if (model) {
        const int total = model->rowCount();
        int row = m_view->view() ? m_view->view()->currentIndex().row() : -1;
        if (row < 0)
            row = 0;
        for (; row < total && lines.size() < kSampleLines; ++row) {
            const QString text = model->messageAt(row);
            if (text.trimmed().isEmpty())
                continue;
            lines.append(SchemaFit::Sample{model->keyAt(row).line, text});
        }
    }
    m_samples->setLines(lines);
}

// ---------------------------------------------------------------------------
// Пересчёт
// ---------------------------------------------------------------------------

void SchemaEditorWindow::onTemplateChanged()
{
    const QString text = m_state.templateText.trimmed();
    const LineTemplate tpl(text);
    auto* edit = static_cast<TemplateEdit*>(m_template);
    if (text.isEmpty() || tpl.isValid()) {
        edit->setErrorAt(-1);
        m_error->hide();
    } else {
        const LineTemplateError& e = tpl.error();
        edit->setErrorAt(e.position);
        m_error->setText(e.position >= 0 ? tr("Character %1: %2").arg(e.position + 1).arg(e.message) : e.message);
        m_error->show();
        // Ошибка — в тексте шаблона: раздел с ним раскрывается сам.
        setAdvancedShown(true);
    }
    if (text.isEmpty() || !tpl.isValid() || m_selectedColumn >= tpl.columns().size())
        m_selectedColumn = -1;
    m_selectedPiece = -1;
    m_selectedLiteral = -1;
    // Разбиение считалось для прежнего шаблона.
    m_splitColumn = -1;
    ++m_splitGeneration;
    ++m_splitTextGeneration;
    m_splitTextTimer->stop();
    m_detectFailure.clear();
    rebuildStrip();
    updateCard();
    m_recompute->start();
}

// ---------------------------------------------------------------------------
// Графическая правка (U-28): блоки, строки, карточка, подсказка
// ---------------------------------------------------------------------------

void SchemaEditorWindow::rebuildStrip()
{
    using Type = LineTemplateElement::Type;
    QVector<SchemaFieldStrip::Item> items;
    const LineTemplate tpl(m_state.templateText.trimmed());
    if (tpl.isValid()) {
        const QVector<SchemaEdit::Piece> pieces = SchemaEdit::piecesOf(tpl);
        int column = 0;
        for (int i = 0; i < pieces.size(); ++i) {
            const SchemaEdit::Piece& p = pieces[i];
            SchemaFieldStrip::Item item;
            item.piece = i;
            item.optional = p.opt >= 0;
            if (p.type == Type::Literal) {
                item.type = SchemaFieldStrip::Item::Type::Literal;
                item.text = p.text.trimmed();
                if (item.text.isEmpty())
                    continue;
                item.toolTip = (item.optional
                                    ? tr("“%1” — text between the fields; some lines do not have it").arg(item.text)
                                    : tr("“%1” — text that stands between the fields in every line").arg(item.text))
                               + QLatin1Char('\n') + tr("Click to change it.");
                items.append(item);
            } else if (p.isField()) {
                item.type = SchemaFieldStrip::Item::Type::Field;
                item.name = p.name;
                item.caption = endCaption(pieces, i);
                item.column = p.name.isEmpty() ? -1 : column++;
                item.toolTip = p.name.isEmpty()
                    ? tr("A part of the line that is read, but is not a column (%1).\n"
                         "Click to make it a column.").arg(item.caption)
                    : tr("%1 — %2.\nClick to rename the field or to change where it ends.\n"
                         "In the template: %3").arg(p.name, item.caption, partOf(p));
                items.append(item);
            }
        }
        if (column > 0) {
            // Новому блоку нужно место: «+» разбивает последнее поле на два.
            SchemaFieldStrip::Item add;
            add.type = SchemaFieldStrip::Item::Type::Add;
            add.text = tr("Add field");
            add.toolTip = tr("Add a field: split the last field, “%1”, into two.\n"
                             "To split another field, click it and press Split… in its card.")
                              .arg(tpl.columns().last());
            items.append(add);
        }
    }
    m_strip->setPlaceholderText(m_state.templateText.trimmed().isEmpty()
                                    ? tr("The fields of the schema appear here as coloured blocks.")
                                    : tr("The template has an error — see Advanced below, or press Undo (Ctrl+Z)."));
    m_strip->setItems(items);
    m_strip->setCurrentColumn(m_selectedColumn);
    m_strip->setCurrentPiece(m_selectedLiteral >= 0 ? m_selectedLiteral : m_selectedPiece);
}

void SchemaEditorWindow::fitTableColumns()
{
    // Как resizeColumnsToContents, но мерить не тысячу строк на колонку, а
    // строки с самыми длинными значениями (их находит расчёт в пуле): ширина
    // по длиннейшим значениям, событие GUI-потока — без работы по всей
    // выборке (S-36).
    QHeaderView* header = m_table->horizontalHeader();
    for (int c = 0; c < m_samples->columnCount(); ++c) {
        int content = 0;
        for (const int row : m_samples->widestRows(c))
            content = qMax(content, m_table->sizeHintForIndex(m_samples->index(row, c)).width());
        if (content > 0 && m_table->showGrid())
            ++content;
        header->resizeSection(c, qMax(content, header->sectionSizeHint(c)));
    }
}

void SchemaEditorWindow::rebuildPreview()
{
    using State = SchemaSampleModel::LineView::State;
    const QVector<SchemaSampleModel::LineView>& views = m_samples->lineViews();
    const int columns = m_samples->columnCount();
    QVector<SchemaLinePreview::Line> lines;
    lines.reserve(views.size());
    for (const SchemaSampleModel::LineView& v : views) {
        SchemaLinePreview::Line line;
        line.text = v.text;
        line.number = v.line;
        line.row = v.row;
        line.state = v.state == State::Accepted ? SchemaLinePreview::Line::State::Accepted
                   : v.state == State::Partial  ? SchemaLinePreview::Line::State::Partial
                   : v.state == State::Missed   ? SchemaLinePreview::Line::State::Missed
                                                : SchemaLinePreview::Line::State::Other;
        if (v.row >= 0) {
            for (int c = 0; c < columns; ++c) {
                const int start = m_samples->cellStart(v.row, c);
                const int size = start >= 0 ? m_samples->cellSize(v.row, c) : 0;
                if (size > 0)
                    line.spans.append(SchemaLinePreview::Span{c, start, size});
            }
        }
        lines.append(line);
    }
    m_preview->setColumnNames(m_samples->columns());
    m_preview->setLines(lines);
    m_preview->setCurrentColumn(m_selectedColumn);
}

void SchemaEditorWindow::selectColumn(int column)
{
    const QStringList columns = columnsOf(m_state.templateText.trimmed());
    if (column < 0 || column >= columns.size())
        column = -1;
    if (m_splitColumn >= 0 && m_splitColumn != column) {
        m_splitColumn = -1;   // выбор другого поля закрывает страницу разбиения
        ++m_splitGeneration;
        ++m_splitTextGeneration;
        m_splitTextTimer->stop();
    }
    m_selectedColumn = column;
    m_selectedPiece = -1;
    m_selectedLiteral = -1;
    m_strip->setCurrentColumn(column);
    m_strip->setCurrentPiece(-1);
    m_preview->setCurrentColumn(column);
    if (column >= 0 && column < m_samples->columnCount() && m_samples->rowCount() > 0
        && m_table->currentIndex().column() != column) {
        m_selecting = true;
        m_table->setCurrentIndex(m_samples->index(qMax(0, m_table->currentIndex().row()), column));
        m_selecting = false;
    }
    updateCard();
}

void SchemaEditorWindow::selectHiddenPiece(int piece)
{
    m_selectedColumn = -1;
    m_selectedPiece = piece;
    m_selectedLiteral = -1;
    m_splitColumn = -1;
    m_strip->setCurrentColumn(-1);
    m_strip->setCurrentPiece(piece);
    m_preview->setCurrentColumn(-1);
    updateCard();
}

void SchemaEditorWindow::selectLiteral(int piece)
{
    const LineTemplate tpl(m_state.templateText.trimmed());
    const QVector<SchemaEdit::Piece> pieces = tpl.isValid() ? SchemaEdit::piecesOf(tpl) : QVector<SchemaEdit::Piece>();
    if (piece < 0 || piece >= pieces.size() || pieces[piece].type != LineTemplateElement::Type::Literal)
        piece = -1;
    m_selectedColumn = -1;
    m_selectedPiece = -1;
    m_selectedLiteral = piece;
    m_splitColumn = -1;
    m_strip->setCurrentColumn(-1);
    m_strip->setCurrentPiece(piece);
    m_preview->setCurrentColumn(-1);
    updateCard();
}

void SchemaEditorWindow::updateCard()
{
    if (!m_card)
        return;
    SchemaFieldCard::Field field;
    const LineTemplate tpl(m_state.templateText.trimmed());
    if (tpl.isValid()) {
        const QVector<SchemaEdit::Piece> pieces = SchemaEdit::piecesOf(tpl);
        int column = 0;
        for (int i = 0; i < pieces.size(); ++i) {
            const SchemaEdit::Piece& p = pieces[i];
            if (!p.isField())
                continue;
            const bool named = !p.name.isEmpty();
            if ((named && column == m_selectedColumn) || (!named && i == m_selectedPiece)) {
                field.column = named ? column : -1;
                field.piece = i;
                field.name = p.name;
                field.caption = endCaption(pieces, i);
                field.templatePart = partOf(p);
                field.isList = p.kind == LineTemplateElement::Kind::Of;
                for (int k = i + 1; k < pieces.size(); ++k)
                    field.canMerge = field.canMerge || (pieces[k].isField() && !pieces[k].name.isEmpty());
            }
            if (named)
                ++column;
        }
    }
    m_card->setHint(tr(
        "<b>No field is selected</b>"
        "<p>Click a field — a coloured block above or coloured text in a line — to rename it or to change "
        "where it ends.</p>"
        "<p>Select a piece of text in a line (drag over it or double-click a word) and press <b>Make Field</b> "
        "to split it out as a field of its own.</p>"
        "<p>Mistake? <b>Ctrl+Z</b> undoes every step.</p>"));
    if (m_selectedLiteral >= 0 && tpl.isValid()) {
        // Текст между полями: что стоит по сторонам, словами.
        const QVector<SchemaEdit::Piece> pieces = SchemaEdit::piecesOf(tpl);
        if (m_selectedLiteral < pieces.size()) {
            QString before, after;
            for (int i = m_selectedLiteral - 1; i >= 0 && before.isEmpty(); --i) {
                if (pieces[i].isField())
                    before = pieces[i].name.isEmpty() ? tr("a hidden part") : tr("“%1”").arg(pieces[i].name);
            }
            for (int i = m_selectedLiteral + 1; i < pieces.size() && after.isEmpty(); ++i) {
                if (pieces[i].isField())
                    after = pieces[i].name.isEmpty() ? tr("a hidden part") : tr("“%1”").arg(pieces[i].name);
            }
            const QString between = !before.isEmpty() && !after.isEmpty() ? tr("between %1 and %2").arg(before, after)
                                    : !before.isEmpty()                    ? tr("after %1").arg(before)
                                    : !after.isEmpty()                     ? tr("before %1").arg(after)
                                                                           : tr("in the line");
            m_card->showLiteral(m_selectedLiteral, pieces[m_selectedLiteral].text, between);
            m_card->setBusy(m_opPending);
            return;
        }
    }
    if (m_splitColumn >= 0 && field.column == m_splitColumn) {
        // Имя новой части — как у ядра: первый свободный FieldN.
        const QStringList columns = tpl.columns();
        QString fresh;
        for (int n = 1; fresh.isEmpty(); ++n) {
            const QString name = QStringLiteral("Field%1").arg(n);
            if (!columns.contains(name, Qt::CaseInsensitive))
                fresh = name;
        }
        m_card->showSplit(field, fresh);
        if (!splitOptionsReady())
            m_card->setSplitOptions({}, false);
        m_card->setBusy(m_opPending);
        fitCardPane();
        return;
    }
    m_card->setField(field);
    if (field.column >= 0) {
        m_card->setTextEndSuggestions(endOptionsReady() ? m_ends.delimiters.value(field.column) : QStringList());
        const bool valuesReady = !m_recompute->isActive() && !m_samples->isComputing()
                                 && m_samples->columns() == tpl.columns();
        m_card->setValues(valuesReady ? m_samples->distinctCount(field.column) : 0,
                          valuesReady ? m_samples->topValues(field.column) : QVector<QPair<QString, int>>(),
                          valuesReady);
        m_card->setEndOptions(endOptions(field.column), endOptionsReady());
        // Итоги пунктов по всему файлу: посчитаны — на место, нет — считать.
        if (endOptionsReady() && field.column == m_selectedColumn) {
            startWholeEnds();
            const QVector<SchemaFit::Result> whole = wholeFileEndFits(field.column);
            if (!whole.isEmpty())
                m_card->setEndResults(whole);
        }
    }
    m_card->setBusy(m_opPending);
    // Карточка не обрезается: панель не уже её содержимого (длинный пункт
    // «где кончается» с итогом).
    fitCardPane();
}

// Ширина панели карточки — функция нынешнего состояния, а не истории: нужное
// карточке сейчас (пункт с итогом не обрезается) либо ширина по умолчанию /
// заданная пользователем, что больше. Сплиттер сам помнит прежний размер
// панели: выросшая под длинный пункт, она осталась бы широкой навсегда, и два
// окна с одной и той же схемой выглядели бы по-разному (theme_mode, Windows).
void SchemaEditorWindow::fitCardPane()
{
    if (!m_cardScroll || !m_workSplitter || m_fittingCardPane)
        return;
    m_fittingCardPane = true;
    const int needed = cardPaneWidth(m_cardScroll, m_card);
    if (m_cardScroll->minimumWidth() != needed)
        m_cardScroll->setMinimumWidth(needed);
    const int target = qMax(needed, m_cardPaneWidth);
    const QList<int> sizes = m_workSplitter->sizes();
    if (sizes.size() == 2 && sizes[0] + sizes[1] > 0 && sizes[1] != target)
        m_workSplitter->setSizes({qMax(0, sizes[0] + sizes[1] - target), target});
    m_fittingCardPane = false;
}

void SchemaEditorWindow::updateGuide()
{
    if (!m_guide)
        return;
    const QString text = m_state.templateText.trimmed();
    const bool valid = !definition().isEmpty();
    const int fields = int(columnsOf(text).size());
    const bool keyed = m_view && m_schemas && m_schemas->keyedFile();
    const bool poor = valid && m_view && m_fileFitReady && m_fileFit.valid && m_fileFit.candidates > 0
                      && SchemaFit::verdict(m_fileFit) == SchemaFit::Verdict::NoFit;
    bool suggestDetect = false;
    QString guide;
    if (!m_view) {
        guide = tr("Open a log and come back: the editor shows its lines and splits them into fields.");
    } else if (keyed) {
        guide = tr("This log is JSON Lines or logfmt: its fields are the keys of the lines, and a schema is not "
                   "needed. Choose the columns in the Log Fields panel.");
    } else if (m_detectPending) {
        guide = tr("Detecting fields…");
    } else if (!valid) {
        guide = tr("The text template has an error — it is shown in Advanced below. Fix it there or press "
                   "Ctrl+Z to undo.");
    } else if (!m_detectFailure.isEmpty()) {
        guide = tr("Detect Fields could not split these lines: %1 You can still select a piece of a line and "
                   "press Make Field.").arg(m_detectFailure);
    } else if (fields <= 1) {
        guide = tr("The lines are not split into fields yet. Press Detect Fields to let DendroLog split them — "
                   "or select a piece of a line below (a date, a level, a name) and press Make Field.");
        suggestDetect = true;
    } else if (poor) {
        guide = tr("This schema reads only %1% of the lines of the log (the lines it does not read are red). "
                   "Press Detect Fields to build a schema from these lines, or Find a Schema to try the known "
                   "formats.").arg(SchemaFit::percent(m_fileFit.coverage()));
        suggestDetect = true;
    } else if (!m_offeredSchema.isEmpty() && savedName() == m_offeredSchema && !isModified()) {
        guide = tr("“%1” from your schemas reads this log (%2% of its lines), so the editor shows it — every "
                   "colour is a field. Press Apply to Tab to use it for this tab. Not the right one? Detect "
                   "Fields splits the lines anew.").arg(m_offeredSchema, m_offeredPercent);
    } else if (isDetected() && !m_replacedSchema.isEmpty()) {
        guide = tr("“%1”, the schema of the tab, reads only %2% of this log, so DendroLog split the lines into "
                   "%3 fields by itself — every colour is a field. Click a field to rename it or to change "
                   "where it ends; select text in a line to make one more field. When it looks right: Apply to "
                   "Tab shows the fields in the log, Save keeps the schema for the next time.")
                    .arg(m_replacedSchema, m_replacedPercent).arg(fields);
    } else if (isDetected()) {
        guide = tr("DendroLog split the lines into %1 fields by itself — every colour is a field. Click a field "
                   "to rename it or to change where it ends; select text in a line to make one more field. "
                   "When it looks right: Apply to Tab shows the fields in the log, Save keeps the schema for "
                   "the next time.").arg(fields);
    } else {
        guide = tr("Every colour is a field. Click a field to rename it or to change where it ends. To add a "
                   "field, press “+ Add field” after the blocks or select text in a line. Apply to Tab shows "
                   "the fields in the log, Save keeps the schema for the next time.");
    }
    m_guideText = guide;
    m_guide->setText(guide);
    m_detectButton->setEnabled(m_view && !keyed && !m_samples->lines().isEmpty() && !m_detectPending);
    QFont f = m_detectButton->font();
    f.setBold(suggestDetect && m_detectButton->isEnabled());
    m_detectButton->setFont(f);
}

bool SchemaEditorWindow::isAdvancedShown() const
{
    return m_advancedToggle && m_advancedToggle->isChecked();
}

void SchemaEditorWindow::setAdvancedShown(bool shown)
{
    if (m_advancedToggle)
        m_advancedToggle->setChecked(shown);
}

bool SchemaEditorWindow::showHiddenField(int piece)
{
    const LineTemplate tpl(m_state.templateText.trimmed());
    if (!tpl.isValid())
        return false;
    QVector<SchemaEdit::Piece> pieces = SchemaEdit::piecesOf(tpl);
    if (piece < 0 || piece >= pieces.size() || !pieces[piece].isField() || !pieces[piece].name.isEmpty())
        return false;
    const QStringList columns = tpl.columns();
    QString name;
    for (int n = 1; name.isEmpty() || columns.contains(name); ++n)
        name = QStringLiteral("Field%1").arg(n);
    pieces[piece].name = name;
    const QString text = SchemaEdit::render(pieces);
    if (!LineTemplate(text).isValid()) {
        setEditMessage(tr("This part of the line cannot become a column here."));
        return false;
    }
    int column = 0;
    for (int i = 0; i < piece; ++i)
        column += pieces[i].isField() && !pieces[i].name.isEmpty() ? 1 : 0;
    applyOperation(text, tr("Show as a Column"));
    selectColumn(column);
    setEditMessage(tr("“%1” is a column now — give it a name in the card.").arg(name));
    return true;
}

void SchemaEditorWindow::recompute()
{
    const QString def = definition();
    FieldExtractorPtr extractor = def.isEmpty() ? nullptr : FieldLayout::extractorFor(def);
    m_samples->setExtractor(extractor);
    startFileFit();
}

void SchemaEditorWindow::startFileFit()
{
    m_fileFitReady = false;
    // Итоги по всему файлу — прежнего шаблона: проход идёт заново после выборки.
    m_wholeJob->cancel();
    m_wholeEndsJob->cancel();
    m_wholeSplitJob->cancel();
    m_wholeFitReady = false;
    m_wholeFit = SchemaFit::Result();
    m_wholeLines = 0;
    m_wholeEnds = WholeOptions();
    m_wholeSplit = WholeOptions();
    const QString def = definition();
    if (!m_view || !m_view->model() || def.isEmpty()) {
        m_fileJob->cancel();
        m_fileFit = SchemaFit::Result();
        m_fileSamples.clear();
        m_samples->setMissLines({});
        startEndOptions();
        updateChrome();
        return;
    }
    const LogFile* file = nullptr;
    LogModel* model = m_view->model();
    const int row = m_view->view() ? m_view->view()->currentIndex().row() : -1;
    m_fitFile.reset();
    if (row >= 0) {
        if (const auto key = model->keyAt(row); key.file) {
            m_fitFile = key.file;
            file = key.file.get();
        }
    }
    m_fileJob->start({FieldLayout::extractorFor(def)}, file, m_fitBudget);
    updateChrome();
}

// ---------------------------------------------------------------------------
// Весь файл (U-29)
// ---------------------------------------------------------------------------

bool SchemaEditorWindow::wholeFileAllowed(int schemas) const
{
    if (!m_view || !m_view->model() || schemas <= 0)
        return false;
    const qint64 rows = m_wholeJob->modelRows();
    return rows > 0 && rows * schemas <= m_wholeAutoWork;
}

void SchemaEditorWindow::startWholeFit()
{
    m_wholeJob->cancel();
    m_wholeFitReady = false;
    const bool requested = m_wholeRequested;
    m_wholeRequested = false;   // один проход на нажатие
    const QString def = definition();
    // Схема, не уложившаяся в бюджет на выборке, по всему файлу не идёт.
    if (def.isEmpty() || !m_fileFitReady || !m_fileFit.valid || m_fileFit.timedOut)
        return;
    if (!requested && !wholeFileAllowed(1))
        return;
    m_wholeJob->startWholeFile({FieldLayout::extractorFor(def)}, m_fitFile.get());
}

bool SchemaEditorWindow::checkWholeFile()
{
    if (!m_view || !m_view->model() || definition().isEmpty() || !m_fileFitReady)
        return false;
    m_wholeRequested = true;
    startWholeFit();
    updateChrome();
    return m_wholeJob->isRunning();
}

void SchemaEditorWindow::startWholeOptions(SchemaFitJob* job, WholeOptions* whole, int column,
                                           const QVector<const SchemaEdit::EndOption*>& options)
{
    const QString base = m_state.templateText.trimmed();
    if (whole->base == base && whole->column == column && (whole->ready || whole->skipped || job->isRunning()))
        return;   // уже посчитано, считается или считать не стали
    job->cancel();
    *whole = WholeOptions();
    if (column < 0 || !m_fileFitReady || !m_fileFit.valid || m_fileFit.timedOut)
        return;   // выборка ещё не проверена — придём снова
    whole->base = base;
    whole->column = column;
    whole->fits.resize(options.size());
    whole->skipped = true;
    QVector<FieldExtractorPtr> schemas;
    for (int i = 0; i < options.size(); ++i) {
        const SchemaEdit::EndOption* o = options[i];
        if (!o->available || o->templateText.isEmpty() || !o->fit.valid)
            continue;
        whole->index.append(i);
        schemas.append(FieldLayout::extractorFor(LineTemplateSchema::definition(o->templateText)));
    }
    if (schemas.isEmpty() || !wholeFileAllowed(int(schemas.size())))
        return;
    whole->skipped = false;
    job->startWholeFile(schemas, m_fitFile.get());
}

void SchemaEditorWindow::startWholeEnds()
{
    if (!endOptionsReady() || m_selectedColumn < 0)
        return;
    QVector<const SchemaEdit::EndOption*> options;
    const QVector<SchemaEdit::EndOption>& all = m_ends.options[m_selectedColumn];
    options.reserve(all.size());
    for (const SchemaEdit::EndOption& o : all)
        options.append(&o);
    startWholeOptions(m_wholeEndsJob, &m_wholeEnds, m_selectedColumn, options);
}

void SchemaEditorWindow::startWholeSplit()
{
    if (!splitOptionsReady())
        return;
    QVector<const SchemaEdit::EndOption*> options;
    options.reserve(m_split.options.size());
    for (const SchemaEdit::SplitOption& o : m_split.options)
        options.append(&o);
    startWholeOptions(m_wholeSplitJob, &m_wholeSplit, m_splitColumn, options);
}

QVector<SchemaFit::Result> SchemaEditorWindow::wholeFileEndFits(int column) const
{
    return m_wholeEnds.ready && m_wholeEnds.column == column && endOptionsReady() && m_wholeEnds.base == m_ends.base
               ? m_wholeEnds.fits
               : QVector<SchemaFit::Result>();
}

QVector<SchemaFit::Result> SchemaEditorWindow::wholeFileSplitFits() const
{
    return m_wholeSplit.ready && splitOptionsReady() && m_wholeSplit.column == m_splitColumn
                   && m_wholeSplit.base == m_split.base
               ? m_wholeSplit.fits
               : QVector<SchemaFit::Result>();
}

bool SchemaEditorWindow::showMissInLog(int row)
{
    const auto& misses = m_samples->misses();
    if (!m_view || !m_view->model() || !m_view->view() || row < 0 || row >= misses.size() || misses[row].line <= 0)
        return false;
    GoToTarget target;
    target.kind = GoToTarget::Kind::Line;
    target.line = misses[row].line;
    const GoToResult found = GoToLocation::resolve(*m_view->model(), target, m_fitFile.get());
    if (found.row < 0) {
        setEditMessage(tr("Line %1 is not in the log now.").arg(target.line));
        return false;
    }
    m_view->view()->goToRow(found.row, NavKind::Other);
    setEditMessage(found.exact ? tr("Line %1 is selected in the log.").arg(target.line)
                               : tr("Line %1 is hidden by a filter — the nearest shown line is selected in the "
                                    "log.").arg(target.line));
    return true;
}

void SchemaEditorWindow::startCatalogueFit()
{
    if (!m_schemas || !m_view || !m_view->model())
        return;
    QVector<FieldExtractorPtr> extractors;
    for (const auto& e : m_schemas->schemas())
        extractors.append(FieldLayout::extractorFor(e.schema));
    m_catalogueJob->start(extractors, nullptr, m_fitBudget);
}

// ---------------------------------------------------------------------------
// Вид
// ---------------------------------------------------------------------------

void SchemaEditorWindow::rebuildList()
{
    if (!m_schemas)
        return;
    const QSignalBlocker block(m_list);
    m_list->clear();
    const auto& list = m_schemas->schemas();
    int current = -1;
    for (int i = 0; i < list.size(); ++i) {
        QString text = list[i].name;
        // Покрытие — только у схем, которые читают этот лог: «0%» и «50%» у
        // чужих форматов — шум.
        QString tip = list[i].description();
        if (i < m_catalogueFits.size() && m_catalogueFits[i].valid && m_catalogueFits[i].candidates > 0
            && SchemaFit::verdict(m_catalogueFits[i]) != SchemaFit::Verdict::NoFit) {
            const QString percent = SchemaFit::percent(m_catalogueFits[i].coverage());
            text += QStringLiteral("  ") + percent + QLatin1Char('%');
            tip += (tip.isEmpty() ? QString() : QStringLiteral("\n"))
                   + tr("Reads %1% of the lines of this log").arg(percent);
        }
        auto* item = new QListWidgetItem(text, m_list);
        item->setData(Qt::UserRole, list[i].name);
        item->setToolTip(tip);
        if (!m_isNew && list[i].name == m_original.name)
            current = i;
    }
    if (m_isNew) {
        auto* item = new QListWidgetItem(tr("%1 (not saved)").arg(m_state.name.isEmpty() ? tr("New schema")
                                                                                          : m_state.name), m_list);
        item->setData(Qt::UserRole, QString());
        QFont f = item->font();
        f.setItalic(true);
        item->setFont(f);
        current = m_list->count() - 1;
    }
    m_list->setCurrentRow(current);
}

void SchemaEditorWindow::onListRowChanged(int row)
{
    QListWidgetItem* item = m_list->item(row);
    if (!item)
        return;
    const QString name = item->data(Qt::UserRole).toString();
    if (name.isEmpty() || (!m_isNew && name == m_original.name))
        return;
    if (!openSchema(name))
        rebuildList();   // отменено — выбор назад
}

void SchemaEditorWindow::updateChrome()
{
    const QString def = definition();
    const bool valid = !def.isEmpty();
    m_apply->setEnabled(valid && m_view);
    m_save->setEnabled(valid && !schemaName().isEmpty() && (isModified() || m_isNew));
    m_saveAs->setEnabled(valid);
    updateEditActions();
    QString title = tr("Field Schemas");
    if (!schemaName().isEmpty())
        title = tr("%1 — %2").arg(schemaName(), title);
    if (isModified())
        title.prepend(QLatin1Char('*'));
    setWindowTitle(title);
    updateFitLabel();
    updateGuide();
}

void SchemaEditorWindow::updateFitLabel()
{
    const bool valid = !definition().isEmpty();
    bool offerWhole = false;
    if (!m_view) {
        m_fileLabel->setText(tr("Open a log to check the schema on its lines."));
    } else if (!valid) {
        m_fileLabel->setText(QString());
    } else if (!m_fileFitReady) {
        m_fileLabel->setText(tr("In the file: checking…"));
    } else if (m_wholeFitReady && m_wholeFit.valid) {
        m_fileLabel->setText(tr("In the whole file: %1").arg(SchemaFit::summary(m_wholeFit)));
        m_fileLabel->setToolTip(tr("Every line of the file is checked (%1 lines).").arg(m_wholeLines));
    } else {
        QString text = tr("In the file: %1").arg(SchemaFit::summary(m_fileFit));
        if (m_wholeJob->isRunning()) {
            text += tr(" · checking the whole file… %1%").arg(int(m_wholeJob->progress() * 100.0));
        } else if (m_wholeFitReady && m_wholeFit.timedOut) {
            text += tr(" · the whole file takes too long to check");
        } else if (m_fileFit.valid && !m_fileFit.timedOut) {
            text += tr(" · a sample of the file");
            offerWhole = true;
        }
        m_fileLabel->setText(text);
        m_fileLabel->setToolTip(tr("Counted on a sample of the file: its first lines and lines spread over it."));
    }
    m_wholeButton->setVisible(offerWhole);
}

void SchemaEditorWindow::showMisses()
{
    const auto& misses = m_samples->misses();
    m_missesLabel->setText(tr("Did not match (%1)").arg(misses.size()));
    // Список — не больше полусотни строк; число — сколько их на самом деле
    // (по всему файлу, когда он проверен, иначе — в выборке).
    const SchemaFit::Result& counted = m_wholeFitReady && m_wholeFit.valid ? m_wholeFit : m_fileFit;
    const qint64 total = m_fileFitReady && counted.valid ? qint64(counted.missed) + counted.partial : misses.size();
    m_missesToggle->setText(total > misses.size() && !misses.isEmpty()
                                ? tr("Lines the schema does not read: %1 (the first %2 are listed)")
                                      .arg(total).arg(misses.size())
                                : tr("Lines the schema does not read: %1").arg(misses.size()));
    m_missesToggle->setVisible(!misses.isEmpty());
    if (misses.isEmpty())
        m_missesToggle->setChecked(false);
    m_misses->setRowCount(int(misses.size()));
    for (int i = 0; i < misses.size(); ++i) {
        const auto& m = misses[i];
        m_misses->setItem(i, 0, new QTableWidgetItem(m.line > 0 ? QString::number(m.line) : QString()));
        m_misses->setItem(i, 1, new QTableWidgetItem(m.reason));
        auto* text = new QTableWidgetItem(m.text);
        text->setToolTip(m.text);
        m_misses->setItem(i, 2, text);
    }
    m_misses->resizeColumnToContents(0);
}

// ---------------------------------------------------------------------------
// Действия
// ---------------------------------------------------------------------------

void SchemaEditorWindow::warn(const QString& title, const QString& text)
{
    m_lastWarning = text;
    if (m_asker) {
        m_asker(text, false);   // тест: без модального окна
        return;
    }
    QMessageBox::warning(this, title, text);
}

SchemaEditorWindow::Answer SchemaEditorWindow::ask(const QString& question, bool saveDiscard)
{
    if (m_asker)
        return m_asker(question, saveDiscard);
    if (saveDiscard) {
        const auto b = QMessageBox::question(this, tr("Field Schemas"), question,
                                             QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
                                             QMessageBox::Save);
        return b == QMessageBox::Save ? Answer::Save : b == QMessageBox::Discard ? Answer::Discard
                                                                                  : Answer::Cancel;
    }
    const auto b = QMessageBox::question(this, tr("Field Schemas"), question,
                                         QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
                                         QMessageBox::Yes);
    return b == QMessageBox::Yes ? Answer::Yes : b == QMessageBox::No ? Answer::No : Answer::Cancel;
}

bool SchemaEditorWindow::resolveModified()
{
    if (!isModified())
        return true;
    const Answer a = ask(tr("The schema “%1” has unsaved changes. Save them?")
                             .arg(schemaName().isEmpty() ? tr("New schema") : schemaName()),
                         true);
    if (a == Answer::Cancel)
        return false;
    if (a == Answer::Save)
        return save();
    // Отброшено: назад к сохранённому (новая — к тому, с чем создана).
    m_newIsWork = false;
    m_undo->clear();
    resetMakeField();
    setState(stateOf(m_original));
    return true;
}

bool SchemaEditorWindow::openSchema(const QString& name)
{
    if (!m_schemas)
        return false;
    if (!m_isNew && name == m_original.name)
        return true;
    if (!resolveModified())
        return false;
    for (const auto& e : m_schemas->schemas()) {
        if (e.name == name) {
            loadEntry(e, false);
            return true;
        }
    }
    return false;
}

bool SchemaEditorWindow::newEmpty()
{
    if (!newFromTemplate(QStringLiteral("{Message}"), tr("New schema")))
        return false;
    m_newIsWork = false;
    updateChrome();
    return true;
}

bool SchemaEditorWindow::newFromSampleLines()
{
    const SchemaInference::Result inferred = SchemaInference::infer(m_samples->lines());
    if (!inferred.ok()) {
        warn(tr("New Schema from Sample Lines"),
                                 inferred.failureText.isEmpty() ? SchemaInference::failureText(inferred.failure)
                                                                : inferred.failureText);
        return false;
    }
    return newFromTemplate(inferred.variants.first().templateText, tr("Inferred schema"));
}

bool SchemaEditorWindow::newFromTemplate(const QString& text, const QString& name)
{
    if (!resolveModified())
        return false;
    SchemaStore::SchemaEntry e;
    e.name = name.isEmpty() ? tr("New schema") : name;
    e.schema = LineTemplateSchema::definition(text);
    loadEntry(e, true);
    m_newIsWork = true;
    updateChrome();
    return true;
}

bool SchemaEditorWindow::importGrok(const QString& grok, QString* error)
{
    const SchemaConverter::Result r = SchemaConverter::fromGrok(grok);
    if (!r.ok) {
        if (error)
            *error = r.error;
        return false;
    }
    if (!newFromTemplate(r.templateText, tr("Imported from Grok")))
        return false;
    if (!r.notes.isEmpty())
        setDescription(r.notes.join(QLatin1Char(' ')));
    return true;
}

bool SchemaEditorWindow::confirmRenames(const QString& oldDefinition, const QString& newDefinition)
{
    if (!m_uses.count || oldDefinition.isEmpty())
        return true;
    const QStringList before = columnsOf(templateOf(oldDefinition));
    const QStringList after = columnsOf(templateOf(newDefinition));
    if (before.size() != after.size())
        return true;
    for (int i = 0; i < before.size(); ++i) {
        if (before[i] == after[i] || after.contains(before[i]) || before.contains(after[i]))
            continue;
        const int uses = m_uses.count(before[i], oldDefinition);
        if (uses <= 0)
            continue;
        const Answer a = ask(tr("The field “%1” is now “%2”. It is referenced %3 in filter "
                                "and profile rules. Rename the field there too?")
                                 .arg(before[i], after[i],
                                      ShortCount::plural(uses, u"time", u"times", true)),
                             false);
        if (a == Answer::Cancel)
            return false;
        if (a == Answer::Yes && m_uses.rename)
            m_uses.rename(before[i], after[i], oldDefinition);
    }
    return true;
}

bool SchemaEditorWindow::applyToTab()
{
    const QString def = definition();
    if (def.isEmpty() || !m_view || !m_schemas)
        return false;
    if (!confirmRenames(m_schemas->shownSchema(), def))
        return false;
    // Тот же путь, что выбор в доке: схема вкладке (или файлу «Applies to»),
    // без перечитывания; пункт каталога — если правка сохранена.
    SchemaStore::SchemaList list = m_schemas->schemas();
    int index = -1;
    for (int i = 0; i < list.size(); ++i) {
        if (list[i].schema == def && (m_isNew || list[i].name == m_original.name || index < 0))
            index = i;
    }
    const QString error = m_schemas->replaceCatalogue(list, def, index);
    if (!error.isEmpty())
        warn(tr("Field Schemas"), error);
    emit appliedToTab(m_view);
    return true;
}

bool SchemaEditorWindow::save()
{
    if (m_isNew)
        return saveAs(schemaName());
    const QString def = definition();
    if (def.isEmpty() || !m_schemas || schemaName().isEmpty())
        return false;
    SchemaStore::SchemaList list = m_schemas->schemas();
    int index = -1;
    for (int i = 0; i < list.size(); ++i) {
        if (list[i].name == m_original.name)
            index = i;
    }
    for (int i = 0; i < list.size(); ++i) {
        if (i != index && list[i].name == schemaName()) {
            warn(tr("Field Schemas"),
                                 tr("There is already a schema named “%1”.").arg(schemaName()));
            return false;
        }
    }
    if (!confirmRenames(m_original.schema, def))
        return false;
    SchemaStore::SchemaEntry entry = index >= 0 ? list[index] : m_original;
    entry.name = schemaName();
    entry.schema = def;
    entry.setDescription(description());
    // Вкладка с прежней версией схемы получает новую.
    const QString chosen = m_view && m_schemas->shownSchema() == m_original.schema ? def : QString();
    if (index >= 0)
        list[index] = entry;
    else
        list.append(entry);
    const QString error = m_schemas->replaceCatalogue(list, chosen, index >= 0 ? index : int(list.size()) - 1);
    if (!error.isEmpty()) {
        warn(tr("Field Schemas"),
                             tr("Could not save schemas to the patterns folder:\n%1").arg(error));
        return false;
    }
    for (const auto& e : m_schemas->schemas()) {
        if (e.name == entry.name)
            entry = e;
    }
    loadEntry(entry, false);
    emit schemaSaved(entry.name);
    return true;
}

bool SchemaEditorWindow::saveAs(const QString& name)
{
    const QString def = definition();
    const QString trimmed = name.trimmed();
    if (def.isEmpty() || !m_schemas || trimmed.isEmpty())
        return false;
    SchemaStore::SchemaList list = m_schemas->schemas();
    for (const auto& e : list) {
        if (e.name == trimmed) {
            warn(tr("Field Schemas"),
                                 tr("There is already a schema named “%1”.").arg(trimmed));
            return false;
        }
    }
    SchemaStore::SchemaEntry entry;
    entry.name = trimmed;
    entry.schema = def;
    entry.setDescription(description());
    list.append(entry);
    const QString error = m_schemas->replaceCatalogue(list, QString(), -1);
    if (!error.isEmpty()) {
        warn(tr("Field Schemas"),
                             tr("Could not save schemas to the patterns folder:\n%1").arg(error));
        return false;
    }
    for (const auto& e : m_schemas->schemas()) {
        if (e.name == trimmed)
            entry = e;
    }
    loadEntry(entry, false);
    emit schemaSaved(trimmed);
    return true;
}

// ---------------------------------------------------------------------------
// Правка на строке (F-17, шаг 10)
// ---------------------------------------------------------------------------

QVector<SchemaFit::Sample> SchemaEditorWindow::editSamples() const
{
    return m_fileSamples.isEmpty() ? m_samples->lines() : m_fileSamples;
}

int SchemaEditorWindow::currentColumn() const
{
    // В таблице — её текущая ячейка; в строках и ряду блоков — выбранное поле.
    const QModelIndex index = m_table->currentIndex();
    if (m_sampleTabs->currentWidget() == m_table && index.isValid())
        return index.column();
    return m_selectedColumn;
}

void SchemaEditorWindow::setEditMessage(const QString& text)
{
    m_editText = text;
    m_editLabel->setText(text.isEmpty() ? tr("Select a piece of text in a line and press Make Field to split it "
                                             "out as a field.")
                                        : text);
}

void SchemaEditorWindow::updateEditActions()
{
    if (!m_makeFieldButton)
        return;
    const bool valid = !definition().isEmpty();
    const bool busy = m_opPending;
    m_makeFieldButton->setEnabled(valid && !busy);
    m_makeFieldAction->setEnabled(valid && !busy);
    const bool other = !busy && variantOnTop();
    m_otherVariantButton->setEnabled(other);
    m_otherVariantAction->setEnabled(other);
    m_otherVariantButton->setText(other ? tr("Other Variant (%1/%2)").arg(m_variantIndex + 1).arg(m_make.variants.size())
                                        : tr("Other Variant"));
}

QString SchemaEditorWindow::askText(const QString& title, const QString& label, const QString& text,
                                    const QStringList& items)
{
    if (m_textAsker)
        return m_textAsker(title, label, text, items).trimmed();
    bool ok = false;
    QString value;
    if (items.isEmpty())
        value = QInputDialog::getText(this, title, label, QLineEdit::Normal, text, &ok);
    else
        value = QInputDialog::getItem(this, title, label, items, 0, /*editable=*/true, &ok);
    return ok ? value.trimmed() : QString();
}

void SchemaEditorWindow::startOperation(const QString& label, bool make, OpWork work)
{
    if (m_opCancel)
        m_opCancel->store(true, std::memory_order_relaxed);
    const int generation = ++m_opGeneration;
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_opCancel = cancel;
    const QString base = m_state.templateText.trimmed();
    SchemaEdit::Options options;
    options.budget = m_fitBudget;
    options.budget.cancel = cancel.get();
    options.cancel = cancel.get();
    // Итог доставляется событием после конца задания: «идёт» — до доставки.
    m_opPending = true;
    m_opWatcher->setFuture(QtConcurrent::run([work, options, cancel, generation, base, label, make]() {
        OpOutcome out = work(options);
        out.generation = generation;
        out.base = base;
        out.label = label;
        out.make = make;
        return out;
    }));
    setEditMessage(tr("%1…").arg(label));
    updateEditActions();
    m_card->setBusy(true);
}

void SchemaEditorWindow::onOperationFinished()
{
    const QFuture<OpOutcome> future = m_opWatcher->future();
    m_opPending = false;
    updateEditActions();
    m_card->setBusy(false);
    if (future.resultCount() == 0)
        return;
    const OpOutcome out = future.result();
    if (out.generation != m_opGeneration)
        return;
    if (out.base != m_state.templateText.trimmed()) {
        setEditMessage(tr("The template changed meanwhile — %1 was not applied.").arg(out.label));
        return;
    }
    if (!out.make) {
        applyEdit(out.edit, out.label);
        if (out.edit.ok()) {
            if (out.deselect)
                selectColumn(-1);
            if (out.select >= 0)
                selectColumn(out.select);
            if (!out.note.isEmpty())
                setEditMessage(out.note);
        }
        return;
    }
    m_make = out.result;
    m_variantIndex = -1;
    m_variantUndoIndex = -1;
    if (!m_make.ok()) {
        setEditMessage(m_make.error);
        updateEditActions();
        return;
    }
    // Метка времени и уровень получают свои имена сразу (если не заняты):
    // «Field1» у даты — лишний шаг для пользователя.
    for (SchemaEdit::Variant& v : m_make.variants) {
        const QString wanted = v.kind == QLatin1String("time")    ? QStringLiteral("Timestamp")
                               : v.kind == QLatin1String("level") ? QStringLiteral("Level")
                                                                  : QString();
        if (wanted.isEmpty() || columnsOf(v.templateText).contains(wanted))
            continue;
        const SchemaEdit::Edit renamed = SchemaEdit::rename(v.templateText, v.column, wanted);
        if (renamed.ok()) {
            v.templateText = renamed.templateText;
            v.field = wanted;
        }
    }
    m_variantIndex = 0;
    m_preview->clearLineSelection();
    const SchemaEdit::Variant& made = m_make.variants.first();
    applyOperation(made.templateText, tr("Make Field"));
    m_variantUndoIndex = m_undo->index();
    m_variantSerial = m_lastOperationSerial;
    selectColumn(made.column);   // новое поле — в карточке: имя и «где кончается» сразу под рукой
    QString text = m_make.noEvidence
        ? m_make.message
        : tr("New field “%1”: it ends at %2 — %3, %4% of the lines. Give it a name in the card.")
              .arg(made.field, SchemaEdit::evidenceText(made.evidence), valuesText(made.distinct()),
                   SchemaFit::percent(made.fit.coverage()));
    if (m_make.variants.size() > 1)
        text += QLatin1Char(' ') + tr("Not what you meant? Other Variant (Ctrl+Shift+M) tries %1 more.")
                                       .arg(m_make.variants.size() - 1);
    setEditMessage(text);
    updateEditActions();
}

void SchemaEditorWindow::applyOperation(const QString& text, const QString& label)
{
    EditState next = m_state;
    next.templateText = text;
    if (next == m_state)
        return;
    const EditState before = m_state;
    m_state = next;
    m_syncing = true;
    if (m_template->toPlainText() != text)
        m_template->setPlainText(text);
    m_syncing = false;
    auto* command = new EditCommand(this, AllFields, before, next);
    command->setText(label);
    m_lastOperationSerial = command->serial();
    m_undo->push(command);
    onTemplateChanged();
    // Операция — не набор текста: пересчёт сразу, без паузы на ввод.
    m_recompute->stop();
    recompute();
    updateChrome();
}

void SchemaEditorWindow::applyEdit(const SchemaEdit::Edit& edit, const QString& label)
{
    if (!edit.ok()) {
        setEditMessage(edit.error);
        return;
    }
    applyOperation(edit.templateText, label);
    setEditMessage(tr("%1 — done. Ctrl+Z undoes it.").arg(label));
}

bool SchemaEditorWindow::makeField(int row, int column, int from, int length)
{
    if (definition().isEmpty()) {
        setEditMessage(tr("Fix the template first."));
        return false;
    }
    if (m_recompute->isActive() || m_samples->isComputing()) {
        setEditMessage(tr("The sample table is being updated — try again in a moment."));
        return false;
    }
    const int start = m_samples->cellStart(row, column);
    const QString raw = m_samples->rawCell(row, column);
    if (start < 0 || from < 0 || length <= 0 || from + length > raw.size()) {
        setEditMessage(tr("Select part of a field value first."));
        return false;
    }
    const QString line = m_samples->rowText(row);
    const QString tpl = m_state.templateText.trimmed();
    const QVector<SchemaFit::Sample> samples = editSamples();
    const qsizetype a = start + from;
    startOperation(tr("Make Field"), true, [tpl, line, a, length, samples](const SchemaEdit::Options& o) {
        OpOutcome out;
        out.result = SchemaEdit::makeField(tpl, line, a, length, samples, o);
        return out;
    });
    return true;
}

bool SchemaEditorWindow::makeFieldInLine(int line, int start, int length)
{
    if (definition().isEmpty()) {
        setEditMessage(tr("Fix the template first."));
        return false;
    }
    if (m_recompute->isActive() || m_samples->isComputing()) {
        setEditMessage(tr("The lines are being updated — try again in a moment."));
        return false;
    }
    const QVector<SchemaLinePreview::Line>& lines = m_preview->lines();
    if (line < 0 || line >= lines.size() || start < 0 || length <= 0
        || start + length > lines[line].text.size()) {
        setEditMessage(tr("Select a piece of text in a line first."));
        return false;
    }
    const SchemaLinePreview::Line& sample = lines[line];
    // Пробелы по краям выделения мышью — не часть поля.
    int a = start;
    int b = start + length;
    while (a < b && sample.text[a].isSpace())
        ++a;
    while (b > a && sample.text[b - 1].isSpace())
        --b;
    if (a >= b) {
        setEditMessage(tr("Select a piece of text in a line first."));
        return false;
    }
    if (sample.row < 0) {
        setEditMessage(sample.state == SchemaLinePreview::Line::State::Missed
                           ? tr("The schema does not read this line (it is red) — select text in a coloured line.")
                           : tr("This line continues the record above — select text in a coloured line."));
        return false;
    }
    int column = -1;
    bool whole = false;
    for (const SchemaLinePreview::Span& span : sample.spans) {
        if (span.start <= a && b <= span.start + span.length) {
            column = span.column;
            whole = span.start == a && b == span.start + span.length;
        }
    }
    if (column < 0) {
        setEditMessage(tr("Select text inside one coloured field: the selection crosses fields or the text "
                          "between them."));
        return false;
    }
    if (whole) {
        selectColumn(column);
        setEditMessage(tr("This is the whole field “%1” — it is selected now: rename it or change where it "
                          "ends in the card.").arg(m_samples->columns().value(column)));
        return false;
    }
    const QString tpl = m_state.templateText.trimmed();
    const QString text = sample.text;
    const QVector<SchemaFit::Sample> samples = editSamples();
    const qsizetype from = a;
    const qsizetype size = b - a;
    startOperation(tr("Make Field"), true, [tpl, text, from, size, samples](const SchemaEdit::Options& o) {
        OpOutcome out;
        out.result = SchemaEdit::makeField(tpl, text, from, size, samples, o);
        return out;
    });
    return true;
}

bool SchemaEditorWindow::makeFieldFromSelection()
{
    if (m_sampleTabs->currentWidget() == m_preview) {
        const SchemaLinePreview::Selection sel = m_preview->lineSelection();
        if (sel.isValid())
            return makeFieldInLine(sel.line, sel.start, sel.length);
        setEditMessage(tr("Select a piece of text in a line first (drag over it or double-click a word), then "
                          "press Make Field (Ctrl+M)."));
        return false;
    }
    if (m_cellEditor && m_cellEditorIndex.isValid() && m_cellEditor->hasSelectedText()) {
        const int row = m_cellEditorIndex.row();
        const int column = m_cellEditorIndex.column();
        const int from = m_cellEditor->selectionStart();
        const int length = int(m_cellEditor->selectedText().size());
        return makeField(row, column, from, length);
    }
    if (m_cellSelection.length > 0)
        return makeField(m_cellSelection.row, m_cellSelection.column, m_cellSelection.from, m_cellSelection.length);
    setEditMessage(tr("Double-click a cell (or press F2), select part of its value and press Make Field "
                      "(Ctrl+M)."));
    return false;
}

bool SchemaEditorWindow::variantOnTop() const
{
    // Последний шаг отмены — та самая команда Make Field (не просто тот же
    // номер шага: после отмены и новой правки номер совпадёт).
    if (m_make.variants.size() < 2 || m_variantUndoIndex <= 0 || m_undo->index() != m_variantUndoIndex)
        return false;
    const auto* top = dynamic_cast<const EditCommand*>(m_undo->command(m_undo->index() - 1));
    return top && top->serial() == m_variantSerial;
}

void SchemaEditorWindow::resetMakeField()
{
    m_make = SchemaEdit::MakeFieldResult();
    m_variantIndex = -1;
    m_variantUndoIndex = -1;
    m_variantSerial = 0;
    m_cellSelection = CellSelection();
}

bool SchemaEditorWindow::otherVariant()
{
    if (!variantOnTop() || m_opPending)
        return false;
    // Тот же шаг отмены: прежний вариант снимается, следующий ставится.
    m_variantIndex = (m_variantIndex + 1) % int(m_make.variants.size());
    m_undo->undo();
    const SchemaEdit::Variant& v = m_make.variants[m_variantIndex];
    applyOperation(v.templateText, tr("Make Field"));
    m_variantUndoIndex = m_undo->index();
    m_variantSerial = m_lastOperationSerial;
    selectColumn(v.column);
    setEditMessage(tr("Variant %1 of %2: “%3” ends at %4 — %5, %6% of the lines%7")
                       .arg(m_variantIndex + 1)
                       .arg(m_make.variants.size())
                       .arg(v.field, SchemaEdit::evidenceText(v.evidence), valuesText(v.distinct()),
                            SchemaFit::percent(v.fit.coverage()),
                            v.supported ? QString() : tr(" (nothing in the lines confirms it)")));
    updateEditActions();
    return true;
}

void SchemaEditorWindow::startEndOptions()
{
    if (m_endsCancel)
        m_endsCancel->store(true, std::memory_order_relaxed);
    const int generation = ++m_endsGeneration;
    const QString tpl = m_state.templateText.trimmed();
    if (definition().isEmpty()) {
        m_ends = EndsOutcome();
        m_endsPending = false;
        return;
    }
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_endsCancel = cancel;
    const QVector<SchemaFit::Sample> samples = editSamples();
    SchemaEdit::Options options;
    options.budget = m_fitBudget;
    options.budget.cancel = cancel.get();
    options.cancel = cancel.get();
    m_endsPending = true;
    m_endsWatcher->setFuture(QtConcurrent::run([tpl, samples, options, cancel, generation]() {
        EndsOutcome out;
        out.generation = generation;
        out.base = tpl;
        const LineTemplate t(tpl);
        const int columns = int(t.columns().size());
        out.options.resize(columns);
        out.suggestions.resize(columns);
        out.delimiters.resize(columns);
        const QVector<SchemaEdit::Piece> pieces = SchemaEdit::piecesOf(t);
        int column = 0;
        for (const auto& p : pieces) {
            if (!p.isField() || p.name.isEmpty())
                continue;
            if (cancel->load(std::memory_order_relaxed))
                break;
            out.options[column] = SchemaEdit::endOptions(tpl, column, samples, options);
            out.delimiters[column] = SchemaEdit::suggestDelimiters(tpl, column, samples, options);
            if (p.kind == LineTemplateElement::Kind::Of)
                out.suggestions[column] = SchemaEdit::suggestValues(tpl, column, samples, options);
            ++column;
        }
        return out;
    }));
}

void SchemaEditorWindow::onEndsFinished()
{
    const QFuture<EndsOutcome> future = m_endsWatcher->future();
    m_endsPending = false;
    if (future.resultCount() == 0)
        return;
    EndsOutcome out = future.result();
    if (out.generation != m_endsGeneration)
        return;
    m_ends = std::move(out);
    updateCard();
}

bool SchemaEditorWindow::endOptionsReady() const
{
    return !m_endsPending && !m_recompute->isActive() && !m_ends.base.isEmpty()
        && m_ends.base == m_state.templateText.trimmed();
}

QVector<SchemaEdit::EndOption> SchemaEditorWindow::endOptions(int column) const
{
    return endOptionsReady() ? m_ends.options.value(column) : QVector<SchemaEdit::EndOption>();
}

QStringList SchemaEditorWindow::suggestedValues(int column) const
{
    return endOptionsReady() ? m_ends.suggestions.value(column) : QStringList();
}

bool SchemaEditorWindow::setFieldEnd(int column, int option)
{
    const QVector<SchemaEdit::EndOption> options = endOptions(column);
    if (option < 0 || option >= options.size() || !options[option].available)
        return false;
    const QString name = columnsOf(m_state.templateText.trimmed()).value(column);
    applyOperation(options[option].templateText, tr("Ends at"));
    setEditMessage(tr("“%1” now ends %2 — %3.").arg(name, options[option].label,
                                                   SchemaFieldCard::resultText(options[option])));
    return true;
}

bool SchemaEditorWindow::renameField(int column, const QString& name)
{
    const SchemaEdit::Edit e = SchemaEdit::rename(m_state.templateText, column, name);
    applyEdit(e, tr("Rename Field"));
    return e.ok();
}

bool SchemaEditorWindow::hideField(int column)
{
    const SchemaEdit::Edit e = SchemaEdit::hide(m_state.templateText, column);
    applyEdit(e, tr("Hide Field"));
    if (e.ok())
        selectColumn(-1);
    return e.ok();
}

bool SchemaEditorWindow::addValue(int column, const QString& value)
{
    const SchemaEdit::Edit e = SchemaEdit::addValue(m_state.templateText, column, value);
    applyEdit(e, tr("Add Value"));
    return e.ok();
}

bool SchemaEditorWindow::removeField(int column)
{
    if (column < 0 || definition().isEmpty())
        return false;
    const QString tpl = m_state.templateText.trimmed();
    const QVector<SchemaFit::Sample> samples = editSamples();
    startOperation(tr("Remove Field"), false, [tpl, column, samples](const SchemaEdit::Options& o) {
        OpOutcome out;
        out.deselect = true;
        out.edit = SchemaEdit::remove(tpl, column, samples, o);
        return out;
    });
    return true;
}

bool SchemaEditorWindow::mergeWithNext(int column)
{
    if (column < 0 || definition().isEmpty())
        return false;
    const QString tpl = m_state.templateText.trimmed();
    const QVector<SchemaFit::Sample> samples = editSamples();
    startOperation(tr("Merge with Next"), false, [tpl, column, samples](const SchemaEdit::Options& o) {
        OpOutcome out;
        out.edit = SchemaEdit::mergeWithNext(tpl, column, samples, o);
        return out;
    });
    return true;
}

QMenu* SchemaEditorWindow::columnMenu(int column)
{
    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("columnMenu"));
    const QString tpl = m_state.templateText.trimmed();
    const LineTemplate t(tpl);
    if (!t.isValid() || column < 0 || column >= t.columns().size()) {
        menu->addAction(tr("Fix the template first"))->setEnabled(false);
        return menu;
    }
    const QString name = t.columns()[column];
    const QVector<SchemaEdit::Piece> pieces = SchemaEdit::piecesOf(t);
    SchemaEdit::Piece field;
    for (int c = 0, i = 0; i < pieces.size(); ++i) {
        if (pieces[i].isField() && !pieces[i].name.isEmpty() && c++ == column)
            field = pieces[i];
    }
    menu->setTitle(name);
    QMenu* ends = menu->addMenu(tr("Ends at"));
    ends->setObjectName(QStringLiteral("endsAtMenu"));
    // Пункты — из итога, посчитанного после правки шаблона; меню, открытое
    // до конца расчёта, наполняется при показе.
    const auto fill = [this, ends, column]() {
        ends->clear();
        const QVector<SchemaEdit::EndOption> options = endOptions(column);
        if (options.isEmpty()) {
            ends->addAction(tr("Computing on the sample lines…"))->setEnabled(false);
            return;
        }
        for (int i = 0; i < options.size(); ++i) {
            const auto& o = options[i];
            QAction* a = ends->addAction(o.available ? tr("%1 — %2").arg(o.label, o.summary())
                                                     : tr("%1 (%2)").arg(o.label, o.reason));
            a->setObjectName(QStringLiteral("endsAt%1").arg(i));
            a->setCheckable(true);
            a->setChecked(o.current);
            a->setEnabled(o.available && !o.current);
            connect(a, &QAction::triggered, this, [this, column, i]() { setFieldEnd(column, i); });
        }
    };
    fill();
    connect(ends, &QMenu::aboutToShow, this, fill);
    connect(m_endsWatcher, &QFutureWatcher<EndsOutcome>::finished, ends, [fill, ends]() {
        if (ends->isVisible())
            fill();
    });
    menu->addSeparator();
    // Сочетания — у действий окна; в меню только подписаны (иначе то же
    // сочетание было бы у двух действий).
    const auto keys = [this](const char* name) {
        const QAction* a = findChild<QAction*>(QLatin1String(name));
        return a ? QLatin1Char('\t') + a->shortcut().toString(QKeySequence::NativeText) : QString();
    };
    QAction* make = menu->addAction(tr("Make Field from Selection") + keys("makeFieldAction"));
    make->setObjectName(QStringLiteral("makeFieldMenuAction"));
    make->setEnabled((m_cellEditor && m_cellEditor->hasSelectedText()) || m_cellSelection.length > 0);
    connect(make, &QAction::triggered, this, &SchemaEditorWindow::makeFieldFromSelection);
    QAction* rename = menu->addAction(tr("Rename…") + keys("renameFieldShortcut"));
    rename->setObjectName(QStringLiteral("renameFieldAction"));
    connect(rename, &QAction::triggered, this, [this, column, name]() {
        const QString n = askText(tr("Rename Field"), tr("Name:"), name);
        if (!n.isEmpty())
            renameField(column, n);
    });
    QAction* addValueAction = menu->addAction(tr("Add Value…") + keys("addValueShortcut"));
    addValueAction->setObjectName(QStringLiteral("addValueAction"));
    addValueAction->setEnabled(field.kind == LineTemplateElement::Kind::Of);
    connect(addValueAction, &QAction::triggered, this, [this, column]() {
        const QStringList items = suggestedValues(column);
        const QString value = askText(tr("Add Value"), tr("Value:"), items.value(0), items);
        if (!value.isEmpty())
            addValue(column, value);
    });
    QAction* split = menu->addAction(tr("Split into Two Fields…"));
    split->setObjectName(QStringLiteral("splitFieldAction"));
    split->setToolTip(tr("Add a field: split this one into two"));
    connect(split, &QAction::triggered, this, [this, column]() { beginSplit(column); });
    QAction* merge = menu->addAction(tr("Merge with Next") + keys("mergeFieldShortcut"));
    merge->setObjectName(QStringLiteral("mergeFieldAction"));
    connect(merge, &QAction::triggered, this, [this, column]() { mergeWithNext(column); });
    QAction* hide = menu->addAction(tr("Hide") + keys("hideFieldShortcut"));
    hide->setObjectName(QStringLiteral("hideFieldAction"));
    hide->setToolTip(tr("Keep parsing this part of the line, but not as a column"));
    connect(hide, &QAction::triggered, this, [this, column]() { hideField(column); });
    QAction* remove = menu->addAction(tr("Remove") + keys("removeFieldShortcut"));
    remove->setObjectName(QStringLiteral("removeFieldAction"));
    remove->setToolTip(tr("The text of the field goes to the field before it"));
    connect(remove, &QAction::triggered, this, [this, column]() { removeField(column); });
    return menu;
}

// ---------------------------------------------------------------------------
// Создание и правка блоков (U-28): разбить поле, свой разделитель, текст
// между полями
// ---------------------------------------------------------------------------

bool SchemaEditorWindow::beginSplit(int column)
{
    const QStringList columns = columnsOf(m_state.templateText.trimmed());
    if (definition().isEmpty()) {
        setEditMessage(tr("Fix the template first."));
        return false;
    }
    if (column < 0 || column >= columns.size())
        return false;
    m_selectedColumn = column;
    m_selectedPiece = -1;
    m_selectedLiteral = -1;
    m_splitColumn = column;
    m_splitTextWanted.clear();
    m_strip->setCurrentColumn(column);
    m_strip->setCurrentPiece(-1);
    m_preview->setCurrentColumn(column);
    startSplitOptions();
    updateCard();
    setEditMessage(tr("Choose in the card where the first part of “%1” ends, then press Split.").arg(columns[column]));
    return true;
}

void SchemaEditorWindow::cancelSplit()
{
    if (m_splitColumn < 0)
        return;
    m_splitColumn = -1;
    ++m_splitGeneration;
    ++m_splitTextGeneration;
    m_splitTextTimer->stop();
    if (m_splitCancel)
        m_splitCancel->store(true, std::memory_order_relaxed);
    updateCard();
    setEditMessage(QString());
}

void SchemaEditorWindow::startSplitOptions()
{
    if (m_splitCancel)
        m_splitCancel->store(true, std::memory_order_relaxed);
    const int generation = ++m_splitGeneration;
    const int column = m_splitColumn;
    if (column < 0 || definition().isEmpty())
        return;
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_splitCancel = cancel;
    const QString tpl = m_state.templateText.trimmed();
    const QVector<SchemaFit::Sample> samples = editSamples();
    SchemaEdit::Options options;
    options.budget = m_fitBudget;
    options.budget.cancel = cancel.get();
    options.cancel = cancel.get();
    m_splitPending = true;
    m_splitWatcher->setFuture(QtConcurrent::run([tpl, column, samples, options, cancel, generation]() {
        SplitOutcome out;
        out.generation = generation;
        out.base = tpl;
        out.column = column;
        out.options = SchemaEdit::splitOptions(tpl, column, samples, options);
        out.delimiters = SchemaEdit::suggestDelimiters(tpl, column, samples, options);
        return out;
    }));
    m_card->setSplitOptions({}, false);
    // Свой разделитель, если набран, — заново на тех же образцах.
    if (!m_splitTextWanted.trimmed().isEmpty())
        m_splitTextTimer->start();
}

void SchemaEditorWindow::onSplitFinished()
{
    const QFuture<SplitOutcome> future = m_splitWatcher->future();
    m_splitPending = false;
    if (future.resultCount() == 0)
        return;
    SplitOutcome out = future.result();
    if (out.generation != m_splitGeneration || out.column != m_splitColumn)
        return;
    m_split = std::move(out);
    if (m_card->isSplitShown()) {
        m_card->setSplitDelimiters(m_split.delimiters);
        m_card->setSplitOptions(m_split.options, true);
        startWholeSplit();   // итоги пунктов — по всему файлу, в фоне
        fitCardPane();
    }
}

bool SchemaEditorWindow::splitOptionsReady() const
{
    return m_splitColumn >= 0 && !m_splitPending && m_split.column == m_splitColumn && !m_split.base.isEmpty()
        && m_split.base == m_state.templateText.trimmed();
}

QVector<SchemaEdit::SplitOption> SchemaEditorWindow::splitOptions() const
{
    return splitOptionsReady() ? m_split.options : QVector<SchemaEdit::SplitOption>();
}

void SchemaEditorWindow::startSplitText()
{
    if (m_splitTextCancel)
        m_splitTextCancel->store(true, std::memory_order_relaxed);
    const int generation = ++m_splitTextGeneration;
    const int column = m_splitColumn;
    const QString text = m_splitTextWanted;
    if (column < 0 || definition().isEmpty() || text.trimmed().isEmpty())
        return;
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_splitTextCancel = cancel;
    const QString tpl = m_state.templateText.trimmed();
    const QVector<SchemaFit::Sample> samples = editSamples();
    SchemaEdit::Options options;
    options.budget = m_fitBudget;
    options.budget.cancel = cancel.get();
    options.cancel = cancel.get();
    m_splitTextPending = true;
    m_splitTextWatcher->setFuture(QtConcurrent::run([tpl, column, text, samples, options, cancel, generation]() {
        SplitTextOutcome out;
        out.generation = generation;
        out.base = tpl;
        out.column = column;
        out.text = text;
        out.option = SchemaEdit::splitAtText(tpl, column, text, samples, options);
        out.every = SchemaEdit::splitAtEveryText(tpl, column, text, samples, options);
        return out;
    }));
}

void SchemaEditorWindow::onSplitTextFinished()
{
    const QFuture<SplitTextOutcome> future = m_splitTextWatcher->future();
    m_splitTextPending = false;
    if (future.resultCount() == 0)
        return;
    const SplitTextOutcome out = future.result();
    if (out.generation != m_splitTextGeneration || out.column != m_splitColumn
        || out.base != m_state.templateText.trimmed() || out.text != m_splitTextWanted)
        return;
    if (m_card->isSplitShown()) {
        m_card->setSplitTextOption(out.option, true);
        m_card->setSplitTextEveryOption(out.every);
    }
}

bool SchemaEditorWindow::applySplit(const SchemaEdit::SplitOption& option, const QString& first,
                                    const QString& second)
{
    if (!option.available || option.templateText.isEmpty() || definition().isEmpty())
        return false;
    if (m_opPending) {
        setEditMessage(tr("Another change is being applied — try again in a moment."));
        return false;
    }
    QString text = option.templateText;
    QStringList columns = columnsOf(text);
    // Пункт посчитан для нынешнего шаблона: колонок больше на число новых частей.
    const int added = qMax(1, option.parts - 1);
    if (columns.size() != columnsOf(m_state.templateText.trimmed()).size() + added || option.column < 0
        || option.column + added >= columns.size()) {
        setEditMessage(tr("The schema changed meanwhile — open the split again."));
        return false;
    }
    if (option.many != SchemaEdit::SplitOption::Many::None) {
        // Несколько полей сразу: имена — у частей (ключи, FieldN), их правят
        // потом в карточках.
        const int column = option.column;
        const QString result = SchemaFieldCard::resultText(option);
        const QString names = option.partNames.join(QStringLiteral(", "));
        const int parts = option.parts;
        applyOperation(text, tr("Split Field"));
        selectColumn(column);
        setEditMessage(tr("Split into %1 fields: %2 — %3. Ctrl+Z undoes it.").arg(parts).arg(names, result));
        return true;
    }
    const QString a = first.trimmed().isEmpty() ? columns[option.column] : first.trimmed();
    const QString b = second.trimmed().isEmpty() ? columns[option.column + 1] : second.trimmed();
    if (a != columns[option.column] || b != columns[option.column + 1]) {
        const SchemaEdit::Edit named = SchemaEdit::nameSplit(text, option.column, a, b);
        if (!named.ok()) {
            setEditMessage(named.error);
            return false;
        }
        text = named.templateText;
    }
    const int column = option.column;
    const QString result = SchemaFieldCard::resultText(option);
    const QString label = option.label;
    applyOperation(text, tr("Split Field"));
    selectColumn(column);
    setEditMessage(tr("Split into “%1” and “%2”: the first part ends %3 — %4. Ctrl+Z undoes it.")
                       .arg(a, b, label, result));
    return true;
}

bool SchemaEditorWindow::endFieldAtText(int column, const QString& text)
{
    const QStringList columns = columnsOf(m_state.templateText.trimmed());
    if (definition().isEmpty() || column < 0 || column >= columns.size())
        return false;
    if (text.trimmed().isEmpty()) {
        setEditMessage(tr("Type the text the field ends at first — any characters."));
        return false;
    }
    const QString tpl = m_state.templateText.trimmed();
    const QString name = columns[column];
    const QVector<SchemaFit::Sample> samples = editSamples();
    startOperation(tr("Ends at the text"), false, [tpl, column, text, name, samples](const SchemaEdit::Options& o) {
        OpOutcome out;
        const SchemaEdit::SplitOption split = SchemaEdit::splitAtText(tpl, column, text, samples, o);
        if (!split.available) {
            out.edit.error = split.reason;
            return out;
        }
        // Поле сохраняет имя; то, что за разделителем, — новое поле.
        const QString fresh = LineTemplate(split.templateText).columns().value(column);
        out.edit = SchemaEdit::nameSplit(split.templateText, column, name, fresh);
        if (out.edit.ok()) {
            out.select = column + 1;
            out.note = QObject::tr("“%1” now ends %2 — %3. What follows it is the new field “%4”: give it a "
                                   "name in the card%5")
                           .arg(name, split.label, SchemaFieldCard::resultText(split), fresh,
                                split.optionalTail ? QObject::tr(" (lines without this text stay whole).")
                                                   : QStringLiteral("."));
        }
        return out;
    });
    return true;
}

void SchemaEditorWindow::updateTextEndHint(int column, const QString& text)
{
    if (text.trimmed().isEmpty() || column < 0 || column >= m_samples->columnCount()
        || m_samples->columns() != columnsOf(m_state.templateText.trimmed())) {
        m_card->setTextEndHint(QString());
        return;
    }
    // Быстрый счёт по образцам таблицы (строки уже разобраны; поиск подстроки).
    int total = 0, with = 0;
    for (int row = 0; row < m_samples->rowCount(); ++row) {
        const int start = m_samples->cellStart(row, column);
        const QString raw = m_samples->rawCell(row, column);
        if (start < 0 || raw.isEmpty())
            continue;
        ++total;
        const QString line = m_samples->rowText(row);
        const int from = qMax(0, start - 1);
        with += raw.contains(text) || line.mid(from, start + int(raw.size()) + 1 - from).contains(text) ? 1 : 0;
    }
    const QString label = SchemaEdit::delimiterLabel(text);
    m_card->setTextEndHint(with == 0
        ? tr("“%1” is not in the values of this field in the sample lines.").arg(text.trimmed())
        : tr("%1: in %2 of %3 sample values. The field will end there; what follows becomes a new field.")
              .arg(label).arg(with).arg(total));
}

bool SchemaEditorWindow::setLiteralText(int piece, const QString& text)
{
    const SchemaEdit::Edit e = SchemaEdit::setLiteral(m_state.templateText, piece, text);
    applyEdit(e, text.trimmed().isEmpty() ? tr("Remove the Text") : tr("Change the Text"));
    if (!e.ok()) {
        updateCard();   // текст в карточке — назад
        return false;
    }
    // Тот же элемент остался текстом — он и выбран; иначе выбор снят.
    selectLiteral(piece);
    return true;
}

// ---------------------------------------------------------------------------
// События
// ---------------------------------------------------------------------------

void SchemaEditorWindow::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    // Тесное окно сжимает панель карточки; когда места снова хватает, она
    // возвращается к своей ширине.
    fitCardPane();
}

void SchemaEditorWindow::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    fitCardPane();
}

void SchemaEditorWindow::closeEvent(QCloseEvent* event)
{
    if (!resolveModified()) {
        event->ignore();
        return;
    }
    m_fileJob->cancel();
    m_catalogueJob->cancel();
    m_wholeJob->cancel();
    m_wholeEndsJob->cancel();
    m_wholeSplitJob->cancel();
    event->accept();
}

bool SchemaEditorWindow::eventFilter(QObject* watched, QEvent* event)
{
    // Ctrl+Z / Ctrl+Shift+Z в полях — QUndoStack окна, а не собственная отмена
    // поля (у шаблона её нет вовсе).
    if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        const bool undo = key->matches(QKeySequence::Undo);
        const bool redo = key->matches(QKeySequence::Redo);
        if (undo || redo) {
            if (event->type() == QEvent::ShortcutOverride) {
                event->accept();
                return true;
            }
            if (undo)
                m_undo->undo();
            else
                m_undo->redo();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
