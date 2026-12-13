# RichEditor User Manual (English)

RichEditor is a lightweight, accessible Win32 text editor for plain text. It is designed to stay fast, keep the interface predictable, and let power features live in external tools (filters and templates). The editor is DPI-aware (Per-Monitor V2) and renders sharply on high-DPI displays, including multi-monitor setups with mixed scaling. If you read this manual once, you will likely discover features that are intentionally hidden from the surface UI.

## Quick Start

Open and save like any classic editor: `File -> Open` (`Ctrl+O`) and `Ctrl+S`. Use `File -> Open Location` (`Ctrl+L`) to type a file or folder path directly — if you type a folder, the Open dialog appears preset to it; if the path does not exist, a warning appears and you can correct the path in the dialog. Use `File -> Reload` (`Ctrl+R`) to discard unsaved changes and re-read the current file from disk; the caret is restored to the same line and column whenever possible, even if the file changed underneath you. Toggle word wrap with `View -> Word Wrap` (`Ctrl+W`). Find, Replace, and Go to Line live under `Search` (`Ctrl+F`, `Ctrl+H`, `Ctrl+G`).

## UI Basics and Status Bar

### Title Bar Indicators

RichEditor is very explicit about state. The title bar uses:

- `*` for unsaved changes
- `[Read-Only]` when editing is blocked
- `[Resumed]` when a document was recovered after shutdown
- `[Interactive Mode]` while a REPL filter is running

### Status Bar

The status bar is built for accessibility and precision. It shows the cursor **position** (tab-aware), the **character** under the caret, and the **currently selected filter**. If the file is stored in anything other than plain UTF-8, the **encoding** follows the character, for example `Windows-1250`. Likewise, `LF` (Unix) or `CR` (old Mac) appears if the file does not have Windows line endings.

When word wrap is ON, the position shows **visual** and **physical** values (soft-wrap vs. real line breaks). This is important for screen readers and for exact column work.

Advanced: the character field includes Unicode codes, control characters, surrogate pairs, and EOF. This makes the editor useful for inspecting files that contain invisible characters.

## Editing

Undo/Redo labels describe the last action (Typing, Paste, Replace All, etc.). Insert/Overtype mode toggles with the **Insert** key. `F5` inserts a time/date string based on your configuration.

To select a block without holding Shift, press `F8` (**Edit → Selection Mark**) where the block starts, move to where it ends by any means, such as the arrows, Find or Go to Line, and press `F8` again. The text between the two places is selected, in either direction, and the caret stays where you are. The mark is invisible: while it is set, the status bar shows "Mark". Screen readers read the selection made by the second F8; the first one is silent, so check the status bar if you are unsure whether a mark is set.

- The mark stays with its text while you edit, also with Replace All, autocorrection tables and Undo. If the text around the mark is replaced, for example by a filter, the mark moves to the start of the new text; so does undoing a Replace All or an autocorrection table used before the mark was set.
- Pressing `F8` again at the mark itself cancels it. Opening a file or creating a new document also cancels it.

New files are saved as UTF‑8 without BOM, with Windows line endings (CRLF). An existing file keeps the encoding and the line endings it was opened with, also for lines you add. If a file mixes several kinds of line endings, all of them are saved as the most common one. RichEditor recognises UTF‑8 (with or without BOM) and UTF‑16 with BOM; any other file is read in the 8-bit encoding of your Windows, for example Windows‑1250 in Czech or Windows‑1252 in English. A file that contains only plain English letters counts as UTF‑8.

If you type a character that the encoding of the file cannot store, such as an emoji in a Windows‑1250 file, saving asks whether to convert the file to UTF‑8. Until you decide, autosave is paused for that file and a message tells you so once.

A file that is not really text, for example one containing zero bytes, opens read-only with a warning, because RichEditor could not save it back complete. Read-only mode cannot be switched off for it. Zero bytes appear as the symbol `␀`.

