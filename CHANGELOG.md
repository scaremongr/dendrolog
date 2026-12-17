# Changelog

All notable changes to DendroLog are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/); versions follow
[Semantic Versioning](https://semver.org/).

## [Unreleased]

## [0.7.2] — 2026-12-17

**Sharper HiDPI visuals, deeper pattern & field analysis, and faster workflow across tabs.**
This release upgrades toolbar and panel icons to crisp vector HiDPI rendering,
adds field value distributions, interval pattern comparisons, background schema
suggestions for unfamiliar logs, and clearer indicators for unapplied filters
and background tab activity. It also introduces whole-entry filtering, time-gap
dividers and navigation, cross-tab jumps at the same timestamp, quick time
intervals, inline tab renaming, clipboard tabs, bookmark investigation reports,
TSV table copy, level record counts and click modifiers, keyboard multi-line
selection summaries, highlighted word occurrences, and cleaner English labels.

### Added

- **Custom tab names (inline rename)** (U-64). Double-clicking a tab label or
  choosing **Rename Tab…** in its context menu opens an inline editor (`Enter`
  or focus loss commits, `Esc` cancels, empty text reverts to the automatic
  file-based title while keeping full file tooltips and U-50 activity dots
  aligned). Custom tab names persist in `TabState` across sessions, previous
  session restore, and **Reopen Closed Tab** (`Ctrl+Shift+T`), without being
  written into per-file memory.

- **Same time in another tab** (U-26). Added **Go → Same Time in Another Tab…**
  (registered in `ShortcutManager`) and the **Same Time in Tab ▸** row context
  submenu to jump to the first visible line at or after the selected line's
  (or record's) timestamp in another open tab (switching directly when only one
  other tab is open or via a tab picker dialog otherwise, using
  `GoToLocation::resolve` semantics and recording navigation history).

- **Navigate to time gaps** (U-72). Added **Go → Next Time Gap** and
  **Go → Previous Time Gap** (registered in `ShortcutManager`) to jump from the
  selected line to the next or previous entry preceded by a time gap above the
  current auto or manual threshold (wrapping around, using the `NavKind::TimeGap`
  navigation history, keeping the gap divider visible above the row, and scanning
  large tabs asynchronously in the background pool with progress and cancellation).

- **Copy dock tables & rows as TSV** (U-71). Added **Copy Row** / **Copy Selected Rows**
  (and `Ctrl+C` for multi-row selection) plus **Copy Table** (TSV with column
  headers and ungrouped numbers across filtered and sorted rows) to the *Patterns*
  panel (normal mode, omitting the *Over time* sparkline, and comparison mode),
  the *Values* section of *Log Fields* (including `(empty)`, `(no value)`, and
  `(other values)` service rows), and the *Top messages* / *Top errors* tables in
  *Statistics* via a shared `TableTsv` helper.

- **New Tab from Clipboard** (F-23). Added **File → New Tab from Clipboard**
  to write clipboard text asynchronously off the GUI thread into an ephemeral
  stream spool file and open it as a tab named `Clipboard HH:MM` (with schema
  detection, line format detection, filters, and search, excluded from Recent
  Files, file memory, and sessions; closing the tab deletes the spool file).
  Empty or non-text clipboards report a message in the status bar without
  creating a tab.

- **Bookmark investigation report (Copy & Save)** (F-21). Added **Copy as Report**
  (with a menu to choose Markdown or plain text) and **Save Report…** to the
  *Bookmarks* panel (`BookmarkStore::formatReport` / `BookmarkStore::saveReport`).
  Reports preserve panel order, include timestamps, file and line numbers
  (naming each file on merged tabs), currently displayed text (`SelectedFields`),
  saved previews for unloaded/missing lines, and trimmed notes.

- **Quick time intervals in Time Filter, Timeline, and row menu** (U-66).
  Added one-click **Last 5 min**, **15 min**, **1 h**, and **24 h** buttons
  to the *Time Range Filter* dock and matching actions to the *Timeline*
  context menu (all measured back from the active tab's last timestamp
  `fullTimeRange`), plus **Time Around This Line ▸ ± 10 s / ± 1 min / ± 5 min**
  in the log row context menu (falling back to the parent record's timestamp
  on continuation lines while keeping the selected line in place on screen).

- **Unapplied-changes indicator in Text Filters & Row Highlighters** (U-74).
  Whenever active rules or row markers in a panel differ from what is
  currently applied to the active open tab (including initial rule input,
  edits/toggles, after **Reset**, or when switching to a tab with different or
  no filters), the panel's **Apply** button (`AccentToolButton`) fills with
  the palette accent (`QPalette::Highlight`) and prepends a hint to its tooltip
  while preserving native hover and press feedback (`FilterPanelWidget`
  `Mode::Filter` and `MarkerPanelWidget`; inactive with no open tab and
  unaffected in **Search**).

- **One-click schema suggestion for unfamiliar logs** (F-28). When
  opening a plain-text log leaves a tab without a matching schema from
  the catalogue, `Log Fields` runs structure inference in the background
  on the same sampled lines and displays a compact **Fields detected: …**
  banner with **Use** (applies the inferred schema as a temporary per-tab
  schema immediately without re-reading or modifying the catalogue) and
  **Edit…** (opens **Schema Editor** pre-filled with the inferred
  template so you can refine and save it). Skips tabs suppressed to
  **(none)** by file name, JSON Lines / logfmt tabs, and disabled
  auto-pick.

- **Time gaps between lines** (U-25). Where the timestamps of two neighbouring
  shown entries are far apart, a thin line runs along the border between them
  with the gap at the right — `+5 m 12 s`: pauses are visible while scrolling.
  The threshold is automatic — ten times the typical gap on the screen,
  rounded up to a round step (1, 2, 5, 10, 15, 30 minutes; 1, 2, 6, 12 hours;
  a day), at least a minute — or fixed in seconds (`[View] timeGapSeconds`).
  The lines keep their place and height; a line earlier than the one above it
  gets no gap line. `View → Time Gaps` turns it off (on by default).

- **Select lines with the keyboard and `Shift`+click** (U-62). `Shift`+click
  extends the selection to the clicked place across any number of lines;
  `Shift+↑/↓`, `Shift+PgUp/PgDn` and `Shift+Home/End` extend it line by line
  (without a selection — from the whole current line). The status bar shows
  how many lines are selected and how long they take, `Ctrl+C` copies them;
  the arrows without `Shift` drop the selection as before. Works on huge
  (indexed) tabs too: only the two ends are read.

- **Level buttons: "only this" and "this and more severe"** (U-60).
  `Ctrl`+click a level button of the toolbar to show only that level
  (`Ctrl`+click it again for every level); `Shift`+click shows that level and
  all more severe ones (Warn → Warn, Error, Fatal). One gesture filters the
  tab once. A plain click toggles as before; the Filters menu items and
  `Alt+1…Alt+6` stay toggles. The button tooltip names the gestures.

- **What changed between two intervals** (F-24). With a time filter set (drag
  over the timeline, double-click a bar), the Patterns panel has **Compare
  with Previous Interval**: it compares the message patterns of the interval
  with those of the interval of the same length right before it —
  *09:00–09:10 vs 08:50–09:00* — and lists the **New** patterns first, then
  those that went **Up** or **Down** at least twice and by at least 5 records,
  then the **Gone** ones, with the numbers before and after (**Show
  unchanged** lists the rest). The right-click menu of a timeline bar has the
  same item: it filters to the bar and opens the comparison at once. The
  other filters of the tab (levels, text, files) apply; the row actions —
  show only, hide, highlight, go to the next line — work as usual. **Back to
  Patterns** or removing the time filter ends the comparison.

- **What values a field has, and how many** (F-20). **Values…** in the menu of
  a field in the Log Fields panel shows the most frequent values of that field
  among the shown lines: the value, the number of records and a bar of its
  share, with **(empty)**, **(no value)** and, past 10,000 distinct values,
  **(other values)**. Which threads, hosts or status codes are here and which
  one is noisy — at a glance; it follows the filters and the appended lines.
  Double-click a value to show only its records (a rule on the field that
  matches exactly this value); the menu also hides, highlights and copies it.

- **A filter rule on the whole entry** (F-25). A Text Filters rule on the
  entire row has a new switch in its advanced settings (⚙): **Whole entry** —
  decide by the first line of a multi-line entry and apply to all its lines.
  "Not contains `Retrying`" then hides the whole retry entry with its stack
  trace, not just its first line; "Contains" keeps the stack traces of the
  entries it finds. Continuation lines written to a growing log later follow
  their entry; a line of free text (no timestamp, no level) is an entry of its
  own. The same switch works in the Search panel. A rule on a field always
  decides on the whole entry, so the switch is on and greyed for it. Saved
  filter profiles, file memory and sessions keep it; older ones read as
  before.

- **When a pattern happened** (F-19). The small *Over time* chart of the
  Patterns panel now says what span it covers: the start and the end of the
  span are written under the column header (time; the date too when the span
  is longer than a day), and the bars are round intervals, like those of the
  timeline. Hover a bar for its interval and the number of records of the
  pattern in it — *09:08:00 – 09:08:30 · 12 entries*; the bar under the mouse
  is highlighted. A click on a column header sorts the table: **Count** — the
  most frequent first, click again for the rarest first; **Over time** — by
  the time a pattern is first seen; **Pattern** — alphabetically (new in the
  order list too). The header and the order list always agree.

- **Bookmarks on the timeline** (U-55). Each bookmark of the active tab is a
  small flag above the timeline bar of its line's time, in the colour of the
  bookmark marks on the scroll bar: the story of your investigation on the
  time axis, next to the bursts and errors. A bookmark hidden by the filters
  has a pale flag; one without a timestamp has none; bookmarks of one bar
  share a flag. Hover a flag for the time, note and start of each bookmarked
  line; click it to go to the bookmark (again — to the next one of that bar),
  `Alt+←` comes back. The right-click menu over a flag has Go to Bookmark and
  Remove Bookmark.

- **Lines like this one.** Right-click a line of the log: **Lines Like This ▸**
  shows its message pattern (numbers and ids replaced with `#`; for a line of
  a stack trace — the pattern of its record) and offers **Show Only**,
  **Hide**, **Highlight** and **Go to the Next Line Like This**. The most
  common way to read a log — "remove the noise that looks like this" — is one
  click, without opening the Patterns panel; the rule is the same as that
  panel's **Hide This Pattern** (a regular expression in Text Filters, removed
  with `Reset Filters`). Also in the results of the Search panel (U-24).

- **How long the selection takes.** Select text across several lines with the
  mouse (or `Shift+→` past the end of a line) and the status bar says
  *31 lines selected · 3.412 s* next to the line count: how many lines and the
  time between the earliest and the latest timestamp at the ends of the
  selection — no time delta column or time zero needed. The tooltip gives the
  exact moments. The count costs nothing on a huge selection: the timestamps
  are looked up only near its ends. A selection inside one line, or lines
  without timestamps, show no time (U-51).

- **Numbers on the level buttons.** Each button of the Log Levels toolbar
  shows how many records of its level the active tab holds — in the whole
  log, before any filter: *Error 127*. A level the log does not have is greyed
  out, so you see what is in the log before filtering. Counted as in
  Statistics (a multi-line record once); large numbers are short (*12K*), the
  exact one is in the tooltip. The numbers follow appended lines, re-read and
  removed files and the active tab (U-48).

