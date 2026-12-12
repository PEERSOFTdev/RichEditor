# RichEditor handoff

What is known, what proves it, what is open and what comes next. Open work is in
beads (`bd ready`); this file holds the evidence. Section numbers `6.x` are
permanent and are never renumbered. When something stops being true, it is replaced
with what holds now and a short note on why; Git keeps the old text.

## 1. Goal

A small, portable, screen-reader-first plain text editor for Windows. The
principles in `PHILOSOPHY.md` stay as they are.

## 2. Order of work (2026-12-12)

File safety (6.1 to 6.4) and the "All Templates" submenu (6.7) are done. The owner
agreed to item 1; the rest is a proposal.

1. File type definitions: section 6.7. The owner needs them in daily use.
2. MSVC build and tests on every push: section 6.5.
3. A release: section 6.6.
4. Found text and its context in the Find dialog, bead `re-5mv`.

The wrap ruler (bead `re-ai7`) stays planned, with no hurry.

## 3. Tests

`./run-tests` builds `tests/test_main.cpp`, which includes the unmodified
`src/main.cpp`, and runs it on Windows. The expected number of tests and of known
open bugs is at the top of the script. A known-bug test that starts passing fails the
run until its bead is removed from the test table.

The tests use a message-only window and replace the calls that open dialogs, take
focus, play sounds or start programs, so they do not disturb a screen reader.

What they do not cover: the real main window, menus, dialogs, speech, the UAC
prompt of an administrator save, the MSVC build (see 6.5), and any RichEdit version other than the
system one (7.5, class `RICHEDIT50W`, at the time of writing).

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

Found on the way: the administrator save restores the old modification time
(`re-6uu`).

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

`.github/workflows/build.yml` builds MSVC only for version tags, and runs no
tests. The tests need Windows, so they belong in a job on a Windows runner.

Tried by hand on 2026-12-12 with Visual Studio 2022 Build Tools and the release
options of `build_msvc.bat`: the program and the tests build, and all 30 tests pass.
The tests additionally need `advapi32.lib`. The compiler reports warnings on 29 lines of older code (`re-yf9`).

### 6.6 Release (`re-17h`)

v2.10.0 (2026-06-12) is the latest release. Commit `c0a2306` later fixed an MSVC
startup crash. Whether the published MSVC download crashes has not been tested.

### 6.7 File types and template sets (`re-wkh`, `re-8qe`)

The owner edits SQL files that contain Markdown text and cannot use the Markdown
templates there. Established from the code:

- A template belongs to one file extension or to all files.
- The filters in the Open and Save dialogs are derived from the installed
  templates, plus text files and all files. That is why there are so few, and why
  a type without a template cannot have a filter.

Decided by the owner (2026-12-12):

- "All Templates" is the last item of the template menu and of the picker, so that
  the templates of the current file type keep priority (`re-wkh`, done).
- It is a bonus for exceptions. Shortcuts of other file types stay without effect,
  like unassigned keys; otherwise file types would lose their meaning.
- The habit, such as Markdown in every SQL file, belongs in file type definitions,
  which also make the shortcuts work. They come next (`re-8qe`). The owner wants to
  see the INI section on the SQL example before any code is written.

The items of "All Templates" have their own command range
(`ID_TOOLS_ALL_TEMPLATES_BASE`), and only that range may cross the file type. Not
tested: how the menus are spoken.

A first sketch of a definition, not yet approved:

```ini
[FileType1]
Name=SQL Files
Extensions=sql
Templates=sql,md
```

One definition would then drive the dialog filters, the template menus and the
shortcuts. Open: the key names, whether addons may define types, and which
template wins when two sets use the same shortcut (proposed: the one listed
first).

### 6.8 Project standards (`re-m84`)

Present: `AGENTS.md`, `README.md`, `LICENSE`, this file, beads and `run-tests`.
Missing: `.gitattributes`, `LEGAL.md` and a release script. Two tracked files have
mixed line endings, so adding `.gitattributes` will touch them.

### 6.9 Characters changed by the edit control (`re-2ab`)

Measured on RichEdit 7.5 by setting and reading back every character from U+0001 to
U+FFFF. Opening and saving a file changes these without a message:

- To a space: U+0007, U+FDD0 to U+FDEF and U+FFF9 to U+FFFF.
- To a line break: U+000B, U+2028 and U+2029.

Open: whether to protect such files, warn, or accept it. Read-only mode would be
harsh for a text with a single such character.
