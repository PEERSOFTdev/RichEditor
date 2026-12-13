# RichEditor handoff

What is known, what proves it, what is open and what comes next. Open work is in
beads (`bd ready`); this file holds the evidence. Section numbers `6.x` are
permanent and are never renumbered. When something stops being true, it is replaced
with what holds now and a short note on why; Git keeps the old text.

## 1. Goal

A small, portable, screen-reader-first plain text editor for Windows. The
principles in `PHILOSOPHY.md` stay as they are.

## 2. Order of work (2026-12-13)

File safety (6.1 to 6.4), file types with "All Templates" (6.7), the MSVC tests in
continuous integration (6.5) and the v2.11.0 release (6.6) are done. For the next
version the owner chose the F8 selection mark first (6.11). The rest is a proposal.

1. Found text and its context in the Find dialog, bead `re-5mv`.

The wrap ruler (bead `re-ai7`) stays planned, with no hurry.

## 3. Tests

`./run-tests` builds `tests/test_main.cpp`, which includes the unmodified
`src/main.cpp`, and runs it on Windows. The expected number of tests and of known
open bugs is at the top of the script. A known-bug test that starts passing fails the
run until its bead is removed from the test table.

The tests use a message-only window and replace the calls that open dialogs, take
focus, play sounds or start programs, so they do not disturb a screen reader.

What they do not cover: the real main window, menus, dialogs, speech, the UAC
prompt of an administrator save, and any RichEdit version other than the system one
(7.5, class `RICHEDIT50W`, at the time of writing). They run for both the MinGW and
the MSVC build, locally and in continuous integration (6.5).

## 4. Facts established (2026-12-12)

- The manifest sets the process code page to UTF-8. `CP_ACP` therefore means
  UTF-8 in this program, and a fallback to the system code page has to ask for it
  with `GetLocaleInfo` and `LOCALE_IDEFAULTANSICODEPAGE`.
- The edit control changes some characters by itself (6.9), U+FFFD among them.
  Looking for U+FFFD in the control therefore cannot reveal a bad decode; it has to
  be detected before the text is set.
- `bd init` makes its own Git commit and registers the Git remote as a sync
  target. The beads database was therefore created in a clone without a remote
  and moved here, and `dolt.local-only` is set. Beads reach GitHub only through
  the committed `.beads/issues.jsonl`.

## 6. Open questions

### 6.1 Encoding (`re-i98`, `re-34u`, closed)

`DecodeText` and `EncodeText` convert between the file and the editor, and
`g_uEncoding` remembers the encoding of the open file. Until 2026-12-12 every file
was decoded as UTF-8 without a validity check, and autosave silently wrote the
damaged text back.

Decided by the owner (2026-12-12):

- Only UTF-8, UTF-16 and the Windows code page of the computer (1250 on Czech, 1252
  on Western European systems) are supported, as in the old Notepad. No other
  encoding is assumed or offered, so no command for choosing one is planned.
- Saving keeps the encoding the file was opened with. New files are UTF-8.
- The status bar shows the encoding when it is not plain UTF-8. There is no message,
  because nothing is at risk if the user does not know it.

How it behaves, all covered by tests:

- UTF-16 is recognised by its byte order mark and UTF-8 by its validity. Everything
  else is read in the Windows code page (see section 4). In the single-byte code
  pages 1250 to 1258 and 874, all 255 non-zero bytes survive a round trip
  (measured), so such a file is always kept exactly.
- If the text contains a character that the encoding lacks, Save offers UTF-8.
  Autosave does not write, and says so once per document, but only while the editor
  is in the foreground.
- A text that cannot be held completely (zero bytes, half a UTF-16 unit, a UTF-8
  mark on invalid UTF-8) opens read-only, and the mode cannot be switched off.
- The recovery file is always UTF-8; the INI key `Encoding` keeps the original.

Not tested: the real dialogs and how they are spoken, Save As, recovery after a real
Windows shutdown, and East Asian code pages, whose invalid sequences are checked by
converting the text back.

### 6.2 Crash-safe saving (`re-emo`, closed)

Documents, the administrator save and the settings file are written by
`WriteFileSafely`: a complete temporary file is swapped in with `ReplaceFile`, or
the file is written in place where that is not possible. Until 2026-12-12 all three
opened the target with `CREATE_ALWAYS`, and the tests showed each of them empty after
a simulated full disk. What the tests establish now:

- The original is complete at every step of a save, and after a full disk.
- Attributes, creation time, an extra stream and permissions survive. `ReplaceFile`
  keeps all of these by itself on NTFS.
