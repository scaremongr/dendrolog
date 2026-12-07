#include "shortcutmanager.h"
#include "appsettings.h"

#include <QSettings>

// ---------------------------------------------------------------------------
ShortcutManager& ShortcutManager::instance()
{
    static ShortcutManager s;
    return s;
}

// ---------------------------------------------------------------------------
ShortcutManager::ShortcutManager()
{
    // The order here is the order shown in the Settings dialog.
    m_commands = {
        { QStringLiteral("open"),        tr("Open log files"),            QKeySequence(QKeySequence::Open) },
        { QStringLiteral("newTabFromClipboard"), tr("New tab from clipboard"), QKeySequence() },
        { QStringLiteral("saveAs"),      tr("Save view as…"),             QKeySequence(QKeySequence::SaveAs) },
        { QStringLiteral("closeTab"),    tr("Close tab"),                 QKeySequence(Qt::CTRL | Qt::Key_W) },
        { QStringLiteral("reopenTab"),   tr("Reopen closed tab"),         QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T) },
        { QStringLiteral("reload"),      tr("Reload file"),               QKeySequence(Qt::Key_F5) },
        { QStringLiteral("autoReload"),  tr("Toggle auto-reload for this tab"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F5) },
        { QStringLiteral("followTail"),  tr("Toggle follow tail"),        QKeySequence(Qt::SHIFT | Qt::Key_F5) },
        // QKeySequence::Preferences is empty on Windows — spell Ctrl+, out.
        { QStringLiteral("settings"),    tr("Settings…"),                 QKeySequence(Qt::CTRL | Qt::Key_Comma) },
        { QStringLiteral("focusSearch"), tr("Focus quick search field"),  QKeySequence(QKeySequence::Find) },
        { QStringLiteral("searchNext"),  tr("Search next"),               QKeySequence(Qt::Key_F3) },
        { QStringLiteral("searchPrev"),  tr("Search previous"),           QKeySequence(Qt::SHIFT | Qt::Key_F3) },
        { QStringLiteral("findAll"),     tr("Find all (Search panel)"),   QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F) },
        { QStringLiteral("findMatchCase"), tr("Quick search: match case (toggle)"),   QKeySequence(Qt::ALT | Qt::Key_C) },
        { QStringLiteral("findWholeWord"), tr("Quick search: whole word (toggle)"),   QKeySequence(Qt::ALT | Qt::Key_W) },
        { QStringLiteral("findRegex"),     tr("Quick search: regular expression (toggle)"), QKeySequence(Qt::ALT | Qt::Key_R) },
        { QStringLiteral("goTo"),        tr("Go to line or time…"),       QKeySequence(Qt::CTRL | Qt::Key_G) },
        // То же время в другой вкладке (U-26).
        { QStringLiteral("sameTimeInTab"), tr("Same time in another tab…"), QKeySequence() },
        // История переходов (R-7): как «назад / вперёд» в браузере.
        { QStringLiteral("navigateBack"),    tr("Navigate back (navigation history)"),    QKeySequence(Qt::ALT | Qt::Key_Left) },
        { QStringLiteral("navigateForward"), tr("Navigate forward (navigation history)"), QKeySequence(Qt::ALT | Qt::Key_Right) },
        { QStringLiteral("nextError"),   tr("Next error"),                QKeySequence(Qt::Key_F8) },
        { QStringLiteral("prevError"),   tr("Previous error"),            QKeySequence(Qt::SHIFT | Qt::Key_F8) },
        { QStringLiteral("nextWarning"), tr("Next warning"),              QKeySequence(Qt::Key_F7) },
        { QStringLiteral("prevWarning"), tr("Previous warning"),          QKeySequence(Qt::SHIFT | Qt::Key_F7) },
        { QStringLiteral("toggleBookmark"), tr("Add / remove bookmark"),  QKeySequence(Qt::CTRL | Qt::Key_F2) },
        { QStringLiteral("nextBookmark"),   tr("Next bookmark"),          QKeySequence(Qt::Key_F2) },
        { QStringLiteral("prevBookmark"),   tr("Previous bookmark"),      QKeySequence(Qt::SHIFT | Qt::Key_F2) },
        // Разрывы во времени (U-72): переход к следующему / предыдущему разрыву.
        { QStringLiteral("nextTimeGap"),    tr("Next time gap"),          QKeySequence() },
        { QStringLiteral("prevTimeGap"),    tr("Previous time gap"),      QKeySequence() },
        // Дельта времени (F-8): «нулевая» на выбранной строке, повтор снимает.
        { QStringLiteral("timeZero"),    tr("Set / clear time zero (time delta)"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D) },
        { QStringLiteral("goToNewLines"), tr("Go to new lines (below the screen)"), QKeySequence(Qt::ALT | Qt::Key_End) },
        // Полный лог (R-3): фильтры вкладки приостановлены и обратно.
        { QStringLiteral("fullLog"),     tr("Show in full log / return to filtered view"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_L) },
        { QStringLiteral("wordWrap"),    tr("Toggle word wrap"),          QKeySequence(Qt::ALT | Qt::Key_Z) },
        // Перенос одной строки (U-23): действует, пока фокус в логе, — Пробел
        // в полях ввода и на кнопках панелей не перехватывается.
        { QStringLiteral("toggleLineWrap"), tr("Wrap / unwrap current line"), QKeySequence(Qt::Key_Space) },
        // Метка файла слитой вкладки (U-23): режимы View → File Labels.
        { QStringLiteral("fileLabelsName"),      tr("File labels: name"),       QKeySequence() },
        { QStringLiteral("fileLabelsColorOnly"), tr("File labels: colour only"), QKeySequence() },
        { QStringLiteral("fileLabelsHidden"),    tr("File labels: hidden"),     QKeySequence() },
        // Номера строк (U-23, часть 3): View → Line Numbers, без сочетания.
        { QStringLiteral("lineNumbers"), tr("Show / hide line numbers"), QKeySequence() },
        // Колонка дельты времени (F-8): View → Time Delta, без сочетания.
        { QStringLiteral("timeDelta"),   tr("Show / hide time delta column"), QKeySequence() },
        // Разрывы во времени между строками (U-25): View → Time Gaps, без сочетания.
        { QStringLiteral("timeGaps"),    tr("Show / hide time gaps between lines"), QKeySequence() },
        // Выделенное слово во всех видимых строках (U-49): View → Highlight
        // Selected Text, без сочетания.
        { QStringLiteral("highlightOccurrences"), tr("Highlight selected text in visible lines"), QKeySequence() },
        { QStringLiteral("zoomIn"),      tr("Larger font"),               QKeySequence(QKeySequence::ZoomIn) },
        { QStringLiteral("zoomOut"),     tr("Smaller font"),              QKeySequence(QKeySequence::ZoomOut) },
        { QStringLiteral("zoomReset"),   tr("Default font size"),         QKeySequence(Qt::CTRL | Qt::Key_0) },
        { QStringLiteral("levelFatal"),  tr("Show only Fatal (toggle)"),  QKeySequence(Qt::ALT | Qt::Key_1) },
        { QStringLiteral("levelError"),  tr("Show only Error (toggle)"),  QKeySequence(Qt::ALT | Qt::Key_2) },
        { QStringLiteral("levelWarn"),   tr("Show only Warn (toggle)"),   QKeySequence(Qt::ALT | Qt::Key_3) },
        { QStringLiteral("levelInfo"),   tr("Show only Info (toggle)"),   QKeySequence(Qt::ALT | Qt::Key_4) },
        { QStringLiteral("levelDebug"),  tr("Show only Debug (toggle)"),  QKeySequence(Qt::ALT | Qt::Key_5) },
        { QStringLiteral("levelTrace"),  tr("Show only Trace (toggle)"),  QKeySequence(Qt::ALT | Qt::Key_6) },
        { QStringLiteral("levelAll"),    tr("Show all levels"),           QKeySequence(Qt::ALT | Qt::Key_0) },
        { QStringLiteral("resetFilters"), tr("Reset filters of this tab"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R) },
        { QStringLiteral("panelTextFilters"),   tr("Show/Hide Text Filters panel"),       QKeySequence(Qt::CTRL | Qt::Key_F1) },
        // Ctrl+F2 — закладка (как в привычной раскладке F2 / Shift+F2 /
        // Ctrl+F2), поэтому Directory Scanner ушёл на Ctrl+F10.
        { QStringLiteral("panelDirScanner"),    tr("Show/Hide Directory Scanner panel"),  QKeySequence(Qt::CTRL | Qt::Key_F10) },
        { QStringLiteral("panelTimeFilter"),    tr("Show/Hide Time Filter panel"),        QKeySequence(Qt::CTRL | Qt::Key_F3) },
        { QStringLiteral("panelFields"),        tr("Show/Hide Log Fields panel"),         QKeySequence(Qt::CTRL | Qt::Key_F4) },
        { QStringLiteral("panelRowHighlighters"), tr("Show/Hide Row Highlighters panel"), QKeySequence(Qt::CTRL | Qt::Key_F5) },
        { QStringLiteral("panelTimeline"),        tr("Show/Hide Timeline panel"),         QKeySequence(Qt::CTRL | Qt::Key_F6) },
        { QStringLiteral("panelSearchResults"),   tr("Show/Hide Search panel"),   QKeySequence(Qt::CTRL | Qt::Key_F7) },
        { QStringLiteral("panelEntryDetails"),    tr("Show/Hide Entry Details panel"),    QKeySequence(Qt::CTRL | Qt::Key_F8) },
        { QStringLiteral("panelStatistics"),      tr("Show/Hide Statistics panel"),       QKeySequence(Qt::CTRL | Qt::Key_F9) },
        { QStringLiteral("panelBookmarks"),       tr("Show/Hide Bookmarks panel"),        QKeySequence(Qt::CTRL | Qt::Key_F11) },
        { QStringLiteral("panelPatterns"),        tr("Show/Hide Patterns panel"),         QKeySequence(Qt::CTRL | Qt::Key_F12) },
        { QStringLiteral("quit"),        tr("Exit"),                      QKeySequence(Qt::CTRL | Qt::Key_Q) },
    };
}