- **The selected word in every visible line** (U-49). Double-click a word —
  say, a `requestId` — or select text inside one line, and the same text is
  softly boxed in grey in the other lines on the screen, as in code editors:
  you see where else it occurs without searching. Case-sensitive, by the text
  as shown; selections shorter than 2 characters, longer than 200, of spaces
  only or across lines highlight nothing. **View → Highlight Selected Text**
  turns it off (on by default, `[View] highlightOccurrences`).

- **Activity mark on background tabs** (U-50). A tab whose files grew while
  you were on another one gets a dot in the left margin of its label, before
  the auto-reload icon or the name — red when
  the new lines hold an Error or Fatal record. The tab tooltip says how much:
  *12 new lines, 2 errors*. Open the tab and the mark goes away. Only lines
  appended to the end count (auto-reload, F5, standard input, command
  output); loading a file, reloading a rewritten one, a new encoding or line
  format and adding a file to the tab do not. The auto-reload icon stays.

### Changed

- **Proper English singular/plural labels and cleaner status bar** (U-69).
  Replaced all `"word(s)"` placeholders across panels, status bar, tooltips,
  menus, dialogs, and shortcuts with proper singular/plural forms (`ShortCount::plural`
  and `ShortCount::noun`). Also suppressed the duplicate transient
  `"Schema: … (auto)"` status message when the permanent schema indicator
  label on the right is already visible.

- **Vector HiDPI icons and unified icon set** (U-11). Toolbar and button SVG
  icons (and level dots) now render directly into physical device pixels
  (`size * devicePixelRatio`) via `QIconEngine` instead of downscaling a
  fixed-size bitmap, so they stay sharp on 125%–300% HiDPI/4K displays and
  automatically adapt to Light and Dark palettes. Main toolbar icons scale
  to 18 DIP (compact card buttons remain 16 DIP), and legacy style pixmaps
  and Unicode glyphs (`⚙`, `✕`, `＋`, `⟲`, `▶`, `⋯`, `⟳`, `↺`) across
  dock panels and dialogs are replaced with a unified monochrome SVG set.
- **The schema editor answers faster on a large sample** (S-36). After each
  edit (Make Field, where a field ends, a rename) the editor no longer colours
  all sample lines and measures a thousand table rows at once: it colours the
  lines on screen and sizes the columns by their longest values, so the
  window stays responsive while the result arrives.
- **A rule made from a pattern reads as the pattern** (U-68). **Hide / Show
  Only This Pattern** and **Lines Like This ▸** used to leave a Text Filters
  card with the tail of a regular expression
  (`\ ERROR\ Failed\ to\ reserve\ stock\ …\w*\d\w*$`). The card now reads
  **Pattern: [main] ERROR Failed to reserve stock for order #**, the
  expression is in its tooltip, and **Edit as Regex** turns it back into an
  ordinary text field. Editing the text of the rule drops the pattern line, so
  it never names something the rule does not search for. The Text chip of the
  Filters toolbar and the "all lines are hidden" notice name a single such
  rule the same way; the chip tooltip lists the rules. Saved profiles, file
  memory and sessions keep the pattern line; older ones are read as before.

- **The Patterns panel reads in a narrow dock** (U-67). The pattern column
  takes all the room left and is cut with "…" (the whole pattern is in its
  tooltip); the table no longer scrolls sideways. When the pattern would get
  fewer than 28 characters, the **Over time** chart is half as wide; with
  fewer than 20 it is hidden and comes back as the panel widens. The same
  holds for the comparison table.

- **The status bar names the file once** (U-61). In a tab of several files the
  line format and encoding indicators no longer both start with the name of
  the current line's file (*worker-eu-2.log: Plain text (auto)* next to
  *worker-eu-2.log: UTF-8 (auto)*): the name is one label before them,
  shortened in the middle when long, with the full path in its tooltip. The
  indicators read as on a one-file tab; their tooltips still name the file.

- **File labels without the common extension** (U-59). In a tab of several
  files the label column no longer repeats an extension all the files share
  (`.log`, `.log.gz`, `.txt`): `api-gateway-us-1.log` and `worker-eu-2.log`
  are labelled `api-gateway-us-1` and `worker-eu-2`, so a name four
  characters longer than the column no longer loses its middle. The default
  column width follows the labels. Different extensions and rotation tails
  (`.log.1`) stay; the legend, the file list and the tooltips keep full names.

- **Hiding a message pattern hides its stack traces too** (F-25). **Hide This
  Pattern** and **Show Only This Pattern** of the Patterns panel and **Lines
  Like This ▸ → Show Only / Hide** of the row menu add a *whole-entry* rule:
  hiding a noisy exception no longer leaves its stack trace hanging without a
  header, and showing only a pattern keeps the continuation lines of its
  entries.

- **The file legend of a tab with dozens of files stays small** (U-58).
  With 50 files the legend above the log used to grow to a dozen rows and
  take most of the window. Now it never takes more than two rows: the files
  that do not fit are behind a **+38 more ▾** chip (it also says how many of
  them the file filter hides: *+38 more · 3 hidden*). Click it for a list of
  all files with a name filter; a click in the list hides or shows a file
  (`Ctrl`+click — only that file) and the list stays open; **Show All
  Files** removes the file filter. Appended lines do not move the chips.

- **The file label in a line is quiet** (U-54). In a tab of several files the
  name of the line's file is no longer a solid block of the file's colour with
  white text on every line: it is written in the file's colour on a light tint
  of it, darkened (in the dark theme — lightened) just enough to read well —
  at least 4.5:1 in both themes and on a selected line. The stripe at the left
  edge keeps the full colour, so the file is still recognised at a glance; the
  legend chips and the timeline are unchanged.

- **The level buttons sit closer together** (U-57). Each button of the Log
  Levels toolbar is now exactly as wide as its dot and label, with the same
  small margin on both sides; the gap between one label and the next dot
  shrank from about 24 to about 10 pixels, and the toolbar is shorter.

### Fixed

- **Schema field detection no longer freezes the editor** (S-39). Opening
  an unparsed log or clicking **Detect Fields** in the schema editor now runs
  structure inference in the background thread pool with a generous timeout,
  keeps editing responsive ("Detecting fields…") while it runs, and cleanly
  distinguishes a timeout from having no detectable structure.
- **A message pattern keeps its opening bracket** (U-63). The line
  *2026-12-03 09:00:08.269 [main] DEBUG GET /orders 200* was shown as the
  pattern *main] DEBUG GET /orders #* — the timestamp was cut off together
  with the bracket before the first word. Now it reads *[main] DEBUG GET
  /orders #*; brackets, parentheses and quotes right before the first word
  stay, a timestamp in brackets is still cut off whole, and a pattern without
  a timestamp is shown from its start. In the Patterns panel, the top messages
  of Statistics and **Lines Like This ▸**.

## [0.7.1] — 2026-12-03

**The schema editor is graphical, and the window explains itself.** An
intermediate release that finishes 0.7: the schema editor shows the lines of
your log with every field in its own colour and splits an unknown log into
fields by itself — no template to write; the new *Patterns* panel folds a log
into message patterns. The Filters toolbar says how many lines are shown and
which filter hides the rest, the timeline draws round intervals in the colours
of the files, the menus are shorter (a new *Go* menu), and the place of the
selected line survives filters and re-reads. Settings, schemas, file memory
and sessions of 0.7.0 are used as they are; only the Filters toolbar moves to
its own row once, and `Ctrl+F12` is a new default shortcut.

### Added
- **The Filters toolbar says why the log is not shown in full.** It has its
  own row above the log: **Shown 5,000 of 116,384** while filters hide lines
  (a quiet line count when nothing is hidden), then a chip per filter with
  its number — **Levels 2**, **Time 09:10:00 – 09:20:00**, **Text 3**,
  **Files 1**, **Fields 3/7** (only the selected fields are shown, so part of
  each line is hidden) and **Markers 2** — in the accent colour. Click a chip
  to open the panel that does the filtering (it is shown and briefly
  outlined; for levels — the level buttons, for files — the file legend);
  **×** on a chip turns off just that filter. Lines hidden by the level
  buttons are counted too. When the filters hide every line, the log itself
  says so and offers the same chips and **Reset Filters**. The toolbar is
  placed on its own row once; your layout of the other toolbars and panels is
  kept.
- **Patterns panel** (`View → Panels → Patterns`, `Ctrl+F12`): the log folded
  into message patterns. Lines that differ only in numbers, ids and addresses
  count as one pattern (`Connection to #.#.#.# lost`), so a log of a million
  lines becomes a table of a hundred rows — the number of records, their
  spread over time and the pattern. Sort by the most frequent, by the
  **rarest** (what happened once is usually the event) or by the first
  occurrence; search the patterns; double-click to go to the next line of a
  pattern. **Hide This Pattern** and **Show Only This Pattern** add a Text
  Filters rule in one click, **Highlight This Pattern** a Row Highlighters
  marker. The panel counts the shown lines, so it follows the filters.
  `Ctrl+F12` is a new default shortcut: if you gave it to another command, it
  stays yours and the panel is left without a key.
- **The Log Fields panel shows the fields of the selected line.** Instead of a
  bare list of check boxes there is a row per field: the colour of the field
  (the same as in the schema editor), its name and its value in the line
  selected in the log. The **⋯** button of a row (or a right click) acts on
  that value: **Show Only Lines with Level “ERROR”**, **Hide Lines with…** —
  a rule on this field in Text Filters, in one click — **Highlight Lines
  with…**, **Copy Value** and **Edit This Field in the Schema…**.
- **Right-click a column to show or hide the columns.** Right-clicking the
  margin, the line numbers, the time delta or the file label column opens a
  menu of these columns instead of the line's menu: **File Labels** (Name /
  Color Only / Hidden), **Line Numbers**, **Time Delta**, and on the time
  delta column **Set as Time Zero** / **Clear Time Zero** for the line under
  the cursor. A hidden column comes back from the menu of any column left —
  the margin is always there. The file legend's menu has the same items.
  They are the View menu settings: every tab and the Search panel follow,
  and the View menu shows the same ticks. Right-clicking the text of a line
  opens the line's menu as before.
- **The timeline shows which file made a burst.** In a tab of several
  files each bar of the upper timeline lane is stacked from parts per file
  in the colours and order of the file legend; files beyond the legend's ten
  colours share one grey part. A file hidden from the legend is not drawn,
  and the hover box lists the files of the column with their entries. The
  errors lane, bar heights and the scale are as before; a single-file tab
  and the Hidden file label mode look as before.
- **Act on a timeline bar.** A double click on a bar of the timeline sets
  the tab's time filter to exactly its interval (a line stamped on the
  boundary belongs to the next bar and is not shown); the line selected by
  the first click stays selected. The timeline's right-click menu has
  **Show Only This Interval**, **Copy Interval** (the hover box's interval
  text) and **Reset Time Filter** (only when a time filter is set). `Esc`
  cancels a drag on the timeline, as a right click already did.

