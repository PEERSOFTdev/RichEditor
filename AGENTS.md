# AGENTS.md - AI Agent Guide for RichEditor

This is the concise, current guide for contributors and AI agents. The detailed design notes live in `docs/notes/AGENTS_APPENDIX.md`.

## Project Snapshot

- **App:** RichEditor - lightweight Win32 text editor
- **Core:** Single-file architecture (most logic in `src/main.cpp`)
- **UI:** Win32 + RichEdit (plain text, UTF-8)
- **Build:** MinGW-w64 or MSVC, static linking
- **Languages:** English + Czech resources in one binary
- **Accessibility:** Screen reader support is non-negotiable

## Non-Negotiables

- **Accessibility first:** menu labels must remain screen-reader friendly.
- **Single-file bias:** new functionality generally lives in `src/main.cpp`.
- **Encodings:** new files are UTF-8 without BOM; an opened file keeps its encoding (`g_uEncoding`).
  Only UTF-8, UTF-16 and the Windows code page are supported. `CP_ACP` means UTF-8 in this process
  because of the manifest; use `GetWindowsCodePage()`. Every path that replaces the document must
  call `SetDocumentEncoding`.
- **Line endings:** new files get CRLF; an opened file keeps its own (`g_LineEnding`), which every
  path that replaces the document must set. File text must go through `UnifyLineEndings` before
  the edit control sees it, because the control swallows CR CR LF.
- **UNC paths:** avoid Win32 INI APIs (no `GetPrivateProfileString`).
- **File types and templates:** a template's availability comes from its file type
  (`GetTemplateRank`), never from comparing extensions directly. Keep `DocType` and similar
  global records in fixed arrays: GCC 13 with LTO crashes on vectors of `std::wstring` records.
- **Long paths:** a document path can be up to `EXTENDED_PATH_MAX`, so never copy it into a
  `MAX_PATH` buffer. Store it only through `SetDocumentPath`.
- **Small binary size:** prefer refactors over new code; report old/new sizes for feature changes.
- **User examples are strictly confidential:** any file path, folder name, username, or other
  identifying detail supplied by the developer in a conversation must never appear in commit
  messages, code comments, documentation, or any other artefact. Treat all examples as opaque
  illustrations only. Use generic placeholders (`C:\path\to\file`, `<unavailable path>`,
  `example.txt`, etc.) whenever a concrete path or name is needed for explanation.
- **Watch cumulative stack usage of `EXTENDED_PATH_MAX` buffers:** each such local is ~64 KB, and
  the codebase has dozens. The startup call chain alone nests enough of them to have exceeded
  MSVC's default 1 MB stack reserve, crashing every launch of the MSVC build with an opaque WER
  `STATUS_FATAL_APP_EXIT` (`0xc000041d`) — the escalated form of `STATUS_STACK_OVERFLOW` — while
  the MinGW build survived only because its linker defaults to a 2 MB reserve. Both build systems
  now pin an explicit 8 MB reserve (`/STACK:8388608` in `build_msvc.bat`, `-Wl,--stack,8388608` in
  the Makefile); never remove those flags. Additionally, never declare a large local array directly
  inside a `case` block of `WndProc`, a `DialogProc`, or a subclass proc — the whole frame is
  reserved in the function prologue, so every such buffer costs its full size on every message
  regardless of which case runs (and unoptimized builds do not overlap disjoint `case` lifetimes at
  all). Extract such logic into a helper function instead, like `FileReload`,
  `BuildResumeFilesMenu`, `ClearAllResumeFiles`, `SaveZoomLevelToINI`.

## Version Number Management

- **Only a human developer may bump the version number or create Git tags.** Agents must never change a version number without an explicit human instruction to do so.
- When a human developer explicitly instructs a version change, update **all** of the following locations in the same commit:

  | File | What to update |
  |------|----------------|
  | `src/resource.rc` | `FILEVERSION` and `PRODUCTVERSION` quads (e.g. `2,8,0,0`) |
  | `src/resource.rc` | `VALUE "FileVersion"` in both language blocks (`040904B0` EN, `040504B0` CS) |
  | `src/resource.rc` | `VALUE "ProductVersion"` in both language blocks |
  | `src/resource.rc` | `LTEXT "RichEditor vX.Y.Z"` in both `IDD_ABOUT` dialog definitions (English + Czech) |
  | `README.md` | Any version references |
  | `docs/USER_MANUAL_EN.md` | If it contains version references |
  | `docs/USER_MANUAL_CS.md` | If it contains version references |

## INI System (Current Behavior)