While saving, the new text is first written to a temporary file in the same folder and then swapped with the original. If the disk is full or the computer stops during a save, the original stays complete. Where such a swap is not possible (for example files inside WSL, symbolic links and hard links), the file is written directly: a full disk still does no harm, but an interruption at that moment can damage the file. If you ever find a file whose name ends in `.tmp` with `.~` before it next to your document, it was left by an interrupted save and may contain the newest text.

If saving fails because the target path requires administrator access, the editor prompts you to retry with elevated permissions. A UAC dialog will appear; if you approve, the file is saved using a temporary staging copy. This applies to both Save (`Ctrl+S`) and Save As.

Advanced: `SelectAfterPaste=1` selects pasted text automatically. Typing replaces the selection; this is a power feature, not a default.

## Word Wrap and Positions

Word wrap changes only how lines are **displayed**, not how they are saved.

- **Wrap ON**: lines wrap to the window width.
- **Wrap OFF**: long lines stay on one physical line.

Note: With Word Wrap off, RichEdit 8+ may still visually segment long lines around ~1000 characters without inserting line breaks. This matches Windows 11 Notepad behavior and is a display-only effect.

## Find and Replace

Find and Replace behave like classic editors (`Ctrl+F`, `Ctrl+H`, `F3`, `Shift+F3`). History is saved only when you perform Find/Replace/Replace All.

Go to Line (`Ctrl+G`) jumps to a specific line number and scrolls it into view.
Line counting follows Word Wrap mode: visual lines when wrap is ON, physical lines when wrap is OFF.

Advanced:
- Escape sequences: `\n`, `\r`, `\t`, `\\`, `\xNN`, `\uNNNN`. Any `\X` with an unrecognised `X` emits `X` (backslash dropped).
- Replace placeholders: `%0` inserts matched text, `%%` inserts a literal `%`
- Replace All can be fully undone.

## Autosave and Session Resume

Autosave runs on a timer (default: 1 minute) and when you switch to another application. Untitled files are not autosaved by default.

If Windows shuts down or restarts, RichEditor saves unsaved work to a recovery file and restores it on the next launch. Recovered files show `[Resumed]` in the title bar.

If the recovery file cannot be reached at startup (for example, if the editor is a portable app that was last used on a different machine, or the file is on an unplugged drive), RichEditor shows its full path and asks whether to try again at the next start. Answer No to stop looking for it; the file itself is not deleted. Once the location is accessible, you can also use **File → Open Resume File** to open it manually.

If the recovery file was deleted while its folder is still there, there is nothing left to recover: RichEditor shows its full path once and stops looking for it.

**File → Open Resume File** lists all recovery files found in the recovery folder. Selecting one opens it with the same `[Resumed]` state as automatic recovery — `Ctrl+S` opens a Save As dialog since the original path is not known for files opened this way. The **Delete all resume files** entry at the bottom of the submenu permanently removes all files in the recovery folder.

Advanced: `AutoSaveUntitledOnClose=1` saves untitled work on close without prompting.

## Reload

`File -> Reload` (`Ctrl+R`) re-reads the current file from disk, discarding unsaved changes. If there are unsaved changes, a confirmation is shown first. The caret is restored to the same line and column afterward whenever possible, even if the file's content changed — RichEditor searches for the surrounding text near the old position (and, if needed, anywhere in the document) rather than relying on a raw character count that could now point somewhere else entirely. A brief `[Reloaded]` message flashes in the status bar when done.

Reload is unavailable only for a document that has never been saved and has no recovery snapshot to fall back on.

For a document recovered from a previous session (`[Resumed]` in the title), Reload behaves differently on purpose: it re-reads the *recovery snapshot itself*, not the original file at its saved location. This discards only the edits made since recovery, reverting to the state RichEditor recovered — it does not touch the original file and the document remains marked `[Resumed]` afterward. This always asks for confirmation, even if the document currently shows no unsaved changes, since autosave can save a resumed document's content to its original location while intentionally keeping the recovery state active — reloading in that state could otherwise silently revert to an older snapshot. To load the clean, pre-crash version of the original file instead, use `File -> Open` on that path directly.