### Changed
- **The schema editor is graphical again.** `Tools → Field Schemas…` no longer
  asks you to write a template: it shows the lines of your log with every
  field in its own colour, and the same fields as coloured blocks above them
  with the name of each field and where it ends, in words.
  - A log without a schema — or with a schema that does not read it — is
    split into fields by the editor itself when the window opens (if one of
    your schemas reads the log, that schema is shown instead); **Detect
    Fields** splits the lines on request. A hint at the top says what to do
    next.
  - Click a field (a block or the coloured text in a line) to open its card:
    the name, the ways the field can end with the result of each on the lines
    of the log (how many different values, what share of lines is read), the
    most frequent values, and **Hide**, **Merge with Next**, **Remove**,
    **Add Value…**.
  - Select text in a line and a **Make Field** button appears at the
    selection; a selected date is named `Timestamp` and a level `Level` right
    away.
  - **+ Add field** at the end of the row of blocks (and **Split…** in the
    card of a field) adds a field by splitting one in two: choose where the
    first part ends — at a separator found in the values, at the first space,
    after N words, at one of the listed values, by its form — with the result
    of each choice and an example on your lines, and name both parts.
  - A field can end at **any text you type** (`~~`, `=>`, ` :: `…): the **or
    at the text** row of the card and the **at the text** choice of the
    split. Spaces around the text count; the editor says at once in how many
    values the text occurs, and when the last field has the separator only
    in some lines, the lines without it stay whole.
  - **Several fields in one step.** When the separator occurs several times
    in the values (`Auth | req-4f2a | text`), the split offers **at every
    “|” — 3 fields** first; when the value is made of `key=value` pairs
    (`request done user=7 status=ok took=153ms`), it offers **key=value
    pairs: user, status, took** — a field per key, named after the key. A
    separator you type yourself gets an **at every occurrence** box when it
    occurs several times.
  - The text between the blocks (`|`, `[`, `-`) is editable: click it to
    change or remove it.
  - Lines the schema does not read are red in place (half-read ones pale
    red); their list with the reasons opens with a button under the lines.
    Double-click a line of the list to select it in the log.
  - **The numbers are counted on the whole file.** The share of lines the
    schema reads, the number of lines it does not read and the result of
    every choice in the card of a field and on the split page are shown on a
    sample of the file at once and then recounted on every line of the file
    in the background ("In the whole file: Parsed 99.2% of 2944216 record
    lines"). For a very big file the pass does not start by itself — the
    label says the numbers are from a sample, and **Check the Whole File**
    runs it once, with the progress in percent.
  - **Undo** and **Redo** buttons under the lines name the step they undo;
    double-click a block (or press `F2` on the row of blocks) to rename the
    field.
  - The template text moved to a collapsed **Advanced** section (it opens by
    itself when the template has an error) together with a reminder of the
    syntax. The table of sample lines is the second view, **Table**; all the
    former shortcuts and the column menu work as before.
  - In the list of schemas the share of lines is shown only for schemas that
    read the log of the tab.
- **The View menu is short.** It keeps only how the log is shown —
  word wrap, wrapping the current line, file labels, line numbers, ANSI
  colours, time delta, Follow tail — and the font size. The panels moved to
  the **View → Panels** submenu, together with **Reset Panel Layout**; every
  jump — Go to Line / Time, Go to New Lines, Navigate Back / Forward, next and
  previous error, warning and bookmark, Add / Remove Bookmark, Set / Clear Time
  Zero — to the new **Go** menu; **Show in Full Log** to **Filters**;
  **Apply Schema to All Tabs** to **Tools**. Names and shortcuts are the same.
- **Menu items for a tab are greyed out in an empty window.** Without a tab
  every command that acts on one — Go to, bookmarks, time zero, new lines,
  errors and warnings, levels, Show in Full Log, Reset Filters, Save View
  As, Save Session As, Reload, Close Tab, Apply Schema to All Tabs — is
  unavailable and comes back with the first tab. The **View → Panels** items
  are named after the panels, without the word "Panel".
- **Timeline bars are several pixels wide.** A bar used to be one pixel, so
  a busy log looked like noise. Now each bar covers a round interval — 1, 2,
  5, 10, 15 or 30 seconds or minutes, 1, 2, 3, 6 or 12 hours, a day and so
  on, the shortest that keeps bars about 4 pixels wide with a 1-pixel gap —
  and the intervals start on round times (09:08:00 – 09:08:10, not
  09:08:03.417). Both lanes use the same intervals, so the error bars stand
  under the bars of all entries. The hover box names the interval and its
  entries (**09:08:00 – 09:08:10 · 132 entries**), and the bar under the
  cursor is highlighted. The scale may start a little before the first line
  and end a little after the last one. Clicks, drags, the time filter and
  zooming work as before, to the point under the mouse.

### Fixed
- After a filter change, an encoding change or a re-read of another file of
  the tab, the selected line stays selected even when it is a continuation of
  a multi-line record (it used to jump to the first line of its record), and
  it stays at its place on the screen instead of moving to the centre.
- In a merged tab of a large (indexed) log, choosing another line format for
  one file (re-reading only it) no longer moves the selected line of another
  file off the screen: lines inserted above the screen keep the selected line
  — or the top line — at its place.
- Copying lines (`Ctrl+C`, **Copy Whole Line**) while the log shows selected
  fields of a schema whose fields are computed in the background (a template
  with a regular expression) now copies every line with its fields: the text
  is computed in the background and the status bar says “Copying N lines…”
  and then “Copied N lines”. It used to copy the lines not yet computed raw
  among the others in columns, and copying thousands of lines delayed the
  fields of the lines on screen. A text selection made inside a raw line is
  cleared when its fields arrive, the selected line stays selected.
- The Find a Schema window no longer hangs on a variant whose fields are slow
  to compute (a template with a regular expression): its sample table and the
  reasons of the lines that did not match are computed in the background, and
  the table says “Computing the fields of the sample lines…” until they are
  ready.
- The colours and the legend order of the files in a merged tab no longer
  change from one run to the next: a file takes its colour and place when it
  is added to the tab (in the order the files were added, a compressed file
  too, before it is unpacked), not when its first lines happen to arrive.
  Reloading a file, choosing its encoding, a saved session, reopening a
  closed tab and merging tabs keep the same order and colours.
- A tab of a smaller log (read into memory) no longer stutters while
  scrolling on a busy machine: drawing the lines and recounting the marks on
  the scroll bar waited for each other on a lock taken by every conversion
  of a line's time, now the time is kept ready with the line.

## [0.7.0] — 2026-11-27

**A log splits into fields without setting anything up.** JSON Lines and
logfmt logs are read by their keys as soon as they are opened, a field schema
is picked for other logs from their lines, and a schema is now one line that
looks like the log line — written by hand, worked out from the lines, found
by *Find a Schema* (offline, or with an AI suggestion if you turn it on) and
edited right on a sample line. Compressed logs and archives open directly,
ANSI colour codes are drawn as colours instead of garbage, a command's output
can be followed as a log, and merged tabs get file labels, a legend and a file
filter. Before updating, see *Changed*: your field schemas are converted to
line templates on the first start (the originals are kept), a schema is picked
automatically when a log is opened, and `Ctrl+Shift+D` and `Space` are new
default shortcuts.

### Added
- **A field schema is picked when a log is opened.** After the first lines of
  a new tab, in the background (the file is not read again and opening does
  not wait): the schema you chose before for a file with this name (rotation
  tails and digits do not matter), if it parses at least half of the lines;
  else the best schema of the catalogue that fits the lines; else the default
  schema if it parses at least half; else none. The status bar says
  “Schema: Logback / Log4j (auto)”, the *Log Fields* list marks it **auto**.
  The saved state of a file and your own choice — “(none)” included — are
  never replaced. `Settings → General`: “Pick a field schema automatically
  when a log is opened” (on by default).
- **JSON Lines and logfmt logs are understood when opened.** The format of a
  file's lines is detected like its encoding: a log of JSON objects, one per
  line (pino, Bunyan, Serilog CLEF, structlog, zap, ECS), or of `key=value`
  pairs (logrus, Go slog, Loki, Prometheus) opens with the time, level and
  message taken from its keys in any order and its keys as fields — no schema
  to set up, whatever schema the tab has. The time may be a timestamp string
  or an epoch number (seconds to nanoseconds, picked by size), the level a
  word or a number (syslog 0–7, pino / Bunyan 10–60). They drive the level
  buttons, the time filter, the timeline and the merge order of several
  files, on both storage paths and in the *Directory Scanner*. Values are
  shown, filtered and exported decoded (`\"`, `\\`, `\uXXXX`); a line that
  is not a JSON object or logfmt pairs (a stack trace, indented pretty JSON)
  continues the record above it; *Entry Details* lists every top-level key
  under **Keys**. The status bar shows the format next to the encoding
  ("JSON Lines (auto)"); click it to choose Plain text, JSON Lines, logfmt or
  your own keys (**Keys…**) — the choice rereads the file, keeps the current
  line in place and is remembered with the file, in sessions and by
  `Ctrl+Shift+T`. In *Log Fields* such a file shows its keys as check boxes
  (**Add Key…**). A file with fewer than 20 lines is read as plain text until
  it grows (then it is read again once). Indexing a large JSON Lines or
  logfmt file costs about the same as a plain log.
- **Find a Schema.** `Tools → Find a Schema…` (and **Find…** in the *Log
  Fields* panel) offers ways to split the lines of the active tab into fields,
  each with the share of record lines it parses: the best schemas from your
  list, line templates worked out from the lines themselves (offline), and —
  if you turn it on — a suggestion by AI. A table shows real lines of the tab
  split into the fields of the selected variant, the number of different
  values per column and the lines that did not match, with the reason in
  words. **Use for This Tab** sets the selected schema or template on the tab
  without reading the file again; **Save to My Schemas…** adds a template to
  your schema list.
- **AI suggestions of field schemas (Claude).** Off by default
  (`Settings → AI`: on/off, model — `claude-opus-5-5` by default, API key).
  **Ask AI…** sends up to 40 lines that start records to `api.anthropic.com`
  and gets back a line template, which is checked on the lines of the tab
  before it is shown (one follow-up request when it does not compile or
  parses fewer than 90% of the lines; too long, too many fields or too slow —
  refused with the reason). **Every request is shown in full in a
  confirmation window first**: host, model, number of lines and characters,
  the exact text; values are masked by default (digits, hex, UUIDs, e-mail
  and IP addresses; timestamps and level words are kept) and lines are cut to
  300 characters. Nothing is sent when a log is opened or in the background;
  the file name, its folder, user and computer names are never sent. The key
  is not stored in the ini file: Windows — encrypted with DPAPI; Linux — a
  file readable only by your user outside the settings folder (not saved in
  portable mode); `ANTHROPIC_API_KEY` takes precedence.
- **Edit a schema on a sample line.** In the schema editor, double-click a cell
  of the sample table (or press `F2`), select part of its value and press
  **Make Field** (`Ctrl+M`): the selection becomes a field. Where it ends is
  decided by the lines, not guessed — the text right after it, its own form
  (a number, an IP, a time…), a form that follows, a wide gap, a fixed column,
  the same number of words or a closed set of values; the variant that parses
  the most lines with the fewest different values wins, **Other Variant**
  (`Ctrl+Shift+M`) shows the next one. When nothing in the lines tells where
  the field ends, the editor says so and makes it a list of the selected value
  (more values — **Add Value…**). The menu of a column header (also `Shift+F10`)
  has **Ends at** with the result of every choice on the sample lines
  ("after 2 words — words(2): 14 values · 100%"), **Rename…**, **Add Value…**,
  **Merge with Next**, **Hide** and **Remove**; every edit is one undo step and
  the template always stays valid.
- **A field schema per file in a merged tab.** A tab with several files gets
  an **Applies to** line under the schema list of *Log Fields*: **All files**
  or one of the tab's files. Pick a file and the schema list shows and changes
  the schema of that file only — an application log and an nginx access log
  are each split with their own schema in one merged tab (a JSON Lines or
  logfmt file keeps its keys). The tab's columns are the union of the files' columns by
  name; a line whose file has none of the shown columns is shown as the raw
  line, and a column rule on a column the line's file does not have does not
  match that line. When the files have different schemas, **All files** shows
  **(mixed)**; picking a schema for **All files** gives it to every file of
  the tab. Merging tabs
  keeps each file's schema, and so does a tab that switches to the indexed
  backend. Sessions, `last-session.json` and **Reopen Closed Tab** keep the
  schema of each file; file memory remembers the schema of a file of a
  merged tab — a file added to a tab gets its remembered schema, a file
  opened alone gets it as the tab's schema.
- **Compressed logs.** A `.gz` file opens in a tab like any log — from the
  Open dialog, a drop, the command line, Recent Files or the Directory
  Scanner; gzip is recognised
  by its bytes, concatenated gzip files included. It is unpacked in the
  background to a temporary file in the application's cache folder: the
  status bar shows the progress and **Cancel Unpacking** stops it. The tab,
  tooltips, Entry Details and the Bookmarks panel name the archive, and the
  tab tooltip gives the size of the unpacked copy. Bookmarks, the file memory
  and sessions remember the archive, so its bookmarks are back when it is
  opened again, also after a session folder was moved together with it.
  A session saved, or a tab closed, while the archive is still unpacking
  keeps it (reopening unpacks it again); an encoding picked meanwhile is
  applied to the unpacked file.
  Auto-reload leaves `.gz` files alone; `F5` unpacks a changed archive again.
  Save View As refuses to overwrite the archive. Temporary files left behind
  by a crash are removed at the next start.
- **Zip archives.** A `.zip` opened from the Open dialog, a drop, the
  command line, a second instance or Recent Files goes to the Directory
  Scanner: its log files (names matched by the scanner's extensions, and
  their `.gz`) are extracted in the background to a temporary folder and
  shown as a folder tree labelled with the archive name; the **←** button
  returns to the folder shown before and removes the extracted files. A zip
  under another name is recognised by its bytes. A file opened from there is
  a tab named after the file, with `bundle.zip › logs/app.log` in tooltips;
  Recent Files get the archive, and bookmarks, the file memory and sessions
  remember the archive and the file inside it (each file of an archive has
  its own memory), so reopening extracts that file again. A `.gz` inside the
  zip opens as text. Names that would leave the extraction folder (`..`,
  absolute paths, drive letters) and links are skipped, names Windows cannot
  hold are renamed, password-protected entries are skipped — the status bar
  says so; a name that differs from another only in case gets `~2` before
  its extensions (`app~2.log.gz`) and still shows in the tree. Free disk
  space is checked before extracting.
- **Tar archives.** `.tar`, `.tar.gz` and `.tgz` open in the Directory
  Scanner the same way as a zip: extracted logs as a folder tree, a file
  opened from there is a tab named after the file, with
  `bundle.tar.gz › logs/app.log` in tooltips, remembered by bookmarks, the
  file memory and sessions. ustar, GNU and pax archives
  are read, long names included. A tar is recognised by its bytes too, so a
  `.gz` with a tar inside goes to the scanner while a `.gz` with one log
  still opens in a tab. Links, devices and names that would leave the
  extraction folder are skipped, a damaged archive is reported and leaves no
  files; free disk space is checked before and while extracting.
- **Compressed logs in the Directory Scanner.** `app.log.gz`, `app.log.1.gz`
  and other `.gz` files whose name without `.gz` is a log are listed in the
  tree. Entry counts, W/E/F, From / To and the content filter read them
  decompressed on the fly (nothing is written to disk) and give the same
  results as the uncompressed file, in every encoding; the content filter's
  progress counts compressed bytes, Size shows the size on disk, a damaged
  archive shows “Parse Failed”.
- **ANSI escape codes are hidden, their colors shown.** Logs written by
  programs with a colored console — `docker logs`, `kubectl logs`, the output
  of a command tab, Spring Boot, Serilog console, pino-pretty, npm — no longer
  show `\x1b[31m`-style garbage. The codes are removed when a line is read,
  on both storage paths and in the Directory Scanner, so quick search, Find
  All, Text Filters, highlighters, field schemas, Entry Details, copying and
  **Save View As** all see the plain text: `ERROR foo` finds a line where
  `ERROR` is red, and a colored level word or a timestamp behind a color code
  is recognized. The file on disk is not changed. The colors themselves
  (16 and 256 colors, 24-bit, bold, italic, underline, dim, inverse) are
  drawn in the log view, readable in the light and the dark theme; the
  ordinary token coloring fills the uncolored parts. **View → ANSI Colors**
  and **Settings → Appearance → Show ANSI colors** turn the colors off (the
  codes stay hidden). Bookmarks and saved positions on lines that contain
  escape codes, saved by an earlier version, are reported as not found.
- **Command output as a growing log.** **File → Open Command Output…** runs
  a command (`kubectl logs -f deploy/api`, `journalctl -f`, `adb logcat`) and
  opens its output — stdout and stderr together, as in a terminal — in a tab
  that follows the tail. The dialog takes the command line, the working
  folder and keeps the recent commands. By default no shell is involved: one
  program is started, arguments are split at spaces, double quotes group
  them; **Run through the shell** (`/bin/sh -c`, `cmd.exe /c`) is needed for
  pipes and redirection. A bar above the log shows the command and its state
  (running with its PID, the exit code, or why it could not start) with
  **Stop** and **Restart** (the new run is appended below); a finished
  command is marked `■` in the tab name. The lines stay after the process
  exits. Closing the tab stops the process — politely, then forcibly after a
  few seconds, children of a shell pipeline included — and removes its
  temporary output file. A command never runs by itself: a command tab is
  not saved in sessions, the previous session, the file memory or the
  closed-tab list.
- **Time delta.** `View → Time Delta` (off by default, `[View] timeDelta`)
  adds a column after the line numbers with the time from the previous shown
  line with a timestamp: `+250 ms`, `+1.234 s`, `+2 m 03 s`, `+5 h 07 m`,
  `+3 d 04 h`. Under a filter it is measured between the shown lines; the
  lines of a multi-line entry share its time, so only its first shown line
  has a delta; a line earlier than the one above it gets `−`. **Set as Time
  Zero** in a line's context menu (or `Ctrl+Shift+D`,
  `View → Set / Clear Time Zero`) makes the column count from that line
  instead — the same command on it clears it. The zero survives filters (a
  hidden zero still counts), tail updates, reloads and the switch to the
  large-file mode. **Entry Details** shows both deltas of the selected line.
  Only the lines on screen are computed, from line metadata, so the column
  costs nothing on a huge log.