- INI content is cached in memory (`g_IniCache`).
- `ReadINIValue` / `WriteINIValue` / `ReplaceINISection` operate on the cache.
- Disk writes only happen via `FlushIniCache()` (on exit and critical paths).
- External edits are **not** detected during runtime by design.
- **Inline comment convention:** a `;` is treated as an inline comment delimiter only when it is preceded by a space or tab (e.g. `Key=Value   ; comment`). A bare `;` not preceded by whitespace is kept as part of the value. This allows JScript `Command=` values to contain semicolons freely. The one residual limitation: a JScript string or regex that literally contains ` ;` (space + semicolon) would still be truncated there.

## Find / Replace Rules (Current)

- **History is saved only when an action happens** (Find/Replace/Replace All).
- **Checkbox options** persist immediately on toggle (cache-only write).
- **INI ordering:** Find/Replace history is written as `Item1..ItemN`, with **Item1 = newest**.

## Autosave Rules (Current)

- Autosave on focus loss uses `WM_ACTIVATEAPP` (external app switch only).
- Timer autosave runs unless a dialog from this app is foreground.
- Autosave is blocked while `g_bSaveInProgress` is set.

## Save Pipeline (Current)

- `FileSave` / `FileSaveAs`: attempt silent save via `SaveTextFileSilently`; on `ERROR_ACCESS_DENIED` → `PerformElevatedSave`.
- `SaveTextFileSilently` → `SaveTextFileInternal(..., bShowErrors=FALSE)`: writes file without showing errors; returns failure type and Win32 error via out-params.
- `SaveTextFileInternal`: canonical implementation; all save wrappers delegate here.
- `WriteFileSafely`: the only function that may overwrite a user's file or the INI. It swaps in a complete temporary file and falls back to writing in place. Never open such a file with `CREATE_ALWAYS`, which empties it before anything is written.
- `SaveTextFile`: thin wrapper for `SaveTextFileInternal` with error display enabled (used by autosave and resume save).
- `PerformElevatedSave`: stages content to `%TEMP%\RichEditor\`, launches self with `/elevated-save` via `ShellExecuteEx` (`runas`), waits, restores foreground.
- `FinalizeSuccessfulSave`: single place that updates `g_szFileName`, clears modified flag, updates title and MRU after any successful save.
- `ShowSaveTextFailure`: single place that shows save error dialogs by failure type.
- `g_bSaveInProgress`: guard set by `FileSave`, `FileSaveAs`, and `DoAutosave`; prevents re-entrant saves. `WM_CLOSE` clears it before the close sequence. `PromptSaveChanges` IDNO path sets `g_bModified=FALSE` and `g_bSaveInProgress=TRUE` to block post-discard saves.
- `OFN_NOTESTFILECREATE` is set on Save As dialog flags intentionally, with a manual overwrite prompt, to bypass the shell's refusal to present the dialog for protected paths.

## DPI Awareness and Visual Styles

- DPI awareness is declared via `src/RichEditor.manifest`, embedded as resource `1 24` in `src/resource.rc`. The manifest also enables Common Controls v6 visual styles, the UTF-8 active code page and paths over 259 characters. Do not remove or modify it without understanding that it controls all four features.
- The app is Per-Monitor V2 DPI-aware (Win10 1703+) with fallback to Per-Monitor V1 (Win8.1+) and system-DPI-aware (Win7/Vista).
- `g_nDpi` holds the current effective DPI. It is initialized in `WM_CREATE` and updated in `WM_DPICHANGED`.
- **Never hardcode pixel constants.** Use `ScaleDpi(value, g_nDpi)` for any pixel measurement that must adapt to DPI (status bar widths, padding, minimum sizes, etc.).
- `GetDpiForHwnd(hwnd)` dynamically loads `GetDpiForWindow` (Win10 1607+); falls back to `GetDeviceCaps(LOGPIXELSX)`.
- `EnableNonClientDpiScaling` is called in `WM_NCCREATE` for correct title bar / scroll bar scaling on Per-Monitor V1.
- New dialogs must use `DIALOGEX` with `FONT 8, "MS Shell Dlg"` and DLU-based coordinates. The Per-Monitor V2 dialog manager handles scaling automatically for such dialogs.
- `WM_GETMINMAXINFO` enforces DPI-scaled minimum window size.

## Menu Bar Accessibility (RichEdit UIA Suppression)

- Modern RichEdit (v8.0+, Office/Win11 DLL) has a native UIA provider that interferes with NVDA's menu bar navigation, causing the system menu position to announce the document title instead of "System menu".
- `g_bInMenuLoop` tracks menu bar activity via `WM_ENTERMENULOOP` / `WM_EXITMENULOOP`.
- Both `EditSubclassProc` and `OutputPaneSubclassProc` return 0 for `WM_GETOBJECT` when `g_bInMenuLoop` is true, suppressing the UIA provider during menu navigation.
- **Any new RichEdit-based child window** must apply the same `WM_GETOBJECT` suppression in its subclass procedure.

## Where Behavior Is Documented

- The two user manuals describe what the program does. Keep them in step with each other, and verify a claim against `src/main.cpp` or a test before writing it down.
- `Reference.md` and `docs/requests/` are frozen since 2026-12-12 and kept as history. Do not update them: the same fact in many files had drifted away from the code.
- Keep examples international and neutral; do not introduce locale-specific slang.
- **Phase numbering is a human decision.** Agents must never add a phase to `docs/PHASES.md` without an explicit instruction from the human developer.

## Commit Message Guidelines

- Subject line: imperative verb + object, no prefix tags, no period, <= 72 chars.
- Be specific: if replacing/migrating, name both old and new.
- One logical change per commit; split unrelated edits.
- Body: add a blank line, then 1-5 short verb-led bullets for intent/impact when non-trivial.
- Docs-only changes: use verbs like Document/Update/Refine.
- Avoid vague subjects ("misc", "fix stuff").
- Tests: if run, add a final "Tests: ..." line; if not run and notable, add "Tests: not run".
- Never commit secrets or ignored/local files unless explicitly requested.
- **All commits must be GPG-signed** (`git commit -S`). The repository enforces signed commits via branch protection. Never use `--no-gpg-sign`; if GPG signing fails, stop and alert the user.
- **Never push to the remote.** Agents must only commit locally. Pushing is always a human action.

## Open Work and Evidence

- Open work is in **beads** (`bd`, prefix `re`): `bd ready` lists it. A bead points to the work;
  `HANDOFF.md` holds the evidence. Its `6.x` section numbers are never renumbered.
- When something in `HANDOFF.md` stops being true, replace it with what holds now and a short
  note on why it changed. Git keeps the old text. Keep a disproved finding only if it saves
  somebody from trying the same dead end again.
- **A requested feature or behavior change** becomes a bead. Search the existing ones first with
  `bd search`. Put the design and the decisions in `HANDOFF.md` when they need more than a few
  sentences, set the bead to `in_progress` while working, and close it when the change is done
  and tested.
- `HANDOFF.md` and memory files stay in use even if `bd prime` says otherwise. Do not use
  `bd remember`, because export leaves it out.
- Before committing, run `bd export -o .beads/issues.jsonl`. This repository is public: the
  confidentiality rule above applies to beads too.
- Do not run `bd init` here: it makes its own Git commit and adds a sync remote (`HANDOFF.md` section 4).

## Tests

- Continuous integration runs the same script on every push: built on Linux, run on Windows,
  and built and run again with MSVC (`build_msvc.bat test`, then
  `./run-tests --run-only msvc/tests.exe`). See `HANDOFF.md` 6.5.
- `./run-tests` must pass before a change is called done. It checks the exact number of tests and
  of known bugs; update `EXPECTED` and `KNOWN` in it when either changes.
- Tests live in `tests/test_main.cpp`, which includes `src/main.cpp` unmodified. A new call that
  opens a dialog, takes focus, plays a sound or starts a program must also be replaced there, so
  that the tests never interrupt a screen reader.
- When fixing a known bug, remove its bead from the test table in the same change.

## Where to Look

- `src/main.cpp`: all primary logic
- `README.md`: user-facing behavior and usage
- `docs/USER_MANUAL_EN.md`, `docs/USER_MANUAL_CS.md`: full description of behavior and settings
- `docs/notes/AGENTS_APPENDIX.md`: historical deep dives and patterns
- `docs/CHANGE_CHECKLIST.md`: post-change documentation checklist
- `HANDOFF.md`: established facts, open questions and the proposed order of work
- `Reference.md`, `docs/requests/`: frozen history, not maintained

## Changelog Maintenance

`docs/CHANGELOG.md` is the user-facing changelog. Every commit with a user-facing or
architectural change adds its own entry at the end of `## Unreleased`.