## Read-Only Mode

Read-only mode prevents edits but still allows viewing and navigation. You can open files, use Save As, copy and select text, run Find, and use non-destructive filters.

## Filters (External Tools)

Filters run external commands on selected text (or the current line if nothing is selected). They can insert output, display it, copy it to the clipboard, or run for side effects only. This lets you build features without bloating the editor itself. Interactive (REPL, Read‑Eval‑Print Loop) filters exist for advanced use and are described in the INI section.

Examples include Uppercase/Lowercase, Sort Lines, Line Count, and Word Count. These are meant as starting points; the rest is for you to explore in the menus.

The built-in **Smart Continue** filter (`Ctrl+Enter` with that filter selected) appends a new line below the current one. It detects what kind of line you are on and continues accordingly: unordered bullets (`-`, `+`, `*`) repeat the same bullet; ordered numeric lists (`1.` / `1)`) increment the number; ordered letter lists (`a)` / `A)`) advance to the next letter (with carry: `z`→`aa`, `Z`→`AA`); any other line copies the leading indent only. If you have an existing `RichEditor.ini` with the old Auto Indent filter in `[Filter8]`, replace its `Command=`, `Name=`, and description lines with the new Smart Continue defaults.

Advanced: filters and categories are defined in `RichEditor.ini`. Categories are user-defined and can be renamed or replaced. You can also control whether a filter appears in the context menu.

The `Command` field accepts a `script:` prefix to run a JScript expression in-process (no external process spawned). The special variable `INPUT` holds the selected text. Example: `script:INPUT.toLocaleUpperCase()`. This correctly handles all Unicode characters including diacritics. JScript reference: https://learn.microsoft.com/en-us/previous-versions//hbxc2t98(v=vs.85)

Three things to keep in mind when writing `script:` expressions:

- The value after `script:` must be a single expression — bare statements such as `var x = 1` are not valid at the top level; for multi-step logic, use an IIFE that returns its result: `(function(){var n=INPUT.length;return String(n)})()`.
- If the expression evaluates to `undefined`, `null`, or an empty string, the filter silently produces no output and no error — wrapping the result in `String(…)` is a safe habit.
- A semicolon preceded by a space or tab anywhere in `Command=` is treated as the start of an INI comment and silently drops everything after it, so keep semicolons tight against their preceding token: write `return x})()` not `return x })()`.

## Templates

Templates insert snippets with variables. You can insert them from `Tools -> Insert Template` or with the template picker (`Ctrl+Shift+T`).

Both the menu and the picker offer the templates that belong to the type of the current file, and their shortcuts work only there. For the occasional exception, for example a Markdown table in an SQL file, the last item `All Templates` holds the templates of every file type, grouped by type.

`File -> New` creates an empty document of a chosen file type, so that its templates and its extension for saving are ready at once.

### File Types

A file type has a name and one or more extensions. The type of the open document decides which templates and shortcuts are offered, and every type appears in the Open and Save As dialogs. Markdown (`md`, `markdown`), Text (`txt`) and HTML (`html`, `htm`) are built in.

**How a template finds its file type.** A template does not name its type. It names an extension with `FileExtension`, and belongs to the file type that has this extension. A template without `FileExtension` belongs to no type and works in every file.

Advanced: the following example in `RichEditor.ini` follows one template to the documents where it can be used.

```ini
[Template1]
Name=Table
FileExtension=md
Template=| Column | Column |\n|---|---|\n| %cursor% | |
Shortcut=Ctrl+Shift+B

[FileType1]
Name=SQL
Extensions=sql,ddl
UseTemplatesFrom=Markdown
```