- **Time without a date.** Lines that start with a time only —
  `13:55:40.016 [main] INFO …` (Logback) and `[13:55:36 INF] …` (Serilog
  console) — now get a moment: they are ordered, filtered by time, drawn on
  the timeline and counted in the Directory Scanner's From/To. The date
  comes from the end of the file: the last such line gets the day the file
  was last modified, and towards the start the date goes back a day each
  time the time goes backwards by more than an hour. Lines appended to an
  open file continue from the lines already shown. Such a line starts an
  entry; a time in the middle of a line (`took 00:01:23`) is not a timestamp.
- **File labels on the left.** In a tab with several files, the source file
  of a line is shown in a column left of the text: a stripe in the file's
  colour down the whole line and the file name. A name that fits the column
  is written whole; a longer one is shortened to the part that tells the
  files apart, and on a line wrapped over several screen lines it is written
  whole over several lines. Drag the column's right edge to resize it
  (double-click — default width); the width is remembered. On a tall wrapped
  line the name stays at the top of the screen. `View → File Labels`
  switches between Name, Color Only and Hidden.
- **File legend** above a tab with several files: colour, name and line
  count of each file; its context menu goes to the next / previous line of
  the file, copies the path or shows the file in its folder.
- **File filter.** Click a chip of the file legend to hide that file's lines
  and click again to bring them back; `Ctrl`+click shows only that file
  (again — all files). The last shown file cannot be hidden. A hidden file's
  chip is dimmed and crossed out; the number on a chip is always the file's
  line count, and chips keep their size. The **Files** button of the
  Filters toolbar lights up while a file is hidden (click it to show all),
  **Reset Filters of This Tab** shows them again, and **Show in Full Log**
  pauses the file filter too. Hidden files are kept in sessions and with
  `Ctrl+Shift+T`.
- **Line numbers** — `View → Line Numbers` (off by default) shows the
  number of each line in its file right after the margin, the same number
  `Go to Line` takes; under a filter the numbers skip. On a tall wrapped
  line the number stays at the top of the screen; numbers are not selected
  or copied with the text.
- **Wrap / Unwrap Current Line** in the `View` menu (`Space` while the log
  has the focus, can be reassigned in Settings). In a field or on a panel
  button `Space` keeps its usual meaning.
- **Bookmarks in the Search panel.** A result line shows the ribbon of its
  bookmark in the tab, its context menu has **Add Bookmark / Remove Bookmark**
  and **Add Bookmark with Note… / Edit Bookmark Note…**, and `Ctrl+F2` with
  the results focused bookmarks the tab line of the selected result. The
  bookmark is the tab's: the log and the Bookmarks panel show it at once, and
  a bookmark set or removed there shows in the results at once.
- **Export to CSV and JSON Lines.** **Save View As** writes the visible rows
  as a table too: pick **CSV** or **JSON Lines** in the file dialog (or name
  the file `.csv` / `.jsonl`). Columns are the field columns the view shows
  (all schema columns when it shows the raw line), plus `_time` (the row's
  moment in ISO 8601 with the local offset) and, in a tab with several files,
  `_file`. A line without recognised fields (a stack trace line) goes to the
  **Message** column as raw text, and so does a line the schema matched
  only in part, without its message. Values of JSON Lines and logfmt files are
  written decoded. CSV follows RFC 4180 (comma, quotes only where needed, CRLF,
  UTF-8 with a BOM so Excel reads it correctly); JSON Lines is one object per
  line, UTF-8 without a BOM. The export runs in the background like before:
  it can be cancelled, writes the view as it was at the start, and never
  overwrites an open log.