### Structure rules

- **Sections:** newest first — `## Unreleased` at the top, then versions descending.
- **Entries within a section:** chronological, oldest-to-newest commit order.
- **Entry format:** human-readable prose (see Writing style below), without commit hashes.
  An entry belongs to the commit that makes the change, and a commit cannot contain its own
  hash. `git blame` finds the commit. Older entries keep their hashes.
- **Grouping:** tightly related commits (e.g. a feature + its follow-up fixes) should be
  consolidated into a single entry: extend the existing one while it is unreleased.
- **Version header format:** `## vX.Y.Z (YYYY-MM-DD)` where the date is the date of the
  first commit that belongs to that version.
- **Unreleased header:** `## Unreleased` with no date.
- **Only a human developer may release a version** (rename `## Unreleased` to
  `## vX.Y.Z (YYYY-MM-DD)` and open a fresh `## Unreleased` above it). Same rule as
  version number bumps.

### Writing style

The changelog is read by users, not developers. Every entry must be understandable by
someone who has never seen the source code.

1. **Write from the user's perspective:** describe what changed in terms of visible
   behaviour, menus, shortcuts, dialogs, or settings — not function names, data
   structures, or internal mechanisms.
2. **For bug fixes, describe the symptom and trigger**, not the root cause.
   Good: "Fixed the Replace All message box appearing behind the main window when the
   Find dialog had been closed before pressing F3."
   Bad: "Fix MessageBox owner HWND falling through to NULL when hDlgFind is hidden."