1. `FileExtension=md` makes the Table template belong to the built-in Markdown type, because that type has the extension `md`. The template is therefore offered in every `.md` and `.markdown` file.
2. `[FileType1]` defines a new type, SQL, for `.sql` and `.ddl` files.
3. `UseTemplatesFrom=Markdown` lets SQL files also use the Markdown templates. In an `.sql` file, the Table template is offered under a Markdown submenu, and `Ctrl+Shift+B` inserts it.
4. In any other file, such as `.txt`, the Table template is only under `All Templates`, and `Ctrl+Shift+B` does nothing.

The keys of a file type:

- `Name` (required): the name used in menus, in dialogs and in `UseTemplatesFrom`. `Name.cs` and similar keys translate it.
- `Extensions`: a comma list; the first one is used when saving a new document of this type.
- `UseTemplatesFrom` (optional): a comma list of other types whose templates, including their shortcuts, are offered too. The type's own templates always belong to it.

More rules:

- When several templates have the same shortcut, the one of the document's own type wins, then the borrowed types in the order listed, then templates for every file.
- A template may use `F8`. Where it applies, F8 inserts it, and **Edit → Selection Mark** sets the mark instead; while a mark is set, F8 completes the selection. In other documents F8 is the selection mark.
- A definition with the name of a built-in type replaces it, for example to add extensions to Markdown.
- An extension that no type has still works as a type of its own. If all its templates share one `Category`, that becomes the type's name; otherwise the extension does, for example `.rst`.
- `Category` only groups templates within their type. A category that only repeats the name of its type is not shown.
- Mistakes, such as an unknown name in `UseTemplatesFrom` or an extension in two types, are reported in the output pane.

### Template Variables

Templates support these variables:

- `%cursor%` — cursor position after insertion
- `%selection%` — current selection
- `%clipboard%` — clipboard text
- `%date%`, `%time%` — configurable formats
- `%shortdate%`, `%longdate%`, `%yearmonth%`, `%monthday%`
- `%shorttime%`, `%longtime%`

Advanced: templates are editable in `RichEditor.ini`. You can localize template names and descriptions using `Name.xx` and `Description.xx` keys (for example, `Name.cs`). Unknown variables are preserved as literals.

## Addons (Filter and Template Packs)

You can extend RichEditor by placing addon packs in an `addons` folder next to the executable. Each addon is a subdirectory containing `filters.ini`, `templates.ini`, and/or `autocorrections.ini`.

Example layout:

```
RichEditor.exe
addons/
  my-tools/
    filters.ini
    tools/
      myfilter.exe
  snippets/
    templates.ini
  my-corrections/
    autocorrections.ini
```

- Addon INI files use the same `[Filter1]`/`[Template1]` section format as the main `RichEditor.ini`. The `Count=` key is optional; if omitted, sections are probed sequentially.
- A `templates.ini` may also define file types with `[FileType1]` sections. A type defined in `RichEditor.ini` wins over an addon's type of the same name.
- Addon directories are loaded alphabetically by name.
- If an addon defines a filter or template with the same `Name=` as an existing one, the addon version overwrites it (last loaded wins). The override is logged to the output pane.
- Filter commands from addons are executed with their addon directory as the working directory, so relative paths to bundled tools work.
- Use `Tools -> Reload Addons` to reload all addons without restarting.

## Autocorrection Tables

Autocorrection tables define search → replace pairs that can be applied while you type, to incoming REPL output, or manually via the menu.

**Manual use:** `Tools → Apply Autocorrections → _Table name_` applies the selected table to the current selection, or to the whole document if nothing is selected. The operation is undoable. The submenu is greyed out when no tables are loaded or when the editor is in read-only mode.

**Typing:** Tables marked `typing` in `[AutocorrectionSettings]` are checked after every keystroke. The characters immediately before the caret are tested against each entry (longest search string first); the first match is replaced in place as a single undoable action.

**Search key flags:** Prefix a search key with `~` for case-insensitive matching, `<` for whole-word matching, or both (e.g. `~<colour`). A leading `\~` or `\<` is treated as a literal character.