### Changed
- **Field schemas are line templates, edited in a new schema editor.** A
  schema is one line that looks like the log line:
  `{Timestamp:time} [{Thread}] {Level:level} {Logger:word} - {Message}` — text
  stands as in the line, a field says where it ends by its kind (`time`,
  `level`, `int`, `ip`, `quoted`, `word`, `of(a|b)`, `padded`, `width(N)`,
  `words(N)`, `rest`, `/regex/`…); a template whose field end is not defined is
  refused with an explanation. `Tools → Field Schemas…` opens a non-modal
  editor: the template line with its error underlined in place, real lines of
  the tab split into fields (each column header shows how many different
  values it has, the tooltip the most frequent ones), the lines of the file
  that did not match with the reason in words, the share of the file parsed,
  *Find a Schema* as a panel, **Apply to Tab**, **Save**, **Save As…**, undo
  and redo (`Ctrl+Z`), a question before closing with unsaved edits, and an
  offer to rename a field in the filter rules and profiles that use it.
  **New ▾** starts an empty schema, one from the sample lines, from a pasted
  template or from a **Grok** expression. The built-in schemas are templates
  (the two Syslog schemas are one now) and parse a line several times faster.
- **Your schemas are converted on the first start.** Each schema file of the
  earlier (block) format becomes a template under the same file name, with its
  description and unknown keys; the original is kept in
  `patterns/converted-from-v3/`. Untouched built-in schemas are replaced by the
  new templates, ones you changed are converted like your own. Schemas saved in
  sessions, file memory and `last-session.json` are read through the same
  conversion, so a tab gets the same fields; the presets of the old editor
  become schemas of the list. The two built-in Syslog schemas (ISO and
  RFC 3164) are one schema, **Syslog**, now; a tab that used either gets it. Column names stay the same, so filter rules on
  them keep working. On lines a schema does not describe the result may differ
  from before: a template stops at the first mismatch and gives the rest of the
  line to the last field.
- **Opening a log may set its field schema.** The automatic pick (see
  *Added*) is on by default. It only acts on a tab whose schema is still the
  default one: a schema you chose, “(none)” included, and one restored from a
  session, `last-session.json`, file memory or **Reopen Closed Tab** stays.
  Turn it off in `Settings → General`.
- **Log Fields panel, reworked.** The schema list shows the share of the
  tab's lines each schema parses, fitting schemas first, and a line
  “Parsed 99.6% of 2300 record lines · 3 did not match”; **Edit…** opens the
  schema editor, **⋯** holds Detect for This Tab, Apply Schema to All Tabs,
  Find a Schema… and Manage Schemas…; “Show in the log: Whole line /
  Selected fields” replaces the **Filter blocks** check box and is only about
  the display: a rule bound to a column searches that field either way
  (before, with the box off, such a rule quietly searched the whole row), and
  a rule on a column the tab's schema does not have is ignored and its card
  says so. For a
  JSON Lines or logfmt file the panel shows “JSON Lines · keys” with the keys
  of the start of the file as check boxes (a checked key is a field) and
  **Add Key…**; the file is not read again.
- **A field schema per tab.** The schema, **Show in the log** and the column
  selection of the *Log Fields* panel now belong to the active tab: picking
  "nginx access" for one tab no longer takes the columns away from the Spring
  log next to it, and the panel follows the tab you switch to. A new tab gets
  the schema chosen last. **Apply Schema to All Tabs** (the **All Tabs**
  button next to **Manage…** and the **View** menu) does what changing the
  schema used to do — the active tab's schema, display and columns on every
  tab. Text Filters and Search bind column rules to the schema of the tab they
  are applied to. Sessions, `last-session.json` and **Reopen Closed Tab**
  keep each tab's schema; file memory keeps the schema of a file that was
  alone in its tab (applied when the file is opened again, if the schema is
  still in the catalogue). Sessions of 0.6 open with their single schema on
  every tab, and 0.6 reads new sessions with the active tab's schema.
- **Switching the field schema is instant on any log.** Fields are no longer
  stored with every line: they are taken from the line text when a line is
  shown, filtered, searched or exported. Picking another schema no longer
  re-extracts fields of a large tab in the background (no "Applying field
  schema…" progress), and a resident tab uses less memory.
- **A field schema no longer changes how a file is read.** Record boundaries,
  timestamps and levels come from the line format only; picking or changing a
  schema never rereads a file. A schema that recognised record starts no
  timestamp or level word could find (a rare custom format) no longer does.
- **Field filters decide for the whole record.** A text-filter or search rule
  bound to a *Log Fields* column now takes the field from the first line of
  the record, and the record's other lines follow it: `Thread contains main`
  keeps the stack traces of `main` records instead of hiding them, and an
  **Exclude** rule hides a stack trace together with its record instead of
  leaving it on screen. Rules on the entire row still work line by line.
- **Logs without timestamps split at the level word.** In a plain log almost
  without timestamps where most lines start with a level word
  (`WARNING:root:…`, `[INFO] …`), such a line starts a record, so a Python
  traceback stays with its entry — without a schema. A line like
  `ERROR: detail` in the middle of an entry of a log with timestamps still
  does not break it.
- **Slow field schemas no longer slow down the log.** The fields of a line
  template with a `/regular expression/` are computed in the background: lines
  show in full at once and switch to the selected columns as soon as their
  fields are ready, scrolling and selecting never wait, and *Entry Details*
  says "Computing fields…" meanwhile. A field filter with such a schema always
  runs in the background, on small logs too. The selected line stays where it
  is on screen when the fields arrive.
- **New default shortcuts:** `Ctrl+Shift+D` — Set / Clear Time Zero,
  `Space` — Wrap / Unwrap Current Line (only while the log has the focus); in
  the schema editor `F2`, `Ctrl+M`, `Ctrl+Shift+M` and `Shift+F10`. **Your
  shortcut stays yours:** a key you had already given to another command
  stays with it, and the new command gets no shortcut.
- **Settings show a default shortcut you gave to another command.** When a
  command's default shortcut is already yours for another command (for
  example, a key you assigned before the command existed), the key stays with
  your command and the field of the new one is empty with a note under it:
  "Default Alt+Left is assigned to “Go to line or time…”". A ↺ button next to
  any field that differs from its default restores that one default; its
  tooltip says what happens to the command that had the key (it gets its own
  default back, or is left without a shortcut if that one is taken too).
  **Restore Defaults** still resets them all.
- **New settings in `DendroLog.ini`:** `[App] autoPickSchema`,
  `[SchemaByName] entries` (the schema you chose for a file name),
  `[View] ansiColors`, `timeDelta`, `lineNumbers`, `fileLabels`,
  `fileColumnChars`, `[AI] enabled`, `[AI] model` and `[Commands] recent`
  (recent commands); the API key is never stored there. `[PatternPresets]`
  is moved to the schema list and removed. Going back to 0.6.0: it ignores
  the new keys but does not read template schemas — the originals of your
  schemas are in `patterns/converted-from-v3/`.
- The spool of standard input (`program | DendroLog -`) lives in the same
  temporary folder as unpacked archives, so files left behind by a crash are
  removed at the next start; merging a stdin tab into another tab keeps it
  live.
- The file badge no longer sits at the right of every line of a merged tab:
  long file names no longer eat the width, and the text of all files now
  starts and ends on the same vertical. File colours were reworked to read
  well in the light and the dark theme.
- On a merged tab the encoding indicator names the file of the current line.
- **Collapsing a long line works from anywhere in it.** The `−` of a wrapped
  line stays at the top of the screen while the line crosses it, and a thin
  rail runs down the whole line: click the `−` or the rail to collapse the
  line, even from the middle of a huge one. The collapsed line stays on the
  screen (at its top if it started above) instead of jumping out of view. A
  click counts on release without dragging, so a text selection that ends at
  the edge collapses nothing.
- The `+N` of a long line is shortened from 10 000 (`12K`, `3.4M`) and always
  fits; the exact number of hidden characters is in its tooltip. The wrap
  toggle is drawn muted, so it no longer competes with the level colours.
- On a large (indexed) tab, where lines are not wrapped, `+N` and `Space`
  select the line and show its full text in the **Entry Details** panel
  instead of doing nothing.

### Removed
- The block schema editor (*Manage Field Schemas* with block cards and
  separators), schema presets in the INI file and the draft schema from a
  single line (**Suggest schema** and its **▾** list of fitting schemas): use
  **New ▾ → From Sample Lines**, *Find a Schema* or the schema picked when a
  log is opened.

### Fixed
- **Grey captions follow a theme change.** In a window left open while
  switching between the light and dark theme (for example *Find a Schema*),
  grey captions could keep the colour of the previous theme until the window
  was reopened.
- **Statistics no longer report pauses that are not there.** On a large
  log shown in file order whose timestamps go back and forth, *Statistics*
  measured a "Gap" between neighbouring lines, so a step back in time and the
  next step forward made a long pause out of a five-minute one. Pauses are now
  measured between moments that are neighbours in time, so the same file shows
  the same gaps below and above the large-file threshold. The first occurrence
  of a message template (its example and the jump to it) is now the earliest
  one in time as well.
- **Timeline and Statistics on a large file whose timestamps go back and
  forth.** A file opened alone above the index threshold (512 MB) is shown in
  file order, and the time scale used to run from its first to its last
  timestamp: records outside that span were squeezed into the edge bars, and
  **Whole Log** in *Time Filter* put the same partial span into From / To.
  The scale is now the real earliest and latest timestamp (kept by the index
  while it reads the file, so it costs nothing on the screen), and the same
  file below and above the threshold gives the same timeline and the same
  time range, rate and peak in statistics.
  The first and last time of a file in *Statistics* are its earliest and
  latest timestamps too. A time filter set far outside years 1–9999 no longer
  breaks the timeline scale.
- Standard input (`program | DendroLog -`): lines that arrived in one burst
  after which the program went quiet did not show up until it wrote more
  (or exited) — they waited in a write buffer of the spool file. They now
  reach the spool at once and show up with the tab's next refresh.
- File colours were missing (all grey) on a merged tab of large files.
- Lines over 10 000 hidden characters lost a few characters at the edge
  that `+N` did not count.
- A line with a very long word (a base64 blob, a dump without spaces) could
  freeze the window while it was drawn: highlighting looked for a URL from
  every letter of the word.
- On Windows, a second launch with files sometimes opened its own window with
  those files although the running window had already opened them too.
- Save View As started right after a quick export finished could run as a
  second export, and the first one never reported that it was done.

## [0.6.0] — 2026-11-19

**An investigation can be put aside and picked up again.** Bookmarks with
notes, a memory of every opened file, session files and the previous session
bring back where you were; Show in Full Log, the navigation history and marks
on the scrollbar make it quicker to move around a log. Logs in Windows-1251,
IBM866, KOI8-R and Windows-1252 are now shown with their real text. Before
updating, see *Changed*: `Ctrl+F2` now adds a bookmark, and file memory is on
by default.