// ---------------------------------------------------------------------------
QKeySequence ShortcutManager::defaultSequence(const QString& id) const
{
    for (const Command& c : m_commands)
        if (c.id == id)
            return c.defaultSeq;
    return QKeySequence();
}

// ---------------------------------------------------------------------------
QKeySequence ShortcutManager::sequence(const QString& id) const
{
    const auto it = m_overrides.constFind(id);
    if (it != m_overrides.constEnd())
        return it.value();
    // Сочетание по умолчанию, которое пользователь уже отдал другой команде
    // (например, новое сочетание вышедшей позже команды), остаётся у той
    // команды: два действия на одной клавише не срабатывали бы оба.
    const QKeySequence def = defaultSequence(id);
    if (!def.isEmpty()) {
        for (auto o = m_overrides.constBegin(); o != m_overrides.constEnd(); ++o)
            if (o.key() != id && o.value() == def)
                return QKeySequence();
    }
    return def;
}

// ---------------------------------------------------------------------------
void ShortcutManager::setSequence(const QString& id, const QKeySequence& seq)
{
    // Сравнение — с сохранённым переопределением, а не с sequence(): у
    // команды, уступившей умолчание (U-20), sequence() пусто, но явный
    // выбор «без сочетания» обязан сохраниться, иначе команда получит
    // умолчание обратно, как только держатель его отпустит.
    if (seq == defaultSequence(id)) {
        if (!m_overrides.remove(id))
            return;   // back to default → no stored override
    } else {
        const auto it = m_overrides.constFind(id);
        if (it != m_overrides.constEnd() && it.value() == seq)
            return;
        m_overrides.insert(id, seq);
    }

    emit shortcutsChanged();
}