- A hidden file can be saved; `CREATE_ALWAYS` used to fail on it with access denied.
- If `ReplaceFile` fails after removing the original, the new text is moved into
  its place. If that fails too, the temporary file is kept.

Limits: `\\wsl.localhost` answers `ReplaceFile` with error 50, not supported, so
files there are written in place. Space is reserved first, so a full disk does no
damage, but a crash in that moment can. Not tested: a real crash or unplugged
drive, USB drives with FAT or exFAT, SMB shares, cloud folders, symbolic links, the
elevated process after a real UAC prompt.

The administrator save restored all old file times after writing, so the file kept
its old modification time (`re-6uu`, fixed 2026-12-13). It now restores none: the
creation time stays by itself, and the test checks both times.

### 6.3 Line endings (`re-2yy`, closed)

`g_LineEnding` remembers the line ending of the open file. `UnifyLineEndings`
prepares the text for the edit control and `ApplyLineEnding` restores the line
ending on save. Until 2026-12-12 every file was saved with CRLF.

Decided by the owner (2026-12-12): a file that mixes line endings is saved with the
most common one. Windows CRLF wins a tie.

- The control swallows CR CR LF: measured, `a`, CR CR LF, `b` came back as `ab`. It now
  counts as two line breaks, so an empty line appears but no text is joined.
- The recovery file has the line endings of the original, so nothing is stored in
  the INI. An original with no line break at all counts as CRLF.

### 6.4 Long paths (`re-yys`, closed)

A document path may now be as long as Windows allows. `SetDocumentPath` is the one
place that stores it. The test goes through opening, autosave, saving, the recovery
file and saving a recovered document with a path of about 1,000 characters.

Until 2026-12-12 the path was copied with a `MAX_PATH` limit: a MinGW build forgot the
file name and an MSVC build ended. Behind that, writing the recovery file and the
question before saving a recovered document copied the path into short buffers
without any limit, and the extended test crashed the old code.

Without the `\\?\` prefix, Windows opens such a path only if the manifest declares
`longPathAware` and the computer has `LongPathsEnabled` set. Measured on the owner's
Windows 11, where it is set: refused with error 3 without the declaration, opened with
it. The manifest declares it now (`re-ifd`). Where the setting is off, only the
prefixed form works, and the test prints a note that it skipped the other one.

Open: long paths of the program folder itself, of addons and of the recovery
folder are still limited to `MAX_PATH`. The administrator save of a long path is not
tested.

### 6.5 Continuous integration (`re-vhd`)

`.github/workflows/build.yml`, since 2026-12-13 (before, MSVC was built only for
version tags and no tests ran):

- `build-mingw` (Ubuntu 24.04, MinGW-w64 GCC 13 as in development) builds the program
  and, with `./run-tests --build-only`, the tests.
- `test-mingw` (Windows Server 2025) runs those tests with `./run-tests --run-only` in
  Git Bash.
- `build-msvc` (Windows Server 2025) builds the program, then the tests with
  `build_msvc.bat test`, and runs them with `./run-tests --run-only msvc/tests.exe`.
- `release` needs all three. Actions are pinned to release commits.

`.gitattributes` keeps `run-tests` at LF and `*.bat` at CRLF; a Windows checkout
would otherwise give bash a script with CR. Imitated on the owner's Windows on
2026-12-13: a checkout with `core.autocrlf=true` by Git for Windows, both build
commands in cmd, and both test runs in Git Bash, 42 of 42 each.

First run on GitHub (run 49112813618, commit `df8b70d`, 2026-12-13): all jobs passed,
42 of 42 tests in both the MinGW and the MSVC job; the release job was skipped as
intended. The runners have RichEdit 7.5 and long paths enabled, so the long path test
ran in full. The MinGW program built there has the same stripped size as locally
(375,808 bytes).

The first run warned that the v4 actions target Node.js 20, which GitHub replaces
with Node.js 24 (`re-aia`). Since 2026-12-13 the workflow uses checkout v7.0.1,
upload-artifact v7.0.2, download-artifact v8.0.2 and action-gh-release v3.0.6, all on
Node.js 24. Their breaking changes do not affect this workflow: downloads are by
name, uploads stay zipped, and the release action keeps the `files`, `body_path` and
`generate_release_notes` inputs. The release job itself runs only for a version tag,
and was first used by the v2.11.0 release, which it published without warnings.

The release text is the version's section of `docs/CHANGELOG.md`, under a "Changelog"
heading, followed by the download guide. Up to v2.10.0 the owner pasted the changelog
in by hand, and v2.11.0 was published with the guide alone, which is why the step was
added. It fails the release when no section starts with `## vX.Y.Z (`, so `## Unreleased`
must be renamed before tagging. Checked locally on 2026-12-13 by running the step from
the workflow: v2.11.0 and v2.10.0 give their sections without the `---` separators, and
an unknown tag fails with an error naming the changelog.