**Cursor placement (`\c`):** Place `\c` anywhere in a replace string to mark where the caret should land after the replacement. Everything before `\c` is inserted to the left of the cursor; everything after is inserted to the right. Example: `(=(\c)` types `(` and produces `()` with the cursor between the parentheses.

**Important — escape `[` and `<` at the start of a search key.** A line beginning with `[` is treated as an INI section header and silently terminates the table, causing all entries that follow it to be ignored. A leading `<` is consumed as the whole-word flag. Both must be escaped with a backslash: `\[=[\c]` and `\<=<h1>\c</h1>`. The `(` character does not need escaping, which can give a false sense of security before you add the `[` entry.

**Smart-pair helpers:** When a replace string contains `\c` and its closing part is a single character, two extra helpers activate automatically (controlled by `SmartPairAssist=1` in `[Settings]`, which is the default):
- Typing that closing character when the caret is already immediately before it skips over it instead of inserting a duplicate.
- Pressing Backspace immediately after the pair was inserted deletes both characters together.

Set `SmartPairAssist=0` to disable both helpers without affecting `\c` cursor placement itself.

**Sound feedback:** You can optionally play a WAV file whenever a typing autocorrection fires. Set `AutocorrectionSound=<path>` in `[Settings]` — relative paths resolve from the `RichEditor.exe` directory. Leave it empty (the default) for no sound.

**REPL output:** Tables marked `repl` are applied to each chunk of text received from the REPL process, before ANSI colour codes are stripped.

Tables are defined in `autocorrections.ini` files inside addon packs, or directly in `RichEditor.ini`. Activation is controlled by `[AutocorrectionSettings]` in the main `RichEditor.ini` (never in addon files). See `docs/autocorrection_tables.md` for the full INI reference.

## URL Handling

URLs are detected automatically. Press Enter on a URL to open it, or right-click to open/copy. If cursor movement feels slow on a very large file, set `DetectURLs=0` in `[Settings]` and restart.

## Configuration (INI)

On first run, RichEditor creates `RichEditor.ini` next to the executable. The file is self‑documenting with comments, and you can safely edit it while the app is closed. Lines starting with `;` or `#` are treated as comments. If you remove the comments and want them back, delete the INI file and let RichEditor recreate it.

Below is a complete, structured overview of all INI sections and keys currently used by the editor. Defaults shown here match the autogenerated INI.

### [Settings]

Editor behavior and defaults.