### Added
- **Bookmarks with notes.** `Ctrl+F2` bookmarks the selected line (or use
  **Add Bookmark** in a line's context menu); a ribbon in the left margin marks
  it. `F2` / `Shift+F2` jump to the next / previous bookmark among the shown
  lines, continuing from the other end of the tab. The **Bookmarks** panel
  (`Ctrl+F11`, `View` menu) lists the bookmarks of the current tab with file,
  line, the start of the line's text and a note you can edit in place; click a
  bookmark to go to it, remove one with ✕ or all with **Clear All** (it asks
  first: bookmarks are kept between runs, see *File memory*). Bookmarks stay
  through filters (a bookmark on a hidden line is marked "hidden by filter"
  and leads to the nearest shown line), tail updates, a full reload of the
  file, the switch of a growing file to the large-file mode, an encoding
  change and merging tabs. If the file is rewritten and the line is gone, the
  bookmark stays in the panel with its text and note, marked "line not found",
  instead of moving to another line.
- **File memory.** A file opened again gets back its bookmarks with notes, row
  highlighters and position (the selected line at the same place on screen, or
  following the tail), auto-reload and an encoding chosen by hand — however it
  is opened: command line, drag and drop, Recent Files, Directory Scanner. Its
  filters are not applied by themselves: a bar above the log offers
  **Restore Filters** for one click. A file added to a tab as the second one
  gets only its bookmarks. A rotated, moved or unpacked-elsewhere file
  (`app.log` → `app.log.1`) finds its memory by its content; a rewritten file
  opens clean, its old bookmarks greyed out in the Bookmarks panel. The memory
  is written when a tab closes, on exit and 2 seconds after a bookmark edit,
  keeps up to 200 files (files with bookmarks are never dropped) and can be
  turned off or cleared in **Settings → General → File memory**. Two windows
  on the same file merge their bookmarks instead of wiping each other's.
- **Sessions.** **File → Save Session As…** writes the whole window to a
  `*.dlsession` file: every tab with its files (a merged tab keeps all of
  them), filters, row highlighters, bookmarks with notes, the selected line
  and its place on screen, auto-reload and a hand-picked encoding, plus the
  active tab, the field schema and the column selection. **File → Open
  Session…** (or a `.dlsession` passed on the command line, sent to the open
  window or dropped into it) adds the session's tabs next to the open ones.
  A session moved together with its logs to another folder or machine finds
  them by their path relative to the session file — also between Windows and
  Linux. Opening asks nothing: a missing file is skipped, a changed one opens
  clean with its bookmarks greyed out, and a status-bar link opens the
  **Session Report**, where **Locate File…** points a missing file at its new
  place (only the same file is accepted); saving the session again keeps a
  missing file with its path. The session's schema is selected if the schema
  folder has it, otherwise added as “(from session)”. Standard input is not
  saved.
- **Previous session and closed tabs.** On a normal exit the main window
  remembers its tabs (`last-session.json` in the settings folder; a window
  closed without tabs keeps the previous one). **Settings → General → Sessions
  → Restore the tabs of the previous session on startup** (off by default)
  reopens them at startup before the command-line files; when it is off, the
  start screen offers **Restore previous session**. Windows opened with
  `--new-instance` or reading stdin neither restore nor overwrite it.
  **`Ctrl+Shift+T`** (**File → Reopen Closed Tab**) brings back the last closed
  tabs (up to 10) at their place with files, filters, highlighters,
  bookmarks, position and encoding choice; missing or rewritten files are
  reported in the status bar.
- **Show in Full Log.** On a filtered tab, **View → Show in Full Log**, the
  line's context menu or **`Ctrl+Shift+L`** pauses the tab's level, time and
  text filters (row highlighters stay) and keeps the selected line selected at
  the same place on screen, so you can read what happened around it. A bar
  above the log says the filters are paused; **Return to Filtered View** (or
  the same command) brings back exactly the same filters — the line selected
  now stays put if it passes them, otherwise the line you left from is
  selected again at its old place, and `Alt+←` goes back near the context
  line. Changing a filter meanwhile ends the full log; **Reset Filters of This
  Tab** drops the paused filters. Each tab keeps its own state; sessions,
  closed tabs and file memory save the paused filters, not empty ones. After
  jumping to a bookmark hidden by the filters, Show in Full Log selects the
  bookmark itself.
- **Navigation history.** `Alt+←` (`View → Navigate Back`) returns to the
  place you jumped from — by Go to, the timeline, Statistics, a Search result,
  the quick search, next error, a bookmark or the "↓ N new lines" badge;
  `Alt+→` goes forward again, as in a browser. The mouse side buttons work too.
  A run of `F3` (or `F8`) presses without moving in between is one step back.
  Each tab keeps its own history of up to 100 places; it survives filters
  (a hidden place leads to the nearest shown line), tail updates, a reload of
  the same content and the switch to the large-file mode, skips places whose
  line is gone, and is dropped with the tab.
- **Marks on the scrollbar.** The vertical scrollbar of a log shows where the
  shown lines with errors (Error and Fatal) and warnings are, where the
  bookmarks are and, on the tab the Search panel searches, where its matches
  are — without scrolling. A level mark stands for the first line of an entry,
  the line `F8` goes to; a line on screen has its mark inside the scrollbar
  handle. Marks follow filters, tail updates, reloads, added files, window
  resizing and bookmark changes. They are computed in the background, so a
  huge or fast-growing log stays as responsive as before.
- **Logs not in UTF-8 are readable, and the encoding can be chosen by hand.**
  A log in Windows-1251, IBM866 (cp866), KOI8-R or Windows-1252 is now shown
  with its real text instead of `�`, and Cyrillic in it is found by quick
  find, Text Filters and the Search panel, case-insensitive too. This works the
  same for small files and for files above the large-file threshold, and a
  growing log keeps its encoding when it crosses the threshold. The encoding is
  detected by the file itself at its first non-ASCII line, wherever that is,
  also when it arrives as an appended tail. While a file has only a little
  non-ASCII text so far (a stray broken byte, a single word), the guess stays
  open: when more text further on or in the appended tail shows another
  encoding, the file is reread in it, keeping the selected line and its place
  on screen — a UTF-8 log that starts with one broken byte is not shown as
  garbage. Every file of a tab with several files keeps its own encoding.
  The **status bar** shows the encoding of the current line's file and where
  it comes from (auto, provisional, byte-order mark, manual); click it to
  choose UTF-8, Windows-1251, IBM866, KOI8-R or Windows-1252, or **Detect
  automatically** to go back to the detected one. A large file is not
  re-indexed for that, and the selected line, its place on screen, bookmarks
  and the navigation history stay. The choice is kept through reloads and
  merging tabs and is remembered with the file (see *File memory*).
  **Settings → General → Non-UTF-8 files** sets the fallback encoding (by
  default, by the system language). `--encoding <name>` (`cp1251`, `cp866`,
  `koi8-r`, …) opens the files of the command line or a piped stream in that
  encoding, also through an already open window; an unknown name is reported
  instead of being read as UTF-8. **Save View As** writes the text as shown,
  in UTF-8. The **Directory Scanner** content filter reads each file in the
  same encoding a tab would: Cyrillic in Windows-1251, IBM866, KOI8-R and any
  text in UTF-16 is found now (before, files were searched as UTF-8 only),
  with the same fallback encoding as tabs; changing it re-checks only the
  files that depend on it. Searching a directory of UTF-8 logs is no slower.

### Changed
- **Shortcuts.** **Show/Hide Directory Scanner panel** moved from `Ctrl+F2`
  to `Ctrl+F10`: `Ctrl+F2` now adds or removes a bookmark. New commands come
  with keys of their own — `F2` / `Shift+F2` (next / previous bookmark),
  `Ctrl+F11` (Bookmarks panel), `Ctrl+Shift+L` (Show in Full Log),
  `Ctrl+Shift+T` (Reopen Closed Tab), `Alt+←` / `Alt+→` (navigation
  history). A key you assigned yourself in Settings is never taken away: if
  it is the new default of another command, it stays with your command, and
  the new one has no key until you give it one in **Settings → Shortcuts**.
- **File memory is on by default.** The settings folder gets a `memory`
  folder with one small file per opened log: the log's path, its bookmarks
  with notes and the start of each bookmarked line's text, highlighters,
  filters and position. Turn it off or clear it in **Settings → General →
  File memory**; when it is off, nothing is read or written there.
- **Regular expressions understand letters and digits of any alphabet.**
  `\w`, `\b`, `\s` and classes like `[[:alpha:]]` now work on Cyrillic and
  other non-Latin text, whatever the file's encoding — `пользовател\w+` finds
  "пользователя", `\bошибка\b` finds the word. This applies everywhere a
  regex is typed: Text Filters, the Search panel, the toolbar find box and
  Find All, Row Highlighters, match highlighting and the Directory Scanner
  content filter, and they all agree. On plain English (ASCII) text queries
  find exactly what they found before, but `\d` now also accepts non-Latin
  digits (such as Arabic-Indic), accented Latin letters (`é`, `ü`) count as
  letters, so `\bcaf\b` no longer matches inside "café", and `\W`, `\D` no
  longer match non-Latin letters.
- Files below the large-file threshold load 5–9% faster.

### Fixed
- Timestamps before 1970 behave the same in large files as in small ones.
  Above the large-file threshold (and in tabs that crossed it) a record dated
  before 1 January 1970 — or one whose time zone puts it just before that
  moment — was treated as having no timestamp: it sorted to the end of a
  merged tab, disappeared under a time filter, was skipped by Go to Time and
  left out of the timeline and statistics. Such records now keep their time
  on both paths, and the timeline, statistics and Go to Time also handle
  them in small files. Dates from year 0001 to 9999 work.
- **Find shortcuts with the Find toolbar hidden.** Hiding the Find toolbar
  (right-click on the toolbar area) also switched off **F3**, **Shift+F3**,
  **Ctrl+Shift+F** and the **Alt+C / Alt+W / Alt+R** search toggles; they now
  work whatever toolbars are shown and bring the hidden Find toolbar back, and
  **Ctrl+F** does the same with the cursor in the search field.
- Files opened from the **Directory Scanner** now appear in **Recent Files**,
  like files opened any other way.
- When a growing log crosses the large-file threshold, the selected line and
  its place on screen (or, without a selection, the top of the view) are kept.
  Before, the selection was dropped and the view jumped to the top of the file.
- A tab with level, time or text filters that switches to the large-file mode
  (a growing file passing the threshold) keeps filtering the lines it reads
  again; before, every line was shown until the filter was applied again.
- A UTF-16 or UTF-32 file added to a tab with other files (or to a large-file
  tab) now says why it is not shown and what to do — open it in a tab of its
  own — instead of a bare "Failed to parse".
- A blank last line of a file is now shown in tabs below the large-file
  threshold, as it already was above it. Before, the line was dropped, and
  lines appended to the file after it got line numbers one too low. A lone
  carriage return inside a line is no longer removed from its text.
- An unfinished last line that ends with a carriage return (half of a
  `\r\n` not yet written) no longer shows the stray `\r` in large-file tabs:
  both modes show it the same way.
- **A file rewritten with the same length is reloaded.** When a log file was
  overwritten in place so that its size stayed the same (or grew) and its last
  bytes matched, but its beginning was different, the tab kept showing the old
  text — or appended the new tail to the old beginning. The tail update now
  also checks the start of the file and reloads such a file from scratch, on
  both the normal and the large-file mode, in merged tabs too. Bookmarks on
  rewritten lines show as "not found", the others stay on their lines. The
  check of an untouched file costs the same as before; the start is read only
  when the file's size or modification time has changed, or the file was
  modified in the last few seconds. An edit only in the
  middle of a file with the same length, start and end is still not noticed.
- **Status bar messages are no longer wiped by an unrelated timer.** Three
  seconds after a file finished loading, the status bar was reset to "Ready"
  whatever it showed then, so the result of **Save View As** (and other
  messages shown in those seconds) could disappear at once. Only the
  "Finished parsing" message itself is now cleared.
- **A window opened with `--new-instance` or reading stdin (`program |
  DendroLog -`) no longer takes the place of the single instance.** Before, if
  such a window was the first one, plain launches handed their files to it,
  and the previous session (`last-session.json`) was saved by no window. Now a
  plain launch next to it opens the main window, which takes the files of
  later launches and saves the session on exit. Two launches at the same moment
  no longer both become the main window.
- **A schema file the program cannot read is no longer deleted.** Any change
  to the list of field schemas (OK in the schema editor, opening a session
  that brings its own schema) removed every `*.json` in the `patterns` folder
  that did not load as a schema — a file broken by a manual edit, or a schema
  written by a newer version. Such files are now left as they are, and a new
  schema no longer takes over their file name.

## [0.5.0] — 2026-11-18

### Added
- **Go to Line / Time** (`Ctrl+G`, `View` menu): one box takes a line number
  of the file or a time (`10:02`, `10:02:03.250`, `2026-03-05 10:02`) and shows
  where the jump lands before you confirm. A line hidden by the filters leads
  to the nearest shown one; in a tab with several files you pick the file the
  line number belongs to.
- **Next / Previous Error** (`F8` / `Shift+F8`) and **Next / Previous
  Warning** (`F7` / `Shift+F7`), `View` menu: jump from the selected line to
  the nearest shown entry of level Error or Fatal (or Warn). A multi-line
  entry such as a stack trace counts once. Past the last one the jump
  continues from the other end of the tab and says so in the status bar.
  Lines hidden by filters are skipped. On a huge log the lookup runs in the
  background and reads no text from disk.
- **Whole word, regular expression and history in quick find.** Two toggles
  next to **Aa** in the toolbar find box: **ab** (`Alt+W`) finds the text only
  as a whole word, **.\*** (`Alt+R`) treats it as a regular expression with the
  same syntax as Text Filters; `Alt+C` toggles **Aa**. An invalid expression
  marks the box red and says where the error is. The toggles, **Aa** included,
  are remembered between runs, and **All** (`Ctrl+Shift+F`) carries them over
  to the Search panel. The down arrow in the find box (or the arrow at its
  right edge) lists the last 20 searches; picking one runs it again, and
  **Clear search history** forgets them.
- **↓ N new lines.** When the log grows while you read further up with Follow
  tail off, a badge at the bottom of the view counts the lines appended below
  the screen (only those the tab's filters show). Click it, or press `Alt+End`
  (`View → Go to New Lines`), to jump to the first new line; lines you scroll
  past drop out of the count, and the badge goes away at the bottom or when
  Follow tail is turned on.
- **Theme** in `Settings → Appearance`: **Same as system** (the default, follows
  the OS as before), **Light** or **Dark**. The choice applies at once to the
  whole window and is remembered.
- **Built-in field schemas** for common formats, in the list from the first
  start: Logback / Log4j, Spring Boot, nginx / Apache access (combined),
  nginx error, Syslog (RFC 3164), Syslog / journalctl (ISO timestamp),
  Serilog (console and file), Python logging (default and `basicConfig`).
  Stack traces stay inside their entry. They are ordinary schema files: an
  edited one is never overwritten, a deleted one does not come back, and a
  schema of yours with the same name is left alone; a new version updates
  only the built-in schemas you have not changed. Nothing is selected by
  default — the schema box now says `(none)` instead of showing the first
  schema while no schema is active.
- **Schema descriptions.** The field schema editor (`Tools → Field Schemas…`)
  has a Description line; the description is the tooltip of the schema in the
  editor's list and in the *Log Fields* schema box. Built-in schemas come with
  one.
- **A folder dropped on the window opens in the Directory Scanner**: the panel
  comes up and the scan starts. The same goes for a folder on the command line
  (`DendroLog C:\logs`) and one handed over to the already open window. Files
  dropped together with folders open as before; of several folders the first
  one is scanned.
- **Rotated logs show up in the Directory Scanner**: `app.log.1`,
  `app.log.10`, `app.log-20260101`, `app.log.2026-01-01` — a configured
  extension followed only by a rotation number or date. They sort right after
  the main file. Backups and editor files (`app.log.bak`, `app.log.swp`) and
  compressed rotations (`app.log.gz`) stay out.

### Changed
- **A line that opens with a timestamp starts a new entry, even without a
  level word.** Access logs (nginx / Apache), syslog and plain
  “timestamp message” logs used to become one huge entry without a field
  schema: every line after the first was glued to it as a continuation, so
  lines had no time of their own, the timeline was empty, the time filter and
  the merge by time did not work, and the Directory Scanner showed one entry.
  Now an entry starts at a line whose timestamp stands at the very start, right
  after a `[` at the start (`[2026-11-18 13:55:36] …`), or — for access logs —
  in brackets after the client address. A timestamp in the middle of a line or
  in an indented line (a JSON or SQL body, the text of an exception) still
  keeps the line inside its entry, and lines with a timestamp and a level word
  start an entry as before. Small and huge files and the Directory Scanner
  split entries the same way.
- **More timestamp forms are read: syslog, access logs and nginx error
  logs.** Lines with `Nov 18 13:55:36` (syslog, no year),
  `18/Nov/2026:13:55:36 +0000` (nginx / Apache access) and
  `2026/11/18 13:55:36` (nginx error) now get their moment: they merge by time
  with other files, and the time filter, the timeline, Go to Time and the
  Directory Scanner's From / To work for them. A syslog line takes the latest
  year that is not after the file's last change, so a file that runs over New
  Year reads correctly. The built-in Syslog (RFC 3164) and access schemas read
  their time field as a timestamp; if you have not edited them, they update by
  themselves. A time without a date (`[13:55:36 INF]`) is not read yet.
- **More level words are recognised.** `CRITICAL`, `CRIT`, `SEVERE`, `EMERG`
  and `FTL` count as Fatal; `ERR` as Error; `WRN` as Warn;
  `INF` and `NOTICE` as Info; `DBG` as Debug; `VERBOSE` and `VRB` as Trace.
  Lines with these words used to have no level: they were not coloured, the
  level buttons, `F7` / `F8` and the error counters ignored them, and without
  a field schema they were glued to the previous entry. The **Level** block of
  a field schema accepts the same words. The full table is in Quick Help
  (`F1`), “Which word means which level”.
- A jump — a click on the timeline, a jump from Statistics, a result picked in
  the Search panel, a quick-search match (`F3`) — now selects the line and
  switches Follow tail off, as Go to Line / Time does, so the next appended
  lines no longer pull the view back to the end of the log.
- Quick search (`F3` / `Shift+F3`) starts from the line you selected. When a
  filter hides that line, the search continues from its place instead of from
  the top of the log, also when the filter is applied while a search is
  running; a line that only got keyboard focus is no longer taken for the
  selected one.

### Fixed
- **The Directory Scanner counts entries, not lines.** A stack trace or any
  other multi-line message used to add one entry per line; now the Entries
  column equals the number of entries of the opened tab, and W/E/F and the
  From / To span agree with it: a level word in a continuation line (a stack
  trace, a dumped message) no longer adds to the counters. Lines in a CRLF
  file are split the same way. The appended part of a **UTF-16** log is read
  correctly (it was decoded as UTF-8 and lost its counts), and a log whose
  last line was still being written no longer gains an extra entry when the
  line is finished.
- **UTF-16 logs that grow.** Lines appended to an open UTF-16 file (and
  UTF-32) used to show as garbage: the new part was read as UTF-8. It is now
  read in the file's encoding, a line written in several parts stays one
  line, and a line continuing a multi-line entry stays in that entry. A UTF-16
  file larger than the indexed-backend threshold is no longer read again from
  the start on every auto-reload tick and every `F5`; only the appended part
  is read.
- **Switching between the light and dark theme repaints everything.** Rule
  and marker cards in Text Filters, Search and Row Highlighters, the header
  cards of Entry Details and the Directory Scanner kept the colours of the
  theme the window was opened in — white boxes and black labels on a dark
  window, or the reverse — until a restart, and lines of an open log kept the
  previous theme's text colour. The same happened when the OS theme changed
  while DendroLog was running. The section toggles of Entry Details, the muted
  captions, the Statistics panel, the scanner's refresh icon and the
  "not found" tint of the quick-search box now follow the theme as well. The
  dark theme looks the same after a switch from light as on a start under a
  dark OS.
- A jump to a line near the end of a growing log (Go to, timeline, Search,
  quick search, `F8`) no longer slides to the tail on the next appended lines
  when Follow tail is off. The view follows the tail again once you scroll
  down to it yourself or switch Follow tail on.
- A jump or a filter applied right after a tab was shown or the window was
  resized no longer loses the scroll position: the view used to return to
  where it stood at the moment of the resize, leaving the selected line off
  screen.
- Saving a schema in the editor no longer drops its description and the keys
  of the schema file DendroLog does not know (also on import and export).
  Editing or renaming a schema saves it to the same file, so an edited or
  renamed built-in schema no longer looks deleted; changing only its
  description keeps it eligible for updates by a new version.
- A piped stream (`program | DendroLog -`) no longer leaves a dead entry in
  **Recent Files**: its temporary file is gone once the window closes. Such
  entries left by earlier versions are dropped on start. The **Open** dialog no
  longer starts in the temporary folder after a piped stream either.
- A relative path passed on the command line while a window is already open
  is resolved against the folder the command was run in, not the folder of
  the open window.

## [0.4.0] — 2026-09-28

### Added
- A start screen replaces the empty frame while no tab is open: buttons to open
  files or scan a folder, a drop hint and the recent files as links.
- The log's context menu acts on selected text: **Find**, **Show Only Lines
  with…**, **Hide Lines with…** and **Highlight Lines with…**. Filters narrow
  what the tab shows now; rules the Text Filters panel holds but has not
  applied to the tab are neither applied nor overwritten.
- **Use as Time Filter Start / End** works without selecting a timestamp: it
  takes the time of the line under the cursor.
- Font size from the keyboard and mouse: `Ctrl` + wheel over the log,
  `Ctrl++`, `Ctrl+-`, and `Ctrl+0` for the default size (`View` menu).
- Quick search can match case (**Aa** next to the search box).
- **Find All**: the **All** button next to the toolbar find box
  (`Ctrl+Shift+F`) and **Find All “…”** in the log's context menu list every
  line with the text in the Search panel.
- Menu commands and shortcuts: **Close Tab** (`Ctrl+W`), **Exit** (`Ctrl+Q`),
  **Scan Directory…**, **Auto-reload This Tab** (`Ctrl+Shift+F5`), **Follow
  Tail** in the View menu, **Show All Levels** (`Alt+0`), **Reset Filters of
  This Tab** (`Ctrl+Shift+R`), **Field Schemas…**, and `Alt+1…Alt+6` for the
  level buttons. All of them are configurable in Settings → Shortcuts.
- **Whole Log** in the Time Range Filter panel, which also shows the time span
  of the log and whether the filter is on.
- Recent files keep 10 entries and can be cleared.

### Changed
- Text Filters is split in two panels instead of one panel with a
  "Non-destructive search" switch that was easy to miss: **Text Filters** hides
  the lines that do not match (Apply / Reset), **Search** finds lines and lists
  them while the log stays complete (Search / Clear). Each panel says in one
  line what it does and keeps its own profiles; both can be used together, and
  each one's Highlight colours its matches in the log. Rules saved by the
  previous version are available in both panels.
- The Search panel holds the query and the results together (the former Search
  Results panel): rules on the left and results on the right when docked at the
  bottom or floating, stacked when docked at a side. It takes the place of the
  Search Results panel in a saved layout, and tells how to start a search when
  none is running.
- A denser, uniform layout: one set of margins and spacings for the whole
  window instead of Fusion's roomy defaults. The log reaches the toolbar and
  the panels (the gap to a docked panel went from ~15 to 4 px), toolbars are
  27 px high instead of 35 with 16 px icons, tabs are lower, text buttons are
  as wide as their text rather than at least 80 px, and panels, cards,
  Statistics, Entry Details and the dialogs use the same tighter spacing.
- The toolbars are regrouped: open, reload, auto-reload, follow tail and word
  wrap; find; log levels; filter indicators. They now fit into one row of a
  default-sized window instead of pushing the filter indicators behind `»`.
  Buttons show icons and their tooltips show the current shortcut.
- Level buttons carry the level's colour, and a pressed one looks like a
  coloured chip, readable in the dark theme too.
- Auto-reload has its own toolbar toggle (right-clicking Reload still works),
  and tabs with auto-reload on are marked with an icon.
- The Time Range Filter fields start at the time span of the active tab's log
  instead of "yesterday–today", show seconds and milliseconds, and a bound left
  at the edge of the log stays open, so a growing log keeps showing new lines.
- The status bar says "Line 12 of 5 000 (filtered from 116 384)" with digit
  grouping, and "No lines match the filters" when everything is hidden.
- A tab with several files is named after the first one ("app.log +2").
- Long lists in the Text Filters, Row Highlighters and Log Fields panels scroll
  instead of stretching the panel past the window. A new rule or marker is
  scrolled into view with the cursor in its text field.
- Row Highlighters uses the same header as Text Filters and explains itself
  while empty; Log Fields puts the schema choice at the top.
- A not-found quick search turns the search box red.
- Settings: the Font and View tabs are merged into **Appearance**; the dialog
  is larger; shortcuts can be cleared with a button in the field, and a
  combination assigned to two commands is marked and must be resolved before
  OK.

### Fixed
- The Help tab of the field schema editor showed garbled characters (`â€”`)
  instead of dashes and symbols.
- Settings (`Ctrl+,`) had no shortcut on Windows although the help listed one.
- A level button click filtered the tab twice, and switching between tabs with
  different level filters filtered the shown tab again — on a large indexed log
  each of these is a full background pass.
- Applying a time range whose From is later than To silently removed the time
  filter; now nothing changes and the panel explains why.
- Search Results now searches every visible row of large indexed documents,
  including matches beyond the former 200,000-row input limit. Search runs in
  the background, keeps text on disk, and reports progress and the search scope.
  Replacing a query, clearing results or switching tabs discards stale results.
- Save View As protects open log files by filesystem identity, including
  differently cased paths, symbolic links, Windows shortcuts and hard links.
  The destination is checked again before publishing the export.
- Save View As writes to a temporary file and only replaces the destination
  after successful completion. Write and commit failures are reported instead
  of displaying a misleading success message; failed exports preserve an
  existing destination.
- Changing the field schema or turning field extraction off while a large tab
  was still filtering in the background could crash the application.
- Filtering, statistics or the timeline running while a new field schema is
  being applied in the background could read fields in the middle of being
  rewritten. New fields are now computed aside and put in place at once;
  cancelling a schema switch (for example, by picking another schema) no
  longer leaves the entries half in the old schema and half in the new one.
- Search Results over a large indexed log honours the text cache budget from
  Settings instead of always using 256 MB.
- File system errors in Save View As are shown in the system language instead
  of garbled characters on non-English Windows.
- Timestamps with an explicit time zone are read as the moment they denote:
  `Z`, `+02:00`, `+0200` or `+02` right after the time, and `+02:00`, `+0200`,
  `UTC` or `GMT` after a space. The zone used to be ignored and the time taken
  as local, which misordered merged files from different zones and shifted the
  time filter and the timeline. Timestamps without a zone are still local time.
- Fractional seconds are read as fractions: `,7` is 700 ms, not 7 ms.
  Timestamps with microseconds or nanoseconds are recognised (lines with more
  than three fraction digits used to get no timestamp at all), and
  `dd.MM.yyyy` / `dd/MM/yyyy` timestamps keep their fraction and zone too.
- A schema Timestamp field now includes a zone glued to the time, so lines
  such as `2026-09-20T10:00:00Z INFO …` match the schema.
- Search Results keeps up with a growing log: appended lines are searched as
  they arrive and added to the results, instead of every appended batch
  starting the whole search over — on a large growing log the panel could stay
  "Searching" forever. A line that was still being written is checked again
  once it is complete. Changing the Log Fields selection updates the results
  panel at once.
- Lines appended to a merged indexed tab without filters are inserted in
  place instead of resetting the view on every batch, so the selection and
  scroll position survive a growing log.
- Quick search (`F3` / `Shift+F3`) runs in the background: the window no longer
  freezes while a huge log without matches is read from disk. A long search
  shows its progress in the status bar, `Esc` in the search box cancels it, and
  a term that is not found is reported there.
- Save View As writes in the background: the window no longer freezes while a
  large view is saved. The status bar shows the progress, **Cancel Save** stops
  the export and keeps an existing destination file as it was, and the saved
  rows are the view as it was when saving started.
- With word wrap on, Down, PageDown and End keep the current line on screen,
  and the last line can be scrolled into view: the view no longer positions
  itself by estimated line heights that change once the lines are drawn.
- A text filter rule bound to a Log Fields column that is not in the current
  schema no longer silently searches the whole row: it is ignored, does not
  highlight, and its card explains why. With Filter blocks off, a card bound to
  a column notes that it searches the entire row.
- A log that grows while open (below the indexed threshold) now reads its tail
  like a large one: a multi-line record written in parts stays one record, so
  its continuation lines keep the record's level and time and Entry Details
  shows it whole; line numbers continue instead of restarting at 1 for every
  appended batch; a line the writer has not finished yet is replaced by its full
  text once completed instead of being split in two; blank appended lines are
  kept; and lines written while the log was being read are neither skipped nor
  read twice.
- Adding a second file to a tab with a large log whose lines are not in time
  order is much faster: the first file is reordered record by record from a
  lock-free snapshot of its index instead of comparing every pair of lines
  under the index lock.
- Lines appended to a large (indexed) log no longer show up empty when the end
  of the file had already been displayed: the cached last block of the file is
  read again once the file grows.

## [0.3.0] — 2026-09-19

### Added
- Directory Scanner: a **⟳ refresh button** that re-reads the scanned directory
  without rescanning it from scratch — only new and modified files are analysed
  again, a log that merely grew is read from where the last scan stopped, and
  deleted files leave the tree.
- Directory Scanner: **three refresh modes** on that button's context menu —
  *manual* (the button lights up when the directory changed on disk),
  *automatic* (a file-system watcher plus a configurable period; deferred while
  the panel is hidden) and *off*. The choice persists between sessions.

### Changed
- Directory Scanner sorts file and directory names **case-insensitively** and
  naturally, so `Alpha.log` no longer jumps above every lower-case name and
  `log2` sorts before `log10`.
- Directory Scanner content filter: files are read in chunks instead of line by
  line, on a dedicated I/O thread pool that no longer queues behind the file
  statistics analysis. Progress is now measured **in bytes**, so the bar tracks
  the real work rather than jumping when a file finishes, and cancellation takes
  effect mid-file.
- Directory Scanner content filter skips files the date filter already rejects
  and caches per-file verdicts, so re-applying the same query — or applying it
  again after a refresh — only reads what actually changed.
- Associated `.log` files now show their own document icon — a sheet of paper
  badged with the ring emblem — instead of the application icon, so log files
  are no longer indistinguishable from the DendroLog shortcut in Explorer.

### Fixed
- The generated `.ico` files again contain the 20 and 40 px images (the shell
  sizes used at 125 % display scaling); the ICO writer had been silently
  dropping them.
- Large logs (above the indexed-store threshold, 512 MB by default):
  **Find Previous** no longer re-reads up to 8 MB of the file for every line it
  steps back over, so searching backwards is as fast as searching forwards.
- Large logs: a tab that received several files at once — opening them
  together, merging tabs, or adding a large file to a tab that already had
  files — **showed no lines at all**. It now shows every file merged by time.
- Large logs: a tab merging several files is now **ordered correctly by time**
  even when a file starts with a header without timestamps or has lines out of
  time order; lines used to land in arbitrary places.
- Large logs whose lines are not in time order: after a filter change the view
  now finds the right row for the previously selected entry instead of losing it
  or landing on a neighbouring row.
- **Filtering no longer throws the view back to the top of the file.** When a
  filter hid the selected entry and the window then regained focus — Alt+Tab, a
  closed dialog, focus returning from a panel — Qt quietly made a row near the
  top of the list current without selecting it, and the view mistook that for
  your choice: the next filter change restored *that* row and scrolled to it.
  The same happened when you scrolled through a log without selecting anything
  at all. The view now ignores a current row it did not get from you, so your
  entry (or, with nothing selected, your scroll position) survives filtering.
- Switching which Log Fields columns are shown keeps the viewport where it was
  instead of scrolling to a row you never selected.
- The first keyboard move in a freshly opened log starts at the first line
  rather than skipping to the second.

## [0.2.0] — 2026-07-17

### Added
- Large-file support: an indexed log store keeps multi-gigabyte logs on disk
  (~10 bytes of RAM per line) while scrolling, filtering and search stay
  responsive.
- Entry Details panel is now configurable and stateful: choose which sections
  to show (Header / Fields / Message / JSON); the choice persists.
- `project_configure.bat` auto-detects the installed Qt (override with
  `QT_PATH`).
- README: screenshot, directory scanner and large-file documentation.

### Changed
- Improved Log Fields parsing and reworked the schema editor.
- Double-click selection no longer treats quoted strings as a single token.

### Fixed
- Keyboard-navigation selection in the log list.

## [0.1.0] — 2026-07-10

First public release under the new name **DendroLog** (previously an unnamed
"log viewer").

### Added
- Multi-file tabs merged by timestamp, directory scanner, recent files.
- Field schemas with auto-detection and Grok import; per-field filters.
- Include/Exclude filter builder, log-level and time-range filters.
- Row highlighters, timeline histogram, statistics and entry-details panels.
- Non-destructive search results panel; syntax highlighting; smart selection.
- Live reload (manual and per-tab auto-reload); Save View As.
- Light/dark OS theme, configurable shortcuts, EN/RU built-in help.
- Application icon, Help menu with About dialog and update check.
- Single-instance mode: opening a file re-uses the running window
  (`--new-instance` opts out); drag & drop files onto the window.
- Portable mode (`portable` marker next to the exe); settings otherwise live
  in the user profile and migrate automatically from old `LogViewer.ini`.
- Windows installer (Inno Setup), portable ZIP and Linux AppImage built by CI.