The MSVC compiler reports warnings on 21 lines of older code (`re-yf9`); they do not
fail the build.

### 6.6 Release (`re-17h`, closed)

v2.11.0 was released on 2026-12-13: the owner pushed the signed tag on the release
commit `d191cf3`, and run 49117306693 built, tested (42 of 42 in both builds) and
published it with the new action versions. Checked without starting the programs:
both zips hold the program, LICENSE, both READMEs, both manuals and the changelog;
both programs carry version 2.11.0.0, the About text "RichEditor v2.11.0" and the
long path declaration. Sizes: MinGW 375,296 bytes, MSVC 361,984 bytes.

The MSVC startup crash that `c0a2306` fixed was never released. Measured on
2026-12-13 by starting each build hidden, with crash dialogs off, for 5 seconds: the
published v2.10.0 MSVC and MinGW downloads and the current MSVC build from CI all ran
normally; the MSVC build of `ec7d78b`, the commit just before the fix, ended with
`0xC000041D`. The stack use that overflowed grew after v2.10.0, with the commits of
June and July. The changelog keeps its entry for `c0a2306`, as for every change. The
owner first wanted it left out of the release notes, then added the v2.11.0 notes by
hand with it, so that they match the changelog as every later release will (6.5).

Starting a build hidden is not enough to keep it away from the user: NVDA announced
the window and it briefly took focus, probably through `SetFocus` during startup. A
future check of a real build should run it on a separate desktop (`CreateDesktop`
and `STARTUPINFO.lpDesktop`), and only after asking the owner.

### 6.7 File types and template sets (`re-wkh`, `re-8qe`, `re-6nf`, closed)

The owner edits SQL files that contain Markdown text. Until 2026-12-13 a template
belonged to one extension, its category doubled as the name of the file type, the
file dialogs were built from template categories, and a shortcut shared by two file
types worked only in the type registered first (measured: Ctrl+1 did nothing in a
Texy file next to the built-in Markdown templates).

Decided by the owner (2026-12-12 and 13):

- A file type and a category are separate things. The type has a name and extensions
  and decides which templates and shortcuts are available. A category is an optional
  group inside one type and means nothing outside it.
- "All Templates" is the last item of the template menu and of the picker, a bonus for
  exceptions. Only its own command range (`ID_TOOLS_ALL_TEMPLATES_BASE`) crosses the
  file type; shortcuts of unrelated types stay without effect, like unassigned keys.
- The habit, such as Markdown in every SQL file, is a file type definition:

```ini
[FileType1]
Name=SQL
Extensions=sql
UseTemplatesFrom=Markdown
```

- File, New creates an empty document of the chosen type. Addons may define types in
  `templates.ini`; `RichEditor.ini` wins.

How it works (`LoadFileTypes`, `g_DocTypes`), all covered by tests:

- Markdown (`md`, `markdown`), Text and HTML are built in; a definition in
  `RichEditor.ini` with the same name replaces one. An extension with templates but no
  definition becomes a type named after the shared category of its templates, which
  keeps the Texy pack unchanged, or `.ext`.
- `GetTemplateRank` orders the templates for the current document: own type, borrowed
  types as listed, templates for all files. A shortcut (`HIWORD(wParam) == 1`) goes to
  the best-ranked template with that key (`FindShortcutTemplate`).
- Unknown names, extensions in two types and duplicate definitions are reported in
  the output pane.
- Checked against the owner's real `RichEditor.ini` and Texy pack: four types, no
  warnings, Ctrl+1 right in both Markdown and Texy files, Markdown templates directly
  under Insert Template.

GCC 13 with LTO crashed (internal compiler error in the dse and tailr passes) on a
`std::vector` of records with `std::wstring` members. `DocType` therefore uses fixed
arrays, like `TemplateInfo`. The same bug is behind the `optimize("O1")` on
`LoadAddons`.

The owner uses it with an SQL type that borrows from the Texy pack, which now defines
its own "Texy!" type. Tested by the owner on 2026-12-13: works as intended. Not
tested: the Open and Save As dialogs.

The manuals explain the link between a template and its type with one example
(`FileExtension` names an extension, which names a type, which other types may
borrow). `TestManualExample` runs that example word for word.