// ---------------------------------------------------------------------------
ShortcutManager::Assignment ShortcutManager::assignment() const
{
    Assignment a;
    for (const Command& c : m_commands)
        a.insert(c.id, sequence(c.id));
    return a;
}

// ---------------------------------------------------------------------------
bool ShortcutManager::isYielded(const QString& id) const
{
    return !m_overrides.contains(id) && !defaultSequence(id).isEmpty() && sequence(id).isEmpty();
}

// ---------------------------------------------------------------------------
QString ShortcutManager::defaultHolder(const QString& id, const Assignment& a) const
{
    const QKeySequence def = defaultSequence(id);
    if (def.isEmpty() || !a.value(id).isEmpty())
        return QString();
    // Порядок команд, а не хэша: ответ один и тот же при любом наполнении.
    for (const Command& c : m_commands)
        if (c.id != id && a.value(c.id) == def)
            return c.id;
    return QString();
}

// ---------------------------------------------------------------------------
ShortcutManager::Restore ShortcutManager::restoreDefault(const QString& id,
                                                         const Assignment& a) const
{
    Restore r;
    r.result = a;
    const QKeySequence def = defaultSequence(id);
    r.result.insert(id, def);
    if (def.isEmpty())
        return r;
    // Держатель обычно один; два — неразрешённый конфликт полей Settings:
    // сочетание снимается со всех, в ответе — первый по порядку команд.
    for (const Command& c : m_commands) {
        if (c.id == id || a.value(c.id) != def)
            continue;
        QKeySequence own = c.defaultSeq;
        if (own == def)
            own = QKeySequence();
        for (auto it = r.result.constBegin(); !own.isEmpty() && it != r.result.constEnd(); ++it)
            if (it.key() != c.id && it.value() == own)
                own = QKeySequence();
        r.result.insert(c.id, own);
        if (r.holder.isEmpty()) {
            r.holder = c.id;
            r.holderKeys = own;
        }
    }
    return r;
}

// ---------------------------------------------------------------------------
void ShortcutManager::load()
{
    QSettings s(AppSettings::iniFilePath(), QSettings::IniFormat);
    s.beginGroup(QStringLiteral("Shortcuts"));
    m_overrides.clear();
    for (const Command& c : m_commands) {
        if (!s.contains(c.id))
            continue;
        const QString str = s.value(c.id).toString();
        const QKeySequence seq = QKeySequence::fromString(str, QKeySequence::PortableText);
        // Only treat it as an override if it actually differs from the default.
        if (seq != c.defaultSeq)
            m_overrides.insert(c.id, seq);
    }
    s.endGroup();
}

// ---------------------------------------------------------------------------
void ShortcutManager::save()
{
    QSettings s(AppSettings::iniFilePath(), QSettings::IniFormat);
    s.beginGroup(QStringLiteral("Shortcuts"));
    s.remove(QString());  // clear the whole group, then write current overrides
    for (auto it = m_overrides.constBegin(); it != m_overrides.constEnd(); ++it)
        s.setValue(it.key(), it.value().toString(QKeySequence::PortableText));
    s.endGroup();
}