3. **Avoid developer/internal jargon.** Do not use terms like: uninitialized buffer,
   bounds check, format placeholder, access violation, format specifier, UIA provider,
   child process's working directory, exit code, stderr, stdout, stdin, sync-point
   mechanism, output chunks, NULL, HWND, subclass procedure, EM\_\* messages, etc.
   If a technical detail genuinely helps the user, explain it briefly in plain language.
4. **For internal-only changes** (refactoring with no user-visible effect), keep entries
   short: "Internal code reorganisation; no user-visible behavior change."
5. **Keep entries concise** — aim for one or two sentences. Add a third only when the
   context would be unclear otherwise (e.g. explaining what the old behaviour was).

Example of a good entry:

```
- The Open dialog now offers an "All Supported Types" filter that combines every
  registered file extension into a single entry, making it easier to browse
  mixed-content folders. The Save As dialog is unaffected.
```

Example of a bad entry (too technical):

```
- Add BuildCombinedFilterString() helper; populate nFilterIndex for OFN struct
  in FileOpen() using aggregated extension list from g_Templates[].
```

### How version boundaries are identified

Releases since v2.9.0 have Git tags (`v2.9.0`, `v2.10.0`, ...); a pushed `vX.Y.Z` tag also
makes the workflow publish the release. Older version boundaries are found by inspecting
`FILEVERSION` in `src/resource.rc` across the commit history:

```bash
git log --oneline                                        # list all commits
git show <hash>:src/resource.rc | grep FILEVERSION       # check version at a commit
```

The first commit where `FILEVERSION` changes to `X,Y,0,0` is the start of that version's
section; its commit date becomes the section date.

Known boundaries (as of 2026-06-12):

| Section    | Boundary commit | Date       | FILEVERSION |
|------------|----------------|------------|-------------|
| Unreleased | `1324cd6`      | 2026-06-12 | 2,10,0,0 (unreleased work) |
| v2.10.0    | `1324cd6`      | 2026-06-12 | 2,10,0,0 |
| v2.9.0     | `fbde613`      | 2026-03-05 | 2,9,0,0 |
| v2.8.0     | `fbde613`      | 2026-03-05 | 2,8,0,0 |
| v2.7.0     | `359d682`      | 2026-01-14 | 2,7,0,0 |
| v2.6.0     | `8eb21ba`      | 2026-01-09 | 2,6,0,0 |
| v2.1.0     | `4ae175c`      | 2025-12-19 | 2,1,0,0 |
| v1.0.0     | `1d06689`      | 2025-12-04 | (initial) |

Note: versions 2.2–2.5 were development phases shipped under the `2,1,0,0` FILEVERSION
label; they are folded into the v2.1.0 section.

To list commits in a version range:

```bash
git log --oneline fbde613..e7e09b4    # example: all v2.8.0 commits
```

### What to include and what to skip

**Keep** commits that are user-facing or architecturally significant:
- New features, behaviour changes, bug fixes visible to the user
- Changes to INI keys, defaults, keyboard shortcuts, menu items
- New build targets or significant toolchain changes
- Refactors that change observable behaviour (e.g. save pipeline rewrites)

**Drop** commits that are purely internal with no user impact:
- Debug output added or removed
- GCC / compiler warning fixes with no behaviour change
- AGENTS.md-only updates
- CI / build-system-only tweaks (unless they introduce a new build target)
- Pure README/doc reformats that only reorganise without adding content
- Internal refactors with zero user-visible effect

When in doubt, include the entry — it is easier to prune later than to reconstruct.

### Adding entries for new work

1. Decide with the keep/drop rules above whether the change needs an entry.
2. Write it following the Writing style rules, in the same commit as the change.
3. Extend an existing unreleased entry if the change belongs to it; otherwise add the new
   entry at the end of `## Unreleased`.
4. Before a release, compare the section with `git log` since the last version, so that
   nothing is missing.

## Quick Build

```bash
make
```

Warnings about GETTEXTEX/SETTEXTEX should not appear; structs are explicitly initialized.

When adding or adjusting features, prefer refactors over new code to keep the binary small, and report old/new binary sizes.