Idea, not planned: a template key `FileType=` that names the type directly, as
`UseTemplatesFrom` does. Not added, because `FileExtension` must stay for existing
INI files and packs, two keys for one thing need a rule for conflicts, and nobody
needs it yet. Worth reconsidering if public addon packs show that extensions confuse
template authors.

### 6.8 Project standards (`re-m84`)

Present: `AGENTS.md`, `README.md`, `LICENSE`, this file, beads, `run-tests` and a CI
workflow that runs it. `.gitattributes` covers only `run-tests`, `*.sh` and `*.bat`
so far (6.5). Missing: rules for all other files, `LEGAL.md` and a release script. Two
tracked files have mixed line endings, so `* text=auto` will touch them.

### 6.9 Characters changed by the edit control (`re-2ab`)

Measured on RichEdit 7.5 by setting and reading back every character from U+0001 to
U+FFFF. Opening and saving a file changes these without a message:

- To a space: U+0007, U+FDD0 to U+FDEF and U+FFF9 to U+FFFF.
- To a line break: U+000B, U+2028 and U+2029.

Open: whether to protect such files, warn, or accept it. Read-only mode would be
harsh for a text with a single such character.

### 6.10 A recovery file that is gone (`re-r4w`, closed)

Reported by the owner on 2026-12-13: a warning about a missing recovery file at every
start. The folder of the file existed; the file did not. Since `4c44e2e` the INI entry
was kept whenever the file could not be opened, meant for a portable editor whose
recovery folder is on another computer, so a deleted file was reported forever. The
only menu command that clears entries is greyed out when the recovery folder is empty.

Decided by the owner: users must not lose access to a recovery file, and every message
names its full path. `ReportMissingResumeFile` uses the error of `GetFileAttributes`:

- `ERROR_FILE_NOT_FOUND`, the folder is there: the file was deleted. One message, then
  the entry is removed.
- Any other error, such as a missing folder or drive: the user is asked whether to try
  again at the next start. No removes the entry, never the file.

Tested with both real error codes. Not tested: the startup path in `wWinMain` itself,
which only passes the error on.

### 6.11 Selection mark with F8 (`re-k9v`, closed)

Decided by the owner on 2026-12-13: the first F8 sets an invisible mark, the second
selects from the mark to the caret, and the selection does not grow while moving
(not Word's extend mode). Emacs works the same way: its mark is invisible, and its echo
area says "Mark set". An off mark would count as a clear bug, worth extra bytes.

- **Keeping the place:** the mark is an empty TOM range (`g_pMarkRange`), which RichEdit
  moves with every edit, undo and redo. Measured by the tests: text typed at the mark,
  key by key or by replacement, stays after it, also at the document start. An earlier
  conclusion that it moves the mark came from a test that typed at the wrong offset.
- **Bulk replacements:** Replace All and applying an autocorrection table rewrite the
  whole span at once, which dropped the mark to the start of the span (measured). While
  a mark is set they write each match separately (`ReplaceMatchesKeepingMark`), grouped
  by `ITextDocument::BeginEditCollection`, which RichEdit 7.5 implements: one Undo
  still reverts them all, and the mark stays put, also through that Undo. Without a
  mark they keep the single fast write, because writing each match costs about 0.4 ms:
  50,000 matches in 1.2 MB took 20 s instead of 3.5 s (measured in the tests). During
  the loop the change and selection notifications are off, so the status bar does
  not rebuild the line index after each match. Bookmarks are moved per match instead.
  The caret ends where the single write leaves it.
- **Known limit:** undoing a Replace All or table made *before* the mark was set moves
  the mark to the start of the replaced text (tested, and stated in the manuals).
  Avoiding it would need the slow per-match write always.
- **Cleared:** by F8 at the mark, opening a file and File, New. Opening and New are the
  only writes of the whole text. A filter replaces only the selection; a mark inside
  it moves to the start of the output.
- **Feedback:** "Mark" in the status bar while the mark is set; screen readers read the
  selection after the second F8 (checked by the owner with NVDA). The first F8 is
  silent, which the owner accepted. Tried and removed: `UiaRaiseNotificationEvent` on
  the edit window's host provider; neither NVDA nor Narrator spoke it (owner,
  2026-12-13), so it was only dead code.
- **When the mark is lost:** if `BeginEditCollection` fails, as it might with an older
  RichEdit, the mark is cancelled with a warning sound and the single write is used.
- **F8 templates:** F8 is not reserved. As the owner was promised, a template on F8
  wins where it applies (`InsertTemplateOnKey`). There the Edit menu item sets the
  mark, and F8 completes it while it is set.

Tested in both builds, 49 of 49, and by the owner with NVDA and Narrator.