- `WordWrap` (default `1`): 1 = wrap enabled, 0 = disabled; controls whether long lines wrap to the window width.
- `AutosaveEnabled` (default `1`): master autosave switch.
- `AutosaveIntervalMinutes` (default `1`): autosave interval; 0 disables timer autosave even if enabled.
- `AutosaveOnFocusLoss` (default `1`): autosave when switching to another app.
- `ShowMenuDescriptions` (default `1`): show filter descriptions in menus (accessibility).
- `SelectAfterPaste` (default `0`): select pasted text automatically.
- `AutoSaveUntitledOnClose` (default `0`): save untitled work on close without prompting.
- `AutoSaveTempDir` (default empty): custom folder for recovery and elevated-save staging files. Leave empty to use `%TEMP%\RichEditor\`. Set to a raw absolute path (environment variables are not expanded). Useful when running RichEditor as a portable app — point this to a folder that travels with the exe so recovery files are always accessible.
- `DetectURLs` (default `1`): 1 = detect and highlight URLs (blue underline, click/Enter to open, screen reader announces as link). Set to 0 if cursor movement is slow on very large files — RichEdit scans the document on every keystroke when URL detection is on. Requires restart. Status bar shows "URL: off" when disabled.
- `TabSize` (default `8`): tab width in spaces for column calculation (valid range 1–32).
- `SelectAfterFind` (default `1`): keep found text selected after a successful find.
- `FindMatchCase` (default `0`): match case by default in Find/Replace.
- `FindWholeWord` (default `0`): whole‑word search by default.
- `FindUseEscapes` (default `0`): interpret escape sequences (\n, \t, \xNN, \uNNNN) in Find/Replace. Any unrecognised `\X` emits `X` (backslash dropped).

Date and time formatting.

- `DateTimeTemplate` (default `%date% %time%`): inserted by F5 and the Insert Time/Date command. Use `%date%`/`%time%` to honor `DateFormat`/`TimeFormat`, or use `%shortdate%`, `%longdate%`, `%shorttime%`, `%longtime%` directly.
- `DateFormat` (default `%shortdate%`): format used by `%date%` in templates. Set it to a built‑in variable (like `%shortdate%`) or a custom date format string.
- `TimeFormat` (default `HH:mm`): format used by `%time%` in templates. Set it to a built‑in variable (like `%shorttime%`) or a custom time format string.
- `OutputPaneLines` (default `5`): height of the output pane. Use an integer for a fixed number of lines (for example, `10`) or append `%` for a percentage of the available area (for example, `20%`).
- `OutputPaneReadOnly` (default `0`): `1` makes the output pane read-only; `0` keeps it editable.
- `FilterDebug` (default `0`): `1` enables debug logging for filter and REPL execution. When active, the output pane shows the resolved command, working directory, exit code, and stderr for each filter run. REPL sessions additionally log every input line sent and output chunk received. In REPL mode, typing `\raw:<text>` on a prompt line sends the text with escape expansion and no automatic EOL — useful for testing exact byte sequences. This key is not written to the INI by default; add `FilterDebug=1` manually when needed for troubleshooting.

Date/time variables and custom formats (Windows date/time picture tokens).

- Built‑in variables:
  - `%shortdate%`: system short date (for example, 1/20/2026).
  - `%longdate%`: system long date (for example, Monday, January 20, 2026).
  - `%yearmonth%`: year and month (for example, January 2026).
  - `%monthday%`: month and day (for example, January 20).
  - `%shorttime%`: short time without seconds (for example, 10:30 PM).
  - `%longtime%`: long time with seconds (for example, 10:30:45 PM).
- Date tokens: `d dd ddd dddd M MM MMM MMMM y yy yyyy g gg`.
- Time tokens: `h hh H HH m mm s ss t tt`.
- Example templates: `DateTimeTemplate=%date% 'at' %time%`, `DateTimeTemplate=%longdate% 'at' %shorttime%`.
- Custom date formats (examples): `yyyy-MM-dd`, `dd.MM.yyyy`, `MMMM d, yyyy`.
- Custom time formats (examples): `HH:mm`, `h:mm tt`, `HH:mm:ss`.
- Literals: wrap in single quotes (example: `DateTimeTemplate=%longdate% 'at' %shorttime%`).

RichEdit library selection (advanced).

- `RichEditLibraryPath` (default empty): custom RichEdit DLL path; empty uses auto‑detection.
- `RichEditClassName` (default empty): optional class override (e.g., `RichEditD2DPT`, `RichEdit60W`).
- `AutocorrectionSound` (default empty): WAV file played after each typing autocorrection; relative paths resolve from the `RichEditor.exe` directory. Empty disables sound.
- `SmartPairAssist` (default `1`): `1` enables the skip-over and Backspace-delete helpers for typing autocorrections that use `\c` cursor placement with a single-character closing. Set to `0` to disable both helpers; `\c` cursor placement itself is unaffected.

Internal state (usually not edited by hand).

- `CurrentFilter` (default empty): last selected filter by name.
- `CurrentREPLFilter` (default empty): last selected REPL filter by name.

### [Filters] and [FilterN]

`[Filters]` stores an optional key:

- `Count` (optional): number of filter entries. If omitted, filter sections are probed sequentially (`[Filter1]`, `[Filter2]`, ...) until an empty or missing `Name=` is found.

Each `[FilterN]` defines one filter. Required fields:

- `Name`: display name.
- `Command`: command line to execute.

Common optional fields:

- `Description`: short help text (shown in menus when enabled).
- `Category`: submenu grouping (user‑defined; can be any label).
- `Name.xx` / `Description.xx`: localized strings (for example, `Name.cs`).
- `Action` (default `insert`): behavior type. `insert` = insert output, `display` = show output, `clipboard` = put in clipboard, `none` = side effects only, `repl` = interactive (REPL).

Action‑specific fields:

- `Insert` (default `below`): `replace`, `below`, or `append`.
- `Display` (default `messagebox`): `messagebox`, `statusbar`, or `pane`.
  - `pane` shows output in the output pane below the editor. The pane appears on the first use and stays visible for the session.
  - Optional `Pane` key (comma‑separated): `append` (add to existing content instead of replacing), `focus` (move focus to pane after writing), `start` (place caret at start of newly written output: position 0 for replace mode, start of appended chunk for append mode). Example: `Pane=append,focus`.
- `Clipboard` (default `copy`): `copy` or `append`.
- `PromptEnd` (default `> `): REPL prompt terminator string (for example, `> ` or `$ `).
- `EOLDetection` (default `auto`): end‑of‑line (EOL) detection for REPL output. `auto` detects from the first output; `crlf` = Windows, `lf` = Unix/Linux/WSL, `cr` = classic Mac.
- `ExitNotification` (default `1`): 1 shows a dialog when a REPL filter exits, 0 is silent.

Context menu placement:

- `ContextMenu` (default `0`): show in right‑click menu (1) or only in Tools (0).
- `ContextMenuOrder` (default `999`): sort order; lower numbers appear first.

### [Templates] and [TemplateN]

`[Templates]` stores an optional key:

- `Count` (optional): number of template entries. If omitted, template sections are probed sequentially until an empty or missing `Name=` is found.

Each `[TemplateN]` defines one template:

- `Name`: template name.
- `Description`: short help text.
- `Category`: optional group within the template's file type (any label).
- `Name.xx` / `Description.xx`: localized strings (for example, `Name.cs`).
- `FileExtension` (default empty): an extension, without the dot, of the file type the template belongs to; empty means every file. See "File Types".
- `Template`: template text; supports `\n`, `\t`, `\r`, `\\`.
- `Shortcut` (default empty): optional hotkey. Use the same format as `Ctrl+1`, `Ctrl+Shift+C`, or `Alt+F2`. Supported key names include letters A–Z, numbers 0–9, F1–F12, and special keys like `Enter`, `Space`, `Tab`, `Backspace`, `Delete`, `Insert`, `Home`, `End`, `PageUp`, `PageDown`, and arrow keys. If a shortcut collides with built‑in commands, it is ignored; if unsure about key names, check the default template examples in `RichEditor.ini`.

### [FileTypeN]

Each `[FileTypeN]` defines one file type; the sections are read from `[FileType1]` until a `Name=` is missing. They may also be in an addon's `templates.ini`.

- `Name` (required): name in menus, dialogs and `UseTemplatesFrom`; `Name.xx` translates it.
- `Extensions`: comma list of extensions without the dot; the first one is used when saving.
- `UseTemplatesFrom` (optional): comma list of other types whose templates and shortcuts are offered too.

See "File Types" for an example.

### [MRU]

Stores most recently used files. `File1` is the newest entry, followed by `File2`, `File3`, and so on. The list length depends on recent activity.

### [AutocorrectionSettings]

Controls which autocorrection tables are applied automatically. Each key is a table name (matching the `Name=` of an `[AutocorrectionTableN]` section); the value is a comma-separated list of modes:

- `typing` — apply after every keystroke.
- `repl` — apply to incoming REPL output before ANSI colours are stripped.

Example:

```ini
[AutocorrectionSettings]
Emoticons=typing,repl
Abbrev=typing
```

Tables not listed here are available for manual use only via the `Tools → Apply Autocorrections` submenu.

### [FindHistory] / [ReplaceHistory]

Each section stores:

- `Count`: number of history items.
- `Item1`, `Item2`, ...: most recent first.

### [Resume]

Autosave recovery data:

- `ResumeFile`: path to the current recovery file (set at runtime; cleared after a successful load).
- `OriginalPath`: original path (empty for untitled files).
- `Encoding`: code page number of the original file; the recovery file itself is always UTF‑8.

Recovery files are stored in `%TEMP%\RichEditor\` by default, or in the folder set by `AutoSaveTempDir`.

## Screen Reader Support

RichEditor annotates its controls with accessible names using the MSAA Dynamic Annotation API (`IAccPropServices`). NVDA, JAWS, and Windows Narrator announce:

- **"Text Editor"** for the main editing area.
- **"Output Pane"** for the secondary output pane (when present).

Both MSAA and UI Automation clients receive these names as the control's Name property.

## RichEdit Library (Advanced)

RichEditor can load newer RichEdit DLLs for better accessibility and rendering. Windows 11 Notepad ships with a modern RichEdit build that improves plain-text caret/selection behavior (especially near line ends and trailing spaces) and uses DirectWrite and UI Automation for color emoji and screen reader support.

You can point to Office RichEdit DLLs (e.g., Office 2013+), which often include more recent fixes than the Windows system DLL. Use `RichEditLibraryPath` and `RichEditClassName` in the INI if you want to experiment. For Windows Notepad, a typical path looks like: `C:\Program Files\WindowsApps\Microsoft.WindowsNotepad_11.x.x.x_x64__8wekyb3d8bbwe\Notepad\riched20.dll`.

## Command Line (Advanced)

```
RichEditor.exe [options] [filename]

