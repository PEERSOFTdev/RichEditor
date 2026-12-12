# RichEditor handoff

What is known, what proves it, what is open and what comes next. Open work is in
beads (`bd ready`); this file holds the evidence. Section numbers `6.x` are
permanent and are never renumbered. When a paragraph stops being true, add below
it what no longer holds and why, instead of deleting it.

## 1. Goal

A small, portable, screen-reader-first plain text editor for Windows. The
principles in `PHILOSOPHY.md` stay as they are.

## 2. Order of work (2026-12-12)

The owner agreed to items 1 and 2; the rest is a proposal.

1. File safety: sections 6.1 to 6.4.
2. The "All templates" submenu: section 6.7. The owner meets this in daily use.
3. MSVC build and tests on every push: section 6.5.
4. A release: section 6.6.
5. Found text and its context in the Find dialog, bead `re-5mv`.

The wrap ruler (bead `re-ai7`) stays planned, with no hurry.

## 3. Tests

`./run-tests` builds `tests/test_main.cpp`, which includes the unmodified
`src/main.cpp`, and runs it on Windows. The expected number of tests and of known
open bugs is at the top of the script. A known-bug test that starts passing fails the
run until its bead is removed from the test table.

The tests use a message-only window and replace the calls that open dialogs, take
focus, play sounds or start programs, so they do not disturb a screen reader.

What they do not cover: the real main window, menus, dialogs, speech, the UAC
prompt of an administrator save, the MSVC build, and any RichEdit version other than the
system one (7.5, class `RICHEDIT50W`, at the time of writing).

## 4. Facts established (2026-12-12)

- The manifest sets the process code page to UTF-8. `CP_ACP` therefore means
  UTF-8 in this program, and a fallback to the system code page has to ask for it
  with `GetLocaleInfo` and `LOCALE_IDEFAULTANSICODEPAGE`.
- RichEdit 7.5 replaces U+FFFD with an ordinary space when text is set. Measured
  with a separate program: the decoded text `0061 FFFD 0062` came back from the
  control as `0061 0020 0062`. Looking for U+FFFD in the control therefore cannot
  reveal a bad decode; it has to be detected before the text is set.
- `bd init` makes its own Git commit and registers the Git remote as a sync
  target. The beads database was therefore created in a clone without a remote
  and moved here, and `dolt.local-only` is set. Beads reach GitHub only through
  the committed `.beads/issues.jsonl`.

## 6. Open questions

### 6.1 Encoding (`re-i98`, `re-34u`)

`LoadTextFile` always decodes as UTF-8, with no validity check, and
`UTF8ToUTF16` stops at the first zero byte. Autosave is on by default, every
minute and on switching to another application. Measured by the tests as open,
type one character, autosave:

- Windows-1250 text: every letter with a diacritic becomes a space.
- UTF-16 LE `text`: the file becomes two spaces, `t` and the typed character.
- UTF-16 BE `text`: the file becomes two spaces and the typed character.
- `before`, a zero byte, `after`: everything from the zero byte on is lost.

No message appears in any of these cases.

A UTF-8 byte order mark is kept as the first character of the text, although
`Reference.md` says it is stripped. Only the INI loaders strip it.

Decided by the owner (2026-12-12): saving keeps the encoding the file was opened
with. The editor therefore has to open such files correctly, which it cannot do
today. New files stay UTF-8.

Consequences for the fix:

- UTF-16 with a byte order mark and valid UTF-8 can be recognised reliably. Text
  in an older 8-bit encoding cannot: Windows-1250, ISO 8859-2 and code page 852
  can all be valid readings of the same bytes. The proposed default is the system
  code page (see section 4), announced when the file opens.
- Text typed later may not exist in the file's encoding, for example an emoji in
  Windows-1250. Saving must then ask, and autosave must not write.
- Autosave must never write a file that did not decode cleanly.

Open: whether the user needs a command to reopen a file in another encoding or to
save in a chosen one.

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
elevated process after a real UAC prompt, and the MSVC build.

Found on the way: the administrator save restores the old modification time
(`re-6uu`).

### 6.3 Line endings (`re-2yy`)

A file with LF line endings is saved with CRLF. The user manuals say line endings
are preserved when possible; that is not true today.

Open: what to do with files that mix both styles.

### 6.4 Long paths (`re-yys`)

Opening a path over 259 characters, with the `\\?\` prefix, leaves the editor
with an empty file name, because the copy is limited to `MAX_PATH` although the
buffer is larger. Without the prefix such a path probably does not open at all,
because the manifest has no long path opt-in; not tested. The MSVC runtime is
expected to end the program instead; not tested.

From reading the code: the function that writes the recovery file (called by
`SaveToResumeFile`) copies `g_szFileName` with no limit into a `MAX_PATH` buffer.
Fixing the first bug alone would expose this one.

### 6.5 Continuous integration (`re-vhd`)

`.github/workflows/build.yml` builds MSVC only for version tags, and runs no
tests. The tests need Windows, so they belong in a job on a Windows runner.

### 6.6 Release (`re-17h`)

v2.10.0 (2026-06-12) is the latest release. Commit `c0a2306` later fixed an MSVC
startup crash. Whether the published MSVC download crashes has not been tested.

### 6.7 File types and template sets (`re-wkh`, `re-8qe`)

The owner edits SQL files that contain Markdown text and cannot use the Markdown
templates there. Established from the code:

- A template belongs to one file extension, and both template menus hide the rest.
- `InsertTemplate` returns silently when the extension does not match, so the
  shortcut of a Markdown template does nothing in an SQL file and nothing says so.
- The filters in the Open and Save dialogs are derived from the installed
  templates, plus text files and all files. That is why there are so few, and why
  a type without a template cannot have a filter.

Decided by the owner (2026-12-12): first an "All templates" submenu as the last
item of the template menu, so that the templates for the current file type keep
priority (bead `re-wkh`). `InsertTemplate` has to accept these templates too, or
choosing one would do nothing.

A later proposal, not yet approved, is to let file types be defined in the INI
file (`re-8qe`), for example:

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