/nomru     Open without adding to MRU
/readonly  Open in read-only mode
```

Note: `/elevated-save` is used internally by the editor when retrying a save with administrator permissions. It is not intended for direct use.

## Keyboard Shortcuts

### Application Shortcuts

| Shortcut | Action |
| --- | --- |
| Ctrl+N | New |
| Ctrl+O | Open |
| Ctrl+L | Open Location (type a file or folder path) |
| Ctrl+R | Reload current file from disk |
| Ctrl+S | Save |
| Ctrl+Z | Undo |
| Ctrl+Y | Redo |
| Ctrl+X | Cut |
| Ctrl+C | Copy |
| Ctrl+V | Paste |
| Ctrl+A | Select All |
| Ctrl+W | Word Wrap |
| F3 | Find Next |
| Shift+F3 | Find Previous |
| Ctrl+F | Find |
| Ctrl+H | Replace |
| Ctrl+G | Go to Line |
| Ctrl+F2 | Toggle Bookmark |
| F2 | Next Bookmark |
| Shift+F2 | Previous Bookmark |
| F5 | Insert Time/Date |
| F8 | Selection Mark: set it, then select from it |
| Ctrl+Enter | Execute Filter |
| Ctrl+Shift+T | Template Picker |
| Ctrl+Shift+I | Start Interactive Mode |
| Ctrl+Shift+Q | Exit Interactive Mode |
| F6 | Switch focus between editor and output pane (when pane is visible) |
| Ctrl+Shift+Delete | Clear output pane (when focus is in the pane) |

### RichEdit Native Shortcuts

These are provided by the RichEdit control itself and work in RichEditor:

| Shortcut | Action |
| --- | --- |
| Alt+X | Convert Unicode hex to character (and back) |
| Alt+Shift+X | Convert character to Unicode hex |
| Ctrl+Left/Right | Move by word |
| Ctrl+Up/Down | Move by paragraph |
| Ctrl+Home/End | Start/end of document |
| Ctrl+Page Up/Down | Move by page |
| Shift+Arrow | Extend selection |
| Ctrl+Shift+Arrow | Extend selection by word/paragraph |
| Ctrl+Backspace | Delete previous word |
| Ctrl+Delete | Delete next word |
| Shift+Delete | Cut |
| Shift+Insert | Paste |
| Insert | Toggle overtype |
