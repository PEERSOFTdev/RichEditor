//============================================================================
// RichEditor - A lightweight text editor using RichEdit control
// Phase 1: Basic text editing with UTF-8 support
//============================================================================

#include <windows.h>
#include <richedit.h>
#include <richole.h>
#include <tom.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shlwapi.h>    // Path functions (PathIsRelative, PathCombine, etc.)
#include <mmsystem.h>   // PlaySound
#include <oleacc.h>     // IAccPropServices — accessible name annotation
#include <stdio.h>
#include <string>
#include <vector>
#include <algorithm>
#include <activscp.h>
#include "resource.h"

//============================================================================
// Windows API Constants (Phase 2.10 - Define if missing from older SDKs)
//============================================================================
#ifndef DATE_MONTHDAY
#define DATE_MONTHDAY 0x00000080
#endif

//============================================================================
// Global Variables
//============================================================================
// Extended path length for UNC and long paths (Windows maximum is 32767)
#define EXTENDED_PATH_MAX 32767

// Custom messages for REPL (Phase 2.5)
#define WM_REPL_OUTPUT  (WM_USER + 100)  // wParam: unused, lParam: LPWSTR (output text to insert)
#define WM_REPL_EXITED  (WM_USER + 101)  // wParam: unused, lParam: unused (filter process exited)
#define WM_FILTER_DEBUG (WM_USER + 102)  // wParam: unused, lParam: LPWSTR (debug text, handler frees)

// Deferred file-load message: allows the menu to fully close before the blocking
// LoadTextFile call starts, preventing accessibility tree confusion on slow RichEdit.
// lParam: malloc'd LPWSTR file path; handler must call LoadTextFile then free it.
#define WM_APP_LOAD_FILE  (WM_APP + 1)

HWND g_hWndMain = NULL;           // Main window handle
HWND g_hWndEdit = NULL;           // RichEdit control handle (to be added)
HWND g_hWndStatus = NULL;         // Status bar handle (to be added)
HWND g_hWndOutputPane = NULL;     // Output pane RichEdit (hidden until first use)
WNDPROC g_pfnOriginalOutputPaneProc = NULL; // Original output pane window proc
int  g_nOutputPaneSizeValue     = 5;    // Height: integer lines or percent value
BOOL g_bOutputPaneSizeIsPercent = FALSE; // TRUE when OutputPaneLines uses % suffix
BOOL g_bOutputPaneReadOnly      = FALSE; // OutputPaneReadOnly INI setting
int  g_nOutputPaneLineHeight    = 0;    // Cached line height in pixels (lazy init)
WCHAR g_szFileName[EXTENDED_PATH_MAX];     // Current file path
WCHAR g_szFileTitle[MAX_PATH];    // Current file name only
BOOL g_bModified = FALSE;         // Document modified flag
BOOL g_bSettingText = FALSE;      // Flag to prevent EN_CHANGE during SetWindowText
BOOL g_bAutoURLEnabled = FALSE;   // TRUE if AURL_ENABLEURL was enabled at startup (from DetectURLs INI setting)
BOOL g_bWordWrap = TRUE;          // Word wrap enabled by default
BOOL g_bReadOnly = FALSE;         // Read-only mode (can be set via /readonly or File menu)
int  g_nZoomPercent = 100;        // Current zoom level in percent (100 = default)

// Encoding of the open file, kept on save: a Windows code page number or one of
// the values below. Stored in the INI for session recovery, so never renumber.
#define ENCODING_UTF16LE   1200     // the numbers Windows uses for these
#define ENCODING_UTF16BE   1201
#define ENCODING_UTF8_BOM  1065001  // our own: UTF-8 (65001) with a byte order mark
UINT g_uEncoding = CP_UTF8;
BOOL g_bTextIncomplete = FALSE;        // The editor could not hold the whole file: forced read-only
BOOL g_bReadOnlyBefore = FALSE;        // The user's own read-only setting while that lasts
BOOL g_bAutosaveEncodingTold = FALSE;  // The user knows that autosave is paused for this document

// Line endings of the open file, kept on save
enum LineEnding { LINE_ENDING_CRLF, LINE_ENDING_LF, LINE_ENDING_CR };
LineEnding g_LineEnding = LINE_ENDING_CRLF;
BOOL g_bSaveInProgress = FALSE;   // Prevent concurrent saves/autosave reentrancy
BOOL g_bInMenuLoop = FALSE;       // TRUE while the user is navigating the menu bar

//============================================================================
// Bookmarks (Phase 2.9.3)
//============================================================================
#define MAX_BOOKMARKS 100
#define BOOKMARK_CONTEXT_LEN 64

struct Bookmark {
    LONG charPos;                          // Char position (0-based)
    LONG lineIndex;                        // Line index (wrap-aware)
    WCHAR context[BOOKMARK_CONTEXT_LEN];   // Line context snippet
    BOOL active;
};

Bookmark g_Bookmarks[MAX_BOOKMARKS];
int g_nBookmarkCount = 0;
BOOL g_bBookmarksDirty = FALSE;
int g_nLastTextLen = 0;
// Line-starts index for O(log N) physical line queries (avoids slow RichEdit APIs on large files)
static std::vector<LONG> g_lineStarts;   // g_lineStarts[i] = char offset of line (i+1)
static bool g_bLineIndexDirty = true;    // rebuild needed; set on any content change
WCHAR g_szBookmarkSectionKey[64] = L"";

// INI cache (single in-memory copy)
struct IniCache {
    std::wstring data;
    BOOL loaded;
    BOOL dirty;
};

IniCache g_IniCache = {L"", FALSE, FALSE};

// RichEdit library management (Phase 2.8)
HMODULE g_hRichEditLib = NULL;                      // RichEdit DLL handle
float g_fRichEditVersion = 0.0f;                    // Detected version (e.g., 7.5, 8.0)
ITextDocument* g_pTextDoc = NULL;                   // TOM interface for O(1) physical line queries
ITextRange* g_pMarkRange = NULL;                    // Selection mark (F8), see ToggleSelectionMark
// IID_ITextDocument GUID — not in any MinGW static import lib; define it here.
// {8CC497C0-A1DF-11CE-8098-00AA0047BE5D}
static const GUID IID_ITextDocument_ =
    {0x8CC497C0,0xA1DF,0x11CE,{0x80,0x98,0x00,0xAA,0x00,0x47,0xBE,0x5D}};
// CLSID_JScript — not in MinGW-w64 headers; define it here.
// {F414C260-6AC0-11CF-B6D1-00AA00BBBB58}
static const CLSID CLSID_JScript_ =
    {0xF414C260,0x6AC0,0x11CF,{0xB6,0xD1,0x00,0xAA,0x00,0xBB,0xBB,0x58}};
// IIDs for IActiveScript COM interfaces — not exported from MXE static libs.
// {00000000-0000-0000-C000-000000000046}
static const IID IID_IUnknown_ =
    {0x00000000,0x0000,0x0000,{0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x46}};
// {BB1A2AE1-A4F9-11CF-8F20-00805F2CD064}
static const IID IID_IActiveScript_ =
    {0xBB1A2AE1,0xA4F9,0x11CF,{0x8F,0x20,0x00,0x80,0x5F,0x2C,0xD0,0x64}};
// {DB01A1E3-A42B-11CF-8F20-00805F2CD064}
static const IID IID_IActiveScriptSite_ =
    {0xDB01A1E3,0xA42B,0x11CF,{0x8F,0x20,0x00,0x80,0x5F,0x2C,0xD0,0x64}};
// IActiveScriptParse has different IIDs on 32-bit and 64-bit Windows.
#ifdef _WIN64
// {C7EF7658-E1EE-480E-97EA-D52CB4D76D17}
static const IID IID_IActiveScriptParse_ =
    {0xC7EF7658,0xE1EE,0x480E,{0x97,0xEA,0xD5,0x2C,0xB4,0xD7,0x6D,0x17}};
#else
// {BB1A2AE2-A4F9-11CF-8F20-00805F2CD064}
static const IID IID_IActiveScriptParse_ =
    {0xBB1A2AE2,0xA4F9,0x11CF,{0x8F,0x20,0x00,0x80,0x5F,0x2C,0xD0,0x64}};
#endif
// Accessible name annotation GUIDs — DEFINE_GUID in oleacc.h only produces
// extern declarations without INITGUID; define storage here instead.
// CLSID_AccPropServices {B5F8350B-0548-48B1-A6EE-88BD00B4A5E7}
static const CLSID CLSID_AccPropServices_ =
    {0xB5F8350B,0x0548,0x48B1,{0xA6,0xEE,0x88,0xBD,0x00,0xB4,0xA5,0xE7}};
// IID_IAccPropServices {6E26E776-04F0-495D-80E4-3330352E3169}
static const IID IID_IAccPropServices_ =
    {0x6E26E776,0x04F0,0x495D,{0x80,0xE4,0x33,0x30,0x35,0x2E,0x31,0x69}};
// PROPID_ACC_NAME {608D3DF8-8128-4AA7-A428-F55E49267291}
static const MSAAPROPID PROPID_ACC_NAME_ =
    {0x608D3DF8,0x8128,0x4AA7,{0xA4,0x28,0xF5,0x5E,0x49,0x26,0x72,0x91}};
// CLSID_FileOpenDialog {DC1C5A9C-E88A-4DDE-A5A1-60F82A20AEF7}
// Class GUID not exported from MXE static libs; define storage here.
static const CLSID CLSID_FileOpenDialog_ =
    {0xDC1C5A9C,0xE88A,0x4DDE,{0xA5,0xA1,0x60,0xF8,0x2A,0x20,0xAE,0xF7}};

WCHAR g_szRichEditLibPath[MAX_PATH] = L"";          // Full path to loaded DLL
WCHAR g_szRichEditLibPathINI[MAX_PATH] = L"";       // User preference from INI
WCHAR g_szRichEditClassName[64] = L"RICHEDIT50W";  // Window class to use
WCHAR g_szRichEditClassNameINI[64] = L"";           // User override from INI (Phase 2.8.5)

// Autosave settings
BOOL g_bAutosaveEnabled = TRUE;              // Enable/disable autosave
UINT g_nAutosaveIntervalMinutes = 1;         // Autosave interval in minutes (0 = disabled)
BOOL g_bAutosaveOnFocusLoss = TRUE;          // Autosave when window loses focus
const UINT_PTR IDT_AUTOSAVE = 1;             // Timer ID for autosave
const UINT_PTR IDT_FILTER_STATUSBAR = 2;     // Timer ID for filter status bar display
const UINT_PTR IDT_AUTOSAVE_FLASH = 3;       // Timer ID for "[Autosaved]" status bar flash
const UINT_PTR IDT_FOCUS_RESTORE = 4;        // Timer ID for deferred focus restore after MRU load
const UINT_PTR IDT_REPL_TAB = 5;            // Timer ID for REPL tab completion timeout

// Accessibility settings
BOOL g_bShowMenuDescriptions = TRUE;         // Show filter descriptions in menus (for accessibility)

// Editor behavior settings
BOOL g_bSelectAfterPaste = FALSE;            // Select pasted text after paste operation (default: off)

// Resume file feature (Phase 2.6)
WCHAR g_szResumeFilePath[EXTENDED_PATH_MAX] = L"";    // Current resume temp file path
WCHAR g_szOriginalFilePath[EXTENDED_PATH_MAX] = L""; // Original file path (for resumed files)
BOOL g_bIsResumedFile = FALSE;                        // TRUE if current file was opened from resume
BOOL g_bAutoSaveUntitledOnClose = FALSE;              // Auto-save untitled files on close (no prompt)
WCHAR g_szCustomTempDir[EXTENDED_PATH_MAX] = L"";    // Custom temp dir from AutoSaveTempDir INI key

// Open Resume File submenu state
#define MAX_RESUME_FILES 25
static WCHAR g_szResumeFiles[MAX_RESUME_FILES][EXTENDED_PATH_MAX];
static int   g_nResumeFileCount = 0;

// Tab settings
UINT g_nTabSize = 8;                          // Tab size in spaces (default 8)

// URL context menu
WCHAR g_szContextMenuURL[2048] = L"";         // URL from context menu (for WM_COMMAND handler)
CHARRANGE g_lastURLRange = {-1, -1};           // Last URL range from EN_LINK (for performance)

// RichEdit subclassing
WNDPROC g_pfnOriginalEditProc = NULL;         // Original RichEdit window procedure

//============================================================================
// Undo/Redo Type Tracking
//============================================================================
// We only need to track filter operations manually.
// All standard operations (typing, delete, cut, paste, drag-drop) are
// reported by RichEdit via EM_GETUNDONAME / EM_GETREDONAME messages.
BOOL g_bLastOperationWasFilter = FALSE;  // TRUE if last operation was a filter
BOOL g_bLastOperationWasReplace = FALSE; // TRUE if last operation was Replace All (Phase 2.9.2)

//============================================================================
// Filter System (Phase 2+)
//============================================================================
#define MAX_FILTERS 100
#define MAX_FILTER_NAME 64
#define MAX_FILTER_COMMAND 1024
#define MAX_FILTER_DESC 256
#define MAX_FILTER_CATEGORY 32

#define MAX_MRU 10                 // Maximum number of MRU items
// ID_FILE_MRU_BASE is now defined in resource.h (6000-6009)
#define ID_CONTEXT_FILTER_BASE 9000  // Base ID for context menu filter items (9000-9099)

//============================================================================
// Template System
//============================================================================
#define MAX_TEMPLATES 100
#define MAX_TEMPLATE_NAME 64
#define MAX_TEMPLATE_VALUE 4096     // Template text with variables (increased for complex templates)
#define MAX_TEMPLATE_DESC 256
#define MAX_TEMPLATE_CATEGORY 32
#define MAX_TEMPLATE_FILEEXT 16

#define ID_TOOLS_TEMPLATE_BASE 7000      // Base ID for template menu items (7000-7099)
#define ID_FILE_NEW_TEMPLATE_BASE 8000   // Base ID for File→New submenu (8000-8031)

//============================================================================
// Autocorrection System
//============================================================================
#define MAX_AUTOCORRECTION_TABLES 100
#define MAX_AUTOCORRECTION_NAME   64
#define MAX_AUTOCORRECTION_DESC   256
#define ID_TOOLS_AUTOCORRECTION_BASE 10000  // Base ID for autocorrection menu items (10000-10099)

//============================================================================
// Keyboard Shortcut Support for Templates
//============================================================================

struct KeyMapping {
    LPCWSTR szName;
    WORD wVirtualKey;
};

// Map key names to VK codes for shortcut parsing
const KeyMapping g_KeyMap[] = {
    // Function keys
    { L"F1", VK_F1 }, { L"F2", VK_F2 }, { L"F3", VK_F3 }, { L"F4", VK_F4 },
    { L"F5", VK_F5 }, { L"F6", VK_F6 }, { L"F7", VK_F7 }, { L"F8", VK_F8 },
    { L"F9", VK_F9 }, { L"F10", VK_F10 }, { L"F11", VK_F11 }, { L"F12", VK_F12 },
    
    // Number keys
    { L"0", '0' }, { L"1", '1' }, { L"2", '2' }, { L"3", '3' }, { L"4", '4' },
    { L"5", '5' }, { L"6", '6' }, { L"7", '7' }, { L"8", '8' }, { L"9", '9' },
    
    // Letter keys
    { L"A", 'A' }, { L"B", 'B' }, { L"C", 'C' }, { L"D", 'D' }, { L"E", 'E' },
    { L"F", 'F' }, { L"G", 'G' }, { L"H", 'H' }, { L"I", 'I' }, { L"J", 'J' },
    { L"K", 'K' }, { L"L", 'L' }, { L"M", 'M' }, { L"N", 'N' }, { L"O", 'O' },
    { L"P", 'P' }, { L"Q", 'Q' }, { L"R", 'R' }, { L"S", 'S' }, { L"T", 'T' },
    { L"U", 'U' }, { L"V", 'V' }, { L"W", 'W' }, { L"X", 'X' }, { L"Y", 'Y' },
    { L"Z", 'Z' },
    
    // Special keys
    { L"Enter", VK_RETURN },
    { L"Return", VK_RETURN },
    { L"Space", VK_SPACE },
    { L"Tab", VK_TAB },
    { L"Backspace", VK_BACK },
    { L"Delete", VK_DELETE },
    { L"Insert", VK_INSERT },
    { L"Home", VK_HOME },
    { L"End", VK_END },
    { L"PageUp", VK_PRIOR },
    { L"PageDown", VK_NEXT },
    { L"Up", VK_UP },
    { L"Down", VK_DOWN },
    { L"Left", VK_LEFT },
    { L"Right", VK_RIGHT },
    { L"Escape", VK_ESCAPE },
    
    // Punctuation
    { L"Plus", VK_OEM_PLUS },
    { L"Minus", VK_OEM_MINUS },
    { L"Comma", VK_OEM_COMMA },
    { L"Period", VK_OEM_PERIOD },
    
    { NULL, 0 }  // Sentinel
};

const int g_nKeyMapCount = (sizeof(g_KeyMap) / sizeof(KeyMapping)) - 1;

// Built-in shortcuts that cannot be overridden by templates
struct ReservedShortcut {
    WORD wVirtualKey;
    BYTE fModifiers;
    LPCWSTR szDescription;
};

const ReservedShortcut g_ReservedShortcuts[] = {
    { 'N', FCONTROL | FVIRTKEY, L"Ctrl+N (New File)" },
    { 'O', FCONTROL | FVIRTKEY, L"Ctrl+O (Open)" },
    { 'L', FCONTROL | FVIRTKEY, L"Ctrl+L (Open Location)" },
    { 'S', FCONTROL | FVIRTKEY, L"Ctrl+S (Save)" },
    { 'R', FCONTROL | FVIRTKEY, L"Ctrl+R (Reload)" },
    { 'Z', FCONTROL | FVIRTKEY, L"Ctrl+Z (Undo)" },
    { 'Y', FCONTROL | FVIRTKEY, L"Ctrl+Y (Redo)" },
    { 'X', FCONTROL | FVIRTKEY, L"Ctrl+X (Cut)" },
    { 'C', FCONTROL | FVIRTKEY, L"Ctrl+C (Copy)" },
    { 'V', FCONTROL | FVIRTKEY, L"Ctrl+V (Paste)" },
    { 'A', FCONTROL | FVIRTKEY, L"Ctrl+A (Select All)" },
    { 'W', FCONTROL | FVIRTKEY, L"Ctrl+W (Word Wrap)" },
    { VK_F5, FVIRTKEY, L"F5 (Time/Date)" },
    { VK_RETURN, FCONTROL | FVIRTKEY, L"Ctrl+Enter (Execute Filter)" },
    { 'I', FCONTROL | FSHIFT | FVIRTKEY, L"Ctrl+Shift+I (Start Interactive)" },
    { 'Q', FCONTROL | FSHIFT | FVIRTKEY, L"Ctrl+Shift+Q (Exit Interactive)" },
    { 'T', FCONTROL | FSHIFT | FVIRTKEY, L"Ctrl+Shift+T (Insert Template)" },
    { 'F', FCONTROL | FVIRTKEY, L"Ctrl+F (Find)" },
    { 'G', FCONTROL | FVIRTKEY, L"Ctrl+G (Go to Line)" },
    { VK_F2, FVIRTKEY, L"F2 (Next Bookmark)" },
    { VK_F2, FSHIFT | FVIRTKEY, L"Shift+F2 (Previous Bookmark)" },
    { VK_F2, FCONTROL | FVIRTKEY, L"Ctrl+F2 (Toggle Bookmark)" },
    { VK_F3, FVIRTKEY, L"F3 (Find Next)" },
    { VK_F3, FSHIFT | FVIRTKEY, L"Shift+F3 (Find Previous)" },
    { 0, 0, NULL }  // Sentinel
};

enum FilterAction {
    FILTER_ACTION_INSERT = 0,
    FILTER_ACTION_DISPLAY = 1,
    FILTER_ACTION_CLIPBOARD = 2,
    FILTER_ACTION_NONE = 3,
    FILTER_ACTION_REPL = 4        // Interactive REPL filter (Phase 2.5)
};

enum FilterInsertMode {
    FILTER_INSERT_REPLACE = 0,
    FILTER_INSERT_BELOW = 1,
    FILTER_INSERT_APPEND = 2
};

enum FilterDisplayMode {
    FILTER_DISPLAY_STATUSBAR = 0,
    FILTER_DISPLAY_MESSAGEBOX = 1,
    FILTER_DISPLAY_PANE = 2          // Output pane
};

enum FilterClipboardMode {
    FILTER_CLIPBOARD_COPY = 0,
    FILTER_CLIPBOARD_APPEND = 1
};

enum REPLEOLMode {
    REPL_EOL_AUTO = 0,      // Auto-detect from first output
    REPL_EOL_CRLF = 1,      // Windows (\r\n)
    REPL_EOL_LF = 2,        // Unix (\n)
    REPL_EOL_CR = 3         // Old Mac (\r)
};

struct FilterInfo {
    WCHAR szName[MAX_FILTER_NAME];
    WCHAR szCommand[MAX_FILTER_COMMAND];
    WCHAR szDescription[MAX_FILTER_DESC];
    WCHAR szCategory[MAX_FILTER_CATEGORY];
    
    // Localized display strings (for UI only, not for identification)
    WCHAR szLocalizedName[MAX_FILTER_NAME];
    WCHAR szLocalizedDescription[MAX_FILTER_DESC];
    WCHAR szLocalizedCategory[MAX_FILTER_CATEGORY];
    
    FilterAction action;
    FilterInsertMode insertMode;
    FilterDisplayMode displayMode;
    FilterClipboardMode clipboardMode;
    
    BOOL bContextMenu;
    int nContextMenuOrder;
    
    // REPL filter settings (Phase 2.5)
    WCHAR szPromptEnd[16];          // Prompt ending characters (e.g., "> ", "$ ")
    REPLEOLMode replEOLMode;        // EOL mode for REPL input/output
    BOOL bExitNotification;         // Show notification when REPL exits

    // Output pane options (Action=display, Display=pane)
    BOOL bPaneAppend;               // Pane=append — append to existing pane content
    BOOL bPaneFocus;                // Pane=focus  — move focus to pane after writing
    BOOL bPaneStart;                // Pane=start  — place caret at start of newly written output

    // Addon source directory (Phase 2.14) — empty for main INI filters
    WCHAR szSourceDir[MAX_PATH];
};

FilterInfo g_Filters[MAX_FILTERS];
int g_nFilterCount = 0;
int g_nCurrentFilter = -1;  // -1 = no filter selected, 0-99 = filter index (classic filters for Execute)
int g_nSelectedREPLFilter = -1;  // Index of selected REPL filter (for Start Interactive Mode)

//============================================================================
// Template System
//============================================================================

struct TemplateInfo {
    WCHAR szName[MAX_TEMPLATE_NAME];
    WCHAR szDescription[MAX_TEMPLATE_DESC];
    WCHAR szCategory[MAX_TEMPLATE_CATEGORY];
    WCHAR szFileExtension[MAX_TEMPLATE_FILEEXT];  // Empty = always available
    WCHAR szTemplate[MAX_TEMPLATE_VALUE];          // Raw template with variables
    
    // Localized display strings (for UI only)
    WCHAR szLocalizedName[MAX_TEMPLATE_NAME];
    WCHAR szLocalizedDescription[MAX_TEMPLATE_DESC];
    WCHAR szLocalizedCategory[MAX_TEMPLATE_CATEGORY];
    
    // Keyboard shortcuts
    WORD wVirtualKey;      // 0 = no shortcut, VK_F1-VK_F12, '0'-'9', 'A'-'Z', etc.
    BYTE fModifiers;       // FCONTROL, FSHIFT, FALT (bitwise OR)

    // Addon source directory (Phase 2.14) — empty for main INI templates
    WCHAR szSourceDir[MAX_PATH];
};

TemplateInfo g_Templates[MAX_TEMPLATES];
int g_nTemplateCount = 0;

// File types: built in, defined by [FileTypeN] sections, or implied by the
// extension of a template that no definition covers. Fixed-size fields, like
// TemplateInfo: a vector of std::wstring records made GCC 13 crash with LTO.
struct DocType {
    WCHAR szName[64];         // as written in the INI; UseTemplatesFrom refers to it
    WCHAR szDisplayName[64];  // translated name for menus and dialogs
    WCHAR szExtensions[128];  // lower case, separated by ';', the first is the default
    WCHAR szUseFrom[256];     // UseTemplatesFrom as written, separated by ',' or ';'
    BOOL bBuiltIn;            // may be replaced by a definition in RichEditor.ini
};
#define MAX_DOC_TYPES 32      // File→New has a command range of 32
DocType g_DocTypes[MAX_DOC_TYPES];
int g_nDocTypes = 0;

// Current file extension for template filtering
WCHAR g_szCurrentFileExtension[MAX_TEMPLATE_FILEEXT] = L"txt";

//============================================================================
// Autocorrection System
//============================================================================

struct AutocorrectionEntry {
    std::wstring search;          // parsed (escape sequences already expanded)
    std::wstring replace;         // parsed (escape sequences already expanded)
    bool bCaseInsensitive = false; // '~' prefix on raw search key
    bool bWholeWord       = false; // '<' prefix on raw search key
};

struct AutocorrectionTable {
    WCHAR szName[MAX_AUTOCORRECTION_NAME];
    WCHAR szLocalizedName[MAX_AUTOCORRECTION_NAME];
    WCHAR szDescription[MAX_AUTOCORRECTION_DESC];
    WCHAR szLocalizedDescription[MAX_AUTOCORRECTION_DESC];
    BOOL  bTyping;   // apply on every WM_CHAR keystroke
    BOOL  bRepl;     // apply to incoming REPL output (before ANSI stripping)
    std::vector<AutocorrectionEntry> entries;  // ordered top-to-bottom
    WCHAR szSourceDir[MAX_PATH];               // empty for main INI tables
};

std::vector<AutocorrectionTable> g_AutocorrectionTables;

// Pre-sorted index for typing autocorrection: longest search string first.
// Each entry points into g_AutocorrectionTables[tableIdx].entries[entryIdx].
struct AutocorrectionTypingEntry {
    int tableIdx;
    int entryIdx;
    int searchLen;  // cached length for fast comparison
};
std::vector<AutocorrectionTypingEntry> g_TypingAutocorrectionIndex;
int g_nMaxTypingSearchLen = 0;  // max search length across all typing entries
WCHAR g_szAutocorrSoundPath[MAX_PATH] = L"";  // resolved absolute path; empty = disabled

// Smart-pair state: set when a typing autocorrection with \c fires and the
// closing string is exactly one character.  Cleared on the next keypress that
// is neither the closing character nor a pair-delete Backspace.
WCHAR g_wchLastPairClosing = L'\0';  // closing char of most recent pair insertion
LONG  g_nLastPairClosePos  = -1;     // doc position of that closing char
BOOL  g_bSmartPairAssist   = TRUE;   // skip-over and Backspace-delete-pair enabled
// Single-character closing chars from active typing-mode \c entries.
// Rebuilt by RebuildTypingAutocorrectionIndex.  Used for positional skip-over.
// Stored as a wstring bag (each char appears at most once); <string> already included.
std::wstring g_SmartPairClosingChars;

// File type tracking for File→New submenu
struct FileTypeInfo {
    WCHAR szCategory[MAX_TEMPLATE_CATEGORY];
    WCHAR szExtension[MAX_TEMPLATE_FILEEXT];
};

FileTypeInfo g_FileTypes[32];  // Max 32 file types in New submenu
int g_nFileTypeCount = 0;

// Accelerator table management
HACCEL g_hAccel = NULL;  // Dynamic accelerator table (includes built-in + template shortcuts)
HMENU g_hTemplateMenu = NULL; // "Insert Template" submenu handle (cached to avoid re-insertion)

// Last pixel width at which ApplyWordWrap performed a reflow.
// WM_SIZE skips ApplyWordWrap when the edit control's width hasn't changed,
// avoiding a full document reflow on every height-only resize and on restore
// from minimize (where the width is typically the same as before).
// Set to -1 to force a reflow on the next WM_SIZE (e.g. after zoom change,
// word-wrap toggle, or DPI change).
int g_nLastWrapWidthPx = -1;

// REPL mode state (Phase 2.5)
BOOL g_bREPLMode = FALSE;              // TRUE when in Interactive Mode
HANDLE g_hREPLProcess = NULL;          // REPL process handle
HANDLE g_hREPLStdin = NULL;            // Pipe to filter stdin
HANDLE g_hREPLStdout = NULL;           // Pipe from filter stdout  
HANDLE g_hREPLStderr = NULL;           // Pipe from filter stderr
int g_nCurrentREPLFilter = -1;         // Index of active REPL filter (when g_bREPLMode is TRUE)
REPLEOLMode g_REPLEOLMode = REPL_EOL_AUTO;  // Detected EOL mode
WCHAR g_szREPLPromptEnd[16] = L"";     // Prompt ending characters
HANDLE g_hREPLStdoutThread = NULL;     // Background thread for reading stdout
DWORD g_dwREPLStdoutThreadId = 0;      // Stdout thread ID
HANDLE g_hREPLStderrThread = NULL;     // Background thread for reading stderr
DWORD g_dwREPLStderrThreadId = 0;      // Stderr thread ID
BOOL g_bREPLIntentionalExit = FALSE;   // TRUE when user intentionally exits REPL (suppress notification)
BOOL g_bREPLTabPending = FALSE;          // TRUE while waiting for tab completion response
BOOL g_bREPLTabRedrawPending = FALSE;    // TRUE after completion applied; absorbs conhost screen redraw
WCHAR g_szREPLEchoExpected[4096] = L""; // Text we expect the child to echo back
int   g_nREPLEchoMatched = 0;           // How many chars of expected echo matched so far
BOOL  g_bREPLEchoActive = FALSE;        // TRUE while echo cancellation is in progress
BOOL  g_bREPLEchoFromTab = FALSE;       // TRUE if echo was triggered by Tab (vs Enter)
LONG  g_nREPLSyncPos = -1;              // Editor pos up to which child received input; -1 = no sync

// Status bar filter display
WCHAR g_szFilterStatusBarText[512] = L"";
BOOL g_bFilterStatusBarActive = FALSE;
WCHAR g_szAutosaveFlashPrevStatus[512] = L"";  // Status text saved before a status bar flash
BOOL g_bStatusFlashActive = FALSE;  // TRUE while a flash timer is pending (avoid stomping saved text)

//============================================================================
// Addon System (Phase 2.14)
//============================================================================
WCHAR g_szAddonStatus[256] = L"";  // Last addon load summary for status bar re-display
BOOL g_bFilterDebug = FALSE;       // FilterDebug INI setting — opt-in filter/REPL debug logging

// INI data source — used by LoadFilters/LoadTemplates to iterate over main INI + addons
struct INISource {
    const WCHAR* pszData;           // INI content as wide string (points into std::wstring)
    WCHAR szSourceDir[MAX_PATH];    // Empty for main INI; addon pack dir for addon files
};

// Addon loading state
BOOL g_bAddonWarnings = FALSE;      // TRUE if any addon warnings/errors were logged

//============================================================================
// DPI Awareness (Per-Monitor V2)
//============================================================================
static UINT g_nDpi = USER_DEFAULT_SCREEN_DPI;   // Current effective DPI (96 at startup)

// Dynamically loaded DPI functions (Win10 1607+ / Win10 1703+)
typedef UINT (WINAPI *PFN_GetDpiForWindow)(HWND);
typedef BOOL (WINAPI *PFN_EnableNonClientDpiScaling)(HWND);
static PFN_GetDpiForWindow       pfnGetDpiForWindow = NULL;
static PFN_EnableNonClientDpiScaling pfnEnableNonClientDpiScaling = NULL;

// Scale a 96-DPI design value to the current DPI
static inline int ScaleDpi(int value, UINT dpi) {
    return MulDiv(value, dpi, USER_DEFAULT_SCREEN_DPI);
}

//============================================================================
// RichEdit helper wrappers — reduce boilerplate across 70+ call sites
//============================================================================
static inline LONG RE_GetTextLen(HWND h) {
    GETTEXTLENGTHEX gtl = {GTL_DEFAULT, 1200};
    return (LONG)SendMessage(h, EM_GETTEXTLENGTHEX, (WPARAM)&gtl, 0);
}

static inline CHARRANGE RE_GetSel(HWND h) {
    CHARRANGE cr;
    SendMessage(h, EM_EXGETSEL, 0, (LPARAM)&cr);
    return cr;
}

static inline void RE_SetSel(HWND h, LONG cpMin, LONG cpMax) {
    CHARRANGE cr = {cpMin, cpMax};
    SendMessage(h, EM_EXSETSEL, 0, (LPARAM)&cr);
}

static inline int RE_GetTextRange(HWND h, LONG cpMin, LONG cpMax, LPWSTR buf) {
    TEXTRANGE tr;
    tr.chrg.cpMin = cpMin;
    tr.chrg.cpMax = cpMax;
    tr.lpstrText = buf;
    return (int)SendMessage(h, EM_GETTEXTRANGE, 0, (LPARAM)&tr);
}

// Find the physical paragraph (line delimited by \r or document start/end)
// containing character position 'pos'.  Returns start and end via out-params.
// RichEdit stores paragraphs separated by \r internally.
static inline void RE_GetParagraphRange(HWND h, LONG pos, LONG* pStart, LONG* pEnd) {
    LONG docLen = RE_GetTextLen(h);
    if (pos < 0) pos = 0;
    if (pos > docLen) pos = docLen;

    // Search backward for \r (or document start)
    LONG start = pos;
    if (start > 0) {
        // Read a chunk before pos to find the \r.  REPL prompt lines are
        // rarely longer than 1024 chars, but allow up to 4096 for safety.
        LONG chunkStart = (start > 4096) ? start - 4096 : 0;
        int chunkLen = (int)(start - chunkStart);
        LPWSTR pszChunk = (LPWSTR)malloc((chunkLen + 1) * sizeof(WCHAR));
        if (pszChunk) {
            RE_GetTextRange(h, chunkStart, start, pszChunk);
            // Walk backward from end of chunk
            for (int i = chunkLen - 1; i >= 0; i--) {
                if (pszChunk[i] == L'\r') {
                    start = chunkStart + i + 1;  // paragraph starts after \r
                    free(pszChunk);
                    goto found_start;
                }
            }
            // No \r found in chunk — paragraph starts at chunkStart (or 0)
            start = chunkStart;
            free(pszChunk);
        }
    }
found_start:

    // Search forward for \r (or document end)
    LONG end = pos;
    if (end < docLen) {
        LONG chunkEnd = (end + 4096 < docLen) ? end + 4096 : docLen;
        int chunkLen = (int)(chunkEnd - end);
        LPWSTR pszChunk = (LPWSTR)malloc((chunkLen + 1) * sizeof(WCHAR));
        if (pszChunk) {
            RE_GetTextRange(h, end, chunkEnd, pszChunk);
            for (int i = 0; i < chunkLen; i++) {
                if (pszChunk[i] == L'\r') {
                    end = end + i;  // paragraph ends before \r
                    free(pszChunk);
                    goto found_end;
                }
            }
            // No \r found — paragraph extends to chunkEnd (or docLen)
            end = chunkEnd;
            free(pszChunk);
        }
    }
found_end:

    *pStart = start;
    *pEnd = end;
}

//============================================================================
// Search System (Phase 2.9)
//============================================================================
#define MAX_FIND_HISTORY 20
#define MAX_SEARCH_TEXT 256

// Find dialog state
HWND g_hDlgFind = NULL;                          // Find dialog handle (modeless)
WCHAR g_szFindWhat[MAX_SEARCH_TEXT] = L"";       // Current search term
BOOL g_bFindMatchCase = FALSE;                   // Case-sensitive search
BOOL g_bFindWholeWord = FALSE;                   // Whole word search
BOOL g_bFindUseEscapes = FALSE;                  // Parse escape sequences
BOOL g_bSearchDown = TRUE;                       // Search direction (TRUE=down/forward)
BOOL g_bSelectAfterFind = TRUE;                  // Select found text (configurable)

// Find history
WCHAR g_szFindHistory[MAX_FIND_HISTORY][MAX_SEARCH_TEXT];
int g_nFindHistoryCount = 0;

// Replace System (Phase 2.9.2)
WCHAR g_szReplaceWith[MAX_SEARCH_TEXT] = L"";    // Current replacement text
WCHAR g_szReplaceHistory[MAX_FIND_HISTORY][MAX_SEARCH_TEXT]; // Replace history
int g_nReplaceHistoryCount = 0;                  // Replace history count
BOOL g_bReplaceMode = FALSE;                     // Dialog mode (FALSE=Find, TRUE=Replace)

//============================================================================
// Date/Time Configuration (Phase 2.10, ToDo #3)
//============================================================================
WCHAR g_szDateTimeTemplate[256] = L"%date% %time%";            // F5/menu template
WCHAR g_szDateFormat[128] = L"%shortdate%";                    // %date% format
WCHAR g_szTimeFormat[128] = L"HH:mm";                          // %time% format

// MRU list
WCHAR g_MRU[MAX_MRU][EXTENDED_PATH_MAX];
int g_nMRUCount = 0;
BOOL g_bNoMRU = FALSE;              // TRUE when /nomru command-line option is specified

// SaveTextFile failure tracking (ToDo #2)
enum SaveTextFailure {
    SAVE_TEXT_FAILURE_NONE = 0,
    SAVE_TEXT_FAILURE_OUT_OF_MEMORY,
    SAVE_TEXT_FAILURE_CONVERT,
    SAVE_TEXT_FAILURE_ENCODING,  // some characters do not exist in the file's encoding
    SAVE_TEXT_FAILURE_CREATE,
    SAVE_TEXT_FAILURE_WRITE
};

//============================================================================
// Function Declarations
//============================================================================
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK EditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
INT_PTR CALLBACK AboutDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM /* lParam */);
HWND CreateRichEditControl(HWND hwndParent);
HWND CreateStatusBar(HWND hwndParent);
void UpdateStatusBar();
void CreateOutputPane(HWND hwndParent);
void CreateUiaLabel(HWND hwndParent, UINT uStringID);
void UpdateTitle(HWND hwnd = NULL);
void UpdateMenuUndoRedo(HMENU hMenu);
int CalculateTabAwareColumn(LPCWSTR pszLineText, int charPosition);
BOOL GetURLAtCursor(HWND hWndEdit, LPWSTR pszURL, int cchMax, CHARRANGE* pRange);
void OpenURL(HWND hwnd, LPCWSTR pszURL);
INT_PTR CALLBACK DlgGotoProc(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam);
INT_PTR CALLBACK DlgOpenLocationProc(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam);
void CopyURLToClipboard(HWND hwnd, LPCWSTR pszURL);
void LoadStringResource(UINT uID, LPWSTR lpBuffer, int cchBufferMax);
void LoadBookmarksForCurrentFile();
void SaveBookmarksForCurrentFile();
void ClearBookmarks();
void ToggleBookmark();
void NextBookmark(BOOL bForward);
void ClearAllBookmarks();
void UpdateBookmarksAfterEdit(LONG nEditPos, int nDelta);
static void ToggleSelectionMark();
static void ClearSelectionMark();
static BOOL BeginKeepingMark();
static void EndKeepingMark(LONG cpCaret);
static void ReplaceMatchesKeepingMark(LONG cpBase, const std::vector<LONG>& positions,
                                      LONG nMatchLen, LPCWSTR pszReplace);
static void RefreshBookmarkLineIndices();
LPWSTR UTF8ToUTF16(LPCSTR pszUTF8);
LPSTR UTF16ToUTF8(LPCWSTR pszUTF16);
static BOOL WriteFileSafely(LPCWSTR pszPath, const void* pData, DWORD cbData, BOOL* pbOpened = NULL);
static void SetDocumentPath(LPCWSTR pszPath);
BOOL LoadTextFile(LPCWSTR pszFileName, BOOL bClearResumeState = TRUE);
BOOL SaveTextFile(LPCWSTR pszFileName, BOOL bClearResumeState = TRUE);
BOOL SaveTextFileInternal(LPCWSTR pszFileName, BOOL bClearResumeState, DWORD* pLastError, SaveTextFailure* pFailure, BOOL bUpdateState, BOOL bShowErrors);
BOOL SaveTextFileSilently(LPCWSTR pszFileName, BOOL bClearResumeState, DWORD* pLastError, SaveTextFailure* pFailure);
void GetDocumentsPath(LPWSTR pszPath, DWORD cchPath);
static void FormatResWithPath(UINT uID, LPCWSTR pszPath, LPWSTR pszOut, size_t cchOut);
static void GetFirstExistingAncestor(LPCWSTR pszPath, LPWSTR pszDir, DWORD cchDir);
static void ShowPathNotFound(HWND hwndOwner, LPCWSTR pszPath);
static BOOL ShowOpenDialogAt(LPCWSTR pszInitialDir, LPCWSTR pszPresetFile);
void OpenUserPath(LPCWSTR pszPath);
void ShowError(UINT uMessageID, LPCWSTR pszEnglishMessage, DWORD dwError);
void ShowSaveTextFailure(SaveTextFailure failure, DWORD dwError);
static void RestoreForegroundAfterElevation();
BOOL FileNew();
void FileNewOfType(int nType);
std::wstring BuildFileDialogFilter(BOOL bIncludeAllSupported);
void FileOpen();
BOOL FileSave();
BOOL FileSaveAs();
void FileReload();
BOOL PromptSaveChanges();
void EditUndo();
void EditRedo();
void EditCut();
void EditCopy();
void EditPaste();
void EditSelectAll();
void EditInsertTimeDate();
void ViewWordWrap();
void SetRichEditWordWrap(HWND hEdit, LONG widthTwips);
LONG GetTwipsForPixels(HWND hWnd, int widthPx);
void ApplyWordWrap(HWND hEdit);
void ExecuteFilter();
void CreateDefaultINI();
void LoadSettings();
void LoadFilters();
void LoadFilters(const std::vector<INISource>& sources);
void LoadTemplates(const std::vector<INISource>& sources);
void LoadAddons();
void ReloadAddons();
void GetExeDirectory(LPWSTR pszDir, DWORD dwSize);
BOOL ValidateFilter(const FilterInfo* filter, int filterIndex, WCHAR* errorMsg, int errorMsgSize);
void SaveCurrentFilter();
void SaveCurrentREPLFilter();
void UpdateFilterDisplay();
void UpdateMenuStates(HWND hwnd);
void BuildFilterMenu(HWND hwnd);
void DoAutosave(BOOL bMayNotify = TRUE);
static void SetReadOnly(BOOL bReadOnly);
static void SetDocumentEncoding(UINT uEncoding, BOOL bTextIncomplete = FALSE);
static void GetEncodingName(UINT uEncoding, LPWSTR pszName, int cchName);
static UINT ReadResumeEncodingFromINI();
static void ReportMissingResumeFile(LPCWSTR pszResumeFile, DWORD dwError);
void StartAutosaveTimer(HWND hwnd);
void FlashStatusBarMessage(LPCWSTR pszText, UINT durationMs);
void LoadMRU();
void SaveMRU();
void AddToMRU(LPCWSTR pszFilePath);
void UpdateMRUMenu(HWND hwnd);
void GetSystemLanguageCode(LPWSTR pszLangCode, int cchLangCode);
void GetINIFilePath(LPWSTR pszPath, DWORD dwSize);
void ShowOutputPane();
void ExecuteFilterDisplayPane(LPCWSTR pszOutput, BOOL bAppend, BOOL bFocus, BOOL bStart);

// RichEdit library management functions (Phase 2.8)
float GetRichEditVersion(HMODULE hModule, LPWSTR pszPath, DWORD cchPath);
LPCWSTR GetRichEditClassName(float fVersion);
BOOL LoadRichEditLibrary();

// Template system functions
BOOL ParseShortcut(LPCWSTR pszShortcut, WORD* pVirtualKey, BYTE* pModifiers);
BOOL IsShortcutReserved(WORD wVirtualKey, BYTE fModifiers);
void LoadTemplates();
HACCEL BuildAcceleratorTable();
void ViewZoomReset();
void ExtractFileExtension(LPCWSTR pszFilePath, LPWSTR pszExt, DWORD dwExtSize);
void UpdateFileExtension(LPCWSTR pszFilePath);
LPWSTR ExpandTemplateVariables(LPCWSTR pszTemplate, LONG* pCursorOffset);
void InsertTemplate(int nTemplateIndex, BOOL bAnyFileType = FALSE);
static void ReadLocalizedValue(const WCHAR* pszData, LPCWSTR pszSection, LPCWSTR pszKey, LPCWSTR pszLangCode,
                               LPWSTR pszValue, DWORD cchValue, LPCWSTR pszDefault);
BOOL IsExtensionInList(const WCHAR *szExt, const WCHAR *szList);
void LoadFileTypes(const std::vector<INISource>& sources);
int PopulateTemplateMenu(HMENU hMenu, BOOL bForToolsMenu, int nIdBase, int nType);
void ShowTemplatePickerMenu(HWND hwnd);
void BuildTemplateMenu(HWND hwnd);
void BuildFileNewMenu(HWND hwnd);
void BuildResumeFilesMenu(HWND hwnd);
void ClearAllResumeFiles(HWND hwnd);
void SaveZoomLevelToINI();

// Autocorrection system functions
void LoadAutocorrectionTables();
void LoadAutocorrectionTables(const std::vector<INISource>& sources);
void RebuildTypingAutocorrectionIndex();
void ApplyAutocorrectionTable(int tableIdx);
void ApplyTypingAutocorrectionAtCaret(HWND hwnd);
void ApplyReplAutocorrections(LPWSTR& pszText);
void BuildAutocorrectionMenu(HWND hwnd);

// Date/Time formatting functions (Phase 2.10, ToDo #3)
void FormatDateByFlag(SYSTEMTIME* pst, DWORD dwFlags, WCHAR* pszOutput, size_t cchMax);
void FormatTimeByFlag(SYSTEMTIME* pst, DWORD dwFlags, WCHAR* pszOutput, size_t cchMax);
void FormatDateByString(SYSTEMTIME* pst, LPCWSTR pszFormat, WCHAR* pszOutput, size_t cchMax);
void FormatTimeByString(SYSTEMTIME* pst, LPCWSTR pszFormat, WCHAR* pszOutput, size_t cchMax);

// Search functions (Phase 2.9)
LPWSTR ParseEscapeSequences(LPCWSTR pszInput);
LONG FindTextInDocument(LPCWSTR pszSearchText, BOOL bMatchCase, BOOL bWholeWord, BOOL bSearchDown, LONG nStartPos);
BOOL DoFind(BOOL bSearchDown, BOOL bSilent = FALSE);
INT_PTR CALLBACK DlgFindProc(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam);
void LoadFindHistory();
void SaveFindHistory();
void SaveFindOptions();
void AddToFindHistory(LPCWSTR pszText);
int LoadHistoryList(LPCWSTR pszSection, WCHAR history[][MAX_SEARCH_TEXT], int maxCount);

// Replace functions (Phase 2.9.2)
void UpdateDialogMode(HWND hDlg, BOOL bReplaceMode);
LPWSTR ExpandReplacePlaceholder(LPCWSTR pszReplace, LPCWSTR pszMatched);
void DoReplace();
void DoReplaceAll();
void LoadReplaceHistory();
void SaveReplaceHistory();
void AddToReplaceHistory(LPCWSTR pszText);

// INI file functions
BOOL ReadINIValue(LPCWSTR pszIniPath, LPCWSTR pszSection, LPCWSTR pszKey, LPWSTR pszValue, DWORD dwSize, LPCWSTR pszDefault);
int ReadINIInt(LPCWSTR pszIniPath, LPCWSTR pszSection, LPCWSTR pszKey, int nDefault);
static BOOL ReadINIValueFromData(const WCHAR* pszData, LPCWSTR pszSection, LPCWSTR pszKey, LPWSTR pszValue, DWORD cchValue, LPCWSTR pszDefault);
static int ReadINIIntFromData(const WCHAR* pszData, LPCWSTR pszSection, LPCWSTR pszKey, int nDefault);
static BOOL LoadINIFileToBuffer(LPCWSTR pszFilePath, std::wstring& outData);
static void LogAddonMessage(LPCWSTR pszMessage);
static void LogFilterDebug(LPCWSTR pszMessage);
static void InitDpiApis();
static UINT GetDpiForHwnd(HWND hwnd);
BOOL WriteINIValue(LPCWSTR pszIniPath, LPCWSTR pszSection, LPCWSTR pszKey, LPCWSTR pszValue);
BOOL EnsureIniCacheLoaded();
BOOL FlushIniCache();
BOOL ReplaceINISection(LPCWSTR pszIniPath, LPCWSTR pszSection, const std::wstring& sectionContent);
void AppendKeyValueLine(std::wstring& section, LPCWSTR pszKey, LPCWSTR pszValue);
void AppendIndexedLine(std::wstring& section, LPCWSTR pszKeyPrefix, int index, LPCWSTR pszValue);
void BuildHistorySection(std::wstring& section, LPCWSTR pszSectionName, const WCHAR history[][MAX_SEARCH_TEXT], int count);

// Resume file functions (Phase 2.6)
enum ResumeFileSaveMode {
    RESUME_SAVE_WITH_INI = 0,      // Normal save, register in INI (default)
    RESUME_SAVE_WITHOUT_INI = 1    // Shutdown save, don't register yet (for two-phase commit)
};

BOOL GetRichEditorTempDir(WCHAR* pszPath, DWORD dwSize);
BOOL EnsureRichEditorTempDirExists();
BOOL GenerateResumeFileName(const WCHAR* pszOriginalPath, WCHAR* pszResumeFile, DWORD dwSize);
void WriteResumeToINI(const WCHAR* pszResumeFile, const WCHAR* pszOriginalPath);
BOOL ReadResumeFromINI(WCHAR* pszResumeFile, DWORD dwResumeSize, WCHAR* pszOriginalPath, DWORD dwOriginalSize);
void ClearResumeFromINI();
BOOL DeleteResumeFile(const WCHAR* pszResumeFile);
BOOL SaveToResumeFile(ResumeFileSaveMode mode = RESUME_SAVE_WITH_INI);
BOOL CreateElevatedSaveStagingFile(WCHAR* pszStagingPath, DWORD cchPath);
BOOL RunElevatedSave(LPCWSTR pszStagingPath, LPCWSTR pszTargetPath, DWORD* pLastError);
void FinalizeSuccessfulSave(LPCWSTR pszFileName, BOOL bClearResumeState);
BOOL PerformElevatedSave(LPCWSTR pszTargetPath);
BOOL ElevatedSaveWorker(LPCWSTR pszStagingPath, LPCWSTR pszTargetPath);

// REPL filter functions (Phase 2.5)
void StartREPLFilter(int filterIndex);
void ExitREPLMode();
void SendLineToREPL();
void SendTabToREPL();
void InsertREPLOutput(LPCWSTR pszOutput);
void ReplaceREPLInput(LPCWSTR pszCompletion);
DWORD WINAPI REPLStdoutThread(LPVOID lpParam);
DWORD WINAPI REPLStderrThread(LPVOID lpParam);
REPLEOLMode DetectEOL(LPCSTR pszOutput, size_t len);
BOOL DetectPrompt(LPCWSTR pszLine, LPCWSTR pszPromptEnd, int* pInputStart);
void StripANSIEscapes(LPWSTR pszText);

//============================================================================
// MsgBoxRes — load two resource strings and show a MessageBox in one call
//============================================================================
static inline int MsgBoxRes(HWND hParent, UINT uMsgID, UINT uTitleID, UINT uFlags) {
    WCHAR szMsg[512], szTitle[128];
    LoadStringResource(uMsgID, szMsg, 512);
    LoadStringResource(uTitleID, szTitle, 128);
    return MessageBox(hParent, szMsg, szTitle, uFlags);
}

//============================================================================
// InitDpiApis - Load DPI functions at runtime for graceful fallback
//============================================================================
static void InitDpiApis()
{
    HMODULE hUser32 = GetModuleHandle(L"user32.dll");
    if (hUser32) {
        pfnGetDpiForWindow = (PFN_GetDpiForWindow)(void*)
            GetProcAddress(hUser32, "GetDpiForWindow");
        pfnEnableNonClientDpiScaling = (PFN_EnableNonClientDpiScaling)(void*)
            GetProcAddress(hUser32, "EnableNonClientDpiScaling");
    }
}

//============================================================================
// GetDpiForHwnd - Query effective DPI for a window (fallback to DC query)
//============================================================================
static UINT GetDpiForHwnd(HWND hwnd)
{
    if (pfnGetDpiForWindow && hwnd) {
        UINT dpi = pfnGetDpiForWindow(hwnd);
        if (dpi > 0) return dpi;
    }
    // Fallback: query the DC (returns system DPI when DPI-unaware or on older OS)
    HDC hdc = GetDC(hwnd);
    if (hdc) {
        UINT dpi = (UINT)GetDeviceCaps(hdc, LOGPIXELSX);
        ReleaseDC(hwnd, hdc);
        if (dpi > 0) return dpi;
    }
    return USER_DEFAULT_SCREEN_DPI;
}

//============================================================================
// WinMain - Entry Point
//============================================================================
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /* hPrevInstance */,
                    LPWSTR /* lpCmdLine */, int nCmdShow)
{
    // Initialize common controls
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    // Load DPI functions early (before any window creation)
    InitDpiApis();

    // Parse command line arguments early (needed for elevated save mode)
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    WCHAR szCommandLineFile[EXTENDED_PATH_MAX] = L"";
    WCHAR szElevatedStaging[EXTENDED_PATH_MAX] = L"";
    WCHAR szElevatedTarget[EXTENDED_PATH_MAX] = L"";
    BOOL bElevatedSaveMode = FALSE;
    BOOL bCmdNoMRU = FALSE;
    BOOL bCmdReadOnly = FALSE;
    
    // Parse arguments: look for /nomru option and filename
    // /nomru can appear before or after the filename
    // Examples: RichEditor.exe file.json /nomru
    //           RichEditor.exe /nomru file.json
    for (int i = 1; i < argc; i++) {
        if (_wcsicmp(argv[i], L"/nomru") == 0) {
            bCmdNoMRU = TRUE;
        } else if (_wcsicmp(argv[i], L"/readonly") == 0) {
            bCmdReadOnly = TRUE;
        } else if (_wcsicmp(argv[i], L"/elevated-save") == 0) {
            if (i + 2 < argc) {
                wcscpy_s(szElevatedStaging, EXTENDED_PATH_MAX, argv[i + 1]);
                wcscpy_s(szElevatedTarget, EXTENDED_PATH_MAX, argv[i + 2]);
                bElevatedSaveMode = TRUE;
                i += 2;
            }
        } else if (argv[i][0] != L'\0' && szCommandLineFile[0] == L'\0') {
            // First non-option argument is the filename
            wcscpy_s(szCommandLineFile, EXTENDED_PATH_MAX, argv[i]);
        }
    }

    if (argv) {
        LocalFree(argv);
    }

    if (bElevatedSaveMode) {
        BOOL bResult = ElevatedSaveWorker(szElevatedStaging, szElevatedTarget);
        return bResult ? 0 : (GetLastError() ? GetLastError() : 1);
    }

    // Create default INI and load settings (must be before LoadRichEditLibrary)
    OleInitialize(NULL);    // Required for TOM (ITextDocument) and RichEdit OLE support
    CreateDefaultINI();
    EnsureIniCacheLoaded();
    LoadSettings();
    
    // Command-line options override settings
    if (bCmdNoMRU) {
        g_bNoMRU = TRUE;
    }
    if (bCmdReadOnly) {
        g_bReadOnly = TRUE;
    }
    
    // Load RichEdit library (uses custom path from INI if specified)
    if (!LoadRichEditLibrary()) {
        MsgBoxRes(NULL, IDS_RICHEDIT_LOAD_FAILED, IDS_ERROR, MB_ICONERROR);
        return 1;
    }

    // Register window class
    WNDCLASSEX wc = {};
    wc.cbSize = sizeof(WNDCLASSEX);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW);
    wc.lpszMenuName = MAKEINTRESOURCE(IDR_MENU_MAIN);
    wc.lpszClassName = L"RichEditorClass";
    wc.hIconSm = LoadIcon(NULL, IDI_APPLICATION);
    
    if (!RegisterClassEx(&wc)) {
        MsgBoxRes(NULL, IDS_WINDOW_REG_FAILED, IDS_ERROR, MB_ICONERROR);
        return 1;
    }
    
    // Create main window (80% of work area, centered, with reasonable bounds)
    // Use work area instead of screen to respect taskbar and other system UI
    RECT rcWork;
    SystemParametersInfo(SPI_GETWORKAREA, 0, &rcWork, 0);
    int workWidth = rcWork.right - rcWork.left;
    int workHeight = rcWork.bottom - rcWork.top;
    
    // Default to 80% of work area
    int windowWidth = (workWidth * 80) / 100;
    int windowHeight = (workHeight * 80) / 100;
    
    // Enforce reasonable bounds: minimum 640x480 (DPI-scaled), maximum work area size
    // Note: g_nDpi is still 96 here (window not yet created), but once DPI-aware the
    // work area is already in physical pixels, so the minimum just needs to be reasonable.
    // WM_GETMINMAXINFO enforces the scaled minimum during subsequent resizes.
    int minW = ScaleDpi(640, g_nDpi);
    int minH = ScaleDpi(480, g_nDpi);
    if (windowWidth < minW) windowWidth = (workWidth < minW) ? workWidth : minW;
    if (windowHeight < minH) windowHeight = (workHeight < minH) ? workHeight : minH;
    if (windowWidth > workWidth) windowWidth = workWidth;
    if (windowHeight > workHeight) windowHeight = workHeight;
    
    // Center in work area (not screen, so it appears correctly with taskbar)
    int x = rcWork.left + (workWidth - windowWidth) / 2;
    int y = rcWork.top + (workHeight - windowHeight) / 2;
    
    g_hWndMain = CreateWindowEx(
        0,
        L"RichEditorClass",
        L"RichEditor",  // Temporary title, will be updated in WM_CREATE
        WS_OVERLAPPEDWINDOW,
        x, y, windowWidth, windowHeight,
        NULL, NULL, hInstance, NULL
    );
    
    if (!g_hWndMain) {
        MsgBoxRes(NULL, IDS_WINDOW_CREATE_FAILED, IDS_ERROR, MB_ICONERROR);
        return 1;
    }
    
    // Load accelerators - use dynamic table with template shortcuts
    g_hAccel = BuildAcceleratorTable();
    
    // Show window
    ShowWindow(g_hWndMain, nCmdShow);
    UpdateWindow(g_hWndMain);
    
    // Command-line arguments have precedence over resume files
    // This allows RichEditor to be used as a file viewer while preserving
    // unsaved work for the next launch without arguments
    if (szCommandLineFile[0] != L'\0') {
        DWORD dwAttrib = GetFileAttributes(szCommandLineFile);
        if (dwAttrib == INVALID_FILE_ATTRIBUTES) {
            // Path doesn't exist: warn and offer the Open dialog for correction
            ShowPathNotFound(g_hWndMain, szCommandLineFile);
            WCHAR szParent[EXTENDED_PATH_MAX];
            GetFirstExistingAncestor(szCommandLineFile, szParent, EXTENDED_PATH_MAX);
            ShowOpenDialogAt(szParent, szCommandLineFile);
        } else if (dwAttrib & FILE_ATTRIBUTE_DIRECTORY) {
            // It's a folder: open the dialog preset to it
            ShowOpenDialogAt(szCommandLineFile, NULL);
        } else {
            // Existing file: original behavior unchanged
            // Pass FALSE to not delete resume file (user might have multiple instances)
            LoadTextFile(szCommandLineFile, FALSE);
            // Add to MRU (respects g_bNoMRU flag set by /nomru command-line option)
            AddToMRU(szCommandLineFile);
            // DON'T clear resume from INI - defer recovery to next launch without args
        }
    } else {
        // No command-line file — check for resume file from previous session.
        // Note: szCommandLineFile is only set by a non-flag argument (line ~949),
        // so /nomru and /readonly alone do NOT suppress resume detection here.
        WCHAR szResumeFile[EXTENDED_PATH_MAX];
        WCHAR szOriginalPath[EXTENDED_PATH_MAX];

        if (ReadResumeFromINI(szResumeFile, EXTENDED_PATH_MAX,
                              szOriginalPath, EXTENDED_PATH_MAX)) {
            // Check if the resume file is reachable on this machine.
            DWORD dwAttrib = GetFileAttributes(szResumeFile);
            if (dwAttrib != INVALID_FILE_ATTRIBUTES) {
                // File is present — load it.
                BOOL bPrevNoMRU = g_bNoMRU;
                g_bNoMRU = TRUE;

                if (LoadTextFile(szResumeFile, FALSE)) {
                    if (szOriginalPath[0] != L'\0') {
                        SetDocumentPath(szOriginalPath);
                    } else {
                        g_szFileName[0] = L'\0';
                        g_szFileTitle[0] = L'\0';
                    }

                    wcscpy(g_szResumeFilePath, szResumeFile);
                    wcscpy(g_szOriginalFilePath, szOriginalPath);
                    g_bIsResumedFile = TRUE;
                    g_bModified = TRUE;
                    SetDocumentEncoding(ReadResumeEncodingFromINI());

                    UpdateTitle(g_hWndMain);
                    UpdateStatusBar();
                }

                g_bNoMRU = bPrevNoMRU;

                // Clear the INI entry only after a successful load attempt.
                // The file stays on disk until the user saves or discards it.
                ClearResumeFromINI();
            } else {
                ReportMissingResumeFile(szResumeFile, GetLastError());
            }
        }
    }
    
    // Re-display addon status on status bar after file load (LoadTextFile's
    // UpdateStatusBar overwrites it with cursor position info)
    if (g_szAddonStatus[0] != L'\0' && g_hWndStatus) {
        SendMessage(g_hWndStatus, SB_SETTEXT, 0, (LPARAM)g_szAddonStatus);
    }

    // Message loop
    MSG msg;
    while (GetMessage(&msg, NULL, 0, 0)) {
        // Handle modeless Find dialog (Phase 2.9)
        if (g_hDlgFind && IsDialogMessage(g_hDlgFind, &msg)) {
            continue;
        }
        
        if (!TranslateAccelerator(g_hWndMain, g_hAccel, &msg)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }
    
    // Cleanup
    if (g_hAccel) {
        DestroyAcceleratorTable(g_hAccel);
    }
    if (g_hRichEditLib) {
        FreeLibrary(g_hRichEditLib);
    }
    OleUninitialize();
    
    return (int)msg.wParam;
}

//============================================================================
// ParseShortcut - Parse shortcut string like "Ctrl+Shift+F1" into VK code + modifiers
// Returns: TRUE if valid, FALSE if invalid
//============================================================================
BOOL ParseShortcut(LPCWSTR pszShortcut, WORD* pVirtualKey, BYTE* pModifiers)
{
    if (!pszShortcut || !pVirtualKey || !pModifiers) return FALSE;
    
    *pVirtualKey = 0;
    *pModifiers = FVIRTKEY;  // Always virtual key
    
    // Copy shortcut string for tokenization (max 64 chars)
    WCHAR szShortcut[64];
    wcsncpy(szShortcut, pszShortcut, 63);
    szShortcut[63] = L'\0';
    
    // Trim whitespace
    LPWSTR psz = szShortcut;
    while (*psz == L' ' || *psz == L'\t') psz++;
    
    if (*psz == L'\0') return FALSE;  // Empty string
    
    // Split by '+' and process tokens
    WCHAR* pToken = wcstok(psz, L"+");
    WCHAR szKeyName[32] = L"";
    
    while (pToken) {
        // Trim whitespace from token
        while (*pToken == L' ' || *pToken == L'\t') pToken++;
        LPWSTR pEnd = pToken + wcslen(pToken) - 1;
        while (pEnd > pToken && (*pEnd == L' ' || *pEnd == L'\t')) {
            *pEnd = L'\0';
            pEnd--;
        }
        
        // Check if it's a modifier (case-insensitive)
        if (_wcsicmp(pToken, L"Ctrl") == 0 || _wcsicmp(pToken, L"Control") == 0) {
            *pModifiers |= FCONTROL;
        } else if (_wcsicmp(pToken, L"Shift") == 0) {
            *pModifiers |= FSHIFT;
        } else if (_wcsicmp(pToken, L"Alt") == 0) {
            *pModifiers |= FALT;
        } else {
            // This is the key name (last token)
            wcscpy(szKeyName, pToken);
        }
        
        pToken = wcstok(NULL, L"+");
    }
    
    // Must have a key name
    if (szKeyName[0] == L'\0') return FALSE;
    
    // Look up key name in mapping table (case-insensitive)
    for (int i = 0; i < g_nKeyMapCount; i++) {
        if (_wcsicmp(szKeyName, g_KeyMap[i].szName) == 0) {
            *pVirtualKey = g_KeyMap[i].wVirtualKey;
            return TRUE;
        }
    }
    
    // Key name not found
    return FALSE;
}

//============================================================================
// IsShortcutReserved - Check if shortcut conflicts with built-in shortcuts
// Returns: TRUE if reserved (cannot be used), FALSE if available
//============================================================================
BOOL IsShortcutReserved(WORD wVirtualKey, BYTE fModifiers)
{
    for (int i = 0; g_ReservedShortcuts[i].szDescription != NULL; i++) {
        if (g_ReservedShortcuts[i].wVirtualKey == wVirtualKey &&
            g_ReservedShortcuts[i].fModifiers == fModifiers) {
            return TRUE;
        }
    }
    return FALSE;
}

//============================================================================
// ParseEscapeSequences - Convert C-style escape sequences to actual characters
// Input: pszInput - String with escape sequences (\n, \t, \xNN, \uNNNN)
// Returns: Allocated WCHAR* with parsed string (caller must free!)
// 
// Supported escapes:
//   \n  -> LF (0x0A)
//   \r  -> CR (0x0D)
//   \t  -> TAB (0x09)
//   \\  -> Backslash
//   \xNN -> Hex byte (e.g., \x41 = 'A')
//   \uNNNN -> Unicode codepoint (e.g., \u00E9 = 'é')
//   \c  -> Cursor placement sentinel (U+0002, STX) used in autocorrection
//          replace strings to mark where the caret should land after insertion
//
// Unknown escapes are preserved as literals (e.g., \q stays as \q)
//============================================================================
LPWSTR ParseEscapeSequences(LPCWSTR pszInput)
{
    if (!pszInput) return NULL;
    
    // Allocate output buffer (same size as input is always enough)
    size_t len = wcslen(pszInput);
    LPWSTR pszResult = (LPWSTR)malloc((len + 1) * sizeof(WCHAR));
    if (!pszResult) return NULL;
    
    const WCHAR* pSrc = pszInput;
    WCHAR* pDest = pszResult;
    
    while (*pSrc) {
        if (*pSrc == L'\\' && *(pSrc + 1)) {
            pSrc++;  // Skip backslash
            
            switch (*pSrc) {
                case L'n':
                    *pDest++ = L'\n';
                    pSrc++;
                    break;
                    
                case L'r':
                    *pDest++ = L'\r';
                    pSrc++;
                    break;
                    
                case L't':
                    *pDest++ = L'\t';
                    pSrc++;
                    break;
                    
                case L'\\':
                    *pDest++ = L'\\';
                    pSrc++;
                    break;

                case L'c':  // \c -> cursor placement sentinel (STX, U+0002)
                    *pDest++ = L'\x02';
                    pSrc++;
                    break;
                    
                case L'x':  // \xNN - hex byte
                {
                    pSrc++;  // Skip 'x'
                    
                    // Check if we have 2 hex digits
                    if (iswxdigit(pSrc[0]) && iswxdigit(pSrc[1])) {
                        WCHAR szHex[3] = {pSrc[0], pSrc[1], L'\0'};
                        WCHAR* pEnd;
                        long val = wcstol(szHex, &pEnd, 16);
                        *pDest++ = (WCHAR)val;
                        pSrc += 2;
                    } else {
                        // Invalid hex sequence - keep literal \x
                        *pDest++ = L'\\';
                        *pDest++ = L'x';
                    }
                    break;
                }
                
                case L'u':  // \uNNNN - Unicode codepoint
                {
                    pSrc++;  // Skip 'u'
                    
                    // Check if we have 4 hex digits
                    if (iswxdigit(pSrc[0]) && iswxdigit(pSrc[1]) &&
                        iswxdigit(pSrc[2]) && iswxdigit(pSrc[3])) {
                        WCHAR szHex[5] = {pSrc[0], pSrc[1], pSrc[2], pSrc[3], L'\0'};
                        WCHAR* pEnd;
                        long val = wcstol(szHex, &pEnd, 16);
                        *pDest++ = (WCHAR)val;
                        pSrc += 4;
                    } else {
                        // Invalid Unicode sequence - keep literal \u
                        *pDest++ = L'\\';
                        *pDest++ = L'u';
                    }
                    break;
                }
                
                default:
                    // Unknown escape — drop backslash, emit the character as-is.
                    // This makes '\' a universal escape prefix: '\X' → 'X' for
                    // any character X not listed above.  In particular '\=' → '='
                    // which is useful in autocorrection search keys.
                    *pDest++ = *pSrc++;
                    break;
            }
        } else {
            *pDest++ = *pSrc++;
        }
    }
    
    *pDest = L'\0';
    return pszResult;
}

//============================================================================
// LoadTemplates - Load template configurations from INI sources
// Accepts a list of INI data sources (main INI + addons).
// When called with an empty list, reads from the main INI cache only.
//============================================================================
void LoadTemplates(const std::vector<INISource>& sources)
{
    g_nTemplateCount = 0;

    // Pre-compute language code once
    WCHAR szLangCode[16];
    GetSystemLanguageCode(szLangCode, 16);

    for (size_t src = 0; src < sources.size(); src++) {
        const WCHAR* pszData = sources[src].pszData;
        if (!pszData || !pszData[0]) continue;

        int nCount = ReadINIIntFromData(pszData, L"Templates", L"Count", 0);
        BOOL bProbeMode = (nCount <= 0);
        if (nCount > MAX_TEMPLATES) nCount = MAX_TEMPLATES;

        for (int idx = 1; /* break below */; idx++) {
            if (!bProbeMode && idx > nCount) break;
            if (g_nTemplateCount >= MAX_TEMPLATES) {
                WCHAR szWarn[256];
                swprintf(szWarn, 256, L"[Addons] Template limit (%d) reached, skipping remaining templates.\r\n", MAX_TEMPLATES);
                LogAddonMessage(szWarn);
                break;
            }

            WCHAR szSection[32];
            swprintf(szSection, 32, L"Template%d", idx);

            WCHAR szName[MAX_TEMPLATE_NAME] = L"";
            ReadINIValueFromData(pszData, szSection, L"Name", szName, MAX_TEMPLATE_NAME, L"");
            if (szName[0] == L'\0') {
                if (bProbeMode) break;
                continue;
            }

            // Read FileExtension (needed for duplicate key)
            WCHAR szFileExt[MAX_TEMPLATE_FILEEXT] = L"";
            ReadINIValueFromData(pszData, szSection, L"FileExtension", szFileExt, MAX_TEMPLATE_FILEEXT, L"");

            // Duplicate check: key = source:Name:FileExtension
            WCHAR szKey[512];
            WCHAR szExistingKey[512];
            _snwprintf(szKey, 512, L"%s:%s:%s", sources[src].szSourceDir, szName, szFileExt);

            int nSlot = -1;
            for (int d = 0; d < g_nTemplateCount; d++) {
                _snwprintf(szExistingKey, 512, L"%s:%s:%s",
                           g_Templates[d].szSourceDir, g_Templates[d].szName,
                           g_Templates[d].szFileExtension);
                if (wcscmp(szKey, szExistingKey) == 0) {
                    nSlot = d;
                    break;
                }
            }
            if (nSlot >= 0) {
                WCHAR szMsg[512];
                WCHAR szTpl[256];
                WCHAR szTemplateType[32];
                LoadStringResource(IDS_TEMPLATE, szTemplateType, 32);
                LoadStringResource(IDS_ADDON_OVERRIDE_TPL, szTpl, 256);
                const WCHAR* pszDisplaySource = sources[src].szSourceDir[0]
                    ? sources[src].szSourceDir : L"RichEditor";
                WCHAR szSourceExt[512];
                _snwprintf(szSourceExt, 512, L"%s:%s", pszDisplaySource, szFileExt);
                _snwprintf(szMsg, 512, szTpl, szTemplateType, szName, szSourceExt, szFileExt);
                szMsg[511] = L'\0';
                size_t len = wcslen(szMsg);
                if (len + 2 < 512) { szMsg[len] = L'\r'; szMsg[len+1] = L'\n'; szMsg[len+2] = L'\0'; }
                LogAddonMessage(szMsg);
            } else {
                nSlot = g_nTemplateCount;
                g_nTemplateCount++;
            }

            ZeroMemory(&g_Templates[nSlot], sizeof(TemplateInfo));
            wcscpy(g_Templates[nSlot].szName, szName);
            wcscpy(g_Templates[nSlot].szSourceDir, sources[src].szSourceDir);

            // Basic fields
            ReadINIValueFromData(pszData, szSection, L"Description",
                                 g_Templates[nSlot].szDescription, MAX_TEMPLATE_DESC, L"");
            ReadINIValueFromData(pszData, szSection, L"Category",
                                 g_Templates[nSlot].szCategory, MAX_TEMPLATE_CATEGORY, L"");
            ReadINIValueFromData(pszData, szSection, L"FileExtension",
                                 g_Templates[nSlot].szFileExtension, MAX_TEMPLATE_FILEEXT, L"");

            // Template value with escape sequences
            WCHAR szTemplateRaw[MAX_TEMPLATE_VALUE];
            ReadINIValueFromData(pszData, szSection, L"Template",
                                 szTemplateRaw, MAX_TEMPLATE_VALUE, L"");
            LPWSTR pszParsed = ParseEscapeSequences(szTemplateRaw);
            if (pszParsed) {
                wcsncpy(g_Templates[nSlot].szTemplate, pszParsed, MAX_TEMPLATE_VALUE - 1);
                g_Templates[nSlot].szTemplate[MAX_TEMPLATE_VALUE - 1] = L'\0';
                free(pszParsed);
            } else {
                wcsncpy(g_Templates[nSlot].szTemplate, szTemplateRaw, MAX_TEMPLATE_VALUE - 1);
                g_Templates[nSlot].szTemplate[MAX_TEMPLATE_VALUE - 1] = L'\0';
            }

            // Localized name, description and category
            ReadLocalizedValue(pszData, szSection, L"Name", szLangCode,
                               g_Templates[nSlot].szLocalizedName, MAX_TEMPLATE_NAME, g_Templates[nSlot].szName);
            ReadLocalizedValue(pszData, szSection, L"Description", szLangCode,
                               g_Templates[nSlot].szLocalizedDescription, MAX_TEMPLATE_DESC, g_Templates[nSlot].szDescription);
            ReadLocalizedValue(pszData, szSection, L"Category", szLangCode,
                               g_Templates[nSlot].szLocalizedCategory, MAX_TEMPLATE_CATEGORY, L"");

            // Shortcut
            WCHAR szShortcut[64];
            ReadINIValueFromData(pszData, szSection, L"Shortcut", szShortcut, 64, L"");
            if (szShortcut[0] != L'\0') {
                WORD wVirtualKey;
                BYTE fModifiers;
                if (ParseShortcut(szShortcut, &wVirtualKey, &fModifiers)) {
                    if (IsShortcutReserved(wVirtualKey, fModifiers)) {
                        g_Templates[nSlot].wVirtualKey = 0;
                        g_Templates[nSlot].fModifiers = 0;
                    } else {
                        g_Templates[nSlot].wVirtualKey = wVirtualKey;
                        g_Templates[nSlot].fModifiers = fModifiers;
                    }
                } else {
                    g_Templates[nSlot].wVirtualKey = 0;
                    g_Templates[nSlot].fModifiers = 0;
                }
            } else {
                g_Templates[nSlot].wVirtualKey = 0;
                g_Templates[nSlot].fModifiers = 0;
            }
        }
    }
}

//============================================================================
// ReadLocalizedValue - Read Key.cs_CZ, then Key.cs, then fall back to pszDefault
//============================================================================
static void ReadLocalizedValue(const WCHAR* pszData, LPCWSTR pszSection, LPCWSTR pszKey, LPCWSTR pszLangCode,
                               LPWSTR pszValue, DWORD cchValue, LPCWSTR pszDefault)
{
    WCHAR szKey[64];
    _snwprintf(szKey, 64, L"%s.%s", pszKey, pszLangCode);
    szKey[63] = L'\0';
    ReadINIValueFromData(pszData, pszSection, szKey, pszValue, cchValue, L"");
    if (pszValue[0] == L'\0') {
        _snwprintf(szKey, 64, L"%s.%.2s", pszKey, pszLangCode);
        szKey[63] = L'\0';
        ReadINIValueFromData(pszData, pszSection, szKey, pszValue, cchValue, pszDefault);
    }
}

//============================================================================
// File types
//============================================================================
static int FindDocTypeByName(LPCWSTR pszName)
{
    for (int t = 0; t < g_nDocTypes; t++) {
        if (_wcsicmp(g_DocTypes[t].szName, pszName) == 0) return t;
    }
    return -1;
}

// Returns: the index of the type that has this extension, or -1
static int FindDocTypeOfExtension(LPCWSTR pszExtension)
{
    if (!pszExtension[0]) return -1;
    for (int t = 0; t < g_nDocTypes; t++) {
        if (IsExtensionInList(pszExtension, g_DocTypes[t].szExtensions)) return t;
    }
    return -1;
}

// The next name of a ',' or ';' list, without the spaces around it
// Returns: FALSE at the end of the list
static BOOL NextName(LPCWSTR& p, LPWSTR pszName, int cchName)
{
    while (*p == L' ' || *p == L',' || *p == L';') p++;
    if (!*p) return FALSE;
    int n = 0;
    while (*p && *p != L',' && *p != L';') {
        if (n < cchName - 1) pszName[n++] = *p;
        p++;
    }
    while (n > 0 && pszName[n - 1] == L' ') n--;
    pszName[n] = L'\0';
    return TRUE;
}

static void LogFileTypeProblem(LPCWSTR pszFormat, LPCWSTR pszName, LPCWSTR pszDetail)
{
    WCHAR szMsg[384];
    _snwprintf(szMsg, 384, pszFormat, pszName, pszDetail);
    szMsg[383] = L'\0';
    LogAddonMessage(szMsg);
}

//============================================================================
// AddDocType - Add or replace a file type; extensions are a ',' or ';' list
//============================================================================
static void AddDocType(LPCWSTR pszName, LPCWSTR pszDisplayName, LPCWSTR pszExtensions,
                       LPCWSTR pszUseFrom, BOOL bBuiltIn)
{
    int nExisting = FindDocTypeByName(pszName);
    if (nExisting >= 0) {
        // RichEditor.ini comes before the addons, so a later duplicate is ignored,
        // except over a built-in type, which the user may redefine
        if (!g_DocTypes[nExisting].bBuiltIn) {
            LogFileTypeProblem(L"[File types] \"%s\" is defined twice; the second definition is ignored.%s\r\n",
                               pszName, L"");
            return;
        }
        g_nDocTypes--;
        memmove(&g_DocTypes[nExisting], &g_DocTypes[nExisting + 1], (g_nDocTypes - nExisting) * sizeof(DocType));
    }
    if (g_nDocTypes >= MAX_DOC_TYPES) return;

    DocType& type = g_DocTypes[g_nDocTypes];
    ZeroMemory(&type, sizeof(type));
    wcsncpy_s(type.szName, 64, pszName, _TRUNCATE);
    wcsncpy_s(type.szDisplayName, 64, pszDisplayName, _TRUNCATE);
    wcsncpy_s(type.szUseFrom, 256, pszUseFrom, _TRUNCATE);
    type.bBuiltIn = bBuiltIn;
    WCHAR szExt[MAX_TEMPLATE_FILEEXT + 1];
    for (LPCWSTR p = pszExtensions; NextName(p, szExt, MAX_TEMPLATE_FILEEXT + 1); ) {
        LPWSTR pszExt = (szExt[0] == L'.') ? szExt + 1 : szExt;  // ".md" means md
        _wcslwr(pszExt);
        if (!pszExt[0] || wcslen(pszExt) >= MAX_TEMPLATE_FILEEXT) continue;
        if (FindDocTypeOfExtension(pszExt) >= 0) {
            LogFileTypeProblem(L"[File types] \"%s\": the extension %s belongs to another type and is ignored.\r\n",
                               pszName, pszExt);
            continue;
        }
        if (type.szExtensions[0]) wcsncat_s(type.szExtensions, 128, L";", _TRUNCATE);
        wcsncat_s(type.szExtensions, 128, pszExt, _TRUNCATE);
    }
    g_nDocTypes++;
}

//============================================================================
// LoadFileTypes - Build g_DocTypes; call after LoadTemplates
//============================================================================
void LoadFileTypes(const std::vector<INISource>& sources)
{
    g_nDocTypes = 0;
    WCHAR szText[64];
    LoadStringResource(IDS_TYPE_TEXT, szText, 64);
    AddDocType(L"Markdown", L"Markdown", L"md,markdown", L"", TRUE);
    AddDocType(L"Text", szText, L"txt", L"", TRUE);
    AddDocType(L"HTML", L"HTML", L"html,htm", L"", TRUE);

    WCHAR szLangCode[16];
    GetSystemLanguageCode(szLangCode, 16);
    for (size_t src = 0; src < sources.size(); src++) {
        const WCHAR* pszData = sources[src].pszData;
        if (!pszData) continue;
        for (int idx = 1; ; idx++) {
            WCHAR szSection[32], szName[64], szDisplay[64], szExtensions[256], szUseFrom[256];
            _snwprintf(szSection, 32, L"FileType%d", idx);
            ReadINIValueFromData(pszData, szSection, L"Name", szName, 64, L"");
            if (!szName[0]) break;
            ReadLocalizedValue(pszData, szSection, L"Name", szLangCode, szDisplay, 64, szName);
            ReadINIValueFromData(pszData, szSection, L"Extensions", szExtensions, 256, L"");
            ReadINIValueFromData(pszData, szSection, L"UseTemplatesFrom", szUseFrom, 256, L"");
            AddDocType(szName, szDisplay, szExtensions, szUseFrom, FALSE);
        }
    }

    // A template extension without a definition is a type of its own. If all its
    // templates share one category, that is the name it has always shown.
    for (int i = 0; i < g_nTemplateCount; i++) {
        LPCWSTR pszExt = g_Templates[i].szFileExtension;
        if (!pszExt[0] || FindDocTypeOfExtension(pszExt) >= 0) continue;
        LPCWSTR pszCategory = g_Templates[i].szLocalizedCategory[0] ? g_Templates[i].szLocalizedCategory
                                                                    : g_Templates[i].szCategory;
        for (int j = i + 1; j < g_nTemplateCount && pszCategory[0]; j++) {
            if (_wcsicmp(g_Templates[j].szFileExtension, pszExt) == 0 &&
                _wcsicmp(g_Templates[j].szCategory, g_Templates[i].szCategory) != 0) {
                pszCategory = L"";
            }
        }
        WCHAR szDisplay[64];
        // A category that is already the name of a type would replace that type
        if (!pszCategory[0] || FindDocTypeByName(pszCategory) >= 0) {
            _snwprintf(szDisplay, 64, L".%s", pszExt);
        } else {
            _snwprintf(szDisplay, 64, L"%s", pszCategory);
        }
        szDisplay[63] = L'\0';
        AddDocType(szDisplay, szDisplay, pszExt, L"", FALSE);
    }

    for (int t = 0; t < g_nDocTypes; t++) {
        WCHAR szName[64];
        for (LPCWSTR p = g_DocTypes[t].szUseFrom; NextName(p, szName, 64); ) {
            if (FindDocTypeByName(szName) < 0) {
                LogFileTypeProblem(L"[File types] \"%s\": UseTemplatesFrom names the unknown type \"%s\".\r\n",
                                   g_DocTypes[t].szName, szName);
            }
        }
    }
}

//============================================================================
// GetTemplateRank - How a template fits the type of the current document
// Returns: 0 = own type, 1.. = borrowed in the order of UseTemplatesFrom,
//          1000 = for all files, -1 = not available here
//============================================================================
static int GetTemplateRank(int nTemplateIndex)
{
    if (g_Templates[nTemplateIndex].szFileExtension[0] == L'\0') return 1000;
    int nType = FindDocTypeOfExtension(g_Templates[nTemplateIndex].szFileExtension);
    int nDocType = FindDocTypeOfExtension(g_szCurrentFileExtension);
    if (nType < 0 || nDocType < 0) return -1;
    if (nType == nDocType) return 0;
    WCHAR szName[64];
    int nRank = 1;
    for (LPCWSTR p = g_DocTypes[nDocType].szUseFrom; NextName(p, szName, 64); nRank++) {
        if (FindDocTypeByName(szName) == nType) return nRank;
    }
    return -1;
}

//============================================================================
// FindShortcutTemplate - The template a shortcut means in the current document
// Several file types may give a template the same shortcut; the best rank wins.
// Returns: template index, or -1 if none of them is available here
//============================================================================
static int FindTemplateOnKey(WORD wVirtualKey, BYTE fModifiers)
{
    int nBest = -1, nBestRank = 0;
    for (int i = 0; i < g_nTemplateCount; i++) {
        if (g_Templates[i].wVirtualKey != wVirtualKey || g_Templates[i].fModifiers != fModifiers) continue;
        int nRank = GetTemplateRank(i);
        if (nRank >= 0 && (nBest < 0 || nRank < nBestRank)) {
            nBest = i;
            nBestRank = nRank;
        }
    }
    return nBest;
}

static int FindShortcutTemplate(int nTemplateIndex)
{
    return FindTemplateOnKey(g_Templates[nTemplateIndex].wVirtualKey, g_Templates[nTemplateIndex].fModifiers);
}

// A built-in shortcut that templates may also use (F8) gives way to a template
// that fits the current document. Returns TRUE if one was inserted.
static BOOL InsertTemplateOnKey(WORD wVirtualKey, BYTE fModifiers)
{
    int nTemplate = FindTemplateOnKey(wVirtualKey, fModifiers);
    if (nTemplate < 0) return FALSE;
    InsertTemplate(nTemplate);
    return TRUE;
}

// Legacy no-arg overload: loads from main INI cache only
void LoadTemplates()
{
    EnsureIniCacheLoaded();
    std::vector<INISource> sources(1);
    sources[0].pszData = g_IniCache.data.c_str();
    sources[0].szSourceDir[0] = L'\0';
    LoadTemplates(sources);
}

//============================================================================
// BuildAcceleratorTable - Build dynamic accelerator table with built-in + template shortcuts
// Returns: HACCEL handle (caller must eventually DestroyAcceleratorTable)
//============================================================================
HACCEL BuildAcceleratorTable()
{
    // Count total accelerators needed
    const int BUILTIN_COUNT = 27;  // Built-in shortcuts (including Open Location, Reload, Mark)
    int nTemplateShortcuts = 0;
    
    for (int i = 0; i < g_nTemplateCount; i++) {
        if (g_Templates[i].wVirtualKey != 0) {
            nTemplateShortcuts++;
        }
    }
    
    int nTotalAccel = BUILTIN_COUNT + nTemplateShortcuts;
    
    // Allocate ACCEL array
    ACCEL* pAccel = (ACCEL*)malloc(nTotalAccel * sizeof(ACCEL));
    if (!pAccel) return NULL;
    
    int idx = 0;
    
    // Add built-in shortcuts (must match resource.rc order!)
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'N'; pAccel[idx++].cmd = ID_FILE_NEW;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'O'; pAccel[idx++].cmd = ID_FILE_OPEN;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'L'; pAccel[idx++].cmd = ID_FILE_OPENLOCATION;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'S'; pAccel[idx++].cmd = ID_FILE_SAVE;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'R'; pAccel[idx++].cmd = ID_FILE_RELOAD;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'Z'; pAccel[idx++].cmd = ID_EDIT_UNDO;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'Y'; pAccel[idx++].cmd = ID_EDIT_REDO;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'X'; pAccel[idx++].cmd = ID_EDIT_CUT;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'C'; pAccel[idx++].cmd = ID_EDIT_COPY;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'V'; pAccel[idx++].cmd = ID_EDIT_PASTE;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'A'; pAccel[idx++].cmd = ID_EDIT_SELECTALL;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'W'; pAccel[idx++].cmd = ID_VIEW_WORDWRAP;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = '0'; pAccel[idx++].cmd = ID_VIEW_ZOOM_RESET;
    pAccel[idx].fVirt = FVIRTKEY; pAccel[idx].key = VK_F5; pAccel[idx++].cmd = ID_EDIT_TIMEDATE;
    pAccel[idx].fVirt = FVIRTKEY; pAccel[idx].key = VK_F8; pAccel[idx++].cmd = ID_EDIT_MARK;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = VK_RETURN; pAccel[idx++].cmd = ID_TOOLS_EXECUTEFILTER;
    pAccel[idx].fVirt = FCONTROL | FSHIFT | FVIRTKEY; pAccel[idx].key = 'I'; pAccel[idx++].cmd = ID_TOOLS_START_INTERACTIVE;
    pAccel[idx].fVirt = FCONTROL | FSHIFT | FVIRTKEY; pAccel[idx].key = 'Q'; pAccel[idx++].cmd = ID_TOOLS_EXIT_INTERACTIVE;
    pAccel[idx].fVirt = FCONTROL | FSHIFT | FVIRTKEY; pAccel[idx].key = 'T'; pAccel[idx++].cmd = ID_TOOLS_INSERT_TEMPLATE;
    
    // Search shortcuts (Phase 2.9)
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'F'; pAccel[idx++].cmd = ID_SEARCH_FIND;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'H'; pAccel[idx++].cmd = ID_SEARCH_REPLACE;
    pAccel[idx].fVirt = FVIRTKEY; pAccel[idx].key = VK_F3; pAccel[idx++].cmd = ID_SEARCH_FIND_NEXT;
    pAccel[idx].fVirt = FSHIFT | FVIRTKEY; pAccel[idx].key = VK_F3; pAccel[idx++].cmd = ID_SEARCH_FIND_PREVIOUS;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = 'G'; pAccel[idx++].cmd = ID_SEARCH_GOTO_LINE;
    pAccel[idx].fVirt = FCONTROL | FVIRTKEY; pAccel[idx].key = VK_F2; pAccel[idx++].cmd = ID_SEARCH_TOGGLE_BOOKMARK;
    pAccel[idx].fVirt = FVIRTKEY; pAccel[idx].key = VK_F2; pAccel[idx++].cmd = ID_SEARCH_NEXT_BOOKMARK;
    pAccel[idx].fVirt = FSHIFT | FVIRTKEY; pAccel[idx].key = VK_F2; pAccel[idx++].cmd = ID_SEARCH_PREV_BOOKMARK;
    
    // Add template shortcuts
    for (int i = 0; i < g_nTemplateCount; i++) {
        if (g_Templates[i].wVirtualKey != 0) {
            pAccel[idx].fVirt = g_Templates[i].fModifiers;
            pAccel[idx].key = g_Templates[i].wVirtualKey;
            pAccel[idx].cmd = ID_TOOLS_TEMPLATE_BASE + i;
            idx++;
        }
    }
    
    // Create accelerator table
    HACCEL hAccel = CreateAcceleratorTable(pAccel, nTotalAccel);
    free(pAccel);
    
    return hAccel;
}

//============================================================================
// ExtractFileExtension - Extract file extension from path (without dot)
// Wrapper around PathFindExtensionW() from shlwapi.dll
// Example: "file.txt" -> "txt", "file.md" -> "md", "file" -> ""
//============================================================================
void ExtractFileExtension(LPCWSTR pszFilePath, LPWSTR pszExt, DWORD dwExtSize)
{
    if (!pszFilePath || !pszExt || dwExtSize == 0) return;
    
    pszExt[0] = L'\0';  // Default: no extension
    
    // Use shlwapi.dll function to find extension. Only in the file name, because
    // the function is limited to MAX_PATH characters.
    LPCWSTR pszExtWithDot = PathFindExtensionW(PathFindFileNameW(pszFilePath));
    
    // PathFindExtensionW returns pointer to dot (or empty string if no extension)
    if (pszExtWithDot && pszExtWithDot[0] == L'.') {
        // Copy extension without the dot
        wcsncpy(pszExt, pszExtWithDot + 1, dwExtSize - 1);
        pszExt[dwExtSize - 1] = L'\0';
        
        // Convert to lowercase for case-insensitive comparison
        for (WCHAR* p = pszExt; *p; p++) {
            *p = towlower(*p);
        }
    }
}

//============================================================================
// FormatDateByFlag - Format date using Windows API dwFlags (Phase 2.10, ToDo #3)
// dwFlags: DATE_SHORTDATE, DATE_LONGDATE, DATE_YEARMONTH, DATE_MONTHDAY
// Used by internal variables: %shortdate%, %longdate%, %yearmonth%, %monthday%
// Note: Function always succeeds with valid SYSTEMTIME and locale constant.
//       Result is not checked - catastrophic errors (out of memory) are not handled.
//============================================================================
void FormatDateByFlag(SYSTEMTIME* pst, DWORD dwFlags, WCHAR* pszOutput, size_t cchMax)
{
    GetDateFormatEx(
        LOCALE_NAME_USER_DEFAULT,
        dwFlags,
        pst,
        NULL,  // Use default format for locale
        pszOutput,
        (int)cchMax,
        NULL
    );
}

//============================================================================
// FormatTimeByFlag - Format time using Windows API dwFlags (Phase 2.10, ToDo #3)
// dwFlags: 0 (with seconds), TIME_NOSECONDS
// Used by internal variables: %longtime%, %shorttime%
// Note: Function always succeeds with valid SYSTEMTIME and locale constant.
//       Result is not checked - catastrophic errors (out of memory) are not handled.
//============================================================================
void FormatTimeByFlag(SYSTEMTIME* pst, DWORD dwFlags, WCHAR* pszOutput, size_t cchMax)
{
    GetTimeFormatEx(
        LOCALE_NAME_USER_DEFAULT,
        dwFlags,
        pst,
        NULL,  // Use default format for locale
        pszOutput,
        (int)cchMax
    );
}

//============================================================================
// FormatDateByString - Format date using custom format string (Phase 2.10, ToDo #3)
// Format syntax: https://learn.microsoft.com/en-us/windows/win32/intl/day--month--year--and-era-format-pictures
// Supports format specifiers (yyyy, MM, dd, etc.) and literal text (enclosed in 'quotes')
// Examples: yyyy-MM-dd, dd.MM.yyyy, 'Day 'dd' of 'MMMM', 'yyyy
// Note: Invalid format strings are NOT validated - they produce undefined output.
//       Per Microsoft docs: "returns no errors for bad format string, just forms best possible date string"
//       Example: "INVALID_FORMAT" → "INVALID_FOR1AT" (M replaced with month number, rest unchanged)
//============================================================================
void FormatDateByString(SYSTEMTIME* pst, LPCWSTR pszFormat, WCHAR* pszOutput, size_t cchMax)
{
    if (pszFormat == NULL || pszFormat[0] == L'\0') {
        // Empty format - fall back to default %shortdate%
        FormatDateByFlag(pst, DATE_SHORTDATE, pszOutput, cchMax);
        return;
    }
    
    GetDateFormatEx(
        LOCALE_NAME_USER_DEFAULT,
        0,  // No flags when using custom format
        pst,
        pszFormat,
        pszOutput,
        (int)cchMax,
        NULL
    );
}

//============================================================================
// FormatTimeByString - Format time using custom format string (Phase 2.10, ToDo #3)
// Format syntax: https://learn.microsoft.com/en-us/windows/win32/intl/time-format-pictures
// Supports format specifiers (HH, mm, ss, tt, etc.) and literal text (enclosed in 'quotes')
// Examples: HH:mm:ss, h:mm tt, 'at 'h:mm' 'tt
// Note: Invalid format strings are NOT validated - they produce undefined output.
//       Per Microsoft docs: "returns no errors for bad format string, just forms best possible time string"
//============================================================================
void FormatTimeByString(SYSTEMTIME* pst, LPCWSTR pszFormat, WCHAR* pszOutput, size_t cchMax)
{
    if (pszFormat == NULL || pszFormat[0] == L'\0') {
        // Empty format - fall back to default HH:mm via GetTimeFormatEx
        GetTimeFormatEx(
            LOCALE_NAME_USER_DEFAULT,
            TIME_NOSECONDS,
            pst,
            L"HH:mm",  // Explicit fallback format
            pszOutput,
            (int)cchMax
        );
        return;
    }
    
    GetTimeFormatEx(
        LOCALE_NAME_USER_DEFAULT,
        0,  // No flags when using custom format
        pst,
        pszFormat,
        pszOutput,
        (int)cchMax
    );
}

//============================================================================
// UpdateFileExtension - Update g_szCurrentFileExtension based on current filename
// Also rebuilds template menu to show only relevant templates
//============================================================================
void UpdateFileExtension(LPCWSTR pszFilePath)
{
    if (pszFilePath && pszFilePath[0] != L'\0') {
        ExtractFileExtension(pszFilePath, g_szCurrentFileExtension, MAX_TEMPLATE_FILEEXT);
    } else {
        // No file (Untitled) - default to txt
        wcscpy(g_szCurrentFileExtension, L"txt");
    }
    
    // Rebuild template menu to filter by new extension
    if (g_hWndMain) {
        BuildTemplateMenu(g_hWndMain);
    }
}

//============================================================================
// ExpandTemplateVariables - Replace %varname% with actual values
// Returns: Allocated string (caller must free()), or NULL on failure
// pCursorOffset: Receives cursor position offset (-1 if no %cursor%)
//============================================================================
LPWSTR ExpandTemplateVariables(LPCWSTR pszTemplate, LONG* pCursorOffset)
{
    if (!pszTemplate) return NULL;
    
    // Allocate output buffer (max 64 KB for expanded template)
    const DWORD MAX_EXPANDED = 65536;
    LPWSTR pszOutput = (LPWSTR)malloc(MAX_EXPANDED * sizeof(WCHAR));
    if (!pszOutput) return NULL;
    
    *pCursorOffset = -1;  // No cursor marker found yet
    BOOL bCursorFound = FALSE;
    
    DWORD outIdx = 0;
    const WCHAR* p = pszTemplate;
    
    while (*p && outIdx < MAX_EXPANDED - 1) {
        if (*p == L'%') {
            // Potential variable
            const WCHAR* pVarStart = p + 1;
            const WCHAR* pVarEnd = wcschr(pVarStart, L'%');
            
            if (pVarEnd) {
                // Extract variable name
                size_t varLen = pVarEnd - pVarStart;
                WCHAR szVarName[64];
                
                if (varLen < 63) {
                    wcsncpy(szVarName, pVarStart, varLen);
                    szVarName[varLen] = L'\0';
                    
                    // Convert to lowercase for case-insensitive comparison
                    for (WCHAR* pv = szVarName; *pv; pv++) {
                        *pv = towlower(*pv);
                    }
                    
                    // Handle variables
                    if (wcscmp(szVarName, L"cursor") == 0) {
                        // %cursor% - Mark cursor position
                        if (!bCursorFound) {
                            *pCursorOffset = (LONG)outIdx;
                            bCursorFound = TRUE;
                        }
                        // Don't insert anything for cursor
                        p = pVarEnd + 1;
                        continue;
                    } else if (wcscmp(szVarName, L"selection") == 0) {
                        // %selection% - Insert current selection
                        CHARRANGE cr = RE_GetSel(g_hWndEdit);
                        
                        if (cr.cpMin != cr.cpMax) {
                            int selLen = cr.cpMax - cr.cpMin;
                            LPWSTR pszSel = (LPWSTR)malloc((selLen + 1) * sizeof(WCHAR));
                            if (pszSel) {
                                RE_GetTextRange(g_hWndEdit, cr.cpMin, cr.cpMax, pszSel);
                                pszSel[selLen] = L'\0';
                                
                                // Copy selection to output
                                for (int i = 0; i < selLen && outIdx < MAX_EXPANDED - 1; i++) {
                                    pszOutput[outIdx++] = pszSel[i];
                                }
                                
                                free(pszSel);
                            }
                        }
                        p = pVarEnd + 1;
                        continue;
                    } else {
                        // Table-driven date/time variables (Phase 2.10, ToDo #3)
                        typedef void (*FmtFunc)(SYSTEMTIME*, DWORD, WCHAR*, size_t);
                        static const struct { const WCHAR* name; FmtFunc fn; DWORD flags; } dtVars[] = {
                            { L"shortdate", FormatDateByFlag, DATE_SHORTDATE },
                            { L"longdate",  FormatDateByFlag, DATE_LONGDATE  },
                            { L"yearmonth", FormatDateByFlag, DATE_YEARMONTH },
                            { L"monthday",  FormatDateByFlag, DATE_MONTHDAY  },
                            { L"longtime",  FormatTimeByFlag, 0              },
                            { L"shorttime", FormatTimeByFlag, TIME_NOSECONDS },
                        };
                        BOOL bHandled = FALSE;
                        for (size_t dti = 0; dti < _countof(dtVars); dti++) {
                            if (wcscmp(szVarName, dtVars[dti].name) == 0) {
                                SYSTEMTIME st;
                                GetLocalTime(&st);
                                WCHAR szBuf[128];
                                dtVars[dti].fn(&st, dtVars[dti].flags, szBuf, 128);
                                for (const WCHAR* ps = szBuf; *ps && outIdx < MAX_EXPANDED - 1; ps++)
                                    pszOutput[outIdx++] = *ps;
                                p = pVarEnd + 1;
                                bHandled = TRUE;
                                break;
                            }
                        }
                        if (bHandled) continue;
                    }

                    if (wcscmp(szVarName, L"date") == 0) {
                        // %date% - Configurable date format (Phase 2.10, ToDo #3)
                        // Uses DateFormat INI setting (can be internal variable or custom format)
                        SYSTEMTIME st;
                        GetLocalTime(&st);
                        WCHAR szDate[128];
                        
                        // Check if DateFormat is an internal variable (exclusive mode)
                        if (wcscmp(g_szDateFormat, L"%shortdate%") == 0) {
                            FormatDateByFlag(&st, DATE_SHORTDATE, szDate, 128);
                        } else if (wcscmp(g_szDateFormat, L"%longdate%") == 0) {
                            FormatDateByFlag(&st, DATE_LONGDATE, szDate, 128);
                        } else if (wcscmp(g_szDateFormat, L"%yearmonth%") == 0) {
                            FormatDateByFlag(&st, DATE_YEARMONTH, szDate, 128);
                        } else if (wcscmp(g_szDateFormat, L"%monthday%") == 0) {
                            FormatDateByFlag(&st, DATE_MONTHDAY, szDate, 128);
                        } else {
                            // Not an internal variable - treat as custom format string
                            FormatDateByString(&st, g_szDateFormat, szDate, 128);
                        }
                        
                        for (const WCHAR* pd = szDate; *pd && outIdx < MAX_EXPANDED - 1; pd++) {
                            pszOutput[outIdx++] = *pd;
                        }
                        p = pVarEnd + 1;
                        continue;
                        
                    } else if (wcscmp(szVarName, L"time") == 0) {
                        // %time% - Configurable time format (Phase 2.10, ToDo #3)
                        // Uses TimeFormat INI setting (can be internal variable or custom format)
                        SYSTEMTIME st;
                        GetLocalTime(&st);
                        WCHAR szTime[128];
                        
                        // Check if TimeFormat is an internal variable (exclusive mode)
                        if (wcscmp(g_szTimeFormat, L"%longtime%") == 0) {
                            FormatTimeByFlag(&st, 0, szTime, 128);  // With seconds
                        } else if (wcscmp(g_szTimeFormat, L"%shorttime%") == 0) {
                            FormatTimeByFlag(&st, TIME_NOSECONDS, szTime, 128);
                        } else {
                            // Not an internal variable - treat as custom format string
                            FormatTimeByString(&st, g_szTimeFormat, szTime, 128);
                        }
                        
                        for (const WCHAR* pt = szTime; *pt && outIdx < MAX_EXPANDED - 1; pt++) {
                            pszOutput[outIdx++] = *pt;
                        }
                        p = pVarEnd + 1;
                        continue;
                        
                    } else if (wcscmp(szVarName, L"clipboard") == 0) {
                        // %clipboard% - Insert clipboard text
                        if (OpenClipboard(g_hWndMain)) {
                            HANDLE hData = GetClipboardData(CF_UNICODETEXT);
                            if (hData) {
                                LPCWSTR pszClip = (LPCWSTR)GlobalLock(hData);
                                if (pszClip) {
                                    for (const WCHAR* pc = pszClip; *pc && outIdx < MAX_EXPANDED - 1; pc++) {
                                        pszOutput[outIdx++] = *pc;
                                    }
                                    GlobalUnlock(hData);
                                }
                            }
                            CloseClipboard();
                        }
                        p = pVarEnd + 1;
                        continue;
                    } else {
                        // Unknown variable - leave as literal
                        pszOutput[outIdx++] = L'%';
                        for (size_t i = 0; i < varLen && outIdx < MAX_EXPANDED - 1; i++) {
                            pszOutput[outIdx++] = pVarStart[i];
                        }
                        if (outIdx < MAX_EXPANDED - 1) {
                            pszOutput[outIdx++] = L'%';
                        }
                        p = pVarEnd + 1;
                        continue;
                    }
                }
            }
        }
        
        // Regular character
        pszOutput[outIdx++] = *p++;
    }
    
    pszOutput[outIdx] = L'\0';
    return pszOutput;
}

//============================================================================
// InsertTemplate - Insert template at cursor position with variable expansion
// bAnyFileType: TRUE = the user chose it from the All Templates submenu, the only
// deliberate way to use a template of another file type
//============================================================================
void InsertTemplate(int nTemplateIndex, BOOL bAnyFileType)
{
    if (nTemplateIndex < 0 || nTemplateIndex >= g_nTemplateCount) return;
    
    // Block template insertion in read-only mode
    if (g_bReadOnly) return;
    
    TemplateInfo* pTemplate = &g_Templates[nTemplateIndex];
    
    // A template of an unrelated file type is like an unassigned key here
    if (!bAnyFileType && GetTemplateRank(nTemplateIndex) < 0) return;
    
    // Expand variables
    LONG nCursorOffset = -1;
    LPWSTR pszExpanded = ExpandTemplateVariables(pTemplate->szTemplate, &nCursorOffset);
    if (!pszExpanded) return;
    
    // Get current selection
    CHARRANGE crOriginal = RE_GetSel(g_hWndEdit);
    
    // Replace selection with expanded template
    SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)pszExpanded);
    
    // Position cursor if %cursor% was found
    if (nCursorOffset >= 0) {
        LONG cpCursor = crOriginal.cpMin + nCursorOffset;
        RE_SetSel(g_hWndEdit, cpCursor, cpCursor);
    }
    
    free(pszExpanded);
    
    // Mark document as modified
    g_bModified = TRUE;
    UpdateTitle(g_hWndMain);
}

//============================================================================
// AppendTemplateItem - Add one template to a menu, with its description if enabled
//============================================================================
static void AppendTemplateItem(HMENU hMenu, int nIdBase, int nTemplateIndex)
{
    const TemplateInfo& t = g_Templates[nTemplateIndex];
    WCHAR szMenuText[MAX_TEMPLATE_NAME + MAX_TEMPLATE_DESC + 4];
    wcscpy(szMenuText, t.szLocalizedName);
    if (g_bShowMenuDescriptions && t.szLocalizedDescription[0] != L'\0') {
        wcscat(szMenuText, L": ");
        wcscat(szMenuText, t.szLocalizedDescription);
    }
    AppendMenu(hMenu, MF_STRING, nIdBase + nTemplateIndex, szMenuText);
}

// The file type of a template: an index into g_DocTypes, -1 for all files, or
// -2 if its type did not fit into g_DocTypes
static int GetTemplateType(int nTemplateIndex)
{
    LPCWSTR pszExt = g_Templates[nTemplateIndex].szFileExtension;
    int nType = FindDocTypeOfExtension(pszExt);
    return pszExt[0] ? (nType >= 0 ? nType : -2) : -1;
}

static int CountTemplatesOfType(int nType)
{
    int nCount = 0;
    for (int i = 0; i < g_nTemplateCount; i++) {
        if (GetTemplateType(i) == nType) nCount++;
    }
    return nCount;
}

//============================================================================
// PopulateTemplateMenu - Add the templates of one file type, grouped by category
// bForToolsMenu: TRUE = a submenu per category, for Tools→Insert Template
//                FALSE = flat with category headers, for Ctrl+Shift+T
// nIdBase: ID_TOOLS_TEMPLATE_BASE, or ID_TOOLS_ALL_TEMPLATES_BASE for All Templates
// nType: index into g_DocTypes, or -1 for the templates for all files
// Returns: the number of templates added
//============================================================================
int PopulateTemplateMenu(HMENU hMenu, BOOL bForToolsMenu, int nIdBase, int nType)
{
    if (!hMenu) return 0;
    // A category that only repeats the name of the type says nothing
    LPCWSTR pszTypeName = (nType >= 0) ? g_DocTypes[nType].szName : L"";
    LPCWSTR pszTypeDisplay = (nType >= 0) ? g_DocTypes[nType].szDisplayName : L"";

    // Build category map
    struct TemplateCategoryInfo {
        WCHAR szName[MAX_TEMPLATE_CATEGORY];         // canonical grouping key
        WCHAR szDisplayName[MAX_TEMPLATE_CATEGORY];  // localized display label
        int templateIndices[MAX_TEMPLATES];
        int count;
    };
    TemplateCategoryInfo categories[32];
    int categoryCount = 0;
    int uncategorizedTemplates[MAX_TEMPLATES];
    int uncategorizedCount = 0;
    
    // Group templates by category
    for (int i = 0; i < g_nTemplateCount; i++) {
        if (GetTemplateType(i) != nType) continue;

        // Check if template has a category
        LPCWSTR pszCategory = g_Templates[i].szCategory;
        if (pszCategory[0] == L'\0' || _wcsicmp(pszCategory, pszTypeName) == 0 ||
            _wcsicmp(pszCategory, pszTypeDisplay) == 0 ||
            _wcsicmp(g_Templates[i].szLocalizedCategory, pszTypeDisplay) == 0) {
            // No category - add to uncategorized list
            uncategorizedTemplates[uncategorizedCount++] = i;
            continue;
        }
        
        // Find or create category
        int catIndex = -1;
        for (int c = 0; c < categoryCount; c++) {
            if (wcscmp(categories[c].szName, g_Templates[i].szCategory) == 0) {
                catIndex = c;
                break;
            }
        }
        
        if (catIndex == -1) {
            if (categoryCount == (int)_countof(categories)) {
                uncategorizedTemplates[uncategorizedCount++] = i;
                continue;
            }
            catIndex = categoryCount++;
            wcscpy(categories[catIndex].szName, g_Templates[i].szCategory);
            wcscpy(categories[catIndex].szDisplayName,
                   g_Templates[i].szLocalizedCategory[0] != L'\0'
                       ? g_Templates[i].szLocalizedCategory
                       : g_Templates[i].szCategory);
            categories[catIndex].count = 0;
        } else if (g_Templates[i].szLocalizedCategory[0] != L'\0') {
            // Last entry with a localized name wins — allows user overrides
            wcscpy(categories[catIndex].szDisplayName, g_Templates[i].szLocalizedCategory);
        }
        
        categories[catIndex].templateIndices[categories[catIndex].count++] = i;
    }
    
    // Create submenu for each category (Tools menu) OR flatten with headers (popup menu)
    for (int c = 0; c < categoryCount; c++) {
        if (bForToolsMenu) {
            // Tools→Insert Template: Create cascading submenu (traditional menu bar behavior)
            HMENU hCategoryMenu = CreatePopupMenu();
            
            // Add templates in this category
            for (int t = 0; t < categories[c].count; t++) {
                AppendTemplateItem(hCategoryMenu, nIdBase, categories[c].templateIndices[t]);
            }
            
            // Add category submenu
            AppendMenu(hMenu, MF_STRING | MF_POPUP, (UINT_PTR)hCategoryMenu, categories[c].szDisplayName);
        } else {
            // Ctrl+Shift+T popup: Flatten menu with category headers for quick access
            
            // Add category name as disabled header (visual grouping)
            AppendMenu(hMenu, MF_STRING | MF_GRAYED, 0, categories[c].szDisplayName);
            
            // Add templates in this category directly to root menu
            for (int t = 0; t < categories[c].count; t++) {
                AppendTemplateItem(hMenu, nIdBase, categories[c].templateIndices[t]);
            }
            
            // Add separator after category (except after last one if no uncategorized templates)
            if (c < categoryCount - 1 || uncategorizedCount > 0) {
                AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
            }
        }
    }
    
    // For Tools menu only: Add separator if we have both categorized and uncategorized templates
    // (Popup menu already handled separators in the loop above)
    if (bForToolsMenu && categoryCount > 0 && uncategorizedCount > 0) {
        AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
    }
    
    // Add uncategorized templates at root level (below categories)
    for (int i = 0; i < uncategorizedCount; i++) {
        AppendTemplateItem(hMenu, nIdBase, uncategorizedTemplates[i]);
    }
    return categoryCount + uncategorizedCount;
}

//============================================================================
// AppendTemplateGroup - Add the templates of a type under its name: as a
// submenu in the menu bar, as a header in the flat picker
//============================================================================
static void AppendTemplateGroup(HMENU hMenu, BOOL bForToolsMenu, int nIdBase, int nType)
{
    if (CountTemplatesOfType(nType) == 0) return;
    LPCWSTR pszName = g_DocTypes[nType].szDisplayName;
    if (bForToolsMenu) {
        HMENU hTypeMenu = CreatePopupMenu();
        PopulateTemplateMenu(hTypeMenu, FALSE, nIdBase, nType);
        AppendMenu(hMenu, MF_STRING | MF_POPUP, (UINT_PTR)hTypeMenu, pszName);
    } else {
        if (GetMenuItemCount(hMenu) > 0) AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
        AppendMenu(hMenu, MF_STRING | MF_GRAYED, 0, pszName);
        PopulateTemplateMenu(hMenu, FALSE, nIdBase, nType);
    }
}

//============================================================================
// FillTemplateMenu - The templates for the current document: its own type, the
// types it borrows from, those for all files, and All Templates at the end
//============================================================================
static void FillTemplateMenu(HMENU hMenu, BOOL bForToolsMenu)
{
    int nDocType = FindDocTypeOfExtension(g_szCurrentFileExtension);
    int nCount = 0;
    BOOL bBorrowed = FALSE;
    if (nDocType >= 0) {
        nCount = PopulateTemplateMenu(hMenu, bForToolsMenu, ID_TOOLS_TEMPLATE_BASE, nDocType);
        WCHAR szName[64];
        for (LPCWSTR p = g_DocTypes[nDocType].szUseFrom; NextName(p, szName, 64); ) {
            int nType = FindDocTypeByName(szName);
            if (nType < 0 || nType == nDocType) continue;
            int nBorrowed = CountTemplatesOfType(nType);
            AppendTemplateGroup(hMenu, bForToolsMenu, ID_TOOLS_TEMPLATE_BASE, nType);
            nCount += nBorrowed;
            bBorrowed |= (nBorrowed > 0);
        }
    }
    if (bBorrowed && CountTemplatesOfType(-1)) AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
    nCount += PopulateTemplateMenu(hMenu, bForToolsMenu, ID_TOOLS_TEMPLATE_BASE, -1);

    if (nCount == 0) {
        WCHAR szNoTemplatesForType[64];
        LoadStringResource(IDS_NO_TEMPLATES_FOR_FILETYPE, szNoTemplatesForType, 64);
        AppendMenu(hMenu, MF_STRING | MF_GRAYED, 0, szNoTemplatesForType);
    }

    // All Templates: every type in a submenu, then the templates for all files
    HMENU hAllMenu = CreatePopupMenu();
    for (int t = 0; t < g_nDocTypes; t++) {
        AppendTemplateGroup(hAllMenu, TRUE, ID_TOOLS_ALL_TEMPLATES_BASE, t);
    }
    if (CountTemplatesOfType(-1)) {
        if (GetMenuItemCount(hAllMenu) > 0) AppendMenu(hAllMenu, MF_SEPARATOR, 0, NULL);
        PopulateTemplateMenu(hAllMenu, FALSE, ID_TOOLS_ALL_TEMPLATES_BASE, -1);
    }
    WCHAR szAllTemplates[64];
    LoadStringResource(IDS_MENU_ALL_TEMPLATES, szAllTemplates, 64);
    AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenu(hMenu, MF_STRING | MF_POPUP, (UINT_PTR)hAllMenu, szAllTemplates);
}

//============================================================================
// ShowTemplatePickerMenu - Show template picker popup menu at cursor (Ctrl+Shift+T)
// Creates a popup menu with templates filtered by file type and shows it at cursor position
//============================================================================
void ShowTemplatePickerMenu(HWND hwnd)
{
    // Block in read-only mode
    if (g_bReadOnly) return;
    
    if (g_nTemplateCount == 0) {
        // No templates configured
        WCHAR szNoTemplates[64];
        LoadString(GetModuleHandle(NULL), IDS_NO_TEMPLATES, szNoTemplates, 64);
        MessageBox(hwnd, szNoTemplates, L"RichEditor", MB_ICONINFORMATION);
        return;
    }
    
    // Create popup menu
    HMENU hPopupMenu = CreatePopupMenu();
    if (!hPopupMenu) return;
    
    // Populate menu with templates (FALSE = popup menu, not Tools menu)
    FillTemplateMenu(hPopupMenu, FALSE);

    // Get cursor position in RichEdit
    CHARRANGE cr = RE_GetSel(g_hWndEdit);
    POINTL ptlEdit = {0, 0};
    SendMessage(g_hWndEdit, EM_POSFROMCHAR, (WPARAM)&ptlEdit, cr.cpMin);
    
    // Convert to screen coordinates
    POINT ptScreen = {ptlEdit.x, ptlEdit.y};
    ClientToScreen(g_hWndEdit, &ptScreen);
    
    // Show popup menu at cursor position
    TrackPopupMenu(hPopupMenu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_LEFTBUTTON, 
                   ptScreen.x, ptScreen.y, 0, hwnd, NULL);
    
    // Cleanup
    DestroyMenu(hPopupMenu);
}

//============================================================================
// BuildTemplateMenu - Build dynamic template menu with categories
// Similar to BuildFilterMenu but for templates
//============================================================================
void BuildTemplateMenu(HWND hwnd)
{
    HMENU hMenu = GetMenu(hwnd);
    if (!hMenu) return;
    
    // Find Tools menu
    int toolsMenuPos = -1;
    int menuCount = GetMenuItemCount(hMenu);
    for (int i = 0; i < menuCount; i++) {
        HMENU hSubMenu = GetSubMenu(hMenu, i);
        if (hSubMenu) {
            int subItemCount = GetMenuItemCount(hSubMenu);
            for (int j = 0; j < subItemCount; j++) {
                if (GetMenuItemID(hSubMenu, j) == ID_TOOLS_EXECUTEFILTER) {
                    toolsMenuPos = i;
                    break;
                }
            }
            if (toolsMenuPos != -1) break;
        }
    }
    
    if (toolsMenuPos == -1) return;
    
    HMENU hToolsMenu = GetSubMenu(hMenu, toolsMenuPos);
    if (!hToolsMenu) return;
    
    // Use the cached submenu handle to avoid the duplication bug:
    // content-based detection fails when templates have categories, because
    // GetMenuItemID() returns 0xFFFFFFFF for MF_POPUP items, causing a false
    // "not found" result and a new submenu being inserted on every call.
    int toolsItemCount = GetMenuItemCount(hToolsMenu);
    HMENU hTemplateMenu;

    if (!g_hTemplateMenu) {
        // First call: create and insert the "Insert Template" submenu.
        hTemplateMenu = CreatePopupMenu();

        // Insert after the first submenu (Select Filter) in the Tools menu.
        int insertPos = 0;
        for (int i = 0; i < toolsItemCount; i++) {
            if (GetSubMenu(hToolsMenu, i)) {
                insertPos = i + 1;
                break;
            }
        }

        WCHAR szInsertTemplate[64];
        LoadString(GetModuleHandle(NULL), IDS_MENU_INSERT_TEMPLATE, szInsertTemplate, 64);

        InsertMenu(hToolsMenu, insertPos, MF_BYPOSITION | MF_STRING | MF_POPUP,
                   (UINT_PTR)hTemplateMenu, szInsertTemplate);

        g_hTemplateMenu = hTemplateMenu;  // cache for subsequent calls
    } else {
        hTemplateMenu = g_hTemplateMenu;

        // Clear existing items before repopulating.
        while (GetMenuItemCount(hTemplateMenu) > 0) {
            DeleteMenu(hTemplateMenu, 0, MF_BYPOSITION);
        }
    }
    
    // Add templates or "No templates" message
    if (g_nTemplateCount == 0) {
        WCHAR szNoTemplates[64];
        LoadString(GetModuleHandle(NULL), IDS_NO_TEMPLATES, szNoTemplates, 64);
        AppendMenu(hTemplateMenu, MF_STRING | MF_GRAYED, ID_TOOLS_TEMPLATE_BASE, szNoTemplates);
    } else {
        // Populate menu with templates (TRUE = Tools menu, handles "no templates" message)
        FillTemplateMenu(hTemplateMenu, TRUE);
    }
    
    DrawMenuBar(hwnd);
}

//============================================================================
// BuildFileNewMenu - Build dynamic File→New submenu with template file types
//============================================================================
void BuildFileNewMenu(HWND hwnd)
{
    HMENU hMenu = GetMenu(hwnd);
    if (!hMenu) return;
    
    // Find File menu (first menu)
    HMENU hFileMenu = GetSubMenu(hMenu, 0);
    if (!hFileMenu) return;
    
    // Find or convert "New" menu item to submenu
    // Look for ID_FILE_NEW in File menu
    int newItemPos = -1;
    int fileItemCount = GetMenuItemCount(hFileMenu);
    
    for (int i = 0; i < fileItemCount; i++) {
        if (GetMenuItemID(hFileMenu, i) == ID_FILE_NEW) {
            newItemPos = i;
            break;
        }
    }
    
    if (newItemPos == -1) return;
    
    // Check if it's already a submenu
    HMENU hNewMenu = GetSubMenu(hFileMenu, newItemPos);
    
    if (!hNewMenu) {
        // Convert from menu item to submenu
        hNewMenu = CreatePopupMenu();
        
        // Remove old "New" item
        DeleteMenu(hFileMenu, newItemPos, MF_BYPOSITION);
        
        // Insert "New" submenu at same position with localized text
        WCHAR szNew[64];
        LoadString(GetModuleHandle(NULL), IDS_MENU_NEW, szNew, 64);
        InsertMenu(hFileMenu, newItemPos, MF_BYPOSITION | MF_STRING | MF_POPUP,
                   (UINT_PTR)hNewMenu, szNew);
    } else {
        // Clear existing submenu items
        while (GetMenuItemCount(hNewMenu) > 0) {
            DeleteMenu(hNewMenu, 0, MF_BYPOSITION);
        }
    }
    
    // Add "Blank Document" as first item (default behavior)
    WCHAR szBlankDoc[64];
    LoadString(GetModuleHandle(NULL), IDS_BLANK_DOCUMENT, szBlankDoc, 64);
    WCHAR szBlankMenuItem[128];
    wcscpy(szBlankMenuItem, L"&");
    wcscat(szBlankMenuItem, szBlankDoc);
    wcscat(szBlankMenuItem, L"\tCtrl+N");
    AppendMenu(hNewMenu, MF_STRING, ID_FILE_NEW_BLANK, szBlankMenuItem);
    
    // Add separator
    AppendMenu(hNewMenu, MF_SEPARATOR, 0, NULL);
    
    // An empty document of every file type except Text, which Blank Document is
    for (int t = 0; t < g_nDocTypes; t++) {
        if (IsExtensionInList(L"txt", g_DocTypes[t].szExtensions)) continue;
        AppendMenu(hNewMenu, MF_STRING, ID_FILE_NEW_TEMPLATE_BASE + t, g_DocTypes[t].szDisplayName);
    }

    DrawMenuBar(hwnd);
}

//============================================================================
// Search Functions (Phase 2.9)
//============================================================================

//============================================================================
// FindTextInDocument - Search for text in RichEdit control
// Returns: Character position of match, or -1 if not found
//============================================================================
LONG FindTextInDocument(LPCWSTR pszSearchText, BOOL bMatchCase, BOOL bWholeWord, 
                       BOOL bSearchDown, LONG nStartPos)
{
    if (!pszSearchText || !pszSearchText[0]) {
        return -1;
    }
    
    // Get document length
    int nDocLen = (int)RE_GetTextLen(g_hWndEdit);
    
    // Setup search range and flags
    FINDTEXTEXW ft;
    DWORD dwFlags = 0;
    
    if (bMatchCase) dwFlags |= FR_MATCHCASE;
    if (bWholeWord) dwFlags |= FR_WHOLEWORD;
    if (bSearchDown) dwFlags |= FR_DOWN;
    
    // Set search range
    if (bSearchDown) {
        ft.chrg.cpMin = nStartPos;
        ft.chrg.cpMax = nDocLen;
    } else {
        ft.chrg.cpMin = nStartPos;
        ft.chrg.cpMax = 0;
    }
    
    ft.lpstrText = pszSearchText;
    
    // Execute search (use W version for Unicode support)
    LONG nPos = (LONG)SendMessage(g_hWndEdit, EM_FINDTEXTEXW, dwFlags, (LPARAM)&ft);
    if (nPos != -1) {
        // Found - ft.chrgText contains the match range
        CHARRANGE cr;
        cr.cpMin = ft.chrgText.cpMin;
        cr.cpMax = ft.chrgText.cpMax;
        
        if (g_bSelectAfterFind) {
            // Select the found text
            RE_SetSel(g_hWndEdit, cr.cpMin, cr.cpMax);
        } else {
            // Position cursor based on search direction
            if (bSearchDown) {
                // Forward search: position cursor after match (allows F3 to continue forward)
                cr.cpMin = cr.cpMax;
            } else {
                // Backward search: position cursor before match (allows Shift+F3 to continue backward)
                cr.cpMax = cr.cpMin;
            }
            RE_SetSel(g_hWndEdit, cr.cpMin, cr.cpMax);
        }
        
        // Scroll into view
        SendMessage(g_hWndEdit, EM_SCROLLCARET, 0, 0);
    }
    
    return nPos;
}

//============================================================================
// ShowFindNotFound — display localized "Cannot find ..." message
//============================================================================
static void ShowFindNotFound()
{
    // Note: Don't use swprintf() with user-provided Unicode text
    // Use wcscpy/wcscat pattern to avoid UTF-16 issues
    WCHAR szMsg[512], szTitle[64], szPrefix[256];
    LoadStringResource(IDS_FIND_NOTFOUND_PREFIX, szPrefix, 256);  // "Cannot find \""
    LoadStringResource(IDS_FIND_NOTFOUND_TITLE, szTitle, 64);
    wcscpy(szMsg, szPrefix);
    wcscat(szMsg, g_szFindWhat);
    wcscat(szMsg, L"\"");
    HWND hOwner = (g_hDlgFind && IsWindowVisible(g_hDlgFind)) ? g_hDlgFind : g_hWndMain;
    MessageBox(hOwner, szMsg, szTitle, MB_ICONINFORMATION);
}

//============================================================================
// DoFind - Perform find operation with current settings
// Called by Find Next/Previous buttons and F3/Shift+F3 shortcuts
// Returns: TRUE if found, FALSE if not found
//============================================================================
BOOL DoFind(BOOL bSearchDown, BOOL bSilent)
{
    // Update search direction
    g_bSearchDown = bSearchDown;
    
    if (g_szFindWhat[0] == L'\0') {
        // No search term - show Find dialog
        if (g_hDlgFind) {
            SetFocus(g_hDlgFind);
        } else {
            SendMessage(g_hWndMain, WM_COMMAND, ID_SEARCH_FIND, 0);
        }
        return FALSE;
    }

    AddToFindHistory(g_szFindWhat);
    SaveFindHistory();
    
    // Parse escape sequences if enabled
    LPWSTR pszSearchText = NULL;
    if (g_bFindUseEscapes) {
        pszSearchText = ParseEscapeSequences(g_szFindWhat);
        if (!pszSearchText) {
            pszSearchText = _wcsdup(g_szFindWhat);  // Fallback
        }
    } else {
        pszSearchText = _wcsdup(g_szFindWhat);
    }
    
    // Get current selection to start search after/before it
    CHARRANGE cr = RE_GetSel(g_hWndEdit);
    
    LONG nStartPos = bSearchDown ? cr.cpMax : cr.cpMin;
    
    // Search
    LONG nPos = FindTextInDocument(pszSearchText, g_bFindMatchCase, g_bFindWholeWord, 
                                   bSearchDown, nStartPos);
    
    free(pszSearchText);
    
    if (nPos == -1) {
        // Not found - show message (unless caller requested silent mode)
        if (!bSilent) {
            ShowFindNotFound();
        }
        return FALSE;
    }
    
    return TRUE;
}

//============================================================================
// DlgGotoProc - Go to Line dialog procedure (modal)
//============================================================================
INT_PTR CALLBACK DlgGotoProc(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    (void)lParam;  // Unused parameter
    switch (message) {
        case WM_INITDIALOG:
        {
            LONG nCurrentLine = SendMessage(g_hWndEdit, EM_LINEFROMCHAR, -1, 0);
            LONG nTotalLines = SendMessage(g_hWndEdit, EM_GETLINECOUNT, 0, 0);

            WCHAR szLabel[128];
            WCHAR szTemplate[128];
            LoadStringResource(IDS_GOTO_LABEL, szTemplate, 128);

            WCHAR szNumber[16];
            _snwprintf(szNumber, 16, L"%ld", nTotalLines);
            szNumber[15] = L'\0';

            // Build label text without swprintf (MinGW-safe)
            // Replace %d with number manually
            const WCHAR* pTemplate = szTemplate;
            WCHAR* pOut = szLabel;
            size_t remaining = sizeof(szLabel) / sizeof(szLabel[0]);
            while (*pTemplate && remaining > 1) {
                if (pTemplate[0] == L'%' && pTemplate[1] == L'd') {
                    const WCHAR* pNum = szNumber;
                    while (*pNum && remaining > 1) {
                        *pOut++ = *pNum++;
                        remaining--;
                    }
                    pTemplate += 2;
                    continue;
                }
                *pOut++ = *pTemplate++;
                remaining--;
            }
            *pOut = L'\0';

            SetDlgItemText(hDlg, IDC_GOTO_LABEL, szLabel);
            SetDlgItemInt(hDlg, IDC_GOTO_LINE, nCurrentLine + 1, FALSE);
            SendDlgItemMessage(hDlg, IDC_GOTO_LINE, EM_SETSEL, 0, -1);
            return TRUE;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK) {
                BOOL bTranslated = FALSE;
                UINT nLine = GetDlgItemInt(hDlg, IDC_GOTO_LINE, &bTranslated, FALSE);
                LONG nTotalLines, nCharPos;
                if (!bTranslated || nLine < 1)
                    goto goto_invalid;

                nTotalLines = SendMessage(g_hWndEdit, EM_GETLINECOUNT, 0, 0);
                if (nLine > (UINT)nTotalLines)
                    goto goto_invalid;

                nCharPos = SendMessage(g_hWndEdit, EM_LINEINDEX, nLine - 1, 0);
                if (nCharPos < 0) {
                goto_invalid:
                    MsgBoxRes(hDlg, IDS_GOTO_INVALID_LINE, IDS_GOTO_TITLE, MB_ICONEXCLAMATION);
                    return TRUE;
                }

                RE_SetSel(g_hWndEdit, nCharPos, nCharPos);
                SendMessage(g_hWndEdit, EM_SCROLLCARET, 0, 0);
                SetFocus(g_hWndEdit);

                EndDialog(hDlg, IDOK);
                return TRUE;
            } else if (LOWORD(wParam) == IDCANCEL) {
                EndDialog(hDlg, IDCANCEL);
                return TRUE;
            }
            break;
    }

    return FALSE;
}

//============================================================================
// DlgOpenLocationProc - Open Location dialog procedure (modal)
// Accepts a file or folder path typed by the user.
// lParam must point to an OpenLocationData struct (input: szPreFill, output: szResult).
//============================================================================
struct OpenLocationData {
    WCHAR szPreFill[EXTENDED_PATH_MAX];
    WCHAR szResult[EXTENDED_PATH_MAX];
};

INT_PTR CALLBACK DlgOpenLocationProc(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
        case WM_INITDIALOG:
        {
            SetWindowLongPtr(hDlg, DWLP_USER, lParam);

            WCHAR szLabel[128];
            LoadStringResource(IDS_OPENLOCATION_LABEL, szLabel, 128);
            SetDlgItemText(hDlg, IDC_OPENLOCATION_LABEL, szLabel);

            OpenLocationData* pData = (OpenLocationData*)lParam;
            if (pData && pData->szPreFill[0] != L'\0') {
                SetDlgItemText(hDlg, IDC_OPENLOCATION_PATH, pData->szPreFill);
            }
            SendDlgItemMessage(hDlg, IDC_OPENLOCATION_PATH, EM_SETSEL, 0, -1);
            return TRUE;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK) {
                OpenLocationData* pData = (OpenLocationData*)GetWindowLongPtr(hDlg, DWLP_USER);
                if (pData) {
                    GetDlgItemText(hDlg, IDC_OPENLOCATION_PATH,
                                   pData->szResult, EXTENDED_PATH_MAX);
                    // Trim leading whitespace
                    WCHAR* p = pData->szResult;
                    while (*p == L' ' || *p == L'\t') p++;
                    if (p != pData->szResult)
                        wmemmove(pData->szResult, p, wcslen(p) + 1);
                    // Trim trailing whitespace
                    int len = (int)wcslen(pData->szResult);
                    while (len > 0 && (pData->szResult[len - 1] == L' ' ||
                                       pData->szResult[len - 1] == L'\t'))
                        pData->szResult[--len] = L'\0';
                }
                EndDialog(hDlg, IDOK);
                return TRUE;
            } else if (LOWORD(wParam) == IDCANCEL) {
                EndDialog(hDlg, IDCANCEL);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

//============================================================================
// DlgFindProc - Find dialog procedure (modeless)
//============================================================================
INT_PTR CALLBACK DlgFindProc(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    (void)lParam;  // Unused parameter
    switch (message) {
        case WM_INITDIALOG:
        {
            // Load Find history into combo box
            HWND hFindCombo = GetDlgItem(hDlg, IDC_FIND_WHAT);
            for (int i = 0; i < g_nFindHistoryCount; i++) {
                SendMessage(hFindCombo, CB_ADDSTRING, 0, (LPARAM)g_szFindHistory[i]);
            }
            
            // If no current search term, use most recent from history
            if (g_szFindWhat[0] == L'\0' && g_nFindHistoryCount > 0) {
                wcscpy(g_szFindWhat, g_szFindHistory[0]);
            }
            
            // Set current search term (or most recent from history)
            SetDlgItemText(hDlg, IDC_FIND_WHAT, g_szFindWhat);
            
            // Load Replace history into combo box
            HWND hReplaceCombo = GetDlgItem(hDlg, IDC_REPLACE_WITH);
            for (int i = 0; i < g_nReplaceHistoryCount; i++) {
                SendMessage(hReplaceCombo, CB_ADDSTRING, 0, (LPARAM)g_szReplaceHistory[i]);
            }
            
            // Set current replace text
            if (g_szReplaceWith[0] != L'\0') {
                SetDlgItemText(hDlg, IDC_REPLACE_WITH, g_szReplaceWith);
            }
            
            // Set checkbox states (restored from saved preferences)
            CheckDlgButton(hDlg, IDC_MATCH_CASE, g_bFindMatchCase ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hDlg, IDC_WHOLE_WORD, g_bFindWholeWord ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hDlg, IDC_USE_ESCAPES, g_bFindUseEscapes ? BST_CHECKED : BST_UNCHECKED);
            
            // Set dialog mode (Find or Replace)
            UpdateDialogMode(hDlg, g_bReplaceMode);
            
            // Focus on search box and select all text (for easy overtyping)
            SetFocus(hFindCombo);
            SendMessage(hFindCombo, CB_SETEDITSEL, 0, MAKELPARAM(0, -1));  // Select all
            
            return FALSE;  // We set focus manually
        }
        
        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case IDC_FIND_NEXT_BTN:
                {
                    // Get search term from combo box
                    GetDlgItemText(hDlg, IDC_FIND_WHAT, g_szFindWhat, MAX_SEARCH_TEXT);
                    
                    // Get checkbox states
                    g_bFindMatchCase = (IsDlgButtonChecked(hDlg, IDC_MATCH_CASE) == BST_CHECKED);
                    g_bFindWholeWord = (IsDlgButtonChecked(hDlg, IDC_WHOLE_WORD) == BST_CHECKED);
                    g_bFindUseEscapes = (IsDlgButtonChecked(hDlg, IDC_USE_ESCAPES) == BST_CHECKED);
                    SaveFindOptions();
                    
                    // Perform search
                    DoFind(TRUE);  // Search down
                    return TRUE;
                }
                
                case IDC_FIND_PREV_BTN:
                {
                    // Get search term
                    GetDlgItemText(hDlg, IDC_FIND_WHAT, g_szFindWhat, MAX_SEARCH_TEXT);
                    
                    // Get checkbox states
                    g_bFindMatchCase = (IsDlgButtonChecked(hDlg, IDC_MATCH_CASE) == BST_CHECKED);
                    g_bFindWholeWord = (IsDlgButtonChecked(hDlg, IDC_WHOLE_WORD) == BST_CHECKED);
                    g_bFindUseEscapes = (IsDlgButtonChecked(hDlg, IDC_USE_ESCAPES) == BST_CHECKED);
                    SaveFindOptions();
                    
                    // Perform search
                    DoFind(FALSE);  // Search up
                    return TRUE;
                }
                
                case IDC_REPLACE_BTN:
                {
                    // Get search and replace terms
                    GetDlgItemText(hDlg, IDC_FIND_WHAT, g_szFindWhat, MAX_SEARCH_TEXT);
                    GetDlgItemText(hDlg, IDC_REPLACE_WITH, g_szReplaceWith, MAX_SEARCH_TEXT);
                    
                    // Get checkbox states
                    g_bFindMatchCase = (IsDlgButtonChecked(hDlg, IDC_MATCH_CASE) == BST_CHECKED);
                    g_bFindWholeWord = (IsDlgButtonChecked(hDlg, IDC_WHOLE_WORD) == BST_CHECKED);
                    g_bFindUseEscapes = (IsDlgButtonChecked(hDlg, IDC_USE_ESCAPES) == BST_CHECKED);
                    SaveFindOptions();
                    
                    // Perform replace
                    DoReplace();
                    return TRUE;
                }
                
                case IDC_REPLACE_ALL_BTN:
                {
                    // Get search and replace terms
                    GetDlgItemText(hDlg, IDC_FIND_WHAT, g_szFindWhat, MAX_SEARCH_TEXT);
                    GetDlgItemText(hDlg, IDC_REPLACE_WITH, g_szReplaceWith, MAX_SEARCH_TEXT);
                    
                    // Get checkbox states
                    g_bFindMatchCase = (IsDlgButtonChecked(hDlg, IDC_MATCH_CASE) == BST_CHECKED);
                    g_bFindWholeWord = (IsDlgButtonChecked(hDlg, IDC_WHOLE_WORD) == BST_CHECKED);
                    g_bFindUseEscapes = (IsDlgButtonChecked(hDlg, IDC_USE_ESCAPES) == BST_CHECKED);
                    SaveFindOptions();
                    
                    // Perform replace all
                    DoReplaceAll();
                    return TRUE;
                }
                
                case IDC_CLOSE_BTN:
                case IDCANCEL:
                    ShowWindow(hDlg, SW_HIDE);  // Hide instead of destroy (modeless)
                    return TRUE;
                
                case IDC_MATCH_CASE:
                case IDC_WHOLE_WORD:
                case IDC_USE_ESCAPES:
                    g_bFindMatchCase = (IsDlgButtonChecked(hDlg, IDC_MATCH_CASE) == BST_CHECKED);
                    g_bFindWholeWord = (IsDlgButtonChecked(hDlg, IDC_WHOLE_WORD) == BST_CHECKED);
                    g_bFindUseEscapes = (IsDlgButtonChecked(hDlg, IDC_USE_ESCAPES) == BST_CHECKED);
                    SaveFindOptions();
                    return TRUE;
            }
            break;
        
        case WM_CLOSE:
            ShowWindow(hDlg, SW_HIDE);  // Hide instead of destroy
            return TRUE;
    }
    
    return FALSE;
}

//============================================================================
// LoadFindHistory - Load find history from INI file
//============================================================================
void LoadFindHistory()
{
    g_nFindHistoryCount = LoadHistoryList(L"FindHistory", g_szFindHistory, MAX_FIND_HISTORY);
}

//============================================================================
// SaveFindHistory - Save find history to INI file
//============================================================================
void SaveFindHistory()
{
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    std::wstring historySection;
    BuildHistorySection(historySection, L"FindHistory", g_szFindHistory, g_nFindHistoryCount);
    ReplaceINISection(szIniPath, L"FindHistory", historySection);
}

void SaveFindOptions()
{
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    WriteINIValue(szIniPath, L"Settings", L"FindMatchCase", 
                 g_bFindMatchCase ? L"1" : L"0");
    WriteINIValue(szIniPath, L"Settings", L"FindWholeWord", 
                 g_bFindWholeWord ? L"1" : L"0");
    WriteINIValue(szIniPath, L"Settings", L"FindUseEscapes", 
                 g_bFindUseEscapes ? L"1" : L"0");
}

//============================================================================
// AddToHistory - Generic MRU history helper (most recent first)
//
// Shared implementation for find and replace histories.
//============================================================================
static void AddToHistory(WCHAR history[][MAX_SEARCH_TEXT], int* pCount,
                         int maxCount, LPCWSTR pszText)
{
    if (!pszText || !pszText[0]) return;
    
    // Check if already in history — move to top if found
    for (int i = 0; i < *pCount; i++) {
        if (wcscmp(history[i], pszText) == 0) {
            WCHAR szTemp[MAX_SEARCH_TEXT];
            wcscpy(szTemp, history[i]);
            for (int j = i; j > 0; j--)
                wcscpy(history[j], history[j - 1]);
            wcscpy(history[0], szTemp);
            return;
        }
    }
    
    // Not in history — shift down and insert at top
    if (*pCount < maxCount)
        (*pCount)++;
    for (int i = *pCount - 1; i > 0; i--)
        wcscpy(history[i], history[i - 1]);
    wcscpy(history[0], pszText);
}

void AddToFindHistory(LPCWSTR pszText)
{
    AddToHistory(g_szFindHistory, &g_nFindHistoryCount, MAX_FIND_HISTORY, pszText);
}

//============================================================================
// Replace Functions (Phase 2.9.2)
//============================================================================

void UpdateDialogMode(HWND hDlg, BOOL bReplaceMode)
{
    // Get control handles
    HWND hReplaceLabel = GetDlgItem(hDlg, IDC_REPLACE_WITH_LABEL);
    HWND hReplaceCombo = GetDlgItem(hDlg, IDC_REPLACE_WITH);
    HWND hReplaceBtn = GetDlgItem(hDlg, IDC_REPLACE_BTN);
    HWND hReplaceAllBtn = GetDlgItem(hDlg, IDC_REPLACE_ALL_BTN);
    
    // Show/hide Replace controls
    int nShow = bReplaceMode ? SW_SHOW : SW_HIDE;
    ShowWindow(hReplaceLabel, nShow);
    ShowWindow(hReplaceCombo, nShow);
    ShowWindow(hReplaceBtn, nShow);
    ShowWindow(hReplaceAllBtn, nShow);
    
    // Update dialog title
    WCHAR szTitle[64];
    if (bReplaceMode) {
        LoadString(GetModuleHandle(NULL), IDS_FIND_REPLACE_TITLE, szTitle, 64);
    } else {
        LoadString(GetModuleHandle(NULL), IDS_FIND_TITLE, szTitle, 64);
    }
    SetWindowText(hDlg, szTitle);
    
    // Disable Replace buttons in read-only mode
    if (bReplaceMode && g_bReadOnly) {
        EnableWindow(hReplaceBtn, FALSE);
        EnableWindow(hReplaceAllBtn, FALSE);
    }
    
    // Update global state
    g_bReplaceMode = bReplaceMode;
}

LPWSTR ExpandReplacePlaceholder(LPCWSTR pszReplace, LPCWSTR pszMatched)
{
    if (!pszReplace) return NULL;
    
    size_t nReplaceLen = wcslen(pszReplace);
    size_t nMatchedLen = pszMatched ? wcslen(pszMatched) : 0;
    
    // Calculate worst-case buffer size
    size_t nMaxLen = nReplaceLen * 2 + nMatchedLen * 10 + 1;
    LPWSTR pszResult = (LPWSTR)malloc(nMaxLen * sizeof(WCHAR));
    if (!pszResult) return NULL;
    
    const WCHAR *pSrc = pszReplace;
    WCHAR *pDst = pszResult;
    
    while (*pSrc) {
        if (*pSrc == L'%') {
            if (*(pSrc + 1) == L'0') {
                // %0 → Insert matched text
                if (pszMatched) {
                    wcscpy(pDst, pszMatched);
                    pDst += nMatchedLen;
                }
                pSrc += 2;
            }
            else if (*(pSrc + 1) == L'%') {
                // %% → Insert single %
                *pDst++ = L'%';
                pSrc += 2;
            }
            else {
                // Unknown placeholder → Copy literally
                *pDst++ = *pSrc++;
            }
        }
        else {
            *pDst++ = *pSrc++;
        }
    }
    
    *pDst = L'\0';
    return pszResult;  // Caller must free!
}

void DoReplace()
{
    // Read-only protection
    if (g_bReadOnly) return;
    
    if (!g_hDlgFind) return;
    
    // Get Find/Replace text from dialog
    GetDlgItemText(g_hDlgFind, IDC_FIND_WHAT, g_szFindWhat, MAX_SEARCH_TEXT);
    GetDlgItemText(g_hDlgFind, IDC_REPLACE_WITH, g_szReplaceWith, MAX_SEARCH_TEXT);
    
    if (g_szFindWhat[0] == L'\0') return;  // Empty find text
    
    // Get current selection
    CHARRANGE cr = RE_GetSel(g_hWndEdit);
    
    // If no selection, find first occurrence then replace it immediately.
    // Without this, the first press would only locate the match and the
    // second press would replace — requiring two presses for one replace.
    if (cr.cpMax - cr.cpMin <= 0) {
        DoFind(TRUE);  // Search down — selects the match if found
        // If DoFind found and selected a match, replace it right away so
        // that a single button press both replaces and advances to next.
        CHARRANGE crFound = RE_GetSel(g_hWndEdit);
        if (crFound.cpMax - crFound.cpMin > 0) {
            DoReplace();  // Selection now matches; replaces + finds next
        }
        return;
    }
    
    // Get selected text
    int nSelLen = cr.cpMax - cr.cpMin;
    LPWSTR pszSelection = (LPWSTR)malloc((nSelLen + 1) * sizeof(WCHAR));
    if (!pszSelection) return;
    
    RE_GetTextRange(g_hWndEdit, cr.cpMin, cr.cpMax, pszSelection);
    
    // Parse Find What (apply escape sequences if enabled)
    LPWSTR pszFindParsed = g_bFindUseEscapes 
        ? ParseEscapeSequences(g_szFindWhat)
        : _wcsdup(g_szFindWhat);
    
    if (!pszFindParsed) {
        free(pszSelection);
        return;
    }
    
    // Check if selection matches search text
    BOOL bMatches = FALSE;
    if (g_bFindMatchCase) {
        bMatches = (wcscmp(pszSelection, pszFindParsed) == 0);
    } else {
        bMatches = (_wcsicmp(pszSelection, pszFindParsed) == 0);
    }
    
    if (!bMatches) {
        // Selection doesn't match - find next occurrence
        free(pszSelection);
        free(pszFindParsed);
        DoFind(TRUE);  // Search down
        return;
    }
    
    // Selection matches - perform replacement
    
    // Parse Replace With (apply escape sequences if enabled)
    LPWSTR pszReplaceParsed = g_bFindUseEscapes 
        ? ParseEscapeSequences(g_szReplaceWith)
        : _wcsdup(g_szReplaceWith);
    
    if (!pszReplaceParsed) {
        free(pszSelection);
        free(pszFindParsed);
        return;
    }
    
    // Expand placeholders (%0 = matched text, %% = %)
    LPWSTR pszReplaceExpanded = ExpandReplacePlaceholder(pszReplaceParsed, pszSelection);
    
    if (!pszReplaceExpanded) {
        free(pszSelection);
        free(pszFindParsed);
        free(pszReplaceParsed);
        return;
    }
    
    // Replace selected text
    SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)pszReplaceExpanded);
    
    // Mark modified
    g_bModified = TRUE;
    UpdateTitle();
    
    // Cleanup
    free(pszSelection);
    free(pszFindParsed);
    free(pszReplaceParsed);
    free(pszReplaceExpanded);
    
    // Add to history
    AddToReplaceHistory(g_szReplaceWith);
    SaveReplaceHistory();
    
    // Find next occurrence; silent if nothing remains — the replacement already
    // succeeded and announcing "Cannot find" in the same press is misleading.
    // The user can press Replace once more to be told there is no next match.
    DoFind(TRUE, TRUE);  // Search down, suppress not-found notification
}

//============================================================================
// Word Boundary Detection
//============================================================================

// Check if character is a word character (alphanumeric or underscore)
// Used for whole-word matching - matches standard regex \b behavior
// Locale-aware via iswalnum() (handles Czech, etc.)
inline BOOL IsWordCharacter(WCHAR ch)
{
    return iswalnum(ch) || ch == L'_';
}

//============================================================================
// Replace All Implementation
//============================================================================

void DoReplaceAll()
{
    // Read-only protection
    if (g_bReadOnly) return;
    
    if (!g_hDlgFind) return;
    
    // Get Find/Replace text from dialog
    GetDlgItemText(g_hDlgFind, IDC_FIND_WHAT, g_szFindWhat, MAX_SEARCH_TEXT);
    GetDlgItemText(g_hDlgFind, IDC_REPLACE_WITH, g_szReplaceWith, MAX_SEARCH_TEXT);
    
    if (g_szFindWhat[0] == L'\0') return;  // Empty find text
    
    // Get checkbox states
    g_bFindMatchCase = (IsDlgButtonChecked(g_hDlgFind, IDC_MATCH_CASE) == BST_CHECKED);
    g_bFindWholeWord = (IsDlgButtonChecked(g_hDlgFind, IDC_WHOLE_WORD) == BST_CHECKED);
    g_bFindUseEscapes = (IsDlgButtonChecked(g_hDlgFind, IDC_USE_ESCAPES) == BST_CHECKED);
    
    // Parse escape sequences (once for efficiency)
    LPWSTR pszFindParsed = g_bFindUseEscapes 
        ? ParseEscapeSequences(g_szFindWhat)
        : _wcsdup(g_szFindWhat);
    
    if (!pszFindParsed) return;
    
    LPWSTR pszReplaceParsed = g_bFindUseEscapes 
        ? ParseEscapeSequences(g_szReplaceWith)
        : _wcsdup(g_szReplaceWith);
    
    if (!pszReplaceParsed) {
        free(pszFindParsed);
        return;
    }
    
    // Expand placeholder using search text (all matches are identical in literal search)
    LPWSTR pszReplaceExpanded = ExpandReplacePlaceholder(pszReplaceParsed, pszFindParsed);
    
    if (!pszReplaceExpanded) {
        free(pszFindParsed);
        free(pszReplaceParsed);
        return;
    }
    
    // Unified fast in-memory replacement with optional whole-word checking
    // Get all text from RichEdit
    int nLen = RE_GetTextLen(g_hWndEdit);
    
    if (nLen <= 0) {
        free(pszFindParsed);
        free(pszReplaceParsed);
        free(pszReplaceExpanded);
        return;
    }
    
    WCHAR *pszOriginal = (WCHAR*)malloc((nLen + 1) * sizeof(WCHAR));
    if (!pszOriginal) {
        free(pszFindParsed);
        free(pszReplaceParsed);
        free(pszReplaceExpanded);
        return;
    }
    
    GETTEXTEX gt;
    gt.cb = (nLen + 1) * sizeof(WCHAR);
    gt.flags = GTL_DEFAULT;
    gt.codepage = 1200;  // UTF-16LE
    gt.lpDefaultChar = NULL;
    gt.lpUsedDefChar = NULL;
    SendMessage(g_hWndEdit, EM_GETTEXTEX, (WPARAM)&gt, (LPARAM)pszOriginal);
    
    // Do in-memory replacement
    size_t nFindLen = wcslen(pszFindParsed);
    size_t nReplaceLen = wcslen(pszReplaceExpanded);
    
    // Safety check: prevent division by zero
    if (nFindLen == 0) {
        free(pszOriginal);
        free(pszFindParsed);
        free(pszReplaceParsed);
        free(pszReplaceExpanded);
        return;
    }
    
    // Allocate result buffer (worst case: all text becomes replacement)
    size_t nMaxResult = nLen * nReplaceLen / nFindLen + nLen + 1000;
    WCHAR *pszResult = (WCHAR*)malloc(nMaxResult * sizeof(WCHAR));
    if (!pszResult) {
        free(pszOriginal);
        free(pszFindParsed);
        free(pszReplaceParsed);
        free(pszReplaceExpanded);
        return;
    }
    
    WCHAR *pSrc = pszOriginal;
    WCHAR *pDst = pszResult;
    int nReplacedCount = 0;
    std::vector<LONG> matches;  // where they are, only needed to keep the mark

    while (*pSrc) {
        BOOL bMatch = FALSE;
        
        // Check for string match
        if (g_bFindMatchCase) {
            bMatch = (wcsncmp(pSrc, pszFindParsed, nFindLen) == 0);
        } else {
            bMatch = (_wcsnicmp(pSrc, pszFindParsed, nFindLen) == 0);
        }
        
        // If matched and whole-word mode is enabled, check word boundaries
        if (bMatch && g_bFindWholeWord) {
            // Check character BEFORE match
            if (pSrc > pszOriginal) {  // Not at document start
                if (IsWordCharacter(*(pSrc - 1))) {
                    bMatch = FALSE;  // Preceded by word character - not a whole word
                }
            }
            
            // Check character AFTER match (only if still matched)
            if (bMatch && *(pSrc + nFindLen) != L'\0') {  // Not at document end
                if (IsWordCharacter(*(pSrc + nFindLen))) {
                    bMatch = FALSE;  // Followed by word character - not a whole word
                }
            }
        }
        
        if (bMatch) {
            // Match found and passed whole-word check (if enabled)
            if (g_pMarkRange) matches.push_back((LONG)(pSrc - pszOriginal));
            wcscpy(pDst, pszReplaceExpanded);
            pDst += nReplaceLen;
            pSrc += nFindLen;
            nReplacedCount++;
        } else {
            // No match or failed whole-word check - copy original character
            *pDst++ = *pSrc++;
        }
    }
    *pDst = L'\0';
    
    if (nReplacedCount > 0) {
        // Replace entire text content using EM_SETTEXTEX (single undo operation!)
        SendMessage(g_hWndEdit, WM_SETREDRAW, FALSE, 0);

        if (BeginKeepingMark()) {
            ReplaceMatchesKeepingMark(0, matches, (LONG)nFindLen, pszReplaceExpanded);
            EndKeepingMark((LONG)(pDst - pszResult));
        } else {
            // Select all text first for proper undo support
            SendMessage(g_hWndEdit, EM_SETSEL, 0, -1);

            SETTEXTEX st;
            st.flags = ST_SELECTION | ST_KEEPUNDO;  // Replace selection with undo support
            st.codepage = 1200;  // UTF-16LE
            SendMessage(g_hWndEdit, EM_SETTEXTEX, (WPARAM)&st, (LPARAM)pszResult);
        }

        SendMessage(g_hWndEdit, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(g_hWndEdit, NULL, TRUE);
        
        g_bModified = TRUE;
        UpdateTitle();
        AddToFindHistory(g_szFindWhat);
        SaveFindHistory();
        AddToReplaceHistory(g_szReplaceWith);
        SaveReplaceHistory();
        
        // Mark as Replace operation for undo menu display
        g_bLastOperationWasReplace = TRUE;
        
        // Show completion message using localized format string
        WCHAR szMsgFormat[128], szMsg[256], szTitle[64];
        LoadStringResource(IDS_REPLACE_COMPLETE_MSG, szMsgFormat, 128);
        _snwprintf(szMsg, 256, szMsgFormat, nReplacedCount);
        szMsg[255] = L'\0';
        LoadStringResource(IDS_REPLACE_COMPLETE_TITLE, szTitle, 64);
        
        HWND hOwner = (g_hDlgFind && IsWindowVisible(g_hDlgFind)) ? g_hDlgFind : g_hWndMain;
        MessageBox(hOwner, szMsg, szTitle, MB_OK | MB_ICONINFORMATION);
    } else {
        // No matches — show the same "Cannot find" message as plain Find/Replace
        ShowFindNotFound();
    }
    
    // Cleanup
    free(pszOriginal);
    free(pszResult);
    free(pszFindParsed);
    free(pszReplaceParsed);
    free(pszReplaceExpanded);
}

void LoadReplaceHistory()
{
    g_nReplaceHistoryCount = LoadHistoryList(L"ReplaceHistory", g_szReplaceHistory, MAX_FIND_HISTORY);
}

void SaveReplaceHistory()
{
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    std::wstring historySection;
    BuildHistorySection(historySection, L"ReplaceHistory", g_szReplaceHistory, g_nReplaceHistoryCount);
    ReplaceINISection(szIniPath, L"ReplaceHistory", historySection);
}

void AddToReplaceHistory(LPCWSTR pszText)
{
    AddToHistory(g_szReplaceHistory, &g_nReplaceHistoryCount, MAX_FIND_HISTORY, pszText);
}

//============================================================================
// WndProc - Main Window Procedure
//============================================================================
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
        case WM_NCCREATE:
            // Enable proper non-client scaling for Per-Monitor V1 fallback (Win10 pre-1703)
            if (pfnEnableNonClientDpiScaling)
                pfnEnableNonClientDpiScaling(hwnd);
            return DefWindowProc(hwnd, msg, wParam, lParam);

        case WM_CREATE:
        {
            // Query effective DPI for this window's monitor
            g_nDpi = GetDpiForHwnd(hwnd);

            // Initialize state
            g_szFileName[0] = L'\0';
            g_szFileTitle[0] = L'\0';
            g_bModified = FALSE;
            wcscpy(g_szCurrentFileExtension, L"txt");  // Default to txt for Untitled files
            
            // Create RichEdit control (label first for UIA name association)
            CreateUiaLabel(hwnd, IDS_ACCNAME_EDITOR);
            g_hWndEdit = CreateRichEditControl(hwnd);
            if (!g_hWndEdit) {
                // Show detailed error with INI guidance (Phase 2.8.5)
                WCHAR szError[1024], szTemplate[900], szTitle[64];
                LoadStringResource(IDS_RICHEDIT_CREATE_FAILED_DETAIL, szTemplate, 900);
                _snwprintf(szError, 1024, szTemplate, g_szRichEditClassName);
                LoadStringResource(IDS_ERROR, szTitle, 64);
                MessageBox(hwnd, szError, szTitle, MB_ICONERROR);
                return -1;
            }
            
            // Acquire TOM ITextDocument for O(1) physical line queries in UpdateStatusBar
            {
                IRichEditOle* pRichOle = NULL;
                if (SendMessage(g_hWndEdit, EM_GETOLEINTERFACE, 0, (LPARAM)&pRichOle) && pRichOle) {
                    pRichOle->QueryInterface(IID_ITextDocument_, (void**)&g_pTextDoc);
                    pRichOle->Release();
                }
            }
            
            // Create status bar
            g_hWndStatus = CreateStatusBar(hwnd);
            
            // Create output pane (hidden; shown on first use)
            CreateOutputPane(hwnd);
            
            // Update status bar
            UpdateStatusBar();
            
             // Load filters, templates, and addons (settings already loaded in wWinMain)
             LoadAddons();  // Loads main INI + addon packs, builds source lists
             BuildFilterMenu(hwnd);
             BuildTemplateMenu(hwnd);  // Build template submenu
             BuildFileNewMenu(hwnd);   // Build File→New submenu
             BuildAutocorrectionMenu(hwnd);  // Build autocorrection submenu
            UpdateFilterDisplay();
            UpdateMenuStates(hwnd);

            // Load MRU list
            LoadMRU();
            UpdateMRUMenu(hwnd);
            BuildResumeFilesMenu(hwnd);  // Build File→Open Resume File submenu

            // Initialize bookmark state
            g_nLastTextLen = GetWindowTextLength(g_hWndEdit);
            
            // Set initial word wrap menu checkmark
            HMENU hMenu = GetMenu(hwnd);
            CheckMenuItem(hMenu, ID_VIEW_WORDWRAP, g_bWordWrap ? MF_CHECKED : MF_UNCHECKED);
            
            // Start autosave timer if enabled
            StartAutosaveTimer(hwnd);
            
            // Set initial window title with localized "Untitled"
            UpdateTitle(hwnd);
            
            return 0;
        }
            
        case WM_SIZE:
            // Skip all layout work when minimizing: ApplyWordWrap sends
            // EM_SETTARGETDEVICE to RichEdit, which triggers a full document
            // reflow that can take seconds on large files or slow devices.
            // The reflow is wasted work — the window is invisible — and it
            // blocks the message pump long enough for Windows to report the
            // app as "not responding".  Layout is recalculated correctly on
            // restore when WM_SIZE fires again with the real window dimensions.
            if (wParam == SIZE_MINIMIZED) return 0;

            // Resize status bar
            if (g_hWndStatus) {
                SendMessage(g_hWndStatus, WM_SIZE, 0, 0);
                
                // Update status bar parts based on new window size
                RECT rcStatus;
                GetClientRect(g_hWndStatus, &rcStatus);
                int parts[] = {rcStatus.right - ScaleDpi(200, g_nDpi), -1};
                SendMessage(g_hWndStatus, SB_SETPARTS, 2, (LPARAM)parts);
            }
            
            // Resize RichEdit control and output pane to fill client area minus status bar
            if (g_hWndEdit) {
                RECT rcClient, rcStatus;
                GetClientRect(hwnd, &rcClient);
                GetClientRect(g_hWndStatus, &rcStatus);
                
                int nStatusH = rcStatus.bottom;
                int nAvailable = rcClient.bottom - nStatusH;
                if (nAvailable < 0) nAvailable = 0;

                // Compute output pane height (only when visible)
                int nPaneH = 0;
                if (g_hWndOutputPane && IsWindowVisible(g_hWndOutputPane)) {
                    if (g_bOutputPaneSizeIsPercent) {
                        nPaneH = MulDiv(nAvailable, g_nOutputPaneSizeValue, 100);
                    } else {
                        // Lines path: lazy-init line height
                        if (g_nOutputPaneLineHeight <= 0) {
                            HDC hdc = GetDC(g_hWndOutputPane);
                            if (hdc) {
                                TEXTMETRIC tm;
                                GetTextMetrics(hdc, &tm);
                                ReleaseDC(g_hWndOutputPane, hdc);
                                g_nOutputPaneLineHeight = tm.tmHeight + tm.tmExternalLeading;
                            }
                        }
                        if (g_nOutputPaneLineHeight > 0)
                            nPaneH = g_nOutputPaneLineHeight * g_nOutputPaneSizeValue + ScaleDpi(15, g_nDpi);
                    }
                    if (nPaneH < ScaleDpi(20, g_nDpi))  nPaneH = ScaleDpi(20, g_nDpi);
                    if (nPaneH > nAvailable - ScaleDpi(20, g_nDpi)) nPaneH = nAvailable - ScaleDpi(20, g_nDpi);
                    if (nPaneH < 0)   nPaneH = 0;

                    SetWindowPos(g_hWndOutputPane, NULL,
                        0, nAvailable - nPaneH,
                        rcClient.right, nPaneH,
                        SWP_NOZORDER);
                }

                SetWindowPos(g_hWndEdit, NULL,
                    0, 0,
                    rcClient.right,
                    nAvailable - nPaneH,
                    SWP_NOZORDER);

                if (g_bWordWrap) {
                    // Only reflow if the edit control's width changed.
                    // Height-only resizes (window taller/shorter) and restores
                    // from minimize to the same size do not affect line breaking
                    // and skipping EM_SETTARGETDEVICE avoids a potentially
                    // multi-second stall on large documents.
                    int nNewWidth = rcClient.right;
                    if (nNewWidth != g_nLastWrapWidthPx) {
                        g_nLastWrapWidthPx = nNewWidth;
                        ApplyWordWrap(g_hWndEdit);
                    }
                }
            }
            return 0;
            
        case WM_DPICHANGED:
        {
            // Per-Monitor V2: window moved to a monitor with different DPI
            g_nDpi = HIWORD(wParam);
            // Reset cached line height so it is recalculated at the new DPI
            g_nOutputPaneLineHeight = 0;
            // Invalidate wrap-width cache: DPI change alters twips-per-pixel,
            // so the next WM_SIZE must reflow even if pixel width is unchanged.
            g_nLastWrapWidthPx = -1;
            // Apply the suggested window rect from the system
            RECT* prcSuggested = (RECT*)lParam;
            SetWindowPos(hwnd, NULL,
                prcSuggested->left, prcSuggested->top,
                prcSuggested->right - prcSuggested->left,
                prcSuggested->bottom - prcSuggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }

        case WM_GETMINMAXINFO:
        {
            // Enforce DPI-scaled minimum window size
            MINMAXINFO* pmmi = (MINMAXINFO*)lParam;
            pmmi->ptMinTrackSize.x = ScaleDpi(640, g_nDpi);
            pmmi->ptMinTrackSize.y = ScaleDpi(480, g_nDpi);
            return 0;
        }

        case WM_SETFOCUS:
            // Restore focus to edit control when window receives focus
            if (g_hWndEdit) {
                SetFocus(g_hWndEdit);
            }
            return 0;
            
        case WM_ACTIVATEAPP:
        {
            if (!wParam) { // app is being deactivated
                if (g_bAutosaveEnabled && g_bAutosaveOnFocusLoss) {
                    DoAutosave(FALSE);  // a message would pull the user back from the other application
                }
            }
            return 0;
        }
            
        case WM_TIMER:
            // Handle autosave timer
            if (wParam == IDT_AUTOSAVE) {
                DoAutosave();
            }
            // Handle status bar flash restore (autosave / reload)
            else if (wParam == IDT_AUTOSAVE_FLASH) {
                KillTimer(hwnd, IDT_AUTOSAVE_FLASH);
                g_bStatusFlashActive = FALSE;
                if (g_hWndStatus)
                    SendMessage(g_hWndStatus, SB_SETTEXT, 0, (LPARAM)g_szAutosaveFlashPrevStatus);
            }
            // Handle filter status bar timer (30-second display)
            else if (wParam == IDT_FILTER_STATUSBAR) {
                KillTimer(hwnd, IDT_FILTER_STATUSBAR);
                g_bFilterStatusBarActive = FALSE;
                UpdateStatusBar();  // Revert to normal display
            }
            // Deferred focus restore after MRU load: old RichEdit reports
            // STATE_SYSTEM_UNAVAILABLE briefly after a large SetWindowText.
            // Re-firing SetFocus 200 ms later gives the control time to settle
            // so the Braille display / screen reader sees the correct state.
            else if (wParam == IDT_FOCUS_RESTORE) {
                KillTimer(hwnd, IDT_FOCUS_RESTORE);
                if (g_hWndEdit && g_hWndMain) {
                    // SetFocus(g_hWndEdit) is a no-op when focus is already
                    // there — Windows does not fire EVENT_OBJECT_FOCUS and
                    // NVDA has no reason to re-query, so the Braille display
                    // stays stuck on "unavailable".
                    // Fix: briefly hand focus to the frame window. The
                    // WM_SETFOCUS handler for g_hWndMain immediately calls
                    // SetFocus(g_hWndEdit), which IS a focus change and
                    // fires EVENT_OBJECT_FOCUS — causing NVDA to re-query
                    // the edit control (which is now settled and available).
                    SetFocus(g_hWndMain);
                    SendMessage(g_hWndEdit, EM_SETSEL, 0, 0);
                    SendMessage(g_hWndEdit, EM_SCROLLCARET, 0, 0);
                }
            }
            else if (wParam == IDT_REPL_TAB) {
                // Tab completion timeout — no response from child process
                KillTimer(hwnd, IDT_REPL_TAB);
                g_bREPLTabPending = FALSE;
                g_bREPLTabRedrawPending = FALSE;
                g_bREPLEchoActive = FALSE;
                g_bREPLEchoFromTab = FALSE;
                g_nREPLEchoMatched = 0;
            }
            return 0;
            
        case WM_COMMAND:
            // Handle edit control notifications
            if (HIWORD(wParam) == EN_CHANGE && (HWND)lParam == g_hWndEdit) {
                if (!g_bSettingText) {
                    int currentLen = GetWindowTextLength(g_hWndEdit);
                    int delta = currentLen - g_nLastTextLen;
                    CHARRANGE cr = RE_GetSel(g_hWndEdit);
                    if (g_nLastTextLen > 0) {
                        LONG editPos = cr.cpMin;
                        if (delta > 0) {
                            editPos = cr.cpMin - delta;
                            if (editPos < 0) editPos = 0;
                        }
                        UpdateBookmarksAfterEdit(editPos, delta);
                    }
                    g_nLastTextLen = currentLen;
                    g_bLineIndexDirty = true;  // text changed; rebuild line index before next query

                    if (!g_bModified) {
                        g_bModified = TRUE;
                        g_lastURLRange.cpMin = -1;  // Invalidate cached URL range
                        UpdateTitle();
                    }
                }
                return 0;
            }
            
            switch (LOWORD(wParam)) {
                // File menu
                case ID_FILE_NEW:
                case ID_FILE_NEW_BLANK:
                    FileNew();
                    break;
                case ID_FILE_OPEN:
                    FileOpen();
                    break;
                case ID_FILE_OPENLOCATION:
                {
                    OpenLocationData data = {};
                    // Pre-fill with current document's folder when a file is open
                    if (g_szFileName[0] != L'\0') {
                        wcsncpy_s(data.szPreFill, EXTENDED_PATH_MAX,
                                  g_szFileName, _TRUNCATE);
                        PathRemoveFileSpec(data.szPreFill);
                    }
                    if (DialogBoxParam(GetModuleHandle(NULL),
                                       MAKEINTRESOURCE(IDD_OPENLOCATION),
                                       hwnd, DlgOpenLocationProc,
                                       (LPARAM)&data) == IDOK
                        && data.szResult[0] != L'\0')
                    {
                        OpenUserPath(data.szResult);
                    }
                    break;
                }
                case ID_FILE_OPENRESUME_CLEAR:
                    ClearAllResumeFiles(hwnd);
                    break;
                case ID_FILE_RELOAD:
                    FileReload();
                    break;
                case ID_FILE_READONLY:
                    if (g_bTextIncomplete) {
                        // Editing would allow a save that loses part of the file
                        MsgBoxRes(hwnd, IDS_TEXT_INCOMPLETE, IDS_READONLY, MB_OK | MB_ICONWARNING);
                        return 0;
                    }
                    SetReadOnly(!g_bReadOnly);
                    UpdateTitle();
                    return 0;
                case ID_FILE_SAVE:
                    FileSave();
                    break;
                case ID_FILE_SAVEAS:
                    FileSaveAs();
                    break;
                case ID_FILE_EXIT:
                    PostMessage(hwnd, WM_CLOSE, 0, 0);
                    break;
                    
                // Edit menu
                case ID_EDIT_UNDO:
                    EditUndo();
                    break;
                case ID_EDIT_REDO:
                    EditRedo();
                    break;
                case ID_EDIT_CUT:
                    EditCut();
                    break;
                case ID_EDIT_COPY:
                    EditCopy();
                    break;
                case ID_EDIT_PASTE:
                    EditPaste();
                    break;
                case ID_EDIT_SELECTALL:
                    EditSelectAll();
                    break;
                case ID_EDIT_TIMEDATE:
                    EditInsertTimeDate();
                    break;
                case ID_EDIT_MARK:
                    // A template on F8 wins in its file types, unless F8 completes a mark
                    if (HIWORD(wParam) == 1 && !g_pMarkRange && InsertTemplateOnKey(VK_F8, FVIRTKEY)) break;
                    ToggleSelectionMark();
                    break;
                
                // View menu
                case ID_VIEW_WORDWRAP:
                    ViewWordWrap();
                    break;
                case ID_VIEW_ZOOM_RESET:
                    ViewZoomReset();
                    break;
                
                // Search menu (Phase 2.9)
                case ID_SEARCH_FIND:
                    // Close existing dialog if open (allows switching from Replace to Find)
                    if (g_hDlgFind) {
                        DestroyWindow(g_hDlgFind);
                        g_hDlgFind = NULL;
                    }
                    
                    // Create modeless Find dialog in Find mode
                    g_bReplaceMode = FALSE;
                    g_hDlgFind = CreateDialog(GetModuleHandle(NULL), MAKEINTRESOURCE(IDD_FIND), 
                                              hwnd, DlgFindProc);
                    if (g_hDlgFind) {
                        ShowWindow(g_hDlgFind, SW_SHOW);
                    }
                    break;
                
                case ID_SEARCH_REPLACE:
                    if (g_bReadOnly) break;  // Block in read-only mode
                    
                    // Close existing dialog if open (allows switching from Find to Replace)
                    if (g_hDlgFind) {
                        DestroyWindow(g_hDlgFind);
                        g_hDlgFind = NULL;
                    }
                    
                    // Create modeless Find dialog in Replace mode
                    g_bReplaceMode = TRUE;
                    g_hDlgFind = CreateDialog(GetModuleHandle(NULL), MAKEINTRESOURCE(IDD_FIND), 
                                              hwnd, DlgFindProc);
                    if (g_hDlgFind) {
                        ShowWindow(g_hDlgFind, SW_SHOW);
                    }
                    break;
                
                case ID_SEARCH_FIND_NEXT:
                    DoFind(TRUE);  // Search down
                    break;
                
                case ID_SEARCH_FIND_PREVIOUS:
                    DoFind(FALSE);  // Search up
                    break;

                case ID_SEARCH_GOTO_LINE:
                    DialogBox(GetModuleHandle(NULL), MAKEINTRESOURCE(IDD_GOTO), hwnd, DlgGotoProc);
                    break;

                case ID_SEARCH_TOGGLE_BOOKMARK:
                    ToggleBookmark();
                    break;

                case ID_SEARCH_NEXT_BOOKMARK:
                    NextBookmark(TRUE);
                    break;

                case ID_SEARCH_PREV_BOOKMARK:
                    NextBookmark(FALSE);
                    break;

                case ID_SEARCH_CLEAR_BOOKMARKS:
                    ClearAllBookmarks();
                    break;
                
                // Tools menu
                case ID_TOOLS_EXECUTEFILTER:
                    // Menu item is only enabled when a valid classic filter is selected
                    // Execute the filter (works for classic filters, even during REPL mode)
                    if (g_nCurrentFilter >= 0 && g_nCurrentFilter < g_nFilterCount) {
                        ExecuteFilter();
                    }
                    break;
                
                // Tools -> Start Interactive Mode
                case ID_TOOLS_START_INTERACTIVE:
                    // Menu item is only enabled when a REPL filter is selected and not in REPL mode
                    if (g_nSelectedREPLFilter >= 0 && g_nSelectedREPLFilter < g_nFilterCount &&
                        g_Filters[g_nSelectedREPLFilter].action == FILTER_ACTION_REPL && !g_bREPLMode) {
                        StartREPLFilter(g_nSelectedREPLFilter);
                        UpdateMenuStates(hwnd);
                    }
                    break;
                
                // Tools -> Exit Interactive Mode
                case ID_TOOLS_EXIT_INTERACTIVE:
                    if (g_bREPLMode) {
                        if (g_bFilterDebug) LogFilterDebug(L"[REPL] Stopped by user\r\n");
                        g_bREPLIntentionalExit = TRUE;
                        ExitREPLMode();
                        UpdateMenuStates(hwnd);
                    }
                    break;

                // Tools -> Reload Addons (Phase 2.14)
                case ID_TOOLS_RELOAD_ADDONS:
                    ReloadAddons();
                    break;
                
                // Tools -> Insert Template (Ctrl+Shift+T) - Show template picker menu
                case ID_TOOLS_INSERT_TEMPLATE:
                    ShowTemplatePickerMenu(hwnd);
                    break;
                
                // Tools -> Select Filter submenu (dynamic filter selection)
                default:
                    {
                        int wmId = LOWORD(wParam);
                        
                        // Handle MRU file clicks
                        if (wmId >= ID_FILE_MRU_BASE && wmId < ID_FILE_MRU_BASE + MAX_MRU) {                            int mruIdx = wmId - ID_FILE_MRU_BASE;
                            if (mruIdx >= 0 && mruIdx < g_nMRUCount) {
                                // Check for unsaved changes (synchronous — must happen before
                                // the menu closes so the user's intent is still clear)
                                if (!PromptSaveChanges()) {
                                    break;
                                }
                                
                                // Defer the actual file load via PostMessage so the menu has
                                // time to fully close before the blocking LoadTextFile starts.
                                // This prevents accessibility tree confusion on slow RichEdit.
                                LPWSTR pszDeferred = (LPWSTR)malloc(EXTENDED_PATH_MAX * sizeof(WCHAR));
                                if (pszDeferred) {
                                    wcscpy_s(pszDeferred, EXTENDED_PATH_MAX, g_MRU[mruIdx]);
                                    PostMessage(hwnd, WM_APP_LOAD_FILE, 0, (LPARAM)pszDeferred);
                                }
                            }
                        }
                        // Handle Open Resume File submenu clicks
                        else if (wmId >= ID_FILE_OPENRESUME_BASE &&
                                 wmId < ID_FILE_OPENRESUME_BASE + MAX_RESUME_FILES) {
                            int idx = wmId - ID_FILE_OPENRESUME_BASE;
                            if (idx >= 0 && idx < g_nResumeFileCount &&
                                g_szResumeFiles[idx][0] != L'\0') {
                                if (!PromptSaveChanges()) break;
                                BOOL bPrevNoMRU = g_bNoMRU;
                                g_bNoMRU = TRUE;
                                if (LoadTextFile(g_szResumeFiles[idx], FALSE)) {
                                    // Original path is not stored for arbitrary resume
                                    // files; treat the same as an untitled resumed file
                                    // so Ctrl+S goes to Save As.
                                    g_szFileName[0]         = L'\0';
                                    g_szFileTitle[0]        = L'\0';
                                    wcscpy(g_szResumeFilePath, g_szResumeFiles[idx]);
                                    g_szOriginalFilePath[0] = L'\0';
                                    g_bIsResumedFile        = TRUE;
                                    g_bModified             = TRUE;
                                    UpdateTitle();
                                    UpdateStatusBar();
                                }
                                g_bNoMRU = bPrevNoMRU;
                                BuildResumeFilesMenu(hwnd);
                            }
                        }
                        // Handle URL actions from context menu
                        else if (wmId == ID_URL_OPEN) {                            // Open URL from context menu (use stored URL)
                            if (g_szContextMenuURL[0] != L'\0') {
                                OpenURL(hwnd, g_szContextMenuURL);
                                g_szContextMenuURL[0] = L'\0';  // Clear after use
                            }
                            return 0;
                        }
                        else if (wmId == ID_URL_COPY) {
                            // Copy URL to clipboard (use stored URL)
                            if (g_szContextMenuURL[0] != L'\0') {
                                CopyURLToClipboard(hwnd, g_szContextMenuURL);
                                g_szContextMenuURL[0] = L'\0';  // Clear after use
                            }
                            return 0;
                        }
                        // Handle template shortcuts (Ctrl+1, Ctrl+B, etc.)
                        else if (wmId >= ID_TOOLS_TEMPLATE_BASE && wmId < ID_TOOLS_TEMPLATE_BASE + MAX_TEMPLATES) {
                            int templateIdx = wmId - ID_TOOLS_TEMPLATE_BASE;
                            // A shortcut (HIWORD 1) is shared by every template that has it;
                            // the one that fits the current document best is meant.
                            if (HIWORD(wParam) == 1 && templateIdx < g_nTemplateCount) {
                                templateIdx = FindShortcutTemplate(templateIdx);
                            }
                            InsertTemplate(templateIdx);
                        }
                        // Handle the All Templates submenu
                        else if (wmId >= ID_TOOLS_ALL_TEMPLATES_BASE && wmId < ID_TOOLS_ALL_TEMPLATES_BASE + MAX_TEMPLATES) {
                            InsertTemplate(wmId - ID_TOOLS_ALL_TEMPLATES_BASE, TRUE);
                        }
                        // Handle File→New template items
                        else if (wmId >= ID_FILE_NEW_TEMPLATE_BASE && wmId < ID_FILE_NEW_TEMPLATE_BASE + 32) {
                            FileNewOfType(wmId - ID_FILE_NEW_TEMPLATE_BASE);
                        }
                        // Handle filter selection from Tools menu
                        else if (wmId >= ID_TOOLS_FILTER_BASE && wmId < ID_TOOLS_FILTER_BASE + 100) {
                            int filterIdx = wmId - ID_TOOLS_FILTER_BASE;
                            if (filterIdx >= 0 && filterIdx < g_nFilterCount) {
                                if (g_Filters[filterIdx].action == FILTER_ACTION_REPL) {
                                    // Selecting a REPL filter
                                    // If another REPL is already running, prompt to exit
                                    if (g_bREPLMode && filterIdx != g_nCurrentREPLFilter) {
                                        int result = MsgBoxRes(hwnd, IDS_REPL_SWITCH_PROMPT, IDS_CONFIRM,
                                                               MB_YESNO | MB_ICONQUESTION);
                                        if (result == IDYES) {
                                            ExitREPLMode();
                                            g_nSelectedREPLFilter = filterIdx;
                                            SaveCurrentREPLFilter();
                                            BuildFilterMenu(hwnd);
                                            UpdateFilterDisplay();
                                            UpdateMenuStates(hwnd);
                                        }
                                    } else {
                                        // Set as selected REPL filter
                                        g_nSelectedREPLFilter = filterIdx;
                                        SaveCurrentREPLFilter();
                                        BuildFilterMenu(hwnd);
                                        UpdateFilterDisplay();
                                        UpdateMenuStates(hwnd);
                                    }
                                } else {
                                    // Selecting a classic filter
                                    g_nCurrentFilter = filterIdx;
                                    SaveCurrentFilter();
                                    BuildFilterMenu(hwnd);
                                    UpdateFilterDisplay();
                                    UpdateMenuStates(hwnd);
                                }
                            }
                        }
                        // Handle autocorrection table items from Tools menu
                        else if (wmId >= ID_TOOLS_AUTOCORRECTION_BASE && wmId < ID_TOOLS_AUTOCORRECTION_BASE + MAX_AUTOCORRECTION_TABLES) {
                            int acIdx = wmId - ID_TOOLS_AUTOCORRECTION_BASE;
                            if (acIdx >= 0 && acIdx < (int)g_AutocorrectionTables.size()) {
                                ApplyAutocorrectionTable(acIdx);
                            }
                        }
                        // Handle filter execution from context menu
                        else if (wmId >= ID_CONTEXT_FILTER_BASE && wmId < ID_CONTEXT_FILTER_BASE + 100) {
                            int filterIdx = wmId - ID_CONTEXT_FILTER_BASE;
                            if (filterIdx >= 0 && filterIdx < g_nFilterCount) {
                                // Block insert and REPL filters in read-only mode
                                if (g_bReadOnly && (g_Filters[filterIdx].action == FILTER_ACTION_INSERT || 
                                                     g_Filters[filterIdx].action == FILTER_ACTION_REPL)) {
                                    return 0;  // Silently fail (should not happen - menu item hidden)
                                }
                                g_nCurrentFilter = filterIdx;
                                ExecuteFilter();
                            }
                        }
                    }
                    break;
                    
                // Help menu
                case ID_HELP_ABOUT:
                    DialogBox(GetModuleHandle(NULL),
                             MAKEINTRESOURCE(IDD_ABOUT),
                             hwnd,
                             AboutDlgProc);
                    SetFocus(g_hWndEdit);
                    break;
            }
            return 0;
            
        case WM_NOTIFY:
            // Handle RichEdit notifications
            if (((LPNMHDR)lParam)->hwndFrom == g_hWndEdit) {
                switch (((LPNMHDR)lParam)->code) {
                    case EN_SELCHANGE:
                        UpdateStatusBar();
                        break;
                        
                    case EN_LINK:
                        // Handle URL link interactions
                        {
                            ENLINK* pEnLink = (ENLINK*)lParam;
                            
                            // Always store the URL range for performance optimization
                            g_lastURLRange = pEnLink->chrg;
                            
                            if (pEnLink->msg == WM_LBUTTONUP) {
                                // Mouse click on URL - open it
                                WCHAR szURL[2048];
                                
                                if (pEnLink->chrg.cpMax - pEnLink->chrg.cpMin < 2048) {
                                    RE_GetTextRange(g_hWndEdit, pEnLink->chrg.cpMin, pEnLink->chrg.cpMax, szURL);
                                    OpenURL(hwnd, szURL);
                                }
                                
                                return 1; // Prevent default handling
                            }
                            else if (pEnLink->msg == WM_SETCURSOR) {
                                // Change cursor to hand pointer over URLs
                                SetCursor(LoadCursor(NULL, IDC_HAND));
                                return 1; // Prevent default handling
                            }
                        }
                        break;
                        
                    case EN_STOPNOUNDO:
                        // Undo buffer is full - notify user
                        {
                            int result = MsgBoxRes(hwnd, IDS_UNDO_BUFFER_FULL_MESSAGE,
                                                   IDS_UNDO_BUFFER_FULL_TITLE,
                                                   MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON1);
                            
                            if (result == IDNO) {
                                // User wants to stop editing - close without saving
                                PostMessage(hwnd, WM_CLOSE, 0, 0);
                            }
                            // If IDYES, continue editing (do nothing)
                        }
                        break;
                }
            }
            return 0;
            
        case WM_INITMENUPOPUP:
            // Update File menu when opened
            if (LOWORD(lParam) == 0) {  // File menu is at position 0
                HMENU hMenu = (HMENU)wParam;
                CheckMenuItem(hMenu, ID_FILE_READONLY, 
                             g_bReadOnly ? MF_CHECKED : MF_UNCHECKED);
                EnableMenuItem(hMenu, ID_FILE_SAVE, 
                              g_bReadOnly ? MF_GRAYED : MF_ENABLED);
                // Reload needs a backing file: either a real path on disk, or
                // (for a resumed document) the temp recovery file itself.
                BOOL bCanReload = (g_szFileName[0] != L'\0') || g_bIsResumedFile;
                EnableMenuItem(hMenu, ID_FILE_RELOAD,
                              bCanReload ? MF_ENABLED : MF_GRAYED);
                BuildResumeFilesMenu(hwnd);  // Refresh resume file list
            }
            // Update Undo/Redo menu items when Edit menu is opened
            if (LOWORD(lParam) == 1) {  // Edit menu is at position 1
                HMENU hMenu = (HMENU)wParam;
                UpdateMenuUndoRedo(hMenu);
                if (g_bReadOnly) {
                    // Disable editing operations in read-only mode
                    EnableMenuItem(hMenu, ID_EDIT_UNDO, MF_GRAYED);
                    EnableMenuItem(hMenu, ID_EDIT_REDO, MF_GRAYED);
                    EnableMenuItem(hMenu, ID_EDIT_CUT, MF_GRAYED);
                    EnableMenuItem(hMenu, ID_EDIT_PASTE, MF_GRAYED);
                    EnableMenuItem(hMenu, ID_EDIT_TIMEDATE, MF_GRAYED);
                } else {
                    // Re-enable editing operations when not in read-only mode
                    // (UpdateMenuUndoRedo already handles Undo/Redo based on availability)
                    BOOL canPaste = SendMessage(g_hWndEdit, EM_CANPASTE, 0, 0);
                    CHARRANGE cr = RE_GetSel(g_hWndEdit);
                    BOOL hasSelection = (cr.cpMin != cr.cpMax);
                    
                    EnableMenuItem(hMenu, ID_EDIT_CUT, hasSelection ? MF_ENABLED : MF_GRAYED);
                    EnableMenuItem(hMenu, ID_EDIT_PASTE, canPaste ? MF_ENABLED : MF_GRAYED);
                    EnableMenuItem(hMenu, ID_EDIT_TIMEDATE, MF_ENABLED);
                }
            }
            // Update Tools menu when opened
            if (LOWORD(lParam) == 4) {  // Tools menu is at position 4
                HMENU hMenu = (HMENU)wParam;
                // Disable Insert Template in read-only mode
                EnableMenuItem(hMenu, ID_TOOLS_INSERT_TEMPLATE, 
                              g_bReadOnly ? MF_GRAYED : MF_ENABLED);
                // Disable Apply Autocorrections when read-only or no tables loaded
                EnableMenuItem(hMenu, ID_TOOLS_APPLY_AUTOCORRECTIONS,
                              (g_bReadOnly || g_AutocorrectionTables.empty()) ? MF_GRAYED : MF_ENABLED);
            }
            // Update View menu when opened
            if (LOWORD(lParam) == 3) {  // View menu is at position 3
                HMENU hMenu = (HMENU)wParam;
                CheckMenuItem(hMenu, ID_VIEW_WORDWRAP,
                              g_bWordWrap ? MF_CHECKED : MF_UNCHECKED);
                // Gray Reset Zoom when already at 100%
                DWORD nNum = 0, nDen = 0;
                BOOL bZoomed = (BOOL)SendMessage(g_hWndEdit, EM_GETZOOM, (WPARAM)&nNum, (LPARAM)&nDen);
                BOOL bAtDefault = (!bZoomed || nNum == 0 || nDen == 0 || nNum == nDen);
                EnableMenuItem(hMenu, ID_VIEW_ZOOM_RESET,
                               bAtDefault ? MF_GRAYED : MF_ENABLED);
            }
            return 0;
            
        case WM_ENTERMENULOOP:
            g_bInMenuLoop = TRUE;
            break;

        case WM_EXITMENULOOP:
            g_bInMenuLoop = FALSE;
            break;

        case WM_CONTEXTMENU:
            // Handle context menu on RichEdit control
            if ((HWND)wParam == g_hWndEdit) {
                // Get cursor position (extract x and y from lParam)
                int xPos = (short)LOWORD(lParam);
                int yPos = (short)HIWORD(lParam);
                
                // Create context menu
                HMENU hMenu = CreatePopupMenu();
                if (hMenu) {
                    // Check if cursor is in a URL
                    BOOL isInURL = FALSE;
                    g_szContextMenuURL[0] = L'\0';  // Clear stored URL
                    LONG cursorPos = -1;
                    
                    // Determine cursor position for URL detection
                    if (xPos == -1 && yPos == -1) {
                        // Keyboard context menu (Shift+F10 or context menu key)
                        // Use current cursor position
                        CHARRANGE cr = RE_GetSel(g_hWndEdit);
                        cursorPos = cr.cpMin;
                    } else {
                        // Mouse right-click - convert screen coords to client
                        POINT pt = {xPos, yPos};
                        ScreenToClient(g_hWndEdit, &pt);
                        cursorPos = SendMessage(g_hWndEdit, EM_CHARFROMPOS, 0, (LPARAM)&pt);
                    }
                    
                    // Check if this position is in a URL
                    // GetURLAtCursor does the CFE_LINK check internally
                    if (cursorPos >= 0 && GetURLAtCursor(g_hWndEdit, g_szContextMenuURL, 2048, NULL)) {
                        isInURL = TRUE;
                    }
                    
                    // Add URL menu items first (highest priority) if in URL
                    if (isInURL) {
                        WCHAR szOpenURL[64], szCopyURL[64];
                        LoadStringResource(IDS_CONTEXT_OPEN_URL, szOpenURL, 64);
                        LoadStringResource(IDS_CONTEXT_COPY_URL, szCopyURL, 64);
                        
                        AppendMenu(hMenu, MF_STRING, ID_URL_OPEN, szOpenURL);
                        AppendMenu(hMenu, MF_STRING, ID_URL_COPY, szCopyURL);
                        AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
                    }
                    
                    // Add filters with ContextMenu=1, sorted by ContextMenuOrder
                    // Build array of filters to show in context menu
                    struct ContextMenuFilter {
                        int filterIdx;
                        int order;
                    };
                    ContextMenuFilter contextFilters[MAX_FILTERS];
                    int contextFilterCount = 0;
                    
                    for (int i = 0; i < g_nFilterCount; i++) {
                        if (g_Filters[i].bContextMenu) {
                            // Skip insert and REPL filters in read-only mode
                            if (g_bReadOnly && (g_Filters[i].action == FILTER_ACTION_INSERT || 
                                                 g_Filters[i].action == FILTER_ACTION_REPL)) {
                                continue;
                            }
                            contextFilters[contextFilterCount].filterIdx = i;
                            contextFilters[contextFilterCount].order = g_Filters[i].nContextMenuOrder;
                            contextFilterCount++;
                        }
                    }
                    
                    // Simple bubble sort by order
                    for (int i = 0; i < contextFilterCount - 1; i++) {
                        for (int j = 0; j < contextFilterCount - i - 1; j++) {
                            if (contextFilters[j].order > contextFilters[j + 1].order) {
                                ContextMenuFilter temp = contextFilters[j];
                                contextFilters[j] = contextFilters[j + 1];
                                contextFilters[j + 1] = temp;
                            }
                        }
                    }
                    
                    // Add sorted filters to menu with descriptions for accessibility (using localized strings)
                    for (int i = 0; i < contextFilterCount; i++) {
                        int filterIdx = contextFilters[i].filterIdx;
                        
                        // Build accessible menu text: "LocalizedName: LocalizedDescription"
                        WCHAR szMenuText[MAX_FILTER_NAME + MAX_FILTER_DESC + 4];
                        if (g_bShowMenuDescriptions && g_Filters[filterIdx].szLocalizedDescription[0] != L'\0') {
                            // Build menu text: "LocalizedName: LocalizedDescription"
                            wcscpy(szMenuText, g_Filters[filterIdx].szLocalizedName);
                            wcscat(szMenuText, L": ");
                            wcscat(szMenuText, g_Filters[filterIdx].szLocalizedDescription);
                        } else {
                            // Just show the localized name
                            wcscpy(szMenuText, g_Filters[filterIdx].szLocalizedName);
                        }
                        
                        AppendMenu(hMenu, MF_STRING, 
                                   ID_CONTEXT_FILTER_BASE + filterIdx, 
                                   szMenuText);
                    }
                    
                    // Add separator if we added any filters
                    if (contextFilterCount > 0) {
                        AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
                    }
                    
                    // Add standard edit menu items
                    // Check if operations are available
                    BOOL canUndo = SendMessage(g_hWndEdit, EM_CANUNDO, 0, 0);
                    BOOL canPaste = SendMessage(g_hWndEdit, EM_CANPASTE, 0, 0);
                    
                    CHARRANGE cr = RE_GetSel(g_hWndEdit);
                    BOOL hasSelection = (cr.cpMin != cr.cpMax);
                    
                    WCHAR szUndo[32], szCut[32], szCopy[32], szPaste[32], szSelectAll[32];
                    LoadStringResource(IDS_CONTEXT_UNDO, szUndo, 32);
                    LoadStringResource(IDS_CONTEXT_CUT, szCut, 32);
                    LoadStringResource(IDS_CONTEXT_COPY, szCopy, 32);
                    LoadStringResource(IDS_CONTEXT_PASTE, szPaste, 32);
                    LoadStringResource(IDS_CONTEXT_SELECT_ALL, szSelectAll, 32);
                    
                    AppendMenu(hMenu, (canUndo && !g_bReadOnly) ? MF_STRING : MF_STRING | MF_GRAYED, 
                               ID_EDIT_UNDO, szUndo);
                    AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
                    AppendMenu(hMenu, (hasSelection && !g_bReadOnly) ? MF_STRING : MF_STRING | MF_GRAYED, 
                               ID_EDIT_CUT, szCut);
                    AppendMenu(hMenu, hasSelection ? MF_STRING : MF_STRING | MF_GRAYED, 
                               ID_EDIT_COPY, szCopy);
                    AppendMenu(hMenu, (canPaste && !g_bReadOnly) ? MF_STRING : MF_STRING | MF_GRAYED, 
                               ID_EDIT_PASTE, szPaste);
                    AppendMenu(hMenu, MF_SEPARATOR, 0, NULL);
                    AppendMenu(hMenu, MF_STRING, ID_EDIT_SELECTALL, szSelectAll);
                    
                    // Show menu
                    TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON,
                                   xPos, yPos, 0, hwnd, NULL);
                    
                    DestroyMenu(hMenu);
                }
                return 0;
            }
            break;
            
        case WM_QUERYENDSESSION:
            // Windows is shutting down - save to temp file but DON'T write to INI yet
            // We'll only write to INI in WM_ENDSESSION if shutdown actually happens
            // This prevents resume file from being registered if another app cancels shutdown
            {
                // Exit REPL silently (user wants to shutdown)
                if (g_bREPLMode) {
                    g_bREPLIntentionalExit = TRUE;
                    ExitREPLMode();
                }
                
                // Handle unsaved changes - save to temp file but don't register in INI yet
                if (g_bModified) {
                    // Use SaveToResumeFile with WITHOUT_INI mode for two-phase commit
                    // This saves the file content but doesn't register in INI yet
                    // WM_ENDSESSION will register in INI if shutdown is confirmed
                    SaveToResumeFile(RESUME_SAVE_WITHOUT_INI);
                }
                
                // Allow Windows to proceed with shutdown
                return TRUE;
            }
            
        case WM_CLOSE:
            // Normal close - behavior depends on AutoSaveUntitledOnClose setting
            {
                // Stop autosave timer to prevent save attempts during shutdown
                KillTimer(hwnd, IDT_AUTOSAVE);
                BOOL bPrevSaveInProgress = g_bSaveInProgress;
                g_bSaveInProgress = FALSE; // allow saves during prompt/close

                // Check if REPL is active and prompt user
                if (g_bREPLMode) {
                    int result = MsgBoxRes(hwnd, IDS_REPL_CLOSE_PROMPT, IDS_CONFIRM,
                                           MB_YESNO | MB_ICONQUESTION);
                    if (result != IDYES) {
                        return 0; // Cancel close
                    }
                    g_bREPLIntentionalExit = TRUE;
                    ExitREPLMode();
                }
                
                // Handle unsaved changes
                if (g_bModified) {
                    BOOL isUntitled = (g_szFileName[0] == L'\0');
                    
                    // For resumed files, always save back to resume file (note-taker behavior)
                    // For untitled files with AutoSaveUntitledOnClose, also save to resume
                    if (g_bIsResumedFile || (g_bAutoSaveUntitledOnClose && isUntitled)) {
                        // Auto-save to resume file (no prompt)
                        if (!SaveToResumeFile()) {
                            // Error already shown - ask if user wants to close anyway
                            WCHAR szPrompt[256];
                            LoadStringResource(IDS_ERROR, szPrompt, 256);
                            int result = MessageBox(hwnd,
                                L"Failed to save session. Close without saving?",
                                szPrompt, MB_YESNO | MB_ICONWARNING);
                            if (result != IDYES) {
                                g_bSaveInProgress = FALSE;
                                return 0;
                            }
                        }
                    } else {
                        // Traditional mode - prompt user
                        if (!PromptSaveChanges()) {
                            if (g_bAutosaveEnabled && g_nAutosaveIntervalMinutes > 0) {
                                StartAutosaveTimer(hwnd);
                            }
                            g_bSaveInProgress = bPrevSaveInProgress;
                            return 0; // User cancelled - keep editing
                        }
                    }
                }

                // Close the window
                DestroyWindow(hwnd);
                g_bSaveInProgress = bPrevSaveInProgress;
                return 0;
            }
            
        case WM_ENDSESSION:
            // Windows is actually shutting down now (or shutdown was cancelled)
            if (wParam) {
                // Session is actually ending - NOW write resume file to INI
                if (g_szResumeFilePath[0] != L'\0') {
                    WriteResumeToINI(g_szResumeFilePath, 
                                   g_szFileName[0] ? g_szFileName : L"");
                }
                FlushIniCache();
                DestroyWindow(hwnd);
            } else {
                // Shutdown was cancelled by another application
                // Delete the temp resume file we created in WM_QUERYENDSESSION
                if (g_szResumeFilePath[0] != L'\0') {
                    DeleteResumeFile(g_szResumeFilePath);
                    g_szResumeFilePath[0] = L'\0';
                }
            }
            return 0;
            
        case WM_REPL_OUTPUT:
        {
            // REPL output received from background thread
            LPWSTR pszOutput = (LPWSTR)lParam;
            if (pszOutput) {
                if (g_bREPLTabRedrawPending) {
                    // Conhost screen-redraw chunk after tab completion — discard
                    g_bREPLTabRedrawPending = FALSE;
                } else if (g_bREPLEchoActive) {
                    // Multi-chunk echo cancellation: walk output char-by-char
                    // against the expected echo string
                    LPCWSTR pSrc = pszOutput;
                    size_t expectedLen = wcslen(g_szREPLEchoExpected);

                    while (*pSrc && (size_t)g_nREPLEchoMatched < expectedLen) {
                        if (*pSrc == g_szREPLEchoExpected[g_nREPLEchoMatched]) {
                            g_nREPLEchoMatched++;
                            pSrc++;
                        } else {
                            // Mismatch — echo expectation was wrong; flush
                            // entire original output as normal content and
                            // abandon echo cancellation
                            g_bREPLEchoActive = FALSE;
                            g_nREPLEchoMatched = 0;
                            if (g_bREPLEchoFromTab) {
                                // Tab was pending but echo didn't match —
                                // treat whole output as completion response
                                KillTimer(hwnd, IDT_REPL_TAB);
                                g_bREPLTabPending = FALSE;
                                g_bREPLEchoFromTab = FALSE;
                                ReplaceREPLInput(pszOutput);
                                g_bREPLTabRedrawPending = TRUE;
                            } else {
                                InsertREPLOutput(pszOutput);
                            }
                            pSrc = NULL;  // signal: already handled
                            break;
                        }
                    }

                    if (pSrc) {
                        if ((size_t)g_nREPLEchoMatched >= expectedLen) {
                            // Echo fully matched — remaining content is real
                            g_bREPLEchoActive = FALSE;
                            g_nREPLEchoMatched = 0;
                            if (g_bREPLEchoFromTab) {
                                g_bREPLEchoFromTab = FALSE;
                                if (*pSrc != L'\0') {
                                    // Completion arrived in same chunk as echo tail
                                    KillTimer(hwnd, IDT_REPL_TAB);
                                    g_bREPLTabPending = FALSE;
                                    ReplaceREPLInput(pSrc);
                                    g_bREPLTabRedrawPending = TRUE;
                                }
                                // else: echo consumed entire chunk; completion
                                // will arrive in a later chunk — keep
                                // g_bREPLTabPending TRUE so the next
                                // WM_REPL_OUTPUT routes to ReplaceREPLInput
                            } else {
                                // Remaining text is normal command output
                                if (*pSrc != L'\0')
                                    InsertREPLOutput(pSrc);
                            }
                        }
                        // else: chunk ended before echo fully matched —
                        // stay active with updated match count, discard chunk
                    }
                } else if (g_bREPLTabPending) {
                    // Tab completion response (no echo expected) — replace input
                    KillTimer(hwnd, IDT_REPL_TAB);
                    g_bREPLTabPending = FALSE;
                    ReplaceREPLInput(pszOutput);
                    g_bREPLTabRedrawPending = TRUE;
                } else {
                    InsertREPLOutput(pszOutput);
                }
                free(pszOutput);  // Free memory allocated by thread
            }
            return 0;
        }
        
        case WM_REPL_EXITED:
        {
            // Debug: log exit before cleanup (process handle still valid)
            if (g_bFilterDebug) {
                if (g_bREPLIntentionalExit) {
                    LogFilterDebug(L"[REPL] Stopped by user\r\n");
                } else {
                    DWORD dwCode = 0;
                    if (g_hREPLProcess)
                        GetExitCodeProcess(g_hREPLProcess, &dwCode);
                    WCHAR szLog[64];
                    _snwprintf(szLog, _countof(szLog),
                               L"[REPL] Exited (code %d)\r\n", (int)dwCode);
                    szLog[_countof(szLog) - 1] = L'\0';
                    LogFilterDebug(szLog);
                }
            }

            // REPL filter process has exited
            // Cleanup REPL resources
            ExitREPLMode();
            
            // Only show exit notification if it was NOT an intentional exit
            if (!g_bREPLIntentionalExit) {
                MsgBoxRes(hwnd, IDS_REPL_EXITED, IDS_INFORMATION, MB_ICONINFORMATION);
            }
            
            // Reset flag for next REPL session
            g_bREPLIntentionalExit = FALSE;
            
            return 0;
        }

        case WM_FILTER_DEBUG:
        {
            // Thread-safe filter debug logging — message posted from background threads
            LPWSTR pszMsg = (LPWSTR)lParam;
            if (pszMsg) {
                LogFilterDebug(pszMsg);
                free(pszMsg);
            }
            return 0;
        }

        case WM_APP_LOAD_FILE:
        {
            // Deferred MRU file load: the menu is now fully closed, so the
            // accessibility tree is clean before the blocking load begins.
            LPWSTR pszPath = (LPWSTR)lParam;
            if (pszPath) {
                BOOL bLoaded = LoadTextFile(pszPath);
                free(pszPath);
                // Only fire the deferred focus/caret restore when the load
                // succeeded.  On failure (e.g. file no longer exists) the
                // document is untouched and the caret must stay in place;
                // firing the timer would reset it to position 0.
                if (bLoaded) {
                    SetTimer(hwnd, IDT_FOCUS_RESTORE, 200, NULL);
                }
            }
            return 0;
        }
        
        case WM_DESTROY:
            // Exit REPL mode if active
            if (g_bREPLMode) {
                ExitREPLMode();
            }

            SaveBookmarksForCurrentFile();
            
            // Destroy Find dialog if open (Phase 2.9)
            if (g_hDlgFind) {
                DestroyWindow(g_hDlgFind);
                g_hDlgFind = NULL;
            }
            
            // Kill timers
            KillTimer(hwnd, IDT_AUTOSAVE);
            KillTimer(hwnd, IDT_FILTER_STATUSBAR);
            KillTimer(hwnd, IDT_AUTOSAVE_FLASH);
            KillTimer(hwnd, IDT_REPL_TAB);
            // Release TOM interface
            ClearSelectionMark();  // the mark is a range of the document
            if (g_pTextDoc) { g_pTextDoc->Release(); g_pTextDoc = NULL; }
            // Save current zoom level before flushing INI
            SaveZoomLevelToINI();
            FlushIniCache();
            PostQuitMessage(0);
            return 0;
    }
    
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

//============================================================================
// OutputPaneSubclassProc - Subclass procedure for the output pane RichEdit
//
// Handles: F6 -> return focus to main edit, Ctrl+Shift+Delete -> clear pane,
// WM_CONTEXTMENU -> "Copy All" / "Clear" popup menu.
// Suppresses WM_GETOBJECT during menu bar navigation (see EditSubclassProc).
//============================================================================
LRESULT CALLBACK OutputPaneSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    // Suppress UIA provider during menu bar navigation (see EditSubclassProc).
    if (msg == WM_GETOBJECT && g_bInMenuLoop)
        return 0;

    if (msg == WM_KEYDOWN) {
        if (wParam == VK_F6) {
            SetFocus(g_hWndEdit);
            return 0;
        }
        // Ctrl+Shift+Delete → clear pane
        if (wParam == VK_DELETE &&
            (GetKeyState(VK_CONTROL) & 0x8000) &&
            (GetKeyState(VK_SHIFT)   & 0x8000)) {
            SetWindowText(hwnd, L"");
            return 0;
        }
    }

    if (msg == WM_CONTEXTMENU) {
        WCHAR szCopyAll[64], szClear[64];
        LoadStringResource(IDS_OUTPUTPANE_COPYALL, szCopyAll, 64);
        LoadStringResource(IDS_OUTPUTPANE_CLEAR,   szClear,   64);

        HMENU hMenu = CreatePopupMenu();
        AppendMenu(hMenu, MF_STRING, 1, szCopyAll);
        AppendMenu(hMenu, MF_STRING, 2, szClear);

        POINT pt;
        if (lParam == (LPARAM)-1) {
            // Keyboard-invoked: position near top-left of pane
            RECT rc;
            GetWindowRect(hwnd, &rc);
            pt.x = rc.left + 4;
            pt.y = rc.top  + 4;
        } else {
            pt.x = (int)(short)LOWORD(lParam);
            pt.y = (int)(short)HIWORD(lParam);
        }

        int nCmd = TrackPopupMenuEx(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                    pt.x, pt.y, hwnd, NULL);
        DestroyMenu(hMenu);

        if (nCmd == 1) {
            // Copy All
            int nLen = GetWindowTextLength(hwnd);
            if (nLen > 0) {
                LPWSTR pszText = (LPWSTR)malloc((nLen + 1) * sizeof(WCHAR));
                if (pszText) {
                    GetWindowText(hwnd, pszText, nLen + 1);
                    if (OpenClipboard(g_hWndMain)) {
                        EmptyClipboard();
                        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, (nLen + 1) * sizeof(WCHAR));
                        if (hMem) {
                            LPWSTR pDst = (LPWSTR)GlobalLock(hMem);
                            if (pDst) {
                                wcscpy(pDst, pszText);
                                GlobalUnlock(hMem);
                                SetClipboardData(CF_UNICODETEXT, hMem);
                            }
                        }
                        CloseClipboard();
                    }
                    free(pszText);
                }
            }
        } else if (nCmd == 2) {
            // Clear
            SetWindowText(hwnd, L"");
        }
        return 0;
    }

    return CallWindowProc(g_pfnOriginalOutputPaneProc, hwnd, msg, wParam, lParam);
}

//============================================================================
// EditSubclassProc - Subclass procedure for RichEdit control
//
// Intercepts WM_KEYDOWN to handle Enter key for REPL mode and URLs.
// Suppresses WM_GETOBJECT during menu bar navigation to prevent the
// RichEdit UIA provider from interfering with NVDA screen reader.
//============================================================================
LRESULT CALLBACK EditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    // Track when VK_TAB was intercepted for REPL tab completion so the
    // subsequent WM_CHAR can be suppressed regardless of whether
    // SendTabToREPL actually armed g_bREPLTabPending.
    static BOOL s_bSuppressNextTabChar = FALSE;

    // Suppress the RichEdit UIA provider while the menu bar is active.
    // Modern RichEdit (Office/Win11, v8.0+) exposes a native UIA provider that
    // can confuse NVDA's hybrid MSAA+UIA bridge during menu bar navigation,
    // causing the system menu position to announce the document title and edit
    // area instead of "System menu".  Returning 0 tells the UIA core that this
    // window has no accessible object for the requested ID, so NVDA falls back
    // to the correct MSAA menu-bar object.
    if (msg == WM_GETOBJECT && g_bInMenuLoop)
        return 0;

    if (msg == WM_KEYDOWN) {
        // F6: move focus to output pane (only when pane is visible)
        if (wParam == VK_F6 && g_hWndOutputPane && IsWindowVisible(g_hWndOutputPane)) {
            SetFocus(g_hWndOutputPane);
            return 0;
        }

        // Handle Ctrl+Shift+I (Start Interactive Mode)
        if (wParam == 'I' && (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_SHIFT) & 0x8000)) {
            // Send command to main window to start interactive mode
            PostMessage(g_hWndMain, WM_COMMAND, MAKEWPARAM(ID_TOOLS_START_INTERACTIVE, 0), 0);
            return 0; // Prevent default behavior
        }
        
        // Handle Ctrl+Shift+Q (Exit Interactive Mode)
        if (wParam == 'Q' && (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_SHIFT) & 0x8000)) {
            // Send command to main window to exit interactive mode
            PostMessage(g_hWndMain, WM_COMMAND, MAKEWPARAM(ID_TOOLS_EXIT_INTERACTIVE, 0), 0);
            return 0; // Prevent default behavior
        }
        
        // Tab completion in REPL mode: send partial input + \t to child process
        if (wParam == VK_TAB && g_bREPLMode && !g_bREPLTabPending) {
            // Only intercept on a prompt line; otherwise fall through to insert literal tab
            CHARRANGE cr = RE_GetSel(g_hWndEdit);
            LONG lineStart, lineEnd;
            RE_GetParagraphRange(g_hWndEdit, cr.cpMin, &lineStart, &lineEnd);
            int lineLen = lineEnd - lineStart;
            if (lineLen > 0) {
                LPWSTR pszLine = (LPWSTR)malloc((lineLen + 1) * sizeof(WCHAR));
                if (pszLine) {
                    RE_GetTextRange(g_hWndEdit, lineStart, lineEnd, pszLine);
                    int inputStart = 0;
                    BOOL bPrompt = DetectPrompt(pszLine, g_szREPLPromptEnd, &inputStart);
                    if (bPrompt) {
                        free(pszLine);
                        SendTabToREPL();
                        s_bSuppressNextTabChar = TRUE;
                        return 0;  // Suppress default Tab (literal tab insertion)
                    }
                    free(pszLine);
                }
            }
            // No prompt — fall through to default Tab behavior (insert literal tab)
        } else if (wParam == VK_TAB && g_bREPLMode && g_bREPLTabPending) {
            // Tab pressed while previous completion still pending — suppress
            s_bSuppressNextTabChar = TRUE;
            return 0;
        }
        
        if (wParam == VK_RETURN) {
            // Check if Shift is held: Shift+Enter always inserts newline
            if (GetKeyState(VK_SHIFT) & 0x8000) {
                // Allow default behavior (insert newline)
                return CallWindowProc(g_pfnOriginalEditProc, hwnd, msg, wParam, lParam);
            }
            
            // If in REPL mode: Enter sends command if on a line with prompt, or at end of document
            if (g_bREPLMode) {
                // Get current cursor position
                CHARRANGE cr = RE_GetSel(g_hWndEdit);
                
                // Get paragraph (physical line) boundaries
                LONG lineStart, lineEnd;
                RE_GetParagraphRange(g_hWndEdit, cr.cpMin, &lineStart, &lineEnd);
                
                // Check if we're at the very end of the document (safety: send empty line to recall prompt)
                LONG docLength = RE_GetTextLen(g_hWndEdit);
                if (cr.cpMin >= docLength) {
                    // At end of document - send to REPL (empty line or whatever is on current line)
                    SendLineToREPL();
                    return 0;
                }
                
                // Extract line text
                int lineLen = lineEnd - lineStart;
                if (lineLen > 0) {
                    LPWSTR pszLine = (LPWSTR)malloc((lineLen + 1) * sizeof(WCHAR));
                    if (pszLine) {
                        RE_GetTextRange(g_hWndEdit, lineStart, lineEnd, pszLine);
                        
                        // Check if line contains prompt
                        int inputStart = 0;
                        if (DetectPrompt(pszLine, g_szREPLPromptEnd, &inputStart)) {
                            // Found prompt on this line - send to REPL
                            free(pszLine);
                            SendLineToREPL();
                            return 0;
                        }
                        free(pszLine);
                    }
                }
                
                // No prompt found and not at end - allow normal Enter (insert newline, or open URL if at one)
            }
            
            // Check if cursor is in a URL
            WCHAR szURL[2048];
            if (GetURLAtCursor(hwnd, szURL, 2048, NULL)) {
                // Open URL
                OpenURL(g_hWndMain, szURL);
                return 0; // Prevent default Enter behavior (don't insert newline)
            }
            
            // If not in URL and not in REPL mode, allow normal Enter key behavior (insert newline)
        }
    }
    
    // Suppress WM_CHAR for Ctrl+Shift+I and Ctrl+Shift+Q to prevent TAB insertion
    if (msg == WM_CHAR) {
        // Block Tab character when we intercepted VK_TAB for REPL completion
        if (wParam == L'\t' && s_bSuppressNextTabChar) {
            s_bSuppressNextTabChar = FALSE;
            return 0;
        }
        if ((wParam == '\t' || wParam == 'I' || wParam == 'i') && 
            (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_SHIFT) & 0x8000)) {
            return 0; // Block the character from being inserted
        }
        if ((wParam == 'Q' || wParam == 'q') && 
            (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_SHIFT) & 0x8000)) {
            return 0; // Block the character from being inserted
        }
        // Guard: drop NUL char (some keyboard layouts emit it for Ctrl+digit combinations)
        if (wParam == 0 && (GetKeyState(VK_CONTROL) & 0x8000)) {
            return 0;
        }
    }

// Ctrl+mouse wheel: RichEdit handles the zoom internally; react by fixing word wrap layout
if (msg == WM_MOUSEWHEEL && (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL)) {
    LRESULT lResult = CallWindowProc(g_pfnOriginalEditProc, hwnd, msg, wParam, lParam);
    // Keep g_nZoomPercent in sync so file-load can restore zoom correctly.
    // EM_GETZOOM returns FALSE (leaves params 0) when zoom is exactly 100%.
    WPARAM nNum = 0; LPARAM nDen = 0;
    if (SendMessage(hwnd, EM_GETZOOM, (WPARAM)&nNum, (LPARAM)&nDen) && nNum > 0 && nDen > 0)
        g_nZoomPercent = (int)MulDiv((int)nNum, 100, (int)nDen);
    else
        g_nZoomPercent = 100;
    ApplyWordWrap(hwnd);  // zoom changed — force reflow regardless of width
    g_nLastWrapWidthPx = -1;
    UpdateStatusBar();
    return lResult;
}
    
    // Typing autocorrection: after each character is inserted, check for matches
    if (msg == WM_CHAR && !g_bReadOnly && !g_TypingAutocorrectionIndex.empty())
    {
        // Smart-pair skip-over: if the character being typed is a known closing
        // char (from any active typing-mode \c entry) and the character
        // immediately to the right of the bare caret is that same character,
        // move past it instead of inserting a duplicate.  No pair-state is
        // consulted — the check is purely positional.
        if (g_bSmartPairAssist && !g_SmartPairClosingChars.empty()
            && g_SmartPairClosingChars.find((WCHAR)wParam) != std::wstring::npos)
        {
            CHARRANGE crCheck = RE_GetSel(hwnd);
            if (crCheck.cpMin == crCheck.cpMax)
            {
                WCHAR chNext[2] = {};
                RE_GetTextRange(hwnd, crCheck.cpMax, crCheck.cpMax + 1, chNext);
                if (chNext[0] == (WCHAR)wParam)
                {
                    RE_SetSel(hwnd, crCheck.cpMax + 1, crCheck.cpMax + 1);
                    // Clear pair state — the skip consumed the closing char
                    g_wchLastPairClosing = L'\0';
                    g_nLastPairClosePos  = -1;
                    return 0;  // suppress the WM_CHAR — no duplicate inserted
                }
            }
        }
        // Any other WM_CHAR clears the smart-pair state
        g_wchLastPairClosing = L'\0';
        g_nLastPairClosePos  = -1;

        LRESULT lr = CallWindowProc(g_pfnOriginalEditProc, hwnd, msg, wParam, lParam);
        ApplyTypingAutocorrectionAtCaret(hwnd);
        return lr;
    }

    // Smart-pair Backspace-delete: if Backspace is pressed immediately after a
    // pair was inserted (caret still right before the single closing char), delete
    // both the opening and closing characters together.
    if (msg == WM_KEYDOWN && wParam == VK_BACK
        && g_bSmartPairAssist && g_wchLastPairClosing != L'\0'
        && !g_bReadOnly)
    {
        CHARRANGE crBack = RE_GetSel(hwnd);
        if (crBack.cpMin == crBack.cpMax
            && crBack.cpMax == g_nLastPairClosePos
            && crBack.cpMax >= 1)
        {
            WCHAR ctx[3] = {};
            RE_GetTextRange(hwnd, crBack.cpMax - 1, crBack.cpMax + 1, ctx);
            if (ctx[1] == g_wchLastPairClosing)
            {
                RE_SetSel(hwnd, crBack.cpMax - 1, crBack.cpMax + 1);
                SendMessage(hwnd, EM_REPLACESEL, TRUE, (LPARAM)L"");
                g_wchLastPairClosing = L'\0';
                g_nLastPairClosePos  = -1;
                return 0;
            }
        }
        // Backspace that doesn't match the pair still clears smart-pair state
        g_wchLastPairClosing = L'\0';
        g_nLastPairClosePos  = -1;
    }

    // Call original window procedure for all other messages
    return CallWindowProc(g_pfnOriginalEditProc, hwnd, msg, wParam, lParam);
}

//============================================================================
// Resume File Management Functions (Phase 2.6)
//============================================================================

//============================================================================
// GetRichEditorTempDir - Get temp directory path for RichEditor
// Returns: TRUE on success, FALSE on failure
//============================================================================
BOOL GetRichEditorTempDir(WCHAR* pszPath, DWORD dwSize)
{
    if (!pszPath || dwSize == 0) return FALSE;

    // Use custom temp directory if configured via AutoSaveTempDir INI key.
    if (g_szCustomTempDir[0] != L'\0') {
        wcsncpy_s(pszPath, dwSize, g_szCustomTempDir, _TRUNCATE);
        // Normalise: ensure exactly one trailing backslash.
        size_t n = wcslen(pszPath);
        if (n > 0 && pszPath[n - 1] != L'\\' && n + 1 < dwSize) {
            pszPath[n]     = L'\\';
            pszPath[n + 1] = L'\0';
        }
        return TRUE;
    }

    // Default: %TEMP%\RichEditor\ (backslash-terminated)
    WCHAR szTempPath[MAX_PATH];
    if (GetTempPath(MAX_PATH, szTempPath) == 0) {
        return FALSE;
    }
    _snwprintf(pszPath, dwSize, L"%sRichEditor\\", szTempPath);
    pszPath[dwSize - 1] = L'\0';
    return TRUE;
}

//============================================================================
// EnsureRichEditorTempDirExists - Create temp directory if needed
// Returns: TRUE on success, FALSE on failure
//============================================================================
BOOL EnsureRichEditorTempDirExists()
{
    WCHAR szTempDir[MAX_PATH];
    
    if (!GetRichEditorTempDir(szTempDir, MAX_PATH)) {
        return FALSE;
    }
    
    // Check if directory exists
    DWORD dwAttrib = GetFileAttributes(szTempDir);
    if (dwAttrib != INVALID_FILE_ATTRIBUTES && (dwAttrib & FILE_ATTRIBUTE_DIRECTORY)) {
        return TRUE;  // Already exists
    }
    
    // Create directory
    if (!CreateDirectory(szTempDir, NULL)) {
        DWORD dwError = GetLastError();
        if (dwError != ERROR_ALREADY_EXISTS) {
            // Show localised error naming the path that could not be created.
            WCHAR szTitle[64], szMsg[EXTENDED_PATH_MAX + 256];
            LoadStringResource(IDS_ERROR, szTitle, 64);
            FormatResWithPath(IDS_RESUME_TEMPDIR_FAIL, szTempDir, szMsg, _countof(szMsg));
            MessageBox(g_hWndMain, szMsg, szTitle, MB_OK | MB_ICONERROR);
            return FALSE;
        }
    }
    
    return TRUE;
}

//============================================================================
// GenerateResumeFileName - Create unique resume file name
// pszOriginalPath: Original file path (or empty for untitled)
// pszResumeFile: Buffer to receive resume file path
// dwSize: Buffer size
// Returns: TRUE on success, FALSE on failure
//============================================================================
BOOL GenerateResumeFileName(const WCHAR* pszOriginalPath, WCHAR* pszResumeFile, DWORD dwSize)
{
    WCHAR szTempDir[MAX_PATH];
    WCHAR szBaseName[MAX_PATH];
    WCHAR szExt[MAX_PATH];
    
    // Get temp directory
    if (!GetRichEditorTempDir(szTempDir, MAX_PATH)) {
        return FALSE;
    }
    
    // Ensure directory exists
    if (!EnsureRichEditorTempDirExists()) {
        // EnsureRichEditorTempDirExists already showed the localised error.
        return FALSE;
    }
    
    // Determine base name and extension
    if (pszOriginalPath && pszOriginalPath[0] != L'\0') {
        // Saved file - extract basename and extension
        const WCHAR* pszFileName = wcsrchr(pszOriginalPath, L'\\');
        if (!pszFileName) {
            pszFileName = wcsrchr(pszOriginalPath, L'/');
        }
        pszFileName = pszFileName ? (pszFileName + 1) : pszOriginalPath;
        
        // Split into name and extension
        const WCHAR* pszDot = wcsrchr(pszFileName, L'.');
        if (pszDot) {
            size_t nameLen = pszDot - pszFileName;
            if (nameLen >= MAX_PATH) nameLen = MAX_PATH - 1;
            wcsncpy(szBaseName, pszFileName, nameLen);
            szBaseName[nameLen] = L'\0';
            wcscpy(szExt, pszDot);
        } else {
            wcscpy(szBaseName, pszFileName);
            wcscpy(szExt, L".txt");
        }
    } else {
        // Untitled file - use timestamp for uniqueness
        SYSTEMTIME st;
        GetLocalTime(&st);
        _snwprintf(szBaseName, MAX_PATH, L"Untitled_%04d%02d%02d_%02d%02d%02d",
                   st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        wcscpy(szExt, L".txt");
    }
    
    // Check if path would fit in buffer (avoid truncation)
    size_t requiredLen = wcslen(szTempDir) + wcslen(szBaseName) + 
                         wcslen(L"_resume") + wcslen(szExt) + 1;
    if (requiredLen > dwSize) {
        WCHAR szError[512];
        LoadStringResource(IDS_ERROR, szError, 512);
        MessageBox(g_hWndMain,
                   L"Resume filename too long. Cannot save session.",
                   szError, MB_OK | MB_ICONERROR);
        return FALSE;
    }
    
    // Construct full resume file path (safe - we checked the length)
    _snwprintf(pszResumeFile, dwSize, L"%s%s_resume%s", szTempDir, szBaseName, szExt);
    pszResumeFile[dwSize - 1] = L'\0';
    
    return TRUE;
}

//============================================================================
// GetINIFilePath - Get path to RichEditor.ini (same directory as .exe)
//============================================================================
void GetINIFilePath(LPWSTR pszPath, DWORD dwSize)
{
    if (!pszPath || dwSize == 0) return;
    
    // Get executable path
    GetModuleFileName(NULL, pszPath, dwSize);
    
    // Replace .exe extension with .ini
    WCHAR* pszExt = wcsrchr(pszPath, L'.');
    if (pszExt) {
        wcscpy(pszExt, L".ini");
    }
}

//============================================================================
// GetExeDirectory - Get directory containing the executable (no trailing backslash)
//============================================================================
void GetExeDirectory(LPWSTR pszDir, DWORD dwSize)
{
    if (!pszDir || dwSize == 0) return;
    GetModuleFileName(NULL, pszDir, dwSize);
    // Remove filename, leaving just the directory
    WCHAR* pszLastSlash = wcsrchr(pszDir, L'\\');
    if (pszLastSlash) {
        *pszLastSlash = L'\0';
    }
}

//============================================================================
// WriteResumeToINI - Store resume file info in INI
//============================================================================
void WriteResumeToINI(const WCHAR* pszResumeFile, const WCHAR* pszOriginalPath)
{
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    WriteINIValue(szIniPath, L"Resume", L"ResumeFile", pszResumeFile);
    WriteINIValue(szIniPath, L"Resume", L"OriginalPath", 
                  pszOriginalPath ? pszOriginalPath : L"");
    // The recovery file itself is always UTF-8, so the encoding of the original
    // has to be remembered separately.
    WCHAR szEncoding[16];
    _snwprintf(szEncoding, 16, L"%u", g_uEncoding);
    WriteINIValue(szIniPath, L"Resume", L"Encoding", szEncoding);
    FlushIniCache();
}

//============================================================================
// ReportMissingResumeFile - The recovery file registered in the INI is not there
// dwError: why GetFileAttributes failed. ERROR_FILE_NOT_FOUND means that its
// folder is there but the file was deleted, so the entry is removed after one
// last message. Anything else, such as an unplugged drive or another computer's
// folder, may come back: the user decides whether to keep looking. The file
// itself is never deleted here.
//============================================================================
static void ReportMissingResumeFile(LPCWSTR pszResumeFile, DWORD dwError)
{
    BOOL bGone = (dwError == ERROR_FILE_NOT_FOUND);
    WCHAR szTitle[64], szMsg[EXTENDED_PATH_MAX + 512];
    LoadStringResource(IDS_RESUME_UNAVAIL_TITLE, szTitle, 64);
    FormatResWithPath(bGone ? IDS_RESUME_GONE_MSG : IDS_RESUME_UNAVAIL_MSG, pszResumeFile,
                      szMsg, _countof(szMsg));
    int nAnswer = MessageBox(g_hWndMain, szMsg, szTitle,
                             bGone ? (MB_OK | MB_ICONINFORMATION) : (MB_YESNO | MB_ICONWARNING));
    if (bGone || nAnswer == IDNO) {
        ClearResumeFromINI();
    }
}

//============================================================================
// ReadResumeEncodingFromINI - Encoding of the original of the resumed document
//============================================================================
static UINT ReadResumeEncodingFromINI()
{
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    UINT uEncoding = (UINT)ReadINIInt(szIniPath, L"Resume", L"Encoding", CP_UTF8);
    // The INI may come from another computer or from an older version.
    BOOL bKnown = uEncoding == ENCODING_UTF8_BOM || uEncoding == ENCODING_UTF16LE ||
                  uEncoding == ENCODING_UTF16BE || (uEncoding != CP_ACP && IsValidCodePage(uEncoding));
    return bKnown ? uEncoding : CP_UTF8;
}

//============================================================================
// ReadResumeFromINI - Read resume file info from INI
// Returns: TRUE if resume file exists, FALSE otherwise
//============================================================================
BOOL ReadResumeFromINI(WCHAR* pszResumeFile, DWORD dwResumeSize,
                       WCHAR* pszOriginalPath, DWORD dwOriginalSize)
{
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    ReadINIValue(szIniPath, L"Resume", L"ResumeFile", pszResumeFile, dwResumeSize, L"");
    ReadINIValue(szIniPath, L"Resume", L"OriginalPath", pszOriginalPath, dwOriginalSize, L"");
    
    return (pszResumeFile[0] != L'\0');
}

//============================================================================
// ClearResumeFromINI - Remove resume section from INI
//============================================================================
void ClearResumeFromINI()
{
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    WriteINIValue(szIniPath, L"Resume", L"ResumeFile", L"");
    WriteINIValue(szIniPath, L"Resume", L"OriginalPath", L"");
    FlushIniCache();
}

//============================================================================
// DeleteResumeFile - Delete temp resume file
// Returns: TRUE if file was deleted or didn't exist, FALSE on error
//============================================================================
BOOL DeleteResumeFile(const WCHAR* pszResumeFile)
{
    if (pszResumeFile && pszResumeFile[0] != L'\0') {
        return DeleteFile(pszResumeFile);
    }
    return TRUE;  // Nothing to delete
}

//============================================================================
// WriteResumeFileContent - Helper function to write document content to resume file
// Parameters:
//   pszResumeFile - Full path to resume file
// Returns: TRUE on success, FALSE on failure
// Note: Does NOT modify global state or write to INI - just writes the file
//============================================================================
BOOL WriteResumeFileContent(LPCWSTR pszResumeFile)
{
    // Save current document state (SaveTextFile() modifies these globals)
    std::wstring savedFileName = g_szFileName;  // may be longer than MAX_PATH
    WCHAR szSavedFileTitle[MAX_PATH];
    BOOL bSavedModified = g_bModified;
    BOOL bSavedIsResumed = g_bIsResumedFile;
    WCHAR szSavedResumeFilePath[EXTENDED_PATH_MAX];
    WCHAR szSavedOriginalFilePath[EXTENDED_PATH_MAX];
    
    wcscpy(szSavedFileTitle, g_szFileTitle);
    wcscpy(szSavedResumeFilePath, g_szResumeFilePath);
    wcscpy(szSavedOriginalFilePath, g_szOriginalFilePath);
    
    // Use the working SaveTextFile() function to save content
    // Always as UTF-8: recovery must not fail because of a character that the
    // encoding of the original file does not have.
    // Pass FALSE to prevent deleting the resume file we're currently writing!
    UINT uSavedEncoding = g_uEncoding;
    g_uEncoding = CP_UTF8;
    BOOL bSuccess = SaveTextFile(pszResumeFile, FALSE);
    g_uEncoding = uSavedEncoding;

    // Restore document state (we're saving to resume file, not actually saving the document)
    wcscpy(g_szFileName, savedFileName.c_str());
    wcscpy(g_szFileTitle, szSavedFileTitle);
    g_bModified = bSavedModified;
    g_bIsResumedFile = bSavedIsResumed;
    wcscpy(g_szResumeFilePath, szSavedResumeFilePath);
    wcscpy(g_szOriginalFilePath, szSavedOriginalFilePath);
    
    // Update title bar (SaveTextFile cleared [Resumed], restore it)
    UpdateTitle();
    UpdateStatusBar();
    
    if (!bSuccess) {
        // SaveTextFile already showed error message
        DeleteFile(pszResumeFile);  // Clean up partial file
    }
    
    return bSuccess;
}

//============================================================================
// SaveToResumeFile - Save current document to resume file and register in INI
// Returns: TRUE on success, FALSE on failure
//============================================================================
BOOL SaveToResumeFile(ResumeFileSaveMode mode)
{
    WCHAR szResumeFile[EXTENDED_PATH_MAX];
    
    // If this is already a resumed file, reuse the existing resume file path
    // This prevents creating a new file every time for untitled documents
    if (g_bIsResumedFile && g_szResumeFilePath[0] != L'\0') {
        wcscpy(szResumeFile, g_szResumeFilePath);
    } else {
        // Generate new resume file name
        if (!GenerateResumeFileName(g_szFileName, szResumeFile, EXTENDED_PATH_MAX)) {
            return FALSE;  // Error already shown to user
        }
    }
    
    // Write resume file content using helper function
    if (!WriteResumeFileContent(szResumeFile)) {
        return FALSE;  // Error already shown to user
    }
    
    // Store resume file path and original path in INI (if requested)
    if (mode == RESUME_SAVE_WITH_INI) {
        WriteResumeToINI(szResumeFile, g_szFileName[0] ? g_szFileName : L"");
    }
    
    // Remember resume file path globally
    wcscpy(g_szResumeFilePath, szResumeFile);
    
    return TRUE;
}

//============================================================================
// CreateElevatedSaveStagingFile - Save document to a temp staging file
// Returns: TRUE on success, FALSE on failure
//============================================================================
BOOL CreateElevatedSaveStagingFile(WCHAR* pszStagingPath, DWORD cchPath)
{
    if (!pszStagingPath || cchPath == 0) {
        return FALSE;
    }

    pszStagingPath[0] = L'\0';

    if (!EnsureRichEditorTempDirExists()) {
        ShowError(IDS_ERROR_CREATE_FILE, L"Could not create temporary directory", 0);
        return FALSE;
    }

    WCHAR szTempDir[MAX_PATH];
    if (!GetRichEditorTempDir(szTempDir, MAX_PATH)) {
        ShowError(IDS_ERROR_CREATE_FILE, L"Could not locate temporary directory", 0);
        return FALSE;
    }

    WCHAR szTempFile[MAX_PATH];
    if (GetTempFileName(szTempDir, L"RES", 0, szTempFile) == 0) {
        ShowError(IDS_ERROR_CREATE_FILE, L"Could not create temporary file", GetLastError());
        return FALSE;
    }

    wcscpy_s(pszStagingPath, cchPath, szTempFile);

    DWORD dwError = 0;
    SaveTextFailure failure = SAVE_TEXT_FAILURE_NONE;
    if (!SaveTextFileInternal(pszStagingPath, FALSE, &dwError, &failure, FALSE, FALSE)) {
        ShowSaveTextFailure(failure, dwError);
        DeleteFile(pszStagingPath);
        pszStagingPath[0] = L'\0';
        return FALSE;
    }

    // Preserve timestamps and attributes of target if it already exists so the elevated worker can restore them
    DWORD dwAttrib = GetFileAttributes(pszStagingPath);
    if (dwAttrib != INVALID_FILE_ATTRIBUTES && (dwAttrib & FILE_ATTRIBUTE_READONLY)) {
        SetFileAttributes(pszStagingPath, dwAttrib & ~FILE_ATTRIBUTE_READONLY);
    }

    return TRUE;
}

//============================================================================
// RunElevatedSave - Launch elevated helper to save staged content
//============================================================================
BOOL RunElevatedSave(LPCWSTR pszStagingPath, LPCWSTR pszTargetPath, DWORD* pLastError)
{
    if (pLastError) {
        *pLastError = 0;
    }

    if (!pszStagingPath || !pszTargetPath) {
        return FALSE;
    }

    WCHAR szExePath[MAX_PATH];
    if (GetModuleFileName(NULL, szExePath, MAX_PATH) == 0) {
        return FALSE;
    }

    WCHAR szParams[EXTENDED_PATH_MAX * 2 + 64];
    _snwprintf(szParams, sizeof(szParams) / sizeof(szParams[0]), L"/elevated-save \"%s\" \"%s\"", pszStagingPath, pszTargetPath);
    szParams[(sizeof(szParams) / sizeof(szParams[0])) - 1] = L'\0';

    SHELLEXECUTEINFO sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = g_hWndMain;
    sei.lpVerb = L"runas";
    sei.lpFile = szExePath;
    sei.lpParameters = szParams;
    sei.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteEx(&sei) || !sei.hProcess) {
        if (pLastError) {
            *pLastError = GetLastError();
        }
        return FALSE;
    }

    WaitForSingleObject(sei.hProcess, INFINITE);

    DWORD dwExitCode = 1;
    GetExitCodeProcess(sei.hProcess, &dwExitCode);
    CloseHandle(sei.hProcess);

    if (dwExitCode != 0) {
        if (pLastError) {
            *pLastError = (dwExitCode == STILL_ACTIVE) ? ERROR_GEN_FAILURE : dwExitCode;
        }
        return FALSE;
    }

    if (pLastError) {
        *pLastError = 0;
    }
    return TRUE;
}

//============================================================================
// ElevatedSaveWorker - Perform the elevated copy from staging to target
//============================================================================
BOOL ElevatedSaveWorker(LPCWSTR pszStagingPath, LPCWSTR pszTargetPath)
{
    DWORD dwError = ERROR_SUCCESS;

    if (!pszStagingPath || !pszTargetPath || pszStagingPath[0] == L'\0' || pszTargetPath[0] == L'\0') {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    // Read the whole staged text before the target is touched.
    HANDLE hSource = CreateFile(pszStagingPath, GENERIC_READ, FILE_SHARE_READ, NULL,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hSource == INVALID_HANDLE_VALUE) return FALSE;
    DWORD cbData = GetFileSize(hSource, NULL);
    DWORD cbRead = 0;
    BYTE* pBuffer = (cbData != INVALID_FILE_SIZE) ? (BYTE*)malloc(cbData + 1) : NULL;
    BOOL bSuccess = pBuffer && ReadFile(hSource, pBuffer, cbData, &cbRead, NULL) && cbRead == cbData;
    if (!bSuccess) dwError = pBuffer ? GetLastError() : ERROR_OUTOFMEMORY;
    CloseHandle(hSource);

    if (bSuccess) {
        WIN32_FILE_ATTRIBUTE_DATA original = {};
        BOOL bTargetExists = GetFileAttributesEx(pszTargetPath, GetFileExInfoStandard, &original);
        BOOL bReadOnly = bTargetExists && (original.dwFileAttributes & FILE_ATTRIBUTE_READONLY);

        bSuccess = (!bReadOnly || SetFileAttributes(pszTargetPath, original.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY)) &&
                   WriteFileSafely(pszTargetPath, pBuffer, cbData);
        if (!bSuccess) dwError = GetLastError();

        // The times are not restored: WriteFileSafely keeps the creation time, and
        // the new modification time is what tells backup and sync programs that the
        // file changed.
        // Also after a failure: the file must not stay writable because of us.
        if (bReadOnly) SetFileAttributes(pszTargetPath, original.dwFileAttributes);
    }
    free(pBuffer);

    if (!bSuccess && dwError == ERROR_SUCCESS) {
        dwError = ERROR_GEN_FAILURE;
    }

    SetLastError(dwError);
    return bSuccess;
}

//============================================================================
// RestoreForegroundAfterElevation - Best-effort to regain focus after UAC
//============================================================================
static void RestoreForegroundAfterElevation()
{
    if (!g_hWndMain) return;

    // Bring the main window to the foreground if allowed by the OS focus rules
    ShowWindow(g_hWndMain, SW_SHOWNORMAL);
    SetForegroundWindow(g_hWndMain);
    SetActiveWindow(g_hWndMain);
    if (g_hWndEdit) {
        SetFocus(g_hWndEdit);
    }
}

//============================================================================
// PerformElevatedSave - Try saving with elevation on access denied
//============================================================================
BOOL PerformElevatedSave(LPCWSTR pszTargetPath)
{
    int result = MsgBoxRes(g_hWndMain, IDS_ELEVATE_SAVE_PROMPT, IDS_CONFIRM,
                           MB_YESNOCANCEL | MB_ICONQUESTION);
    if (result != IDYES) {
        return FALSE;
    }

    WCHAR szStagingPath[EXTENDED_PATH_MAX];
    if (!CreateElevatedSaveStagingFile(szStagingPath, EXTENDED_PATH_MAX)) {
        return FALSE;
    }

    DWORD dwElevatedError = 0;
    BOOL bSuccess = RunElevatedSave(szStagingPath, pszTargetPath, &dwElevatedError);
    DeleteFile(szStagingPath);

    // Attempt to bring focus back after UAC prompt
    RestoreForegroundAfterElevation();

    if (!bSuccess) {
        if (dwElevatedError == ERROR_CANCELLED) {
            return FALSE;
        }

        // If the elevated worker propagated a Win32 error, map to create/write failure to reuse messaging
        if (dwElevatedError == ERROR_ACCESS_DENIED || dwElevatedError == ERROR_SHARING_VIOLATION) {
            ShowSaveTextFailure(SAVE_TEXT_FAILURE_WRITE, dwElevatedError);
        } else {
            ShowError(IDS_ERROR_ELEVATED_SAVE, L"Could not save with administrator permissions", dwElevatedError);
        }
        return FALSE;
    }

    FinalizeSuccessfulSave(pszTargetPath, TRUE);
    return TRUE;
}

//============================================================================
// URL Detection and Handling Functions
//============================================================================

//============================================================================
// GetURLAtCursor - Extract URL text at cursor position
//
// Parameters:
//   hWndEdit - RichEdit control handle
//   pszURL - Buffer to receive URL text (must be at least cchMax WCHARs)
//   cchMax - Maximum buffer size in WCHARs
//   pRange - Optional, receives character range of the URL
//
// Returns: TRUE if URL found and extracted, FALSE otherwise
//============================================================================
BOOL GetURLAtCursor(HWND hWndEdit, LPWSTR pszURL, int cchMax, CHARRANGE* pRange)
{
    // Get current cursor position
    CHARRANGE savedSel = RE_GetSel(hWndEdit);
    LONG cursorPos = savedSel.cpMin;
    
    // Fast path: Check if cursor is within cached URL range from EN_LINK
    if (g_lastURLRange.cpMin != -1 && 
        cursorPos >= g_lastURLRange.cpMin && 
        cursorPos < g_lastURLRange.cpMax) {
        
        // Extract URL from known range (instant)
        if (g_lastURLRange.cpMax - g_lastURLRange.cpMin < cchMax) {
            RE_GetTextRange(hWndEdit, g_lastURLRange.cpMin, g_lastURLRange.cpMax, pszURL);
            if (pRange) {
                *pRange = g_lastURLRange;
            }
            return TRUE;
        }
    }
    
    // Suppress redraws while we move the selection for character-format probing.
    // Each EM_EXSETSEL call would otherwise repaint the selection highlight,
    // causing a visible ~1 s delay for a typical URL length.
    SendMessage(hWndEdit, WM_SETREDRAW, FALSE, 0);
    
    // Quick check: is cursor in a URL? (single check, minimal cost)
    CHARFORMAT2 cf;
    ZeroMemory(&cf, sizeof(CHARFORMAT2));
    cf.cbSize = sizeof(CHARFORMAT2);
    cf.dwMask = CFM_LINK;
    
    CHARRANGE cr;
    cr.cpMin = cursorPos;
    cr.cpMax = cursorPos + 1;
    RE_SetSel(hWndEdit, cr.cpMin, cr.cpMax);
    SendMessage(hWndEdit, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    
    if (!(cf.dwEffects & CFE_LINK)) {
        RE_SetSel(hWndEdit, savedSel.cpMin, savedSel.cpMax);
        SendMessage(hWndEdit, WM_SETREDRAW, TRUE, 0);
        return FALSE;  // Not in URL
    }
    
    // Scan outward from cursorPos using CFE_LINK character formatting to find URL boundaries.
    // EM_FINDWORDBREAK is NOT used: URLs span multiple word-break units (e.g. two adjacent URLs
    // separated only by punctuation have no spaces, so the entire run is one "word"), which
    // causes boundary-bounded scans to include characters from a neighbouring URL.
    // Character-by-character CFE_LINK scanning is authoritative: RichEdit sets CFE_LINK
    // exactly on each URL's characters, and non-URL separator characters (quotes, colons, etc.)
    // are not CFE_LINK even when adjacent to a URL.
    
    // Scan backward from cursorPos to find URL start
    LONG wordLeft = cursorPos;
    for (LONG pos = cursorPos - 1; pos >= 0; pos--) {
        cr.cpMin = pos;
        cr.cpMax = pos + 1;
        RE_SetSel(hWndEdit, cr.cpMin, cr.cpMax);
        SendMessage(hWndEdit, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
        if (cf.dwEffects & CFE_LINK) {
            wordLeft = pos;
        } else {
            break;
        }
    }
    
    // Scan forward from cursorPos to find URL end
    LONG docLen = RE_GetTextLen(hWndEdit);
    LONG wordRight = cursorPos;
    for (LONG pos = cursorPos; pos < docLen; pos++) {
        cr.cpMin = pos;
        cr.cpMax = pos + 1;
        RE_SetSel(hWndEdit, cr.cpMin, cr.cpMax);
        SendMessage(hWndEdit, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
        if (cf.dwEffects & CFE_LINK) {
            wordRight = pos + 1;
        } else {
            break;
        }
    }
    
    // Extract URL text
    int urlLen = wordRight - wordLeft;
    if (urlLen <= 0 || urlLen >= cchMax) {
        RE_SetSel(hWndEdit, savedSel.cpMin, savedSel.cpMax);
        SendMessage(hWndEdit, WM_SETREDRAW, TRUE, 0);
        return FALSE;
    }
    
    RE_GetTextRange(hWndEdit, wordLeft, wordRight, pszURL);
    
    if (pRange) {
        pRange->cpMin = wordLeft;
        pRange->cpMax = wordRight;
    }
    
    // Cache for next time
    g_lastURLRange.cpMin = wordLeft;
    g_lastURLRange.cpMax = wordRight;
    
    // Restore selection (single restore at end)
    RE_SetSel(hWndEdit, savedSel.cpMin, savedSel.cpMax);
    SendMessage(hWndEdit, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hWndEdit, NULL, FALSE);
    
    return TRUE;
}





//============================================================================
// OpenURL - Open URL in default browser/handler
//
// Opens the URL using ShellExecute with no validation.
// Shows error MessageBox on failure, writes error code to debug output.
// Silent on success (no status bar message).
//============================================================================
void OpenURL(HWND hwnd, LPCWSTR pszURL)
{
    // Validate URL is not empty
    if (!pszURL || pszURL[0] == L'\0') {
        return;
    }
    
    // Open URL with ShellExecute (no validation, trust the OS)
    HINSTANCE result = ShellExecute(
        hwnd,
        L"open",
        pszURL,
        NULL,
        NULL,
        SW_SHOWNORMAL
    );
    
    // ShellExecute returns value > 32 on success
    INT_PTR errorCode = (INT_PTR)result;
    if (errorCode <= 32) {
        // Write error code to debug output
        WCHAR szDebug[256];
        _snwprintf(szDebug, 256, L"ShellExecute failed with error code: %d\n", (int)errorCode);
        OutputDebugString(szDebug);
        
        // Show basic error message to user
        WCHAR szError[128];
        LoadStringResource(IDS_ERROR_OPEN_URL, szError, 128);
        
        WCHAR szMessage[512];
        _snwprintf(szMessage, 512, L"%s\n\n%s", szError, pszURL);
        
        MessageBox(hwnd, szMessage, L"RichEditor", MB_OK | MB_ICONERROR);
    }
    // Silent on success - no status bar message, no feedback
}

//============================================================================
// CopyURLToClipboard - Copy URL text to clipboard
//
// Silently copies the URL to clipboard with no visual feedback.
//============================================================================
void CopyURLToClipboard(HWND hwnd, LPCWSTR pszURL)
{
    if (!pszURL || pszURL[0] == L'\0') {
        return;
    }
    
    if (!OpenClipboard(hwnd)) {
        return;
    }
    
    EmptyClipboard();
    
    // Calculate size needed (length + null terminator)
    size_t len = wcslen(pszURL);
    HGLOBAL hGlob = GlobalAlloc(GMEM_MOVEABLE, (len + 1) * sizeof(WCHAR));
    
    if (hGlob) {
        LPWSTR pszCopy = (LPWSTR)GlobalLock(hGlob);
        if (pszCopy) {
            wcscpy(pszCopy, pszURL);
            GlobalUnlock(hGlob);
            SetClipboardData(CF_UNICODETEXT, hGlob);
        } else {
            GlobalFree(hGlob);
        }
    }
    
    CloseClipboard();
    // Silent operation - no confirmation message
}

//============================================================================
// CreateUiaLabel - Create a 1x1 invisible STATIC label immediately before
// a RichEdit in the parent's Z-order.  The Win32 UIA HWND composition layer
// resolves UIA_NamePropertyId from the text of the immediately-preceding
// STATIC sibling when the control's native UIA provider returns VT_EMPTY for
// Name.  This covers the modern RichEdit (Office/Notepad DLL) path where
// IAccPropServices (MSAA-only) is not consulted by UIA-mode screen readers.
//============================================================================
void CreateUiaLabel(HWND hwndParent, UINT uStringID)
{
    WCHAR szName[128];
    LoadStringResource(uStringID, szName, 128);
    if (szName[0] == L'\0') return;
    CreateWindowEx(0, L"STATIC", szName,
        WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP | SS_NOPREFIX,
        0, 0, 1, 1, hwndParent, NULL,
        GetModuleHandle(NULL), NULL);
}

//============================================================================
// SetAccessibleName - Annotate a window with an accessible name via
// IAccPropServices (Dynamic Annotation API).  Effective for MSAA-based screen
// readers (NVDA/JAWS/Narrator) with the default RichEdit library.  UIA-mode
// screen readers on modern RichEdit (native UIA provider) require the
// preceding STATIC label approach in CreateUiaLabel above.
//============================================================================
static void SetAccessibleName(HWND hwnd, UINT uStringID)
{
    if (!hwnd) return;
    WCHAR szName[128];
    LoadStringResource(uStringID, szName, 128);
    if (szName[0] == L'\0') return;

    IAccPropServices* pAccProp = NULL;
    if (SUCCEEDED(CoCreateInstance(CLSID_AccPropServices_, NULL,
                                   CLSCTX_INPROC_SERVER,
                                   IID_IAccPropServices_,
                                   (void**)&pAccProp))) {
        pAccProp->SetHwndPropStr(hwnd, OBJID_CLIENT, CHILDID_SELF,
                                 PROPID_ACC_NAME_, szName);
        pAccProp->Release();
    }
}

//============================================================================
// CreateRichEditControl - Create and configure RichEdit control
//============================================================================
HWND CreateRichEditControl(HWND hwndParent)
{
    // Create style based on word wrap setting
    DWORD style = WS_CHILD | WS_VISIBLE | WS_VSCROLL | 
                  ES_MULTILINE | ES_AUTOVSCROLL | ES_NOHIDESEL;
    
    if (!g_bWordWrap) {
        // Add horizontal scroll when word wrap is off
        style |= WS_HSCROLL | ES_AUTOHSCROLL;
    }
    
    // Try to create RichEdit control with primary class
    HWND hwndEdit = CreateWindowEx(
        WS_EX_CLIENTEDGE,
        g_szRichEditClassName,  // Use detected class name from LoadRichEditLibrary()
        L"",
        style,
        0, 0, 0, 0,
        hwndParent,
        (HMENU)IDC_RICHEDIT,
        GetModuleHandle(NULL),
        NULL
    );
    
    // Fallback chain for v8.0+ if primary class (RichEditD2DPT) failed
    // This gracefully handles cases where D2DPT isn't available
    static const struct { float minVer; LPCWSTR cls; } kFallbacks[] = {
        { 8.0f, L"RichEditD2D"  },
        { 6.0f, L"RichEdit60W"  },
        { 5.0f, L"RichEdit20W"  },
        { 4.0f, L"RICHEDIT50W"  },
        { 0.0f, L"RICHEDIT"     },  // v1.0 final fallback
    };
    for (size_t i = 0; !hwndEdit && i < _countof(kFallbacks); i++) {
        if (g_fRichEditVersion < kFallbacks[i].minVer) continue;
        hwndEdit = CreateWindowEx(
            WS_EX_CLIENTEDGE, kFallbacks[i].cls, L"", style,
            0, 0, 0, 0, hwndParent, (HMENU)IDC_RICHEDIT,
            GetModuleHandle(NULL), NULL
        );
        if (hwndEdit) {
            wcscpy(g_szRichEditClassName, kFallbacks[i].cls);
        }
    }
    
    if (hwndEdit) {
        // Set undo limit
        SendMessage(hwndEdit, EM_SETUNDOLIMIT, 100, 0);
        
        // Enable automatic URL detection only if the DetectURLs INI setting is on.
        // AURL_ENABLEURL provides native accessibility (screen reader link roles via
        // IAccessible/UIA, context menu "Open URL", EN_LINK click/hover), but does
        // O(cursor-position) internal work on every EN_SELCHANGE — unusably slow on
        // large files. Users with large files should set DetectURLs=0 in the INI.
        // AURL_ENABLEURL must be sent BEFORE TM_PLAINTEXT on some RichEdit versions.
        if (g_bAutoURLEnabled) {
            SendMessage(hwndEdit, EM_AUTOURLDETECT, AURL_ENABLEURL, 0);
        }
        
        // Set plain text mode (must follow AURL_ENABLEURL on some RichEdit versions)
        SendMessage(hwndEdit, EM_SETTEXTMODE, TM_PLAINTEXT, 0);
        
        // Set event mask for notifications; ENM_LINK is required for EN_LINK
        // (mouse hover hand cursor, click-to-open) which works with AURL_ENABLEURL.
        SendMessage(hwndEdit, EM_SETEVENTMASK, 0, ENM_CHANGE | ENM_SELCHANGE | ENM_LINK);
        
        // Set large text limit (2GB)
        SendMessage(hwndEdit, EM_EXLIMITTEXT, 0, 0x7FFFFFFE);
        
        // Set read-only mode if specified
        if (g_bReadOnly) {
            SendMessage(hwndEdit, EM_SETREADONLY, TRUE, 0);
        }

        // Apply saved zoom level before word wrap so the first layout is zoom-aware
        if (g_nZoomPercent != 100) {
            SendMessage(hwndEdit, EM_SETZOOM, (WPARAM)g_nZoomPercent, (LPARAM)100);
        }

        g_nLastWrapWidthPx = -1;  // zoom restored — force reflow on next WM_SIZE
        ApplyWordWrap(hwndEdit);
        
        // Subclass the RichEdit control to intercept WM_KEYDOWN
        g_pfnOriginalEditProc = (WNDPROC)SetWindowLongPtr(hwndEdit, GWLP_WNDPROC, (LONG_PTR)EditSubclassProc);

        // Set accessible name so screen readers can identify this control
        SetAccessibleName(hwndEdit, IDS_ACCNAME_EDITOR);

        // Set focus to editor
        SetFocus(hwndEdit);
    }
    
    return hwndEdit;
}

//============================================================================
// CreateStatusBar - Create status bar control
//============================================================================
HWND CreateStatusBar(HWND hwndParent)
{
    HWND hwndStatus = CreateWindowEx(
        0,
        STATUSCLASSNAME,
        NULL,
        WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
        0, 0, 0, 0,
        hwndParent,
        (HMENU)IDC_STATUSBAR,
        GetModuleHandle(NULL),
        NULL
    );
    
    if (hwndStatus) {
        // Get the actual window size to set parts correctly
        RECT rcParent;
        GetClientRect(hwndParent, &rcParent);
        
        // Set parts: part 0 for main status, part 1 (200px) for filter
        // Parts array contains right edge positions of each part
        int parts[2];
        parts[0] = rcParent.right - ScaleDpi(200, g_nDpi);  // Part 0 ends 200dp from right
        parts[1] = -1;                     // Part 1 extends to right edge
        SendMessage(hwndStatus, SB_SETPARTS, 2, (LPARAM)parts);
    }
    
    return hwndStatus;
}

//============================================================================
// CreateOutputPane - Create output pane RichEdit (hidden; shown on first use)
//============================================================================
void CreateOutputPane(HWND hwndParent)
{
    DWORD dwStyle = WS_CHILD | WS_VSCROLL | WS_HSCROLL |
                    ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_NOHIDESEL;
    if (g_bOutputPaneReadOnly)
        dwStyle |= ES_READONLY;

    // Create invisible label for UIA name association (preceding STATIC → Name)
    CreateUiaLabel(hwndParent, IDS_ACCNAME_OUTPUTPANE);

    g_hWndOutputPane = CreateWindowEx(
        WS_EX_CLIENTEDGE,
        g_szRichEditClassName,
        NULL,
        dwStyle,
        0, 0, 0, 0,
        hwndParent,
        (HMENU)IDC_OUTPUT_PANE,
        GetModuleHandle(NULL),
        NULL
    );

    if (g_hWndOutputPane) {
        // Disable word wrap (wide target device)
        SetRichEditWordWrap(g_hWndOutputPane, 32000);

        // Remove text limit
        SendMessage(g_hWndOutputPane, EM_LIMITTEXT, 0, 0);

        // Subclass
        g_pfnOriginalOutputPaneProc = (WNDPROC)SetWindowLongPtr(
            g_hWndOutputPane, GWLP_WNDPROC, (LONG_PTR)OutputPaneSubclassProc);

        // Set accessible name so screen readers can identify this control
        SetAccessibleName(g_hWndOutputPane, IDS_ACCNAME_OUTPUTPANE);
    }
}

//============================================================================
// ShowOutputPane - Make the output pane visible and retrigger layout
//============================================================================
void ShowOutputPane()
{
    if (!g_hWndOutputPane) return;
    ShowWindow(g_hWndOutputPane, SW_SHOW);
    SendMessage(g_hWndMain, WM_SIZE, 0, 0);
}

//============================================================================
// ExecuteFilterDisplayPane - Write output to the output pane
//============================================================================
void ExecuteFilterDisplayPane(LPCWSTR pszOutput, BOOL bAppend, BOOL bFocus, BOOL bStart)
{
    if (!g_hWndOutputPane) return;

    if (!IsWindowVisible(g_hWndOutputPane))
        ShowOutputPane();

    LONG nCaretPos = 0;
    if (bAppend) {
        // Save pre-append length; used by bStart to position caret at chunk start
        LONG nPreAppendLen = RE_GetTextLen(g_hWndOutputPane);
        RE_SetSel(g_hWndOutputPane, nPreAppendLen, nPreAppendLen);
        SendMessage(g_hWndOutputPane, EM_REPLACESEL, FALSE, (LPARAM)pszOutput);
        if (bStart) {
            // Place caret at start of newly appended chunk
            nCaretPos = nPreAppendLen;
        } else {
            // Default: caret at end of all content
            nCaretPos = RE_GetTextLen(g_hWndOutputPane);
        }
    } else {
        SetWindowText(g_hWndOutputPane, pszOutput);
        nCaretPos = 0;  // replace mode: always scroll to top (bStart has same effect)
    }

    SendMessage(g_hWndOutputPane, EM_SETSEL, (WPARAM)nCaretPos, (LPARAM)nCaretPos);
    SendMessage(g_hWndOutputPane, EM_SCROLLCARET, 0, 0);

    if (bFocus)
        SetFocus(g_hWndOutputPane);
}

//============================================================================
// LogAddonMessage - Append a message to the output pane for addon loading
// Sets g_bAddonWarnings so the pane is auto-shown at the end if any were logged.
//============================================================================
static void LogAddonMessage(LPCWSTR pszMessage)
{
    g_bAddonWarnings = TRUE;
    ExecuteFilterDisplayPane(pszMessage, TRUE /*append*/, FALSE /*no focus*/, FALSE /*no start*/);
}

//============================================================================
// LogFilterDebug - Append a filter execution debug message to the output pane.
// Appends the text and shows the pane, but does not steal focus.
//============================================================================
static void LogFilterDebug(LPCWSTR pszMessage)
{
    if (!g_bFilterDebug) return;
    ExecuteFilterDisplayPane(pszMessage, TRUE /*append*/, FALSE /*no focus*/, FALSE /*no start*/);
}

//============================================================================
// CalculateTabAwareColumn - Calculate visual column position with tab expansion
// 
// Parameters:
//   pszLineText - text from start of line to cursor
//   charPosition - number of characters from line start (buffer position)
//
// Returns: Visual column number (1-based), accounting for tab stops
//
// Tab behavior: Each tab moves to the next tab stop (multiple of g_nTabSize)
// Example with TabSize=8:
//   ""      -> column 1
//   "a"     -> column 2
//   "ahoj"  -> column 5
//   "\t"    -> column 9 (jumps to next tab stop after column 1)
//   "ahoj\t" -> column 9 (from column 5, jumps to next tab stop)
//   "ahoj\ta" -> column 10
//============================================================================
int CalculateTabAwareColumn(LPCWSTR pszLineText, int charPosition)
{
    int visualColumn = 1;  // Start at column 1
    
    for (int i = 0; i < charPosition; i++) {
        if (pszLineText[i] == L'\t') {
            // Move to next tab stop (next multiple of g_nTabSize)
            visualColumn = ((visualColumn - 1) / g_nTabSize + 1) * g_nTabSize + 1;
        } else {
            // Regular character, advance one column
            visualColumn++;
        }
    }
    
    return visualColumn;
}

//============================================================================
// RebuildLineIndex - Scan document text and cache character offset of each line start.
// Called lazily before any physical-line query; O(N) once per content change.
// Cursor-movement queries then use std::upper_bound: O(log N), no RichEdit API call.
//============================================================================
static void RebuildLineIndex()
{
    g_lineStarts.clear();
    g_lineStarts.push_back(0);  // line 1 always starts at character 0

    int totalLen = g_nLastTextLen;
    if (totalLen <= 0) {
        g_bLineIndexDirty = false;
        return;
    }

    // Reserve a rough estimate to avoid repeated reallocations (assume avg ~40 chars/line)
    g_lineStarts.reserve(totalLen / 40 + 2);

    const int CHUNK = 262144;  // 256 K chars per request (~512 KB); few Win32 round-trips
    LPWSTR buf = (LPWSTR)malloc((CHUNK + 1) * sizeof(WCHAR));
    if (!buf) { g_bLineIndexDirty = false; return; }

    bool prevCR = false;  // tracks \r at end of previous chunk for \r\n pair handling
    int pos = 0;
    while (pos < totalLen) {
        int end = (pos + CHUNK < totalLen) ? pos + CHUNK : totalLen;
        int got = RE_GetTextRange(g_hWndEdit, pos, end, buf);
        if (got <= 0) break;

        for (int i = 0; i < got; i++) {
            WCHAR c = buf[i];
            if (prevCR && c == L'\n') {
                // \r\n pair: the tentative line start (pushed after \r) must be after the \n
                g_lineStarts.back() = (LONG)(pos + i + 1);
                prevCR = false;
            } else if (c == L'\r') {
                g_lineStarts.push_back((LONG)(pos + i + 1));
                prevCR = true;
            } else if (c == L'\n') {
                g_lineStarts.push_back((LONG)(pos + i + 1));
                prevCR = false;
            } else {
                prevCR = false;
            }
        }
        pos = end;
    }
    free(buf);
    g_bLineIndexDirty = false;
}

//============================================================================
// UpdateStatusBar - Update status bar with current position and info
//============================================================================
//============================================================================
// GetSelectionActiveEnd - The end of the selection where the caret is
// EM_EXGETSEL always returns cpMin <= cpMax regardless of selection direction.
// TOM ITextSelection::GetFlags() exposes tomSelStartActive (0x1): when set,
// Start (cpMin) is the active/caret end (backward selection); when clear,
// End (cpMax) is active (forward selection).  Falls back to cpMin when TOM
// is unavailable or there is no selection.
//============================================================================
static LONG GetSelectionActiveEnd(CHARRANGE cr)
{
    LONG caretPos = cr.cpMin;
    if (cr.cpMax > cr.cpMin && g_pTextDoc) {
        ITextSelection* pSel = NULL;
        if (SUCCEEDED(g_pTextDoc->GetSelection(&pSel)) && pSel) {
            LONG selFlags = 0;
            pSel->GetFlags(&selFlags);
            if (!(selFlags & tomSelStartActive))
                caretPos = cr.cpMax;  // forward selection: caret is at the end
            pSel->Release();
        }
    }
    return caretPos;
}

//============================================================================
// Selection mark (F8): the first F8 marks the caret position, the second
// selects from the mark to the caret. The mark is kept by a TOM range, which
// RichEdit itself moves with every insertion, deletion, paste, undo or
// replacement, so it stays in place however the text before it changes.
// Nothing is spoken: NVDA and Narrator ignored UiaRaiseNotificationEvent from
// this window (tested 2026-12-13). The status bar shows the mark, and screen
// readers read the selection made by the second F8 themselves.
//============================================================================

static void ClearSelectionMark()
{
    if (g_pMarkRange) {
        g_pMarkRange->Release();
        g_pMarkRange = NULL;
    }
}

//============================================================================
// ReplaceMatchesKeepingMark - Write replacements as separate edits
// Replace All and autocorrection tables normally rewrite the whole text at
// once, which would drop the mark to its start. While a mark is set they call
// this instead: one edit per match, from the last, so that the earlier
// positions stay valid. BeginKeepingMark and EndKeepingMark around the calls
// group the edits, so one Undo reverts them all. positions are offsets from
// cpBase. Writing each match takes about 0.4 ms, which is why it is not done
// without a mark.
//============================================================================
static LRESULT g_nEventMaskBeforeMark = 0;

// Returns FALSE when the whole text may be written at once
static BOOL BeginKeepingMark()
{
    if (!g_pMarkRange) return FALSE;
    if (FAILED(g_pTextDoc->BeginEditCollection())) {
        // Without grouping one Undo would revert a single match; rather lose
        // the mark, with a warning sound, than write each match as its own step
        ClearSelectionMark();
        MessageBeep(MB_ICONWARNING);
        return FALSE;
    }
    // A status bar update after each edit would rebuild the line index each time
    g_nEventMaskBeforeMark = SendMessage(g_hWndEdit, EM_GETEVENTMASK, 0, 0);
    SendMessage(g_hWndEdit, EM_SETEVENTMASK, 0, g_nEventMaskBeforeMark & ~(ENM_CHANGE | ENM_SELCHANGE));
    return TRUE;
}

static void ReplaceMatchesKeepingMark(LONG cpBase, const std::vector<LONG>& positions,
                                      LONG nMatchLen, LPCWSTR pszReplace)
{
    int nDelta = (int)wcslen(pszReplace) - (int)nMatchLen;
    for (size_t i = positions.size(); i-- > 0; ) {
        RE_SetSel(g_hWndEdit, cpBase + positions[i], cpBase + positions[i] + nMatchLen);
        SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)pszReplace);
        UpdateBookmarksAfterEdit(cpBase + positions[i], nDelta);  // EN_CHANGE is off
    }
}

// cpCaret: where the single write would have left the caret
static void EndKeepingMark(LONG cpCaret)
{
    g_pTextDoc->EndEditCollection();
    SendMessage(g_hWndEdit, EM_SETEVENTMASK, 0, g_nEventMaskBeforeMark);
    g_nLastTextLen = GetWindowTextLength(g_hWndEdit);
    g_bLineIndexDirty = true;
    RE_SetSel(g_hWndEdit, cpCaret, cpCaret);
}

static void ToggleSelectionMark()
{
    if (!g_pTextDoc) {
        MessageBeep(MB_ICONWARNING);
        return;
    }
    LONG cpCaret = GetSelectionActiveEnd(RE_GetSel(g_hWndEdit));
    if (!g_pMarkRange) {
        // An empty range stays before text typed at it, so that text is selected
        if (FAILED(g_pTextDoc->Range(cpCaret, cpCaret, &g_pMarkRange))) {
            g_pMarkRange = NULL;
            MessageBeep(MB_ICONWARNING);
            return;
        }
    } else {
        LONG cpMark = cpCaret;
        g_pMarkRange->GetStart(&cpMark);
        ClearSelectionMark();
        // At the mark itself F8 only cancels it. Otherwise the mark is the
        // anchor, so the caret stays where it is and Shift with the arrows goes
        // on from there
        ITextSelection* pSel = NULL;
        if (cpMark != cpCaret && SUCCEEDED(g_pTextDoc->GetSelection(&pSel)) && pSel) {
            pSel->SetRange(cpMark, cpCaret);
            pSel->Release();
        }
    }
    UpdateStatusBar();
}

void UpdateStatusBar()
{
    if (!g_hWndStatus || !g_hWndEdit) return;
    
    // Get cursor position
    CHARRANGE cr = RE_GetSel(g_hWndEdit);
    
    int visualLine, visualCol;
    int physicalLine, physicalCol;

    auto getPhysicalLineAndCol = [&](int charPos, int* outLine, int* outCol) {
        // Use the pre-built line-starts index for O(log N) lookup.
        // RebuildLineIndex() is O(N) but runs at most once per content change,
        // not on every cursor movement.
        if (g_bLineIndexDirty) RebuildLineIndex();

        // Binary search: find the last entry whose value is <= charPos.
        auto it = std::upper_bound(g_lineStarts.begin(), g_lineStarts.end(), (LONG)charPos);
        if (it != g_lineStarts.begin()) --it;

        *outLine   = (int)(it - g_lineStarts.begin()) + 1;  // 1-based line number
        int lineStart = (int)*it;

        int charCount = charPos - lineStart;
        if (charCount > 0) {
            LPWSTR lineText = (LPWSTR)malloc((charCount + 1) * sizeof(WCHAR));
            if (lineText) {
                int retrieved = RE_GetTextRange(g_hWndEdit, lineStart, charPos, lineText);
                *outCol = (retrieved > 0) ? CalculateTabAwareColumn(lineText, charCount) : 1;
                free(lineText);
            } else {
                *outCol = charCount + 1;
            }
        } else {
            *outCol = 1;
        }
    };
    
    if (g_bWordWrap) {
        // When word wrap is ON:
        // - Visual line/col: counts display lines including soft wraps (from RichEdit)
        // - Physical line/col: counts only hard line breaks by parsing the text
        
        // Get visual (wrapped) line and its start via TOM.
        // GetIndex(tomLine) uses RichEdit's internal line table and does NOT trigger
        // a full D2D layout pass, unlike EM_EXLINEFROMCHAR on RichEdit 8.
        int currentLineStart = 0;
        if (g_pTextDoc) {
            ITextRange* pRange = NULL;
            if (SUCCEEDED(g_pTextDoc->Range(cr.cpMin, cr.cpMin, &pRange)) && pRange) {
                LONG visLine = 1;
                pRange->GetIndex(tomLine, &visLine);
                visualLine = (int)visLine;
                // Collapse to start of visual line to get line start position
                LONG delta = 0;
                pRange->StartOf(tomLine, 0, &delta);
                LONG visLineStart = 0;
                pRange->GetStart(&visLineStart);
                pRange->Release();
                currentLineStart = (int)visLineStart;
            } else {
                if (pRange) { pRange->Release(); pRange = NULL; }
                // TOM Range failed — fall back to message-based API
                int lineIdx = (int)SendMessage(g_hWndEdit, EM_EXLINEFROMCHAR, 0, cr.cpMin);
                visualLine = lineIdx + 1;
                currentLineStart = (int)SendMessage(g_hWndEdit, EM_LINEINDEX, lineIdx, 0);
            }
        } else {
            // TOM unavailable — fall back to message-based API
            int lineIdx = (int)SendMessage(g_hWndEdit, EM_EXLINEFROMCHAR, 0, cr.cpMin);
            visualLine = lineIdx + 1;
            currentLineStart = (int)SendMessage(g_hWndEdit, EM_LINEINDEX, lineIdx, 0);
        }
        
        // Calculate tab-aware visual column
        int charCount = cr.cpMin - currentLineStart;
        if (charCount > 0) {
            // Get line text from currentLineStart to cursor
            LPWSTR lineText = (LPWSTR)malloc((charCount + 1) * sizeof(WCHAR));
            if (lineText) {
                int retrieved = RE_GetTextRange(g_hWndEdit, currentLineStart, cr.cpMin, lineText);
                if (retrieved > 0) {
                    visualCol = CalculateTabAwareColumn(lineText, charCount);
                } else {
                    visualCol = 1;  // Fallback
                }
                free(lineText);
            } else {
                visualCol = charCount + 1;  // Fallback if malloc fails
            }
        } else {
            visualCol = 1;  // At start of line
        }
        
        getPhysicalLineAndCol(cr.cpMin, &physicalLine, &physicalCol);
        
    } else {
        // When word wrap is OFF:
        if (g_fRichEditVersion >= 8.0f) {
            // RichEdit 8+ may visually segment long lines; show physical (hard-break) lines
            // to avoid line counts drifting from actual newline-based lines.
            getPhysicalLineAndCol(cr.cpMin, &physicalLine, &physicalCol);
            visualLine = physicalLine;
            visualCol = physicalCol;
        } else {
            // Older RichEdit: visual = physical (no soft wraps)
            visualLine = (int)SendMessage(g_hWndEdit, EM_EXLINEFROMCHAR, 0, cr.cpMin) + 1;
            int lineStart = (int)SendMessage(g_hWndEdit, EM_LINEINDEX, visualLine - 1, 0);

            // Calculate tab-aware column
            int charCount = cr.cpMin - lineStart;
            if (charCount > 0) {
                // Get line text from lineStart to cursor
                LPWSTR lineText = (LPWSTR)malloc((charCount + 1) * sizeof(WCHAR));
                if (lineText) {
                    int retrieved = RE_GetTextRange(g_hWndEdit, lineStart, cr.cpMin, lineText);
                    if (retrieved > 0) {
                        visualCol = CalculateTabAwareColumn(lineText, charCount);
                    } else {
                        visualCol = 1;  // Fallback
                    }
                    free(lineText);
                } else {
                    visualCol = charCount + 1;  // Fallback if malloc fails
                }
            } else {
                visualCol = 1;  // At start of line
            }

            physicalLine = visualLine;
            physicalCol = visualCol;
        }
    }
    
    // Get character at cursor (handle surrogate pairs for characters > U+FFFF)
    WCHAR charInfo[128] = L"";
    int textLen = g_nLastTextLen;  // Use cached length; updated by EN_CHANGE, avoids O(N) call per keystroke

    int caretPos = GetSelectionActiveEnd(cr);

    if (caretPos < textLen) {
        // Get up to 2 WCHARs to handle surrogate pairs
        WCHAR buffer[3] = {0};
        int charsRead = RE_GetTextRange(g_hWndEdit, caretPos, caretPos + 2, buffer);
        
        WCHAR firstChar = buffer[0];
        
        // Check if this is a high surrogate (U+D800 to U+DBFF)
        if (firstChar >= 0xD800 && firstChar <= 0xDBFF && charsRead >= 2) {
            WCHAR secondChar = buffer[1];
            // Check if followed by low surrogate (U+DC00 to U+DFFF)
            if (secondChar >= 0xDC00 && secondChar <= 0xDFFF) {
                // This is a surrogate pair - calculate the full Unicode code point
                unsigned int codepoint = 0x10000 + 
                    ((firstChar - 0xD800) << 10) + 
                    (secondChar - 0xDC00);
                
                // Format with the surrogate pair displayed as the character
                WCHAR szChar[32], szDec[32];
                LoadStringResource(IDS_STATUS_CHAR, szChar, 32);
                LoadStringResource(IDS_STATUS_DEC, szDec, 32);
                _snwprintf(charInfo, 128, L"%s: '%c%c' (%s: %u, U+%X)",
                           szChar, firstChar, secondChar, szDec, codepoint, codepoint);
            } else {
                // High surrogate without low surrogate (invalid)
                WCHAR szChar[32], szInvalid[64];
                LoadStringResource(IDS_STATUS_CHAR, szChar, 32);
                LoadStringResource(IDS_STATUS_INVALID_SURROGATE, szInvalid, 64);
                _snwprintf(charInfo, 128, L"%s: (%s: 0x%04X)",
                           szChar, szInvalid, (unsigned int)firstChar);
            }
        } else if (firstChar >= 0xDC00 && firstChar <= 0xDFFF) {
            // Low surrogate without high surrogate (invalid)
            WCHAR szChar[32], szInvalid[64];
            LoadStringResource(IDS_STATUS_CHAR, szChar, 32);
            LoadStringResource(IDS_STATUS_INVALID_SURROGATE, szInvalid, 64);
            _snwprintf(charInfo, 128, L"%s: (%s: 0x%04X)",
                       szChar, szInvalid, (unsigned int)firstChar);
        } else {
            // Regular BMP character (U+0000 to U+FFFF, excluding surrogates)
            WCHAR szChar[32], szDec[32];
            LoadStringResource(IDS_STATUS_CHAR, szChar, 32);
            LoadStringResource(IDS_STATUS_DEC, szDec, 32);
            if (firstChar >= 32 && firstChar != 127) {
                // Printable character
                _snwprintf(charInfo, 128, L"%s: '%lc' (%s: %u, U+%04X)",
                           szChar, firstChar, szDec, (unsigned int)firstChar, (unsigned int)firstChar);
            } else {
                // Control character or non-printable
                _snwprintf(charInfo, 128, L"%s: (%s: %u, U+%04X)",
                           szChar, szDec, (unsigned int)firstChar, (unsigned int)firstChar);
            }
        }
    } else {
        // Cursor is at end of file or empty file
        WCHAR szChar[32], szEOF[32];
        LoadStringResource(IDS_STATUS_CHAR, szChar, 32);
        LoadStringResource(IDS_STATUS_EOF, szEOF, 32);
        _snwprintf(charInfo, 128, L"%s: %s", szChar, szEOF);
    }
    
    // Format position string
    WCHAR posInfo[128];
    bool bHasSelection = (cr.cpMax > cr.cpMin);

    if (bHasSelection) {
        // --- Selection mode: show visual line span + char count + total ---
        int selChars = cr.cpMax - cr.cpMin;  // UTF-16 code units
        int selLines = 1;

        if (g_bWordWrap) {
            // Visual lines via TOM (same approach used above for cursor position)
            if (g_pTextDoc) {
                LONG lineAtStart = 1, lineAtEnd = 1;
                ITextRange* pR1 = NULL;
                if (SUCCEEDED(g_pTextDoc->Range(cr.cpMin, cr.cpMin, &pR1)) && pR1) {
                    pR1->GetIndex(tomLine, &lineAtStart);
                    pR1->Release();
                }
                ITextRange* pR2 = NULL;
                if (SUCCEEDED(g_pTextDoc->Range(cr.cpMax, cr.cpMax, &pR2)) && pR2) {
                    pR2->GetIndex(tomLine, &lineAtEnd);
                    // If cpMax is exactly at the start of a visual line (and further
                    // along than cpMin's line), don't count that trailing line —
                    // matches Shift+Down-to-start-of-next-line = N lines, not N+1.
                    LONG delta = 0;
                    pR2->StartOf(tomLine, 0, &delta);
                    LONG visLineStart = 0;
                    pR2->GetStart(&visLineStart);
                    if (visLineStart == (LONG)cr.cpMax && lineAtEnd > lineAtStart)
                        lineAtEnd--;
                    pR2->Release();
                }
                selLines = (int)(lineAtEnd - lineAtStart) + 1;
            } else {
                // TOM unavailable — message-based fallback
                int lineOfStart = (int)SendMessage(g_hWndEdit, EM_EXLINEFROMCHAR, 0, cr.cpMin);
                int lineOfEnd   = (int)SendMessage(g_hWndEdit, EM_EXLINEFROMCHAR, 0, cr.cpMax);
                int lineStartPos = (int)SendMessage(g_hWndEdit, EM_LINEINDEX, lineOfEnd, 0);
                if (lineStartPos == cr.cpMax && lineOfEnd > lineOfStart)
                    lineOfEnd--;
                selLines = lineOfEnd - lineOfStart + 1;
            }
        } else {
            // Word wrap OFF: use physical line index (visual = physical here)
            if (g_bLineIndexDirty) RebuildLineIndex();
            auto it1 = std::upper_bound(g_lineStarts.begin(), g_lineStarts.end(), (LONG)cr.cpMin);
            if (it1 != g_lineStarts.begin()) --it1;
            int lineOfStart = (int)(it1 - g_lineStarts.begin());

            auto it2 = std::upper_bound(g_lineStarts.begin(), g_lineStarts.end(), (LONG)cr.cpMax);
            if (it2 != g_lineStarts.begin()) --it2;
            int lineOfEnd = (int)(it2 - g_lineStarts.begin());

            // If cpMax lands exactly at a line start, don't count that trailing line
            if (lineOfEnd > lineOfStart && (LONG)cr.cpMax == g_lineStarts[lineOfEnd])
                lineOfEnd--;
            selLines = lineOfEnd - lineOfStart + 1;
        }
        if (selLines < 1) selLines = 1;

        WCHAR szSel[16], szLns[16], szChs[16], szTot[16];
        LoadStringResource(IDS_STATUS_SEL,   szSel, 16);
        LoadStringResource(IDS_STATUS_LINES, szLns, 16);
        LoadStringResource(IDS_STATUS_CHARS, szChs, 16);
        LoadStringResource(IDS_STATUS_TOTAL, szTot, 16);
        _snwprintf(posInfo, 128, L"%s: %d %s, %d %s    %s: %d",
                   szSel, selLines, szLns, selChars, szChs, szTot, textLen);

    } else {
        // --- No selection: existing Ln/Col display ---
        WCHAR szLn[32], szCol[32];
        LoadStringResource(IDS_STATUS_LINE,   szLn,  32);
        LoadStringResource(IDS_STATUS_COLUMN, szCol, 32);

        if (g_bWordWrap) {
            // When word wrap is on, always show both visual and physical positions
            // visualLine/visualCol: includes soft wraps (displayed lines)
            // physicalLine/physicalCol: count only hard line breaks
            _snwprintf(posInfo, 128, L"%s %d, %s %d / %d,%d",
                       szLn, visualLine, szCol, visualCol, physicalLine, physicalCol);
        } else {
            // When word wrap is off, show only one position
            _snwprintf(posInfo, 128, L"%s %d, %s %d",
                       szLn, visualLine, szCol, visualCol);
        }
    }
    
    // Check if filter status bar is active
    if (g_bFilterStatusBarActive) {
        // Show filter result instead of normal position/char info
        SendMessage(g_hWndStatus, SB_SETTEXT, 0, (LPARAM)g_szFilterStatusBarText);
    } else {
        // Format status text (without filename - it's already in title bar)
        WCHAR szStatus[512];

        // Build optional zoom suffix
        WCHAR szZoom[16] = L"";
        {
            DWORD nNum = 0, nDen = 0;
            BOOL bZoomed = (BOOL)SendMessage(g_hWndEdit, EM_GETZOOM, (WPARAM)&nNum, (LPARAM)&nDen);
            if (bZoomed && nNum > 0 && nDen > 0 && nNum != nDen) {
                int pct = MulDiv((int)nNum, 100, (int)nDen);
                _snwprintf(szZoom, 16, L"    %d%%", pct);
            }
        }

        // Encoding and line endings only when they are not the usual ones, to keep
        // ordinary files short
        WCHAR szEncoding[64] = L"";  // encoding, line endings and mark
        if (g_uEncoding != CP_UTF8) {
            wcscpy(szEncoding, L"    ");
            GetEncodingName(g_uEncoding, szEncoding + 4, 28);
        }
        if (g_LineEnding != LINE_ENDING_CRLF) {
            wcscat(szEncoding, g_LineEnding == LINE_ENDING_LF ? L"    LF" : L"    CR");
        }
        if (g_pMarkRange) {
            WCHAR szMark[16];
            LoadStringResource(IDS_STATUS_MARK, szMark, 16);
            wcscat(szEncoding, L"    ");
            wcscat(szEncoding, szMark);
        }

        if (!g_bAutoURLEnabled) {
            WCHAR szURLOff[32];
            LoadStringResource(IDS_STATUS_AUTOURL_OFF, szURLOff, 32);
            _snwprintf(szStatus, 512, L"%s    %s%s    %s%s", posInfo, charInfo, szEncoding, szURLOff, szZoom);
        } else {
            _snwprintf(szStatus, 512, L"%s    %s%s%s", posInfo, charInfo, szEncoding, szZoom);
        }
        
        SendMessage(g_hWndStatus, SB_SETTEXT, 0, (LPARAM)szStatus);
    }
    
    // Update filter display in separate status bar part
    UpdateFilterDisplay();
}

//============================================================================
// UpdateTitle - Update window title with filename and modified state
//============================================================================
void UpdateTitle(HWND hwnd)
{
    WCHAR szTitle[MAX_PATH + 100];  // Increased size for [Interactive Mode] and [Resumed]
    WCHAR szUntitled[64];
    WCHAR szReadOnly[32];
    WCHAR szResumed[32];
    
    // Use provided hwnd or fall back to g_hWndMain
    HWND targetWnd = hwnd ? hwnd : g_hWndMain;
    if (!targetWnd) return;
    
    LoadStringResource(IDS_UNTITLED, szUntitled, 64);
    
    // Build base title
    if (g_szFileTitle[0]) {
        _snwprintf(szTitle, MAX_PATH + 100, L"%s%s",
                   g_bModified ? L"*" : L"", g_szFileTitle);
    } else {
        _snwprintf(szTitle, MAX_PATH + 100, L"%s%s",
                   g_bModified ? L"*" : L"", szUntitled);
    }
    
    // Append [Read-Only] indicator if in read-only mode
    if (g_bReadOnly) {
        LoadStringResource(IDS_READONLY, szReadOnly, 32);
        wcscat(szTitle, L" [");
        wcscat(szTitle, szReadOnly);
        wcscat(szTitle, L"]");
    }
    
    // Append [Resumed] indicator if this is a resumed file
    if (g_bIsResumedFile) {
        LoadStringResource(IDS_RESUMED, szResumed, 32);
        wcscat(szTitle, L" [");
        wcscat(szTitle, szResumed);
        wcscat(szTitle, L"]");
    }
    
    // Append [Interactive Mode] indicator if in REPL mode
    if (g_bREPLMode) {
        WCHAR szInteractiveMode[64];
        LoadStringResource(IDS_INTERACTIVE_MODE_INDICATOR, szInteractiveMode, 64);
        wcscat(szTitle, L" [");
        wcscat(szTitle, szInteractiveMode);
        wcscat(szTitle, L"]");
    }
    
    // Append application name
    wcscat(szTitle, L" - RichEditor");
    
    SetWindowText(targetWnd, szTitle);
}

//============================================================================
// UpdateMenuUndoRedo - Update Undo/Redo menu items with operation type
//============================================================================
void UpdateMenuUndoRedo(HMENU hMenu)
{
    if (!hMenu) return;
    
    BOOL canUndo = SendMessage(g_hWndEdit, EM_CANUNDO, 0, 0);
    BOOL canRedo = SendMessage(g_hWndEdit, EM_CANREDO, 0, 0);
    
    // Update Undo menu item
    WCHAR szUndoText[64];
    if (canUndo) {
        // Get undo type from RichEdit (or use custom operation flags)
        LRESULT undoType = (g_bLastOperationWasFilter || g_bLastOperationWasReplace) ? 0 : SendMessage(g_hWndEdit, EM_GETUNDONAME, 0, 0);
        
        UINT stringID = IDS_UNDO;
        if (g_bLastOperationWasFilter) {
            stringID = IDS_UNDO_FILTER;
        } else if (g_bLastOperationWasReplace) {
            stringID = IDS_UNDO_REPLACE;
        } else {
            switch (undoType) {
                case 1: stringID = IDS_UNDO_TYPING;   break; // UID_TYPING
                case 2: stringID = IDS_UNDO_DELETE;   break; // UID_DELETE
                case 3: stringID = IDS_UNDO_DRAGDROP; break; // UID_DRAGDROP
                case 4: stringID = IDS_UNDO_CUT;      break; // UID_CUT
                case 5: stringID = IDS_UNDO_PASTE;    break; // UID_PASTE
                default: stringID = IDS_UNDO;         break; // UID_UNKNOWN
            }
        }
        LoadStringResource(stringID, szUndoText, 64);
    } else {
        LoadStringResource(IDS_UNDO, szUndoText, 64);
    }
    
    // Add keyboard shortcut to text
    WCHAR szUndoFinal[80];
    wcscpy(szUndoFinal, szUndoText);
    wcscat(szUndoFinal, L"\tCtrl+Z");
    
    MENUITEMINFO mii = {};
    mii.cbSize = sizeof(MENUITEMINFO);
    mii.fMask = MIIM_STRING | MIIM_STATE;
    mii.dwTypeData = szUndoFinal;
    mii.fState = canUndo ? MFS_ENABLED : MFS_GRAYED;
    SetMenuItemInfo(hMenu, ID_EDIT_UNDO, FALSE, &mii);
    
    // Update Redo menu item
    WCHAR szRedoText[64];
    if (canRedo) {
        // Get redo type from RichEdit
        LRESULT redoType = SendMessage(g_hWndEdit, EM_GETREDONAME, 0, 0);
        
        UINT stringID = IDS_REDO;
        switch (redoType) {
            case 1: stringID = IDS_REDO_TYPING;   break; // UID_TYPING
            case 2: stringID = IDS_REDO_DELETE;   break; // UID_DELETE
            case 3: stringID = IDS_REDO_DRAGDROP; break; // UID_DRAGDROP
            case 4: stringID = IDS_REDO_CUT;      break; // UID_CUT
            case 5: stringID = IDS_REDO_PASTE;    break; // UID_PASTE
            // Note: RichEdit doesn't know about filters or replace, so they show as UID_UNKNOWN
            // We can't distinguish between them after undo, so just show generic "Redo"
            default: stringID = IDS_REDO;         break; // UID_UNKNOWN, filter, or replace
        }
        LoadStringResource(stringID, szRedoText, 64);
    } else {
        LoadStringResource(IDS_REDO, szRedoText, 64);
    }
    
    // Add keyboard shortcut to text
    WCHAR szRedoFinal[80];
    wcscpy(szRedoFinal, szRedoText);
    wcscat(szRedoFinal, L"\tCtrl+Y");
    
    mii.dwTypeData = szRedoFinal;
    mii.fState = canRedo ? MFS_ENABLED : MFS_GRAYED;
    SetMenuItemInfo(hMenu, ID_EDIT_REDO, FALSE, &mii);
    
    // Update Cut, Copy, Paste menu items based on current state
    // (Same logic as context menu for consistency)
    BOOL canPaste = SendMessage(g_hWndEdit, EM_CANPASTE, 0, 0);
    
    CHARRANGE cr = RE_GetSel(g_hWndEdit);
    BOOL hasSelection = (cr.cpMin != cr.cpMax);
    
    // Update Cut - enabled only if there's a selection
    mii.fMask = MIIM_STATE;
    mii.fState = hasSelection ? MFS_ENABLED : MFS_GRAYED;
    SetMenuItemInfo(hMenu, ID_EDIT_CUT, FALSE, &mii);
    
    // Update Copy - enabled only if there's a selection
    mii.fState = hasSelection ? MFS_ENABLED : MFS_GRAYED;
    SetMenuItemInfo(hMenu, ID_EDIT_COPY, FALSE, &mii);
    
    // Update Paste - enabled only if clipboard has pastable content
    mii.fState = canPaste ? MFS_ENABLED : MFS_GRAYED;
    SetMenuItemInfo(hMenu, ID_EDIT_PASTE, FALSE, &mii);
}

//============================================================================
// UTF8ToUTF16 - Convert UTF-8 string to UTF-16 (caller must free result)
//============================================================================
LPWSTR UTF8ToUTF16(LPCSTR pszUTF8)
{
    if (!pszUTF8) return NULL;
    
    // Get required buffer size
    int cchWide = MultiByteToWideChar(CP_UTF8, 0, pszUTF8, -1, NULL, 0);
    if (cchWide == 0) return NULL;
    
    // Allocate buffer
    LPWSTR pszWide = (LPWSTR)malloc(cchWide * sizeof(WCHAR));
    if (!pszWide) return NULL;
    
    // Convert
    if (MultiByteToWideChar(CP_UTF8, 0, pszUTF8, -1, pszWide, cchWide) == 0) {
        free(pszWide);
        return NULL;
    }
    
    return pszWide;
}

//============================================================================
// UTF16ToUTF8 - Convert UTF-16 string to UTF-8 (caller must free result)
//============================================================================
LPSTR UTF16ToUTF8(LPCWSTR pszUTF16)
{
    if (!pszUTF16) return NULL;
    
    // Get required buffer size
    int cbUTF8 = WideCharToMultiByte(CP_UTF8, 0, pszUTF16, -1, NULL, 0, NULL, NULL);
    if (cbUTF8 == 0) return NULL;
    
    // Allocate buffer
    LPSTR pszUTF8 = (LPSTR)malloc(cbUTF8);
    if (!pszUTF8) return NULL;
    
    // Convert
    if (WideCharToMultiByte(CP_UTF8, 0, pszUTF16, -1, pszUTF8, cbUTF8, NULL, NULL) == 0) {
        free(pszUTF8);
        return NULL;
    }
    
    return pszUTF8;
}

//============================================================================
// GetWindowsCodePage - The 8-bit encoding of this Windows, for example 1250
// CP_ACP cannot be used: our manifest makes it mean UTF-8 in this process.
//============================================================================
static UINT GetWindowsCodePage()
{
    DWORD dwCodePage = 0;
    GetLocaleInfo(LOCALE_SYSTEM_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                  (LPWSTR)&dwCodePage, sizeof(dwCodePage) / sizeof(WCHAR));
    // Languages without an 8-bit code page report 0
    return (dwCodePage == 0 || dwCodePage == CP_UTF8) ? 1252 : dwCodePage;
}

//============================================================================
// GetEncodingName - Name of an encoding for the status bar and messages
//============================================================================
static void GetEncodingName(UINT uEncoding, LPWSTR pszName, int cchName)
{
    switch (uEncoding) {
        case CP_UTF8:           wcscpy_s(pszName, cchName, L"UTF-8"); break;
        case ENCODING_UTF8_BOM: wcscpy_s(pszName, cchName, L"UTF-8 BOM"); break;
        case ENCODING_UTF16LE:  wcscpy_s(pszName, cchName, L"UTF-16 LE"); break;
        case ENCODING_UTF16BE:  wcscpy_s(pszName, cchName, L"UTF-16 BE"); break;
        default:                _snwprintf(pszName, cchName, L"Windows-%u", uEncoding); break;
    }
}

//============================================================================
// EncodeText - Convert UTF-16 text to the bytes of a file (caller must free)
// pbLossy: receives TRUE if some characters do not exist in the encoding
// Returns: NULL if the conversion failed
//============================================================================
static char* EncodeText(LPCWSTR pszText, int cchText, UINT uEncoding, DWORD* pcbData, BOOL* pbLossy)
{
    *pbLossy = FALSE;
    char* pData;
    if (uEncoding == ENCODING_UTF16LE || uEncoding == ENCODING_UTF16BE) {
        *pcbData = ((DWORD)cchText + 1) * 2;
        pData = (char*)malloc(*pcbData);
        if (!pData) return NULL;
        int nHigh = (uEncoding == ENCODING_UTF16LE) ? 1 : 0;  // offset of the high byte
        for (int i = -1; i < cchText; i++) {
            WCHAR ch = (i < 0) ? 0xFEFF : pszText[i];
            pData[(i + 1) * 2 + nHigh] = (char)(ch >> 8);
            pData[(i + 1) * 2 + 1 - nHigh] = (char)ch;
        }
        return pData;
    }

    BOOL bUtf8 = (uEncoding == CP_UTF8 || uEncoding == ENCODING_UTF8_BOM);
    UINT uCodePage = bUtf8 ? CP_UTF8 : uEncoding;
    // Without this flag Windows would quietly store similar characters instead
    DWORD dwFlags = bUtf8 ? 0 : WC_NO_BEST_FIT_CHARS;
    int cbBom = (uEncoding == ENCODING_UTF8_BOM) ? 3 : 0;
    int cbText = cchText ? WideCharToMultiByte(uCodePage, dwFlags, pszText, cchText, NULL, 0, NULL, NULL) : 0;
    if (cchText && !cbText) return NULL;
    pData = (char*)malloc(cbBom + cbText + 1);
    if (!pData) return NULL;
    memcpy(pData, "\xEF\xBB\xBF", cbBom);
    if (cchText) {
        WideCharToMultiByte(uCodePage, dwFlags, pszText, cchText, pData + cbBom, cbText,
                            NULL, bUtf8 ? NULL : pbLossy);
    }
    *pcbData = cbBom + cbText;
    return pData;
}

//============================================================================
// DecodeText - Convert the bytes of a file to UTF-16 text (caller must free)
// Recognises UTF-16 and UTF-8 by their byte order mark and UTF-8 by its validity;
// everything else is read in the Windows code page.
// pbIncomplete: receives TRUE if saving the text would not give the same data
// Returns: NULL if the conversion failed
//============================================================================
static LPWSTR DecodeText(const char* pData, DWORD cbData, UINT* puEncoding, BOOL* pbIncomplete)
{
    *pbIncomplete = FALSE;
    *puEncoding = CP_UTF8;
    if (cbData > 0x7FFFFFFF) return NULL;

    if (cbData >= 3 && memcmp(pData, "\xEF\xBB\xBF", 3) == 0) {
        *puEncoding = ENCODING_UTF8_BOM;
        pData += 3;
        cbData -= 3;
    } else if (cbData >= 2 && (memcmp(pData, "\xFF\xFE", 2) == 0 || memcmp(pData, "\xFE\xFF", 2) == 0)) {
        *puEncoding = (pData[0] == '\xFF') ? ENCODING_UTF16LE : ENCODING_UTF16BE;
        pData += 2;
        cbData -= 2;
    }

    int cchText;
    LPWSTR pszText;
    if (*puEncoding == ENCODING_UTF16LE || *puEncoding == ENCODING_UTF16BE) {
        cchText = cbData / 2;
        *pbIncomplete = (cbData % 2) != 0;
        pszText = (LPWSTR)malloc((cchText + 1) * sizeof(WCHAR));
        if (!pszText) return NULL;
        int nHigh = (*puEncoding == ENCODING_UTF16LE) ? 1 : 0;
        for (int i = 0; i < cchText; i++) {
            pszText[i] = (WCHAR)(((BYTE)pData[i * 2 + nHigh] << 8) | (BYTE)pData[i * 2 + 1 - nHigh]);
        }
    } else {
        UINT uCodePage = CP_UTF8;
        DWORD dwFlags = MB_ERR_INVALID_CHARS;
        cchText = cbData ? MultiByteToWideChar(uCodePage, dwFlags, pData, cbData, NULL, 0) : 0;
        if (cbData && !cchText) {
            // Not valid UTF-8
            dwFlags = 0;
            if (*puEncoding == CP_UTF8) {
                *puEncoding = uCodePage = GetWindowsCodePage();
            } else {
                *pbIncomplete = TRUE;  // it said it was UTF-8
            }
            cchText = MultiByteToWideChar(uCodePage, dwFlags, pData, cbData, NULL, 0);
            if (!cchText) return NULL;
        }
        pszText = (LPWSTR)malloc((cchText + 1) * sizeof(WCHAR));
        if (!pszText) return NULL;
        if (cchText) MultiByteToWideChar(uCodePage, dwFlags, pData, cbData, pszText, cchText);

        if (uCodePage != CP_UTF8) {
            // East Asian code pages have invalid byte sequences; single-byte ones do not.
            DWORD cbBack = 0;
            BOOL bLossy = FALSE;
            char* pBack = EncodeText(pszText, cchText, uCodePage, &cbBack, &bLossy);
            *pbIncomplete = !pBack || bLossy || cbBack != cbData || memcmp(pBack, pData, cbData) != 0;
            free(pBack);
        }
    }
    pszText[cchText] = L'\0';

    // The edit control would end the text at the first zero character. Show the
    // symbol for it instead, so that the rest can at least be read.
    for (int i = 0; i < cchText; i++) {
        if (pszText[i] == L'\0') {
            pszText[i] = 0x2400;
            *pbIncomplete = TRUE;
        }
    }
    // An incomplete text can only be saved elsewhere, as ordinary new text.
    if (*pbIncomplete) *puEncoding = CP_UTF8;
    return pszText;
}

//============================================================================
// UnifyLineEndings - Turn every line break into CR, in place
// The edit control must not see the original ones: it swallows CR CR LF, which
// joins two lines.
// Returns: the most common line ending of the text; Windows CRLF wins a tie
//============================================================================
static LineEnding UnifyLineEndings(LPWSTR pszText)
{
    int nCount[3] = {};
    LPWSTR pOut = pszText;
    for (LPCWSTR p = pszText; *p; p++) {
        if (p[0] == L'\r' && p[1] == L'\n') {
            nCount[LINE_ENDING_CRLF]++;
            p++;
            *pOut++ = L'\r';
        } else if (*p == L'\r' || *p == L'\n') {
            nCount[*p == L'\n' ? LINE_ENDING_LF : LINE_ENDING_CR]++;
            *pOut++ = L'\r';
        } else {
            *pOut++ = *p;
        }
    }
    *pOut = L'\0';

    LineEnding ending = LINE_ENDING_CRLF;
    if (nCount[LINE_ENDING_LF] > nCount[ending]) ending = LINE_ENDING_LF;
    if (nCount[LINE_ENDING_CR] > nCount[ending]) ending = LINE_ENDING_CR;
    return ending;
}

//============================================================================
// ApplyLineEnding - Turn the CRLF that the edit control returns into the line
// ending of the file, in place
// Returns: the new length of the text
//============================================================================
static int ApplyLineEnding(LPWSTR pszText, int cchText, LineEnding ending)
{
    if (ending == LINE_ENDING_CRLF) return cchText;
    int nOut = 0;
    for (int i = 0; i < cchText; i++) {
        if (pszText[i] == L'\r' && i + 1 < cchText && pszText[i + 1] == L'\n') {
            pszText[nOut++] = (ending == LINE_ENDING_LF) ? L'\n' : L'\r';
            i++;
        } else {
            pszText[nOut++] = pszText[i];
        }
    }
    pszText[nOut] = L'\0';
    return nOut;
}

//============================================================================
// SetReadOnly - Switch read-only mode and everything that depends on it
//============================================================================
static void SetReadOnly(BOOL bReadOnly)
{
    g_bReadOnly = bReadOnly;
    SendMessage(g_hWndEdit, EM_SETREADONLY, bReadOnly, 0);
    BuildFilterMenu(g_hWndMain);   // Rebuild filter menu to update grayed state
    UpdateMenuStates(g_hWndMain);  // Update Execute Filter / Start Interactive
}

//============================================================================
// SetDocumentEncoding - Remember how the new document is stored
// bTextIncomplete: TRUE = protect the file by read-only mode. The user's own
// read-only setting comes back with the next document.
//============================================================================
static void SetDocumentEncoding(UINT uEncoding, BOOL bTextIncomplete)
{
    g_uEncoding = uEncoding;
    g_bAutosaveEncodingTold = FALSE;
    if (bTextIncomplete == g_bTextIncomplete) return;
    if (bTextIncomplete) g_bReadOnlyBefore = g_bReadOnly;
    g_bTextIncomplete = bTextIncomplete;
    SetReadOnly(bTextIncomplete || g_bReadOnlyBefore);
}

//============================================================================
// SetDocumentPath - Remember the path of the document and its name for the title
//============================================================================
static void SetDocumentPath(LPCWSTR pszPath)
{
    wcsncpy_s(g_szFileName, EXTENDED_PATH_MAX, pszPath, _TRUNCATE);
    wcsncpy_s(g_szFileTitle, MAX_PATH, PathFindFileNameW(pszPath), _TRUNCATE);
}

//============================================================================
// LoadTextFile - Load a text file into the RichEdit control
// bClearResumeState: TRUE = delete resume file (explicit open), FALSE = keep it
//============================================================================
BOOL LoadTextFile(LPCWSTR pszFileName, BOOL bClearResumeState)
{
    // Open file
    HANDLE hFile = CreateFile(pszFileName, GENERIC_READ, FILE_SHARE_READ, NULL,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        ShowError(IDS_ERROR_OPEN_FILE, L"Could not open file", GetLastError());
        return FALSE;
    }
    
    // Get file size
    DWORD dwFileSize = GetFileSize(hFile, NULL);
    if (dwFileSize == INVALID_FILE_SIZE) {
        CloseHandle(hFile);
        ShowError(IDS_ERROR_GET_FILE_SIZE, L"Could not get file size", GetLastError());
        return FALSE;
    }
    
    // Allocate buffer for file data
    char* pData = (char*)malloc((size_t)dwFileSize + 1);
    if (!pData) {
        CloseHandle(hFile);
        ShowError(IDS_ERROR_OUT_OF_MEMORY, L"Out of memory", 0);
        return FALSE;
    }
    
    // Read file
    DWORD dwBytesRead;
    if (!ReadFile(hFile, pData, dwFileSize, &dwBytesRead, NULL)) {
        free(pData);
        CloseHandle(hFile);
        ShowError(IDS_ERROR_READ_FILE, L"Could not read file", GetLastError());
        return FALSE;
    }
    CloseHandle(hFile);

    // Convert to UTF-16
    UINT uEncoding;
    BOOL bTextIncomplete;
    LPWSTR pszUTF16 = DecodeText(pData, dwBytesRead, &uEncoding, &bTextIncomplete);
    free(pData);

    if (!pszUTF16) {
        ShowError(IDS_ERROR_CONVERT_ENCODING, L"Could not convert file encoding", 0);
        return FALSE;
    }
    
    g_LineEnding = UnifyLineEndings(pszUTF16);

    // Set text in RichEdit control (block EN_CHANGE notifications)
    ClearSelectionMark();  // the mark belonged to the replaced text
    g_bSettingText = TRUE;
    SetWindowText(g_hWndEdit, pszUTF16);
    g_bSettingText = FALSE;
    // RichEdit resets zoom on WM_SETTEXT; restore the user's zoom level
    if (g_nZoomPercent != 100)
        SendMessage(g_hWndEdit, EM_SETZOOM, (WPARAM)g_nZoomPercent, (LPARAM)100);
    g_bLineIndexDirty = true;  // new file content; EN_CHANGE was suppressed
    free(pszUTF16);
    
    // Apply read-only mode if set
    if (g_bReadOnly) {
        SendMessage(g_hWndEdit, EM_SETREADONLY, TRUE, 0);
    }
    SetDocumentEncoding(uEncoding, bTextIncomplete);

    // Update state
    SetDocumentPath(pszFileName);

    g_bModified = FALSE;
    
    // Update file extension for template filtering
    UpdateFileExtension(pszFileName);

    LoadBookmarksForCurrentFile();
    
    // Clear resume file state when loading a new file (if requested)
    if (bClearResumeState && g_bIsResumedFile) {
        DeleteResumeFile(g_szResumeFilePath);
        g_bIsResumedFile = FALSE;
        g_szResumeFilePath[0] = L'\0';
        g_szOriginalFilePath[0] = L'\0';
    }
    
    UpdateTitle();
    UpdateStatusBar();

    // Add to MRU list (only for explicit opens, not resume loads)
    if (bClearResumeState) {
        AddToMRU(pszFileName);
    }

    // Ensure the editor has keyboard focus and the caret is visible at position 0.
    // This is especially important after a slow load (old RichEdit) where focus may
    // not have been explicitly handed to the edit control by the caller.
    SetFocus(g_hWndEdit);
    SendMessage(g_hWndEdit, EM_SETSEL, 0, 0);
    SendMessage(g_hWndEdit, EM_SCROLLCARET, 0, 0);

    if (bTextIncomplete) {
        MsgBoxRes(g_hWndMain, IDS_TEXT_INCOMPLETE, IDS_READONLY, MB_OK | MB_ICONWARNING);
    }

    return TRUE;
}

//============================================================================
// WriteAndFlush - Write all bytes and force them to the disk
//============================================================================
static BOOL WriteAndFlush(HANDLE hFile, const void* pData, DWORD cbData)
{
    DWORD cbWritten = 0;
    if (!WriteFile(hFile, pData, cbData, &cbWritten, NULL)) return FALSE;
    if (cbWritten != cbData) {
        SetLastError(ERROR_DISK_FULL);
        return FALSE;
    }
    if (FlushFileBuffers(hFile)) return TRUE;
    // Some network file systems cannot flush; that is no reason to refuse a save.
    DWORD dwError = GetLastError();
    return dwError == ERROR_INVALID_FUNCTION || dwError == ERROR_NOT_SUPPORTED;
}

//============================================================================
// WriteFileSafely - Replace the content of a file without risking the old content
// A complete temporary file is written next to the target and then swapped in, so
// a full disk, a crash or an unplugged drive leaves the old or the new content.
// Where a swap is impossible or would do harm, the file is written in place.
// pbOpened: receives FALSE if the target could not be opened at all
// Returns: TRUE on success; on FALSE, GetLastError() holds the reason
//============================================================================
static BOOL WriteFileSafely(LPCWSTR pszPath, const void* pData, DWORD cbData, BOOL* pbOpened)
{
    // Opening first reports a read-only, protected or locked target with the same
    // error as a plain write would; callers offer an administrator save on it.
    HANDLE hFile = CreateFile(pszPath, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    BOOL bExisted = (GetLastError() == ERROR_ALREADY_EXISTS);
    if (pbOpened) *pbOpened = (hFile != INVALID_HANDLE_VALUE);
    if (hFile == INVALID_HANDLE_VALUE) return FALSE;

    // A swap would turn a symbolic link into a plain file and separate hard links.
    // GetFileAttributes describes the link itself, the open handle its target.
    BY_HANDLE_FILE_INFORMATION info = {};
    DWORD dwAttributes = GetFileAttributes(pszPath);
    BOOL bSwap = bExisted && GetFileInformationByHandle(hFile, &info) &&
                 info.nNumberOfLinks == 1 && (info.nFileSizeLow || info.nFileSizeHigh) &&
                 dwAttributes != INVALID_FILE_ATTRIBUTES && !(dwAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
    DWORD dwError;

    if (bSwap) {
        WCHAR szSuffix[24];
        _snwprintf(szSuffix, 24, L".~%lx.tmp", GetTickCount());
        std::wstring temp = std::wstring(pszPath) + szSuffix;
        HANDLE hTemp = CreateFile(temp.c_str(), GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        // No temporary file, for example in a folder where only this one file may
        // be changed, means falling through to writing in place.
        if (hTemp != INVALID_HANDLE_VALUE) {
            CloseHandle(hFile);
            BOOL bWritten = WriteAndFlush(hTemp, pData, cbData);
            dwError = GetLastError();
            CloseHandle(hTemp);
            if (!bWritten) {
                DeleteFile(temp.c_str());
                SetLastError(dwError);
                return FALSE;
            }
            // Not MoveFileEx, which would lose the permissions, streams, attributes
            // and creation time of the old file.
            if (ReplaceFile(pszPath, temp.c_str(), NULL, 0, NULL, NULL)) return TRUE;

            if (GetFileAttributes(pszPath) == INVALID_FILE_ATTRIBUTES) {
                // ReplaceFile can fail halfway, with the target already removed.
                // The temporary file is then the only copy, so it is never deleted.
                return MoveFileEx(temp.c_str(), pszPath, 0);
            }
            DeleteFile(temp.c_str());
            hFile = CreateFile(pszPath, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
            if (hFile == INVALID_HANDLE_VALUE) return FALSE;
        }
    }

    // In place: reserve the space first, so that a full disk is discovered before
    // any old content is overwritten.
    LARGE_INTEGER oldSize, newSize, start = {};
    newSize.QuadPart = cbData;
    BOOL bOk = GetFileSizeEx(hFile, &oldSize);
    if (bOk && newSize.QuadPart > oldSize.QuadPart) {
        bOk = SetFilePointerEx(hFile, newSize, NULL, FILE_BEGIN) && SetEndOfFile(hFile) &&
              SetFilePointerEx(hFile, start, NULL, FILE_BEGIN);
    }
    if (bOk) {
        bOk = WriteAndFlush(hFile, pData, cbData);
        dwError = GetLastError();
        // Also cuts the rest of a longer old text, or returns the reserved space.
        if (SetFilePointerEx(hFile, bOk ? newSize : oldSize, NULL, FILE_BEGIN) && !SetEndOfFile(hFile) && bOk) {
            bOk = FALSE;
            dwError = GetLastError();
        }
    } else {
        dwError = GetLastError();
    }
    CloseHandle(hFile);
    if (!bOk && !bExisted) DeleteFile(pszPath);
    SetLastError(dwError);
    return bOk;
}

//============================================================================
// SaveTextFileInternal - Save RichEdit control content as UTF-8 text file
// bClearResumeState: TRUE = delete resume file (explicit save), FALSE = keep it (autosave)
// bUpdateState: TRUE = update global state, FALSE = save only
// bShowErrors: TRUE = show UI errors, FALSE = silent
//============================================================================
BOOL SaveTextFileInternal(LPCWSTR pszFileName, BOOL bClearResumeState, DWORD* pLastError, SaveTextFailure* pFailure, BOOL bUpdateState, BOOL bShowErrors)
{
    if (pLastError) {
        *pLastError = 0;
    }
    if (pFailure) {
        *pFailure = SAVE_TEXT_FAILURE_NONE;
    }

    // Get text length
    int cchText = GetWindowTextLength(g_hWndEdit);
    if (cchText < 0) return FALSE;
    
    // Allocate buffer for UTF-16 text
    LPWSTR pszUTF16 = (LPWSTR)malloc((cchText + 1) * sizeof(WCHAR));
    if (!pszUTF16) {
        if (pFailure) {
            *pFailure = SAVE_TEXT_FAILURE_OUT_OF_MEMORY;
        }
        if (bShowErrors) {
            ShowSaveTextFailure(SAVE_TEXT_FAILURE_OUT_OF_MEMORY, 0);
        }
        return FALSE;
    }
    
    // Get text from RichEdit control
    cchText = GetWindowText(g_hWndEdit, pszUTF16, cchText + 1);
    cchText = ApplyLineEnding(pszUTF16, cchText, g_LineEnding);

    // Convert to the encoding of the file
    DWORD cbData = 0;
    BOOL bLossy = FALSE;
    char* pData = EncodeText(pszUTF16, cchText, g_uEncoding, &cbData, &bLossy);
    free(pszUTF16);

    if (!pData || bLossy) {
        SaveTextFailure failure = pData ? SAVE_TEXT_FAILURE_ENCODING : SAVE_TEXT_FAILURE_CONVERT;
        free(pData);
        if (pFailure) {
            *pFailure = failure;
        }
        if (bShowErrors) {
            ShowSaveTextFailure(failure, 0);
        }
        return FALSE;
    }

    BOOL bOpened = FALSE;
    BOOL bWritten = WriteFileSafely(pszFileName, pData, cbData, &bOpened);
    DWORD dwError = GetLastError();
    free(pData);
    if (!bWritten) {
        SaveTextFailure failure = bOpened ? SAVE_TEXT_FAILURE_WRITE : SAVE_TEXT_FAILURE_CREATE;
        if (pFailure) {
            *pFailure = failure;
        }
        if (pLastError) {
            *pLastError = dwError;
        }
        if (bShowErrors) {
            ShowSaveTextFailure(failure, dwError);
        }
        return FALSE;
    }

    if (bUpdateState) {
        FinalizeSuccessfulSave(pszFileName, bClearResumeState);
    }
    
    return TRUE;
}

//============================================================================
// FinalizeSuccessfulSave - Update state after a successful save
//============================================================================
void FinalizeSuccessfulSave(LPCWSTR pszFileName, BOOL bClearResumeState)
{
    // Update state
    SetDocumentPath(pszFileName);

    // Update file extension for template filtering
    UpdateFileExtension(pszFileName);
    
    // Clear modified flag only for explicit saves, not autosaves
    // (Autosaves shouldn't affect the "unsaved changes" state)
    if (bClearResumeState) {
        g_bModified = FALSE;
        // After Save As of an incomplete text, the new file holds just this text
        SetDocumentEncoding(g_uEncoding);
    }

    if (bClearResumeState) {
        SaveBookmarksForCurrentFile();
    }
    
    // Clear resume file state after successful save (if requested)
    if (bClearResumeState && g_bIsResumedFile) {
        DeleteResumeFile(g_szResumeFilePath);
        g_bIsResumedFile = FALSE;
        g_szResumeFilePath[0] = L'\0';
        g_szOriginalFilePath[0] = L'\0';
    }
    
    UpdateTitle();
    UpdateStatusBar();
    
    // Add to MRU list (only for explicit saves, not autosaves/resume saves)
    if (bClearResumeState) {
        AddToMRU(pszFileName);
    }
}

//============================================================================
// SaveTextFile - Save RichEdit control content as UTF-8 text file
// bClearResumeState: TRUE = delete resume file (explicit save), FALSE = keep it (autosave)
//============================================================================
BOOL SaveTextFile(LPCWSTR pszFileName, BOOL bClearResumeState)
{
    return SaveTextFileInternal(pszFileName, bClearResumeState, NULL, NULL, TRUE, TRUE);
}

//============================================================================
// SaveTextFileSilently - Save file without showing errors
//============================================================================
BOOL SaveTextFileSilently(LPCWSTR pszFileName, BOOL bClearResumeState, DWORD* pLastError, SaveTextFailure* pFailure)
{
    return SaveTextFileInternal(pszFileName, bClearResumeState, pLastError, pFailure, TRUE, FALSE);
}

//============================================================================
// GetDocumentsPath - Get user's Documents folder path
//============================================================================
void GetDocumentsPath(LPWSTR pszPath, DWORD cchPath)
{
    if (SUCCEEDED(SHGetFolderPath(NULL, CSIDL_MYDOCUMENTS, NULL, 0, pszPath))) {
        return;
    }
    // Fallback to current directory
    GetCurrentDirectory(cchPath, pszPath);
}

//============================================================================
// ShowError - Display error message with Win32 error details
// uMessageID: String resource ID for localized error message
// pszEnglishMessage: English message for debug output
// dwError: Win32 error code (0 if none)
//============================================================================
void ShowError(UINT uMessageID, LPCWSTR pszEnglishMessage, DWORD dwError)
{
    WCHAR szError[512];
    WCHAR szLocalizedMessage[256];
    
    // Load localized error message from resources
    LoadStringResource(uMessageID, szLocalizedMessage, 256);
    
    if (dwError != 0) {
        // Format Win32 error message (this will be localized by Windows)
        WCHAR szErrorMsg[256];
        FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                     NULL, dwError, 0, szErrorMsg, 256, NULL);
        
        // Load localized "Error:" prefix
        WCHAR szErrorPrefix[64];
        LoadStringResource(IDS_ERROR_PREFIX, szErrorPrefix, 64);
        
        // Build localized message for UI
        _snwprintf(szError, 512, L"%s\n\n%s: %s", szLocalizedMessage, szErrorPrefix, szErrorMsg);
        
        // Output English message to debugger for troubleshooting
        OutputDebugString(L"RichEditor Error: ");
        OutputDebugString(pszEnglishMessage);
        OutputDebugString(L" - ");
        OutputDebugString(szErrorMsg);
        OutputDebugString(L"\n");
    } else {
        // No Win32 error, just use the message
        wcscpy_s(szError, 512, szLocalizedMessage);
        
        // Output English message to debugger
        OutputDebugString(L"RichEditor Error: ");
        OutputDebugString(pszEnglishMessage);
        OutputDebugString(L"\n");
    }
    
    WCHAR szTitle[64];
    LoadStringResource(IDS_ERROR, szTitle, 64);
    
    MessageBox(g_hWndMain, szError, szTitle, MB_OK | MB_ICONERROR);
}

//============================================================================
// EncodingMsgBox - Message that names the encoding of the open file
//============================================================================
static int EncodingMsgBox(UINT uMessageID, UINT uFlags)
{
    WCHAR szTemplate[512], szName[32], szMsg[560];
    LoadStringResource(uMessageID, szTemplate, 512);
    GetEncodingName(g_uEncoding, szName, 32);
    _snwprintf(szMsg, 560, szTemplate, szName);
    szMsg[559] = L'\0';
    return MessageBox(g_hWndMain, szMsg, L"RichEditor", uFlags);
}

//============================================================================
// SaveTextFileOrConvert - Save for the user, offering UTF-8 if the encoding of
// the file cannot store the text. If the user declines, *pFailure is NONE.
//============================================================================
static BOOL SaveTextFileOrConvert(LPCWSTR pszFileName, DWORD* pLastError, SaveTextFailure* pFailure)
{
    if (SaveTextFileSilently(pszFileName, TRUE, pLastError, pFailure)) return TRUE;
    if (*pFailure != SAVE_TEXT_FAILURE_ENCODING) return FALSE;

    if (EncodingMsgBox(IDS_ENCODING_PROMPT, MB_YESNO | MB_ICONWARNING) != IDYES) {
        *pFailure = SAVE_TEXT_FAILURE_NONE;
        return FALSE;
    }
    // Stays UTF-8 even if this save fails, because the administrator save follows
    g_uEncoding = CP_UTF8;
    return SaveTextFileSilently(pszFileName, TRUE, pLastError, pFailure);
}

//============================================================================
// ShowSaveTextFailure - Display save errors based on failure type
//============================================================================
void ShowSaveTextFailure(SaveTextFailure failure, DWORD dwError)
{
    switch (failure) {
        case SAVE_TEXT_FAILURE_OUT_OF_MEMORY:
            ShowError(IDS_ERROR_OUT_OF_MEMORY, L"Out of memory", 0);
            break;
        case SAVE_TEXT_FAILURE_CONVERT:
        case SAVE_TEXT_FAILURE_ENCODING:
            ShowError(IDS_ERROR_CONVERT_TEXT_ENCODING, L"Could not convert text encoding", 0);
            break;
        case SAVE_TEXT_FAILURE_CREATE:
            ShowError(IDS_ERROR_CREATE_FILE, L"Could not create file", dwError);
            break;
        case SAVE_TEXT_FAILURE_WRITE:
            ShowError(IDS_ERROR_WRITE_FILE, L"Could not write file", dwError);
            break;
        case SAVE_TEXT_FAILURE_NONE:
        default:
            break;
    }
}

//============================================================================
// Bookmark helpers (Phase 2.9.3)
//============================================================================
static DWORD HashStringFNV1a(LPCWSTR pszText)
{
    DWORD hash = 2166136261u;
    if (!pszText) return hash;

    for (const WCHAR* p = pszText; *p; ++p) {
        WCHAR ch = *p;
        // Normalize to lowercase for stable path hashing
        if (ch >= L'A' && ch <= L'Z') {
            ch = (WCHAR)(ch + (L'a' - L'A'));
        }
        hash ^= (DWORD)ch;
        hash *= 16777619u;
    }

    return hash;
}

static void NormalizePathForBookmarkKey(LPCWSTR pszPath, WCHAR* pszOut, int cchOut)
{
    if (!pszPath || !pszOut || cchOut <= 0) return;
    pszOut[0] = L'\0';

    WCHAR szFull[EXTENDED_PATH_MAX];
    if (GetFullPathName(pszPath, EXTENDED_PATH_MAX, szFull, NULL) == 0) {
        wcsncpy(pszOut, pszPath, cchOut - 1);
        pszOut[cchOut - 1] = L'\0';
        return;
    }

    // Normalize slashes and lowercase
    for (int i = 0; szFull[i] != L'\0' && i < cchOut - 1; i++) {
        WCHAR ch = szFull[i];
        if (ch == L'/') ch = L'\\';
        if (ch >= L'A' && ch <= L'Z') ch = (WCHAR)(ch + (L'a' - L'A'));
        pszOut[i] = ch;
        pszOut[i + 1] = L'\0';
    }
}

static void GetBookmarkSectionKey(LPCWSTR pszPath, WCHAR* pszKey, int cchKey)
{
    if (!pszKey || cchKey <= 0) return;
    pszKey[0] = L'\0';

    WCHAR szNorm[EXTENDED_PATH_MAX];
    NormalizePathForBookmarkKey(pszPath, szNorm, EXTENDED_PATH_MAX);

    DWORD hash = HashStringFNV1a(szNorm);
    _snwprintf(pszKey, cchKey, L"Bookmarks.%08X", hash);
    pszKey[cchKey - 1] = L'\0';
}

static int HexValue(WCHAR ch)
{
    if (ch >= L'0' && ch <= L'9') return ch - L'0';
    if (ch >= L'a' && ch <= L'f') return ch - L'a' + 10;
    if (ch >= L'A' && ch <= L'F') return ch - L'A' + 10;
    return -1;
}

static void EncodeContextHex(const WCHAR* pszContext, WCHAR* pszOut, int cchOut)
{
    if (!pszContext || !pszOut || cchOut <= 0) return;
    int outPos = 0;
    for (int i = 0; pszContext[i] != L'\0' && outPos + 4 < cchOut; i++) {
        WCHAR ch = pszContext[i];
        _snwprintf(pszOut + outPos, cchOut - outPos, L"%04X", (unsigned int)ch);
        outPos += 4;
    }
    pszOut[outPos] = L'\0';
}

static void DecodeContextHex(const WCHAR* pszHex, WCHAR* pszOut, int cchOut)
{
    if (!pszHex || !pszOut || cchOut <= 0) return;
    int outPos = 0;
    int inPos = 0;
    while (pszHex[inPos] && pszHex[inPos + 1] && pszHex[inPos + 2] && pszHex[inPos + 3] && outPos + 1 < cchOut) {
        int v1 = HexValue(pszHex[inPos]);
        int v2 = HexValue(pszHex[inPos + 1]);
        int v3 = HexValue(pszHex[inPos + 2]);
        int v4 = HexValue(pszHex[inPos + 3]);
        if (v1 < 0 || v2 < 0 || v3 < 0 || v4 < 0) break;
        WCHAR ch = (WCHAR)((v1 << 12) | (v2 << 8) | (v3 << 4) | v4);
        pszOut[outPos++] = ch;
        inPos += 4;
    }
    pszOut[outPos] = L'\0';
}

static int GetLineIndexWrapAwareFromChar(LONG charPos)
{
    if (g_bWordWrap) {
        int visualLine = 1;
        int currentLineStart = 0;
        int lineIndex = 0;

        while (currentLineStart < charPos) {
            int nextLineStart = (int)SendMessage(g_hWndEdit, EM_LINEINDEX, lineIndex + 1, 0);
            if (nextLineStart == -1 || nextLineStart <= currentLineStart) {
                break;
            }
            if (nextLineStart <= charPos) {
                visualLine++;
                currentLineStart = nextLineStart;
                lineIndex++;
            } else {
                break;
            }
        }

        return visualLine - 1;  // 0-based
    }

    return (int)SendMessage(g_hWndEdit, EM_EXLINEFROMCHAR, 0, charPos);
}

static int GetCurrentLineIndexWrapAware()
{
    CHARRANGE cr = RE_GetSel(g_hWndEdit);
    return GetLineIndexWrapAwareFromChar(cr.cpMin);
}

static void GetLineContextFromCharPos(LONG charPos, WCHAR* pszOut, int cchOut)
{
    if (!pszOut || cchOut <= 0) return;
    pszOut[0] = L'\0';

    LONG lineIndex = (LONG)SendMessage(g_hWndEdit, EM_EXLINEFROMCHAR, 0, charPos);
    LONG lineStart = (LONG)SendMessage(g_hWndEdit, EM_LINEINDEX, lineIndex, 0);
    LONG lineLength = (LONG)SendMessage(g_hWndEdit, EM_LINELENGTH, lineStart, 0);
    if (lineLength <= 0) return;

    LONG copyLen = lineLength;
    if (copyLen > BOOKMARK_CONTEXT_LEN - 1) {
        copyLen = BOOKMARK_CONTEXT_LEN - 1;
    }

    RE_GetTextRange(g_hWndEdit, lineStart, lineStart + copyLen, pszOut);
    pszOut[copyLen] = L'\0';
}

static LONG GetBookmarkLineStart(int lineIndex)
{
    if (g_bWordWrap) {
        int currentLineStart = 0;
        int currentIndex = 0;

        while (currentIndex < lineIndex) {
            int nextLineStart = (int)SendMessage(g_hWndEdit, EM_LINEINDEX, currentIndex + 1, 0);
            if (nextLineStart == -1 || nextLineStart <= currentLineStart) {
                return -1;
            }
            currentLineStart = nextLineStart;
            currentIndex++;
        }

        return (LONG)currentLineStart;
    }

    return (LONG)SendMessage(g_hWndEdit, EM_LINEINDEX, lineIndex, 0);
}

void ClearBookmarks()
{
    for (int i = 0; i < MAX_BOOKMARKS; i++) {
        g_Bookmarks[i].active = FALSE;
        g_Bookmarks[i].charPos = 0;
        g_Bookmarks[i].lineIndex = 0;
        g_Bookmarks[i].context[0] = L'\0';
    }
    g_nBookmarkCount = 0;
    g_bBookmarksDirty = FALSE;
}

static void GetBookmarkIniKey(int index, WCHAR* pszKey, int cchKey)
{
    if (!pszKey || cchKey <= 0) return;
    WCHAR szNum[16];
    wcscpy(pszKey, L"Item");
    _itow(index + 1, szNum, 10);
    wcscat(pszKey, szNum);
}

static int FindBookmarkByLineIndex(int lineIndex)
{
    for (int i = 0; i < MAX_BOOKMARKS; i++) {
        if (!g_Bookmarks[i].active) continue;
        if (g_Bookmarks[i].lineIndex == lineIndex) return i;
    }
    return -1;
}

void LoadBookmarksForCurrentFile()
{
    ClearBookmarks();
    g_szBookmarkSectionKey[0] = L'\0';

    if (g_szFileName[0] == L'\0') {
        return;
    }

    WCHAR szSection[64];
    GetBookmarkSectionKey(g_szFileName, szSection, 64);
    wcscpy(g_szBookmarkSectionKey, szSection);

    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);

    int count = ReadINIInt(szIniPath, szSection, L"Count", 0);
    if (count > MAX_BOOKMARKS) count = MAX_BOOKMARKS;

    for (int i = 0; i < count; i++) {
        WCHAR szKey[32];
        WCHAR szValue[512];
        GetBookmarkIniKey(i, szKey, 32);
        ReadINIValue(szIniPath, szSection, szKey, szValue, 512, L"");
        if (szValue[0] == L'\0') continue;

        WCHAR* pPos = wcsstr(szValue, L"pos=");
        WCHAR* pCtx = wcsstr(szValue, L"|ctx=");
        if (!pPos || !pCtx) continue;

        *pCtx = L'\0';
        pCtx += 5;
        LONG pos = _wtol(pPos + 4);

        g_Bookmarks[i].charPos = pos;
        g_Bookmarks[i].lineIndex = 0;
        DecodeContextHex(pCtx, g_Bookmarks[i].context, BOOKMARK_CONTEXT_LEN);
        g_Bookmarks[i].active = TRUE;
        g_nBookmarkCount++;
    }

    g_bBookmarksDirty = TRUE;
    g_nLastTextLen = GetWindowTextLength(g_hWndEdit);
}

void SaveBookmarksForCurrentFile()
{
    if (g_szFileName[0] == L'\0') {
        return;
    }

    WCHAR szSection[64];
    GetBookmarkSectionKey(g_szFileName, szSection, 64);
    wcscpy(g_szBookmarkSectionKey, szSection);

    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);

    int count = 0;
    for (int i = 0; i < MAX_BOOKMARKS; i++) {
        if (!g_Bookmarks[i].active) continue;
        count++;
    }

    if (count == 0) {
        ReplaceINISection(szIniPath, szSection, L"");
        FlushIniCache();
        return;
    }

    std::wstring sectionData;
    sectionData.reserve(4096);

    sectionData += L"[";
    sectionData += szSection;
    sectionData += L"]\r\n";
    sectionData += L"Path=";
    sectionData += g_szFileName;
    sectionData += L"\r\n";

    WCHAR szCount[16];
    _itow(count, szCount, 10);
    sectionData += L"Count=";
    sectionData += szCount;
    sectionData += L"\r\n";

    int idx = 0;
    for (int i = 0; i < MAX_BOOKMARKS; i++) {
        if (!g_Bookmarks[i].active) continue;

        WCHAR szKey[32];
        WCHAR szPos[32];
        WCHAR szCtx[BOOKMARK_CONTEXT_LEN * 4 + 1];

        GetBookmarkIniKey(idx, szKey, 32);
        _snwprintf(szPos, 32, L"%ld", g_Bookmarks[i].charPos);
        szPos[31] = L'\0';
        EncodeContextHex(g_Bookmarks[i].context, szCtx, (int)(sizeof(szCtx) / sizeof(szCtx[0])));

        sectionData += szKey;
        sectionData += L"=pos=";
        sectionData += szPos;
        sectionData += L"|ctx=";
        sectionData += szCtx;
        sectionData += L"\r\n";
        idx++;
    }

    ReplaceINISection(szIniPath, szSection, sectionData);
    FlushIniCache();
}

static BOOL BookmarkContextMatchesAt(LONG charPos, const WCHAR* context)
{
    if (!context || context[0] == L'\0') return FALSE;

    int ctxLen = (int)wcslen(context);
    if (ctxLen <= 0) return FALSE;

    WCHAR buffer[BOOKMARK_CONTEXT_LEN + 1];
    int retrieved = RE_GetTextRange(g_hWndEdit, charPos, charPos + ctxLen, buffer);
    if (retrieved <= 0) return FALSE;

    buffer[ctxLen] = L'\0';
    return (wcscmp(buffer, context) == 0);
}

static LONG FindContextNearPos(LONG charPos, const WCHAR* context, int windowSize)
{
    if (!context || context[0] == L'\0') return -1;

    int textLen = GetWindowTextLength(g_hWndEdit);
    if (textLen <= 0) return -1;

    LONG start = charPos - windowSize;
    if (start < 0) start = 0;
    LONG end = charPos + windowSize;
    if (end > textLen) end = textLen;

    int ctxLen = (int)wcslen(context);
    if (ctxLen <= 0) return -1;

    LONG rangeLen = end - start;
    if (rangeLen <= 0) return -1;

    WCHAR* buffer = (WCHAR*)malloc((rangeLen + 1) * sizeof(WCHAR));
    if (!buffer) return -1;

    int retrieved = RE_GetTextRange(g_hWndEdit, start, end, buffer);
    if (retrieved <= 0) {
        free(buffer);
        return -1;
    }

    buffer[retrieved] = L'\0';

    WCHAR* found = wcsstr(buffer, context);
    if (!found) {
        free(buffer);
        return -1;
    }

    LONG offset = (LONG)(found - buffer);
    free(buffer);
    return start + offset;
}

static LONG FindContextInDocument(const WCHAR* context)
{
    if (!context || context[0] == L'\0') return -1;

    int textLen = GetWindowTextLength(g_hWndEdit);
    if (textLen <= 0) return -1;

    WCHAR* buffer = (WCHAR*)malloc((textLen + 1) * sizeof(WCHAR));
    if (!buffer) return -1;

    int retrieved = RE_GetTextRange(g_hWndEdit, 0, textLen, buffer);
    if (retrieved <= 0) {
        free(buffer);
        return -1;
    }

    buffer[retrieved] = L'\0';
    WCHAR* found = wcsstr(buffer, context);
    if (!found) {
        free(buffer);
        return -1;
    }

    LONG offset = (LONG)(found - buffer);
    free(buffer);
    return offset;
}

static int CompareBookmarksByLine(const void* a, const void* b)
{
    const Bookmark* pa = *(const Bookmark* const*)a;
    const Bookmark* pb = *(const Bookmark* const*)b;
    if (pa->lineIndex < pb->lineIndex) return -1;
    if (pa->lineIndex > pb->lineIndex) return 1;
    return 0;
}

void UpdateBookmarksAfterEdit(LONG nEditPos, int nDelta)
{
    if (nDelta == 0) return;

    LONG deletedCount = 0;
    LONG deletedStart = nEditPos;
    LONG deletedEnd = nEditPos;
    if (nDelta < 0) {
        deletedCount = -nDelta;
        deletedEnd = nEditPos + deletedCount;
        if (deletedEnd < deletedStart) deletedEnd = deletedStart;
    }

    for (int i = 0; i < MAX_BOOKMARKS; i++) {
        if (!g_Bookmarks[i].active) continue;

        LONG pos = g_Bookmarks[i].charPos;

        if (nDelta < 0 && pos >= deletedStart && pos < deletedEnd) {
            LONG newPos = deletedStart;
            int lineIndex = GetLineIndexWrapAwareFromChar(newPos);
            LONG lineStart = GetBookmarkLineStart(lineIndex);
            if (lineStart >= 0) newPos = lineStart;
            g_Bookmarks[i].charPos = newPos;
        } else if (pos >= nEditPos) {
            g_Bookmarks[i].charPos += nDelta;
            if (g_Bookmarks[i].charPos < 0) g_Bookmarks[i].charPos = 0;
        }
    }

    g_bBookmarksDirty = TRUE;
}

void ToggleBookmark()
{
    if (!g_hWndEdit) return;

    if (g_bBookmarksDirty) {
        RefreshBookmarkLineIndices();
    }

    int currentLineIndex = GetCurrentLineIndexWrapAware();
    LONG lineStart = GetBookmarkLineStart(currentLineIndex);
    if (lineStart < 0) return;

    // Check if bookmark exists on this line
    int existingIndex = FindBookmarkByLineIndex(currentLineIndex);
    if (existingIndex >= 0) {
        g_Bookmarks[existingIndex].active = FALSE;
        g_nBookmarkCount--;
        if (g_nBookmarkCount < 0) g_nBookmarkCount = 0;
        return;
    }

    // Find empty slot
    for (int i = 0; i < MAX_BOOKMARKS; i++) {
        if (g_Bookmarks[i].active) continue;

        g_Bookmarks[i].active = TRUE;
        g_Bookmarks[i].charPos = lineStart;
        g_Bookmarks[i].lineIndex = currentLineIndex;
        GetLineContextFromCharPos(lineStart, g_Bookmarks[i].context, BOOKMARK_CONTEXT_LEN);
        g_nBookmarkCount++;
        return;
    }
}

static void RefreshBookmarkLineIndices()
{
    CHARRANGE crOriginal = RE_GetSel(g_hWndEdit);

    for (int i = 0; i < MAX_BOOKMARKS; i++) {
        if (!g_Bookmarks[i].active) continue;
        if (!BookmarkContextMatchesAt(g_Bookmarks[i].charPos, g_Bookmarks[i].context)) {
            LONG nearPos = FindContextNearPos(g_Bookmarks[i].charPos, g_Bookmarks[i].context, 8192);
            if (nearPos < 0) {
                nearPos = FindContextInDocument(g_Bookmarks[i].context);
            }
            if (nearPos >= 0) {
                g_Bookmarks[i].charPos = nearPos;
            }
        }
        if (g_bWordWrap) {
            RE_SetSel(g_hWndEdit, g_Bookmarks[i].charPos, g_Bookmarks[i].charPos);
            g_Bookmarks[i].lineIndex = GetCurrentLineIndexWrapAware();
        } else {
            g_Bookmarks[i].lineIndex = (int)SendMessage(g_hWndEdit, EM_EXLINEFROMCHAR, 0, g_Bookmarks[i].charPos);
        }
    }

    RE_SetSel(g_hWndEdit, crOriginal.cpMin, crOriginal.cpMax);

    g_bBookmarksDirty = FALSE;
}

void NextBookmark(BOOL bForward)
{
    if (g_nBookmarkCount <= 0) {
        MsgBoxRes(g_hWndMain, IDS_NO_BOOKMARKS, IDS_INFORMATION, MB_ICONINFORMATION);
        return;
    }

    if (g_bBookmarksDirty) {
        RefreshBookmarkLineIndices();
    }

    CHARRANGE crOriginal = RE_GetSel(g_hWndEdit);

    int currentLine = GetCurrentLineIndexWrapAware();
    Bookmark* sorted[MAX_BOOKMARKS];
    int sortedCount = 0;

    for (int i = 0; i < MAX_BOOKMARKS; i++) {
        if (!g_Bookmarks[i].active) continue;
        sorted[sortedCount++] = &g_Bookmarks[i];
    }

    qsort(sorted, sortedCount, sizeof(Bookmark*), CompareBookmarksByLine);

    int targetIndex = -1;
    if (bForward) {
        for (int i = 0; i < sortedCount; i++) {
            if (sorted[i]->lineIndex > currentLine) {
                targetIndex = i;
                break;
            }
        }
        if (targetIndex < 0) targetIndex = 0;  // Wrap
    } else {
        for (int i = sortedCount - 1; i >= 0; i--) {
            if (sorted[i]->lineIndex < currentLine) {
                targetIndex = i;
                break;
            }
        }
        if (targetIndex < 0) targetIndex = sortedCount - 1;  // Wrap
    }

    if (targetIndex >= 0 && targetIndex < sortedCount) {
        LONG pos = sorted[targetIndex]->charPos;
        RE_SetSel(g_hWndEdit, pos, pos);
        SendMessage(g_hWndEdit, EM_SCROLLCARET, 0, 0);
        SetFocus(g_hWndEdit);
    } else {
        RE_SetSel(g_hWndEdit, crOriginal.cpMin, crOriginal.cpMax);
    }
}

void ClearAllBookmarks()
{
    ClearBookmarks();
}

//============================================================================
// LoadStringResource - Load string from resource with language fallback
//============================================================================
void LoadStringResource(UINT uID, LPWSTR lpBuffer, int cchBufferMax)
{
    if (LoadString(GetModuleHandle(NULL), uID, lpBuffer, cchBufferMax) == 0) {
        // Fallback to empty string if resource not found
        lpBuffer[0] = L'\0';
    }
}

//============================================================================
// FormatResWithPath - Load a resource string and replace {PATH} placeholder
// A path that does not fit loses its beginning, because the file name and the
// rest of the message matter more. cchOut must be over 512, the template size.
//============================================================================
static void FormatResWithPath(UINT uID, LPCWSTR pszPath, LPWSTR pszOut, size_t cchOut)
{
    WCHAR szTemplate[512];
    LoadStringResource(uID, szTemplate, 512);
    WCHAR* p = wcsstr(szTemplate, L"{PATH}");
    if (p) {
        *p = L'\0';
        p += 6;  // Skip "{PATH}"
        size_t cchPath = wcslen(pszPath);
        size_t cchFree = cchOut - wcslen(szTemplate) - wcslen(p) - 1;
        LPCWSTR pszEllipsis = L"";
        if (cchPath > cchFree) {
            pszEllipsis = L"...";
            pszPath += cchPath - (cchFree - 3);
        }
        _snwprintf(pszOut, cchOut, L"%s%s%s%s", szTemplate, pszEllipsis, pszPath, p);
        pszOut[cchOut - 1] = L'\0';
    } else {
        wcsncpy_s(pszOut, cchOut, szTemplate, _TRUNCATE);
    }
}

//============================================================================
// GetRichEditVersion - Detect RichEdit version from DLL file version
// Based on KeyNote NF logic - maps file version to logical RichEdit version
// Returns: 1.0, 2.0, 3.0, 4.0, 4.1, 5.0, 6.0, 7.5, 8.0, or 0.0 on failure
// pszPath: Receives full path to DLL (buffer must be at least cchPath WCHARs)
//============================================================================
float GetRichEditVersion(HMODULE hModule, LPWSTR pszPath, DWORD cchPath)
{
    if (!hModule || !pszPath || cchPath == 0) return 0.0f;
    
    // Get DLL path
    if (GetModuleFileName(hModule, pszPath, cchPath) == 0) {
        return 0.0f;  // Failed to get path
    }
    
    // Get version info size
    DWORD dwDummy;
    DWORD dwSize = GetFileVersionInfoSize(pszPath, &dwDummy);
    if (dwSize == 0) {
        return 0.0f;  // No version info available
    }
    
    // Allocate buffer and get version info
    BYTE* pBuffer = (BYTE*)malloc(dwSize);
    if (!pBuffer) return 0.0f;
    
    float fResult = 0.0f;
    
    if (GetFileVersionInfo(pszPath, 0, dwSize, pBuffer)) {
        VS_FIXEDFILEINFO* pFileInfo = NULL;
        UINT uLen = 0;
        
        if (VerQueryValue(pBuffer, L"\\", (LPVOID*)&pFileInfo, &uLen) && pFileInfo) {
            // Extract version numbers
            WORD wFileVersionMajor = HIWORD(pFileInfo->dwFileVersionMS);
            WORD wFileVersionMinor = LOWORD(pFileInfo->dwFileVersionMS);
            
            // Extract DLL name (uppercase for comparison)
            WCHAR szDllName[MAX_PATH];
            wcscpy(szDllName, pszPath);
            WCHAR* pFileName = wcsrchr(szDllName, L'\\');
            if (pFileName) {
                wcscpy(szDllName, pFileName + 1);
            }
            _wcsupr(szDllName);
            
            // Map DLL name + version to logical RichEdit version
            // Based on KeyNote NF mapping logic
            
            if (wcscmp(szDllName, L"RICHED32.DLL") == 0) {
                fResult = 1.0f;  // RichEdit 1.0
            }
            else if (wcscmp(szDllName, L"RICHED20.DLL") == 0) {
                // RichEdit 2.0-8.0 (depending on file version)
                switch (wFileVersionMinor) {
                    case 30: fResult = 3.0f; break;  // Windows 98/ME/2000
                    case 31: fResult = 3.1f; break;
                    case 40: fResult = 4.0f; break;  // Windows XP
                    case 50: fResult = 5.0f; break;  // Office 2003
                    case 0:
                        // Minor version 0 - check major version
                        switch (wFileVersionMajor) {
                            case 5:  fResult = 2.0f; break;  // Windows 95/NT 4.0
                            case 12: fResult = 6.0f; break;  // Office 2007
                            case 14: fResult = 6.0f; break;  // Office 2010
                            case 15: fResult = 8.0f; break;  // Office 2013
                            default:
                                if (wFileVersionMajor > 15) {
                                    fResult = 8.0f;  // Office 2016+ (treat as 8.0)
                                } else {
                                    fResult = 3.0f;  // Conservative fallback
                                }
                                break;
                        }
                        break;
                    default:
                        fResult = 3.0f;  // Conservative fallback
                        break;
                }
            }
            else if (wcscmp(szDllName, L"MSFTEDIT.DLL") == 0) {
                // RichEdit 4.1 or 7.5 (depending on version)
                if (wFileVersionMajor == 5 && wFileVersionMinor == 41) {
                    fResult = 4.1f;  // Windows Vista/7
                }
                else if (wFileVersionMajor == 6 && wFileVersionMinor == 2) {
                    fResult = 7.5f;  // Windows 8
                }
                else if (wFileVersionMajor == 10 && wFileVersionMinor == 0) {
                    fResult = 7.5f;  // Windows 10
                }
                else if (wFileVersionMajor > 10) {
                    fResult = 7.5f;  // Windows 11+ (treat as 7.5)
                }
                else {
                    fResult = 4.1f;  // Conservative fallback
                }
            }
        }
    }
    
    free(pBuffer);
    return fResult;
}

//============================================================================
// GetRichEditClassName - Determine window class based on version
// Returns appropriate class name for CreateWindow
//============================================================================
LPCWSTR GetRichEditClassName(float fVersion)
{
    if (fVersion == 1.0f) {
        return L"RICHEDIT";  // Version 1.0 (ANSI)
    }
    else if (fVersion == 5.0f) {
        return L"RichEdit20W";  // Office 2003
    }
    else if (fVersion >= 6.0f && fVersion < 7.0f) {
        return L"RichEdit60W";  // Office 2007/2010 (version 6.0)
    }
    else if (fVersion >= 8.0f) {
        return L"RichEditD2DPT";  // Office 2013+ / Windows 11 (version 8.0+) - Direct2D + UI Automation
    }
    else if (fVersion >= 4.0f) {
        return L"RICHEDIT50W";  // RichEdit 4.x and 7.5 (MSFTEDIT.DLL)
    }
    else {
        return L"RichEdit20W";  // RichEdit 2.x/3.x (fallback)
    }
}

//============================================================================
// LoadRichEditLibrary - Load RichEdit DLL with custom path support
// Returns TRUE on success, FALSE on total failure
// Tries custom path first (if set), then falls back to system cascade
//============================================================================
BOOL LoadRichEditLibrary()
{
    WCHAR szFullPath[MAX_PATH];
    
    // Try user-specified custom path first
    if (g_szRichEditLibPathINI[0] != L'\0') {
        
        // Resolve path (handle both relative and absolute)
        if (PathIsRelative(g_szRichEditLibPathINI)) {
            // Get EXE directory
            WCHAR szExePath[MAX_PATH];
            GetModuleFileName(NULL, szExePath, MAX_PATH);
            PathRemoveFileSpec(szExePath);
            PathCombine(szFullPath, szExePath, g_szRichEditLibPathINI);
        } else {
            wcscpy(szFullPath, g_szRichEditLibPathINI);
        }
        
        // Try to load custom library
        g_hRichEditLib = LoadLibrary(szFullPath);
        
        if (g_hRichEditLib) {
            // Success - detect version
            g_fRichEditVersion = GetRichEditVersion(g_hRichEditLib, g_szRichEditLibPath, MAX_PATH);
            
            // Check for INI class name override (Phase 2.8.5)
            if (g_szRichEditClassNameINI[0] != L'\0') {
                wcscpy(g_szRichEditClassName, g_szRichEditClassNameINI);
            } else {
                wcscpy(g_szRichEditClassName, GetRichEditClassName(g_fRichEditVersion));
            }
            return TRUE;
        } else {
            // Custom load failed - show warning
            WCHAR szMsg[768], szTitle[64];
            FormatResWithPath(IDS_RICHEDIT_LOAD_FAILED, szFullPath, szMsg, 768);
            LoadStringResource(IDS_ERROR, szTitle, 64);
            MessageBox(NULL, szMsg, szTitle, MB_OK | MB_ICONWARNING);
        }
    }
    
    // Fallback cascade: MSFTEDIT.DLL → RICHED20.DLL → RICHED32.DLL
    static const LPCWSTR kFallbackDLLs[] = {
        L"MSFTEDIT.DLL", L"RICHED20.DLL", L"RICHED32.DLL"
    };
    for (size_t i = 0; i < _countof(kFallbackDLLs); i++) {
        g_hRichEditLib = LoadLibrary(kFallbackDLLs[i]);
        if (g_hRichEditLib) {
            g_fRichEditVersion = GetRichEditVersion(g_hRichEditLib, g_szRichEditLibPath, MAX_PATH);
            if (g_szRichEditClassNameINI[0] != L'\0') {
                wcscpy(g_szRichEditClassName, g_szRichEditClassNameINI);
            } else {
                wcscpy(g_szRichEditClassName, GetRichEditClassName(g_fRichEditVersion));
            }
            return TRUE;
        }
    }
    
    // Total failure - no RichEdit library available
    return FALSE;
}

//============================================================================
// GetSystemLanguageCode - Get current system language code (e.g., "cs_CZ")
//============================================================================
void GetSystemLanguageCode(LPWSTR pszLangCode, int cchLangCode)
{
    // Get user's default locale
    LCID lcid = GetUserDefaultLCID();
    
    // Get language code (ISO 639-1, e.g., "cs", "en")
    WCHAR szLang[10];
    if (GetLocaleInfo(lcid, LOCALE_SISO639LANGNAME, szLang, 10) == 0) {
        wcscpy_s(pszLangCode, cchLangCode, L"en_US");
        return;
    }
    
    // Get country code (ISO 3166-1, e.g., "CZ", "US")
    WCHAR szCountry[10];
    if (GetLocaleInfo(lcid, LOCALE_SISO3166CTRYNAME, szCountry, 10) == 0) {
        wcscpy_s(pszLangCode, cchLangCode, L"en_US");
        return;
    }
    
    // Combine into "xx_YY" format
    _snwprintf(pszLangCode, cchLangCode, L"%s_%s", szLang, szCountry);
}

//============================================================================
// INI reader backed by cached in-memory data (UNC-safe)
//============================================================================
// ReadINIValueFromData - Parse INI data buffer for [Section] Key=Value
// Core parsing logic used by both ReadINIValue (main INI cache) and addon loading
//============================================================================
static BOOL ReadINIValueFromData(const WCHAR* pszData, LPCWSTR pszSection, LPCWSTR pszKey, LPWSTR pszValue, DWORD cchValue, LPCWSTR pszDefault)
{
    if (!pszData || !pszData[0]) {
        if (pszDefault) {
            wcsncpy(pszValue, pszDefault, cchValue);
            pszValue[cchValue - 1] = L'\0';
        } else {
            pszValue[0] = L'\0';
        }
        return FALSE;
    }
    
    // Parse INI: find [Section]
    WCHAR szSectionHeader[256];
    _snwprintf(szSectionHeader, 256, L"[%s]", pszSection);
    
    const WCHAR* pszSectionStart = wcsstr(pszData, szSectionHeader);
    if (!pszSectionStart) {
        if (pszDefault) {
            wcsncpy(pszValue, pszDefault, cchValue);
            pszValue[cchValue - 1] = L'\0';
        } else {
            pszValue[0] = L'\0';
        }
        return FALSE;
    }
    
    // Move past section header to next line
    pszSectionStart = wcschr(pszSectionStart, L'\n');
    if (!pszSectionStart) {
        if (pszDefault) {
            wcsncpy(pszValue, pszDefault, cchValue);
            pszValue[cchValue - 1] = L'\0';
        } else {
            pszValue[0] = L'\0';
        }
        return FALSE;
    }
    pszSectionStart++;
    
    // Find key=value
    const WCHAR* pszLine = pszSectionStart;
    while (pszLine && *pszLine) {
        // Check if we hit another section
        if (*pszLine == L'[') break;
        
        // Skip whitespace
        while (*pszLine == L' ' || *pszLine == L'\t') pszLine++;
        
        // Skip comments and empty lines
        if (*pszLine == L';' || *pszLine == L'#' || *pszLine == L'\r' || *pszLine == L'\n') {
            pszLine = wcschr(pszLine, L'\n');
            if (pszLine) pszLine++;
            continue;
        }
        
        // Check if this line starts with our key
        size_t keyLen = wcslen(pszKey);
        if (wcsncmp(pszLine, pszKey, keyLen) == 0) {
            pszLine += keyLen;
            // Skip whitespace and =
            while (*pszLine == L' ' || *pszLine == L'\t') pszLine++;
            if (*pszLine == L'=') {
                pszLine++;
                while (*pszLine == L' ' || *pszLine == L'\t') pszLine++;
                
                // Copy value until end of line or inline comment.
                // Inline comment: ';' is a comment delimiter only when preceded by
                // whitespace (e.g. "Value   ; comment").  A bare ';' inside a value
                // (e.g. in a JScript command) is kept as-is.
                DWORD i = 0;
                while (i < cchValue - 1 && *pszLine && *pszLine != L'\r' && *pszLine != L'\n') {
                    if (*pszLine == L';' && i > 0 && (pszValue[i-1] == L' ' || pszValue[i-1] == L'\t'))
                        break;
                    pszValue[i++] = *pszLine++;
                }
                pszValue[i] = L'\0';
                
                // Trim trailing whitespace
                while (i > 0 && (pszValue[i-1] == L' ' || pszValue[i-1] == L'\t')) {
                    pszValue[--i] = L'\0';
                }
                
                return TRUE;
            }
        }
        
        // Move to next line
        pszLine = wcschr(pszLine, L'\n');
        if (pszLine) pszLine++;
    }
    
    if (pszDefault) {
        wcsncpy(pszValue, pszDefault, cchValue);
        pszValue[cchValue - 1] = L'\0';
    } else {
        pszValue[0] = L'\0';
    }
    return FALSE;
}

//============================================================================
// ReadINIIntFromData - Read integer value from INI data buffer
//============================================================================
static int ReadINIIntFromData(const WCHAR* pszData, LPCWSTR pszSection, LPCWSTR pszKey, int nDefault)
{
    WCHAR szValue[32];
    if (ReadINIValueFromData(pszData, pszSection, pszKey, szValue, 32, NULL)) {
        return _wtoi(szValue);
    }
    return nDefault;
}

//============================================================================
// ReadINIValue - Read value from main INI cache
//============================================================================
BOOL ReadINIValue(LPCWSTR pszIniPath, LPCWSTR pszSection, LPCWSTR pszKey, LPWSTR pszValue, DWORD cchValue, LPCWSTR pszDefault)
{
    (void)pszIniPath;

    if (!EnsureIniCacheLoaded()) {
        if (pszDefault) {
            wcsncpy(pszValue, pszDefault, cchValue);
            pszValue[cchValue - 1] = L'\0';
        } else {
            pszValue[0] = L'\0';
        }
        return FALSE;
    }
    
    return ReadINIValueFromData(g_IniCache.data.c_str(), pszSection, pszKey, pszValue, cchValue, pszDefault);
}

int ReadINIInt(LPCWSTR pszIniPath, LPCWSTR pszSection, LPCWSTR pszKey, int nDefault)
{
    WCHAR szValue[32];
    if (ReadINIValue(pszIniPath, pszSection, pszKey, szValue, 32, NULL)) {
        return _wtoi(szValue);
    }
    return nDefault;
}

//============================================================================
// WriteINIValue - Write value to INI file (works with UNC paths)
//============================================================================
BOOL WriteINIValue(LPCWSTR pszIniPath, LPCWSTR pszSection, LPCWSTR pszKey, LPCWSTR pszValue)
{
    (void)pszIniPath;

    if (!EnsureIniCacheLoaded()) {
        return FALSE;
    }
    
    std::wstring& wideData = g_IniCache.data;
    
    // Build section header
    WCHAR szSectionHeader[256];
    _snwprintf(szSectionHeader, 256, L"[%s]", pszSection);
    
    // Find or create section
    size_t sectionPos = wideData.find(szSectionHeader);
    std::wstring result;
    
    if (sectionPos == std::wstring::npos) {
        // Section doesn't exist - add it at the end
        if (!wideData.empty() && wideData[wideData.length() - 1] != L'\n') {
            wideData += L"\r\n";
        }
        wideData += szSectionHeader;
        wideData += L"\r\n";
        AppendKeyValueLine(wideData, pszKey, pszValue);
        g_IniCache.dirty = TRUE;
        return TRUE;
    }
    
    // Section exists - find the key or insert it
    size_t lineStart = sectionPos + wcslen(szSectionHeader);
    
    // Skip to next line after section header
    size_t nextLine = wideData.find(L'\n', lineStart);
    if (nextLine != std::wstring::npos) {
        lineStart = nextLine + 1;
    }
    
    // Look for the key in this section
    size_t keyLen = wcslen(pszKey);
    bool keyFound = false;
    size_t searchPos = lineStart;
    
    while (searchPos < wideData.length()) {
        // Check if we hit another section
        if (wideData[searchPos] == L'[') break;
        
        // Check if this line starts with our key
        if (wideData.compare(searchPos, keyLen, pszKey) == 0) {
            // Skip whitespace after key
            size_t afterKey = searchPos + keyLen;
            while (afterKey < wideData.length() && (wideData[afterKey] == L' ' || wideData[afterKey] == L'\t')) {
                afterKey++;
            }
            
            if (afterKey < wideData.length() && wideData[afterKey] == L'=') {
                // Found the key - replace the value
                size_t lineEnd = wideData.find(L'\n', searchPos);
                if (lineEnd == std::wstring::npos) lineEnd = wideData.length();
                
                result = wideData.substr(0, searchPos);
                result += pszKey;
                result += L"=";
                result += pszValue;
                if (lineEnd < wideData.length()) {
                    result += wideData.substr(lineEnd);
                } else {
                    result += L"\r\n";
                }
                keyFound = true;
                break;
            }
        }
        
        // Move to next line
        size_t nextLinePos = wideData.find(L'\n', searchPos);
        if (nextLinePos == std::wstring::npos) break;
        searchPos = nextLinePos + 1;
    }
    
    if (keyFound) {
        wideData = result;
        g_IniCache.dirty = TRUE;
        return TRUE;
    }
    
    // Key not found in section - add it after section header
    result = wideData.substr(0, lineStart);
    AppendKeyValueLine(result, pszKey, pszValue);
    result += wideData.substr(lineStart);
    wideData = result;
    g_IniCache.dirty = TRUE;
    return TRUE;
}

//============================================================================
// EnsureIniCacheLoaded - Load INI file into cache if needed
//============================================================================
BOOL EnsureIniCacheLoaded()
{
    if (g_IniCache.loaded) {
        return TRUE;
    }
    
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    std::string existingData;
    HANDLE hFile = CreateFile(szIniPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    
    if (hFile != INVALID_HANDLE_VALUE) {
        DWORD dwSize = GetFileSize(hFile, NULL);
        if (dwSize > 0 && dwSize != INVALID_FILE_SIZE) {
            char* pszFileData = (char*)malloc(dwSize + 1);
            if (pszFileData) {
                DWORD dwRead;
                if (ReadFile(hFile, pszFileData, dwSize, &dwRead, NULL)) {
                    pszFileData[dwRead] = '\0';
                    existingData.assign(pszFileData, dwRead);
                }
                free(pszFileData);
            }
        }
        CloseHandle(hFile);
    }
    
    g_IniCache.data.clear();
    if (existingData.empty()) {
        g_IniCache.loaded = TRUE;
        g_IniCache.dirty = FALSE;
        return TRUE;
    }
    
    int cchWide = MultiByteToWideChar(CP_UTF8, 0, existingData.c_str(), -1, NULL, 0);
    if (cchWide <= 0) {
        return FALSE;
    }
    
    WCHAR* pszWideData = (WCHAR*)malloc(cchWide * sizeof(WCHAR));
    if (!pszWideData) {
        return FALSE;
    }
    
    int nWideWritten = MultiByteToWideChar(CP_UTF8, 0, existingData.c_str(), -1, pszWideData, cchWide);
    if (nWideWritten <= 0) {
        free(pszWideData);
        return FALSE;
    }
    
    // Strip UTF-8 BOM if present (EF BB BF -> UTF-16 0xFEFF)
    if (pszWideData[0] == 0xFEFF) {
        g_IniCache.data = pszWideData + 1;
    } else {
        g_IniCache.data = pszWideData;
    }
    free(pszWideData);
    
    g_IniCache.loaded = TRUE;
    g_IniCache.dirty = FALSE;
    return TRUE;
}

//============================================================================
// LoadINIFileToBuffer - Read an arbitrary INI file into a wide string buffer
// Returns TRUE on success; on failure outData is left empty.
//============================================================================
static BOOL LoadINIFileToBuffer(LPCWSTR pszFilePath, std::wstring& outData)
{
    outData.clear();

    HANDLE hFile = CreateFile(pszFilePath, GENERIC_READ, FILE_SHARE_READ,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return FALSE;

    DWORD dwSize = GetFileSize(hFile, NULL);
    if (dwSize == 0 || dwSize == INVALID_FILE_SIZE) {
        CloseHandle(hFile);
        return (dwSize == 0) ? TRUE : FALSE;  // empty file is OK
    }

    char* pszRaw = (char*)malloc(dwSize + 1);
    if (!pszRaw) { CloseHandle(hFile); return FALSE; }

    DWORD dwRead;
    BOOL bOK = ReadFile(hFile, pszRaw, dwSize, &dwRead, NULL);
    CloseHandle(hFile);
    if (!bOK || dwRead == 0) { free(pszRaw); return FALSE; }
    pszRaw[dwRead] = '\0';

    int cchWide = MultiByteToWideChar(CP_UTF8, 0, pszRaw, -1, NULL, 0);
    if (cchWide <= 0) { free(pszRaw); return FALSE; }

    WCHAR* pszWide = (WCHAR*)malloc(cchWide * sizeof(WCHAR));
    if (!pszWide) { free(pszRaw); return FALSE; }

    MultiByteToWideChar(CP_UTF8, 0, pszRaw, -1, pszWide, cchWide);
    free(pszRaw);

    // Strip UTF-8 BOM if present (0xFEFF)
    if (pszWide[0] == 0xFEFF)
        outData = pszWide + 1;
    else
        outData = pszWide;
    free(pszWide);
    return TRUE;
}

//============================================================================
// FlushIniCache - Write cached INI to disk if dirty
//============================================================================
BOOL FlushIniCache()
{
    if (!g_IniCache.loaded || !g_IniCache.dirty) {
        return TRUE;
    }
    
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    int cbUTF8 = WideCharToMultiByte(CP_UTF8, 0, g_IniCache.data.c_str(), -1, NULL, 0, NULL, NULL);
    if (cbUTF8 <= 0) {
        return FALSE;
    }
    
    char* pszUTF8 = (char*)malloc(cbUTF8);
    if (!pszUTF8) {
        return FALSE;
    }
    
    int nUTF8Written = WideCharToMultiByte(CP_UTF8, 0, g_IniCache.data.c_str(), -1, pszUTF8, cbUTF8, NULL, NULL);
    if (nUTF8Written <= 0) {
        free(pszUTF8);
        return FALSE;
    }
    
    BOOL success = WriteFileSafely(szIniPath, pszUTF8, (DWORD)strlen(pszUTF8));
    free(pszUTF8);
    
    if (success) {
        g_IniCache.dirty = FALSE;
    }
    
    return success;
}

//============================================================================
// ReplaceINISection - Replace or append a section with new content
//============================================================================
BOOL ReplaceINISection(LPCWSTR pszIniPath, LPCWSTR pszSection, const std::wstring& sectionContent)
{
    (void)pszIniPath;

    if (!EnsureIniCacheLoaded()) {
        return FALSE;
    }
    
    std::wstring& wideData = g_IniCache.data;
    
    WCHAR szSectionHeader[256];
    _snwprintf(szSectionHeader, 256, L"[%s]", pszSection);
    
    size_t sectionPos = wideData.find(szSectionHeader);
    bool removed = false;
    if (sectionPos != std::wstring::npos) {
        size_t nextSectionPos = wideData.find(L"\n[", sectionPos + wcslen(szSectionHeader));
        if (nextSectionPos != std::wstring::npos) {
            wideData.erase(sectionPos, nextSectionPos - sectionPos + 1);
        } else {
            wideData.erase(sectionPos);
        }
        removed = true;
    }

    if (sectionContent.empty()) {
        if (removed) {
            g_IniCache.dirty = TRUE;
        }
        return TRUE;
    }
    
    if (!wideData.empty() && wideData[wideData.length() - 1] != L'\n') {
        wideData += L"\r\n";
    }
    wideData += sectionContent;
    g_IniCache.dirty = TRUE;
    
    return TRUE;
}

//============================================================================
// AppendKeyValueLine - Append key=value\r\n to section string
//============================================================================
void AppendKeyValueLine(std::wstring& section, LPCWSTR pszKey, LPCWSTR pszValue)
{
    section += pszKey;
    section += L"=";
    section += pszValue;
    section += L"\r\n";
}

//============================================================================
// AppendIndexedLine - Append PrefixN=value\r\n (N is 1-based)
//============================================================================
void AppendIndexedLine(std::wstring& section, LPCWSTR pszKeyPrefix, int index, LPCWSTR pszValue)
{
    WCHAR szKey[64];
    WCHAR szNum[16];
    wcscpy(szKey, pszKeyPrefix);
    _itow(index, szNum, 10);
    wcscat(szKey, szNum);
    AppendKeyValueLine(section, szKey, pszValue);
}

//============================================================================
// BuildHistorySection - Build [Section] with Count and Item1..ItemN
//============================================================================
void BuildHistorySection(std::wstring& section, LPCWSTR pszSectionName, const WCHAR history[][MAX_SEARCH_TEXT], int count)
{
    WCHAR szCount[16];
    _itow(count, szCount, 10);
    
    section = L"[";
    section += pszSectionName;
    section += L"]\r\n";
    AppendKeyValueLine(section, L"Count", szCount);
    
    for (int i = 0; i < count; i++) {
        AppendIndexedLine(section, L"Item", i + 1, history[i]);
    }
}

//============================================================================
// LoadHistoryList - Load Item1..ItemN history list from INI
//============================================================================
int LoadHistoryList(LPCWSTR pszSection, WCHAR history[][MAX_SEARCH_TEXT], int maxCount)
{
    (void)maxCount;

    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    int count = ReadINIInt(szIniPath, pszSection, L"Count", 0);
    if (count > maxCount) {
        count = maxCount;
    }
    
    for (int i = 0; i < count; i++) {
        WCHAR szKey[32];
        WCHAR szNum[16];
        wcscpy(szKey, L"Item");
        _itow(i + 1, szNum, 10);
        wcscat(szKey, szNum);
        ReadINIValue(szIniPath, pszSection, szKey, history[i], MAX_SEARCH_TEXT, L"");
    }
    
    return count;
}

//============================================================================
// FileNew - Create new document
//============================================================================
// Returns: FALSE if the user kept the current document
BOOL FileNew()
{
    // Check for unsaved changes
    if (!PromptSaveChanges()) {
        return FALSE;
    }

    // Clear editor (block EN_CHANGE notifications)
    ClearSelectionMark();  // the mark belonged to the replaced text
    g_bSettingText = TRUE;
    SetWindowText(g_hWndEdit, L"");
    g_bSettingText = FALSE;
    // RichEdit resets zoom on WM_SETTEXT; restore the user's zoom level
    if (g_nZoomPercent != 100)
        SendMessage(g_hWndEdit, EM_SETZOOM, (WPARAM)g_nZoomPercent, (LPARAM)100);
    g_bLineIndexDirty = true;  // cleared document; EN_CHANGE was suppressed
    
    // Reset state
    g_szFileName[0] = L'\0';
    g_szFileTitle[0] = L'\0';
    g_bModified = FALSE;
    SetDocumentEncoding(CP_UTF8);
    g_LineEnding = LINE_ENDING_CRLF;
    wcscpy(g_szCurrentFileExtension, L"txt");  // Reset to txt for new file

    ClearBookmarks();
    g_szBookmarkSectionKey[0] = L'\0';
    g_nLastTextLen = 0;
    
    // Clear read-only mode on new file
    g_bReadOnly = FALSE;
    SendMessage(g_hWndEdit, EM_SETREADONLY, FALSE, 0);
    
    // Rebuild template and File→New menus to reflect new file type
    if (g_hWndMain) {
        BuildTemplateMenu(g_hWndMain);
        BuildFileNewMenu(g_hWndMain);
    }
    
    UpdateTitle();
    UpdateStatusBar();
    SetFocus(g_hWndEdit);
    return TRUE;
}

//============================================================================
// FileNewOfType - Create an empty document of a file type (File→New)
// Its templates and its extension for saving are ready at once.
//============================================================================
void FileNewOfType(int nType)
{
    if (nType < 0 || nType >= g_nDocTypes || !FileNew()) return;
    LPCWSTR p = g_DocTypes[nType].szExtensions;
    NextName(p, g_szCurrentFileExtension, MAX_TEMPLATE_FILEEXT);  // the first is the default
    BuildTemplateMenu(g_hWndMain);
}

//============================================================================
// IsExtensionInList - Check if extension exists in semicolon-separated list
//============================================================================
BOOL IsExtensionInList(const WCHAR *szExt, const WCHAR *szList)
{
    if (!szExt || !szList || szExt[0] == L'\0' || szList[0] == L'\0') {
        return FALSE;
    }
    
    // Manual tokeniser (no wcstok — matches LoadFilters portability fix)
    const WCHAR *p = szList;
    while (*p) {
        const WCHAR *pStart = p;
        while (*p && *p != L';') p++;
        size_t len = p - pStart;
        if (len > 0 && len == wcslen(szExt)) {
            if (_wcsnicmp(pStart, szExt, len) == 0) {
                return TRUE;
            }
        }
        if (*p == L';') p++;
    }
    
    return FALSE;
}

//============================================================================
// BuildFileDialogFilter - Filter for the Open and Save As dialogs, from g_DocTypes
// Format: "Markdown Files (*.md;*.markdown)\0*.md;*.markdown\0...All Files (*.*)\0*.*\0\0"
// bIncludeAllSupported: TRUE = start with "All Supported Types" (for Open). For
// Save As the type at index t of g_DocTypes is then entry t + 1, All Files the last.
//============================================================================
std::wstring BuildFileDialogFilter(BOOL bIncludeAllSupported)
{
    std::wstring filter, allPatterns;
    WCHAR szLabel[256], szFormat[64];
    LoadStringResource(IDS_TYPE_FILES, szFormat, 64);
    for (int t = 0; t < g_nDocTypes; t++) {
        // "md;markdown" becomes "*.md;*.markdown"
        std::wstring pattern;
        WCHAR szExt[MAX_TEMPLATE_FILEEXT];
        for (LPCWSTR p = g_DocTypes[t].szExtensions; NextName(p, szExt, MAX_TEMPLATE_FILEEXT); ) {
            pattern += (pattern.empty() ? L"*." : L";*.");
            pattern += szExt;
        }
        if (g_DocTypes[t].bBuiltIn && wcscmp(g_DocTypes[t].szName, L"Text") == 0) {
            LoadStringResource(IDS_TEXT_FILES, szLabel, 256);  // the established translation
        } else {
            _snwprintf(szLabel, 256, szFormat, g_DocTypes[t].szDisplayName);
            szLabel[255] = L'\0';
        }
        filter += std::wstring(szLabel) + L" (" + pattern + L")" + L'\0' + pattern + L'\0';
        if (!allPatterns.empty()) allPatterns += L';';
        allPatterns += pattern;
    }
    if (bIncludeAllSupported) {
        LoadStringResource(IDS_ALL_SUPPORTED_TYPES, szLabel, 256);
        filter = std::wstring(szLabel) + L" (" + allPatterns + L")" + L'\0' + allPatterns + L'\0' + filter;
    }
    LoadStringResource(IDS_FILE_FILTER_ALL, szLabel, 256);
    return filter + szLabel + L'\0' + L"*.*" + L'\0';  // c_str() adds the final terminator
}

//============================================================================
// GetFirstExistingAncestor - Walk up pszPath until a directory that exists
// is found; write it to pszDir.  Falls back to Documents if none found.
//============================================================================
static void GetFirstExistingAncestor(LPCWSTR pszPath, LPWSTR pszDir, DWORD cchDir)
{
    WCHAR szWork[EXTENDED_PATH_MAX];
    wcsncpy_s(szWork, EXTENDED_PATH_MAX, pszPath, _TRUNCATE);

    while (szWork[0] != L'\0') {
        DWORD dw = GetFileAttributes(szWork);
        if (dw != INVALID_FILE_ATTRIBUTES && (dw & FILE_ATTRIBUTE_DIRECTORY)) {
            wcsncpy_s(pszDir, cchDir, szWork, _TRUNCATE);
            return;
        }
        if (!PathRemoveFileSpec(szWork) || szWork[0] == L'\0')
            break;
    }
    GetDocumentsPath(pszDir, cchDir);
}

//============================================================================
// ShowPathNotFound - Warn the user that the typed path could not be found
//============================================================================
static void ShowPathNotFound(HWND hwndOwner, LPCWSTR pszPath)
{
    WCHAR szTitle[64], szFmt[128], szMsg[EXTENDED_PATH_MAX + 128];
    LoadStringResource(IDS_OPENLOCATION_TITLE, szTitle, 64);
    LoadStringResource(IDS_OPENLOCATION_NOTFOUND, szFmt, 128);
    wcsncpy_s(szMsg, _countof(szMsg), szFmt, _TRUNCATE);
    wcsncat_s(szMsg, _countof(szMsg), L"\n", _TRUNCATE);
    wcsncat_s(szMsg, _countof(szMsg), pszPath, _TRUNCATE);
    MessageBox(hwndOwner, szMsg, szTitle, MB_ICONWARNING | MB_OK);
}

//============================================================================
// ShowOpenDialogAt - Show the Open File dialog with a preset directory/file.
// pszInitialDir: directory to start in (NULL = Documents).
// pszPresetFile: text to place in the File name field (NULL = empty).
// Does NOT call PromptSaveChanges – caller is responsible.
// Returns TRUE if the user picked a file (file is loaded); FALSE on cancel.
//============================================================================
static BOOL ShowOpenDialogAt(LPCWSTR pszInitialDir, LPCWSTR pszPresetFile)
{
    WCHAR szDir[EXTENDED_PATH_MAX];
    if (pszInitialDir && pszInitialDir[0])
        wcsncpy_s(szDir, EXTENDED_PATH_MAX, pszInitialDir, _TRUNCATE);
    else
        GetDocumentsPath(szDir, EXTENDED_PATH_MAX);

    // Canonicalize szDir to an absolute path so SHCreateItemFromParsingName
    // receives a rooted path even when the caller supplies a relative one
    // (e.g. "." or "..\dir" from a command-line invocation).
    // GetFullPathNameW resolves "." / ".." against the process CWD without
    // adding a \\?\ prefix, so the result is always accepted by shell APIs.
    // The EXTENDED_PATH_MAX buffer is safe for long-path-aware sessions.
    {
        WCHAR szAbs[EXTENDED_PATH_MAX];
        if (GetFullPathNameW(szDir, EXTENDED_PATH_MAX, szAbs, NULL) > 0)
            wcsncpy_s(szDir, EXTENDED_PATH_MAX, szAbs, _TRUNCATE);
    }

    // Build the file-type filter string (OFN-style, double-null terminated).
    // Kept alive until after SetFileTypes so the COMDLG_FILTERSPEC pointers
    // remain valid for the duration of the SetFileTypes call.
    std::wstring filter = BuildFileDialogFilter(TRUE);
    const WCHAR* szFilter = filter.c_str();

    // Use IFileOpenDialog (Vista+) whose SetFolder() reliably sets the initial
    // folder, unlike GetOpenFileName's lpstrInitialDir which Windows may
    // override with its persistent per-application directory memory.
    IFileOpenDialog *pfd = NULL;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog_, NULL,
                                  CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd));
    if (SUCCEEDED(hr))
    {
        // Convert OFN null-delimited filter string to COMDLG_FILTERSPEC array.
        COMDLG_FILTERSPEC aSpecs[MAX_DOC_TYPES + 2];  // + All Supported Types and All Files
        int nSpecs = 0;
        for (const WCHAR *p = szFilter;
             p[0] != L'\0' && nSpecs < MAX_DOC_TYPES + 2;
             p += wcslen(p) + 1)
        {
            aSpecs[nSpecs].pszName = p;
            p += wcslen(p) + 1;
            if (p[0] == L'\0') break;
            aSpecs[nSpecs].pszSpec = p;
            nSpecs++;
        }
        if (nSpecs > 0)
            pfd->SetFileTypes(nSpecs, aSpecs);
        pfd->SetFileTypeIndex(1);

        // SetFolder() forces the dialog to open in szDir regardless of any
        // previously remembered directory.
        IShellItem *psiFolder = NULL;
        if (SUCCEEDED(SHCreateItemFromParsingName(szDir, NULL,
                                                  IID_PPV_ARGS(&psiFolder))))
        {
            pfd->SetFolder(psiFolder);
            psiFolder->Release();
        }

        // Pre-fill the filename field with the full original path. Unlike
        // GetOpenFileName (where a path in lpstrFile forces navigation),
        // SetFileName is purely cosmetic — SetFolder still controls where the
        // dialog opens. The full path in the edit box lets the user press OK
        // once the target location becomes available (e.g. after unlocking a
        // protected folder), and the dialog will resolve it as an absolute path
        // regardless of the current folder shown in the tree.
        if (pszPresetFile && pszPresetFile[0])
            pfd->SetFileName(pszPresetFile);

        DWORD dwFlags = 0;
        pfd->GetOptions(&dwFlags);
        pfd->SetOptions(dwFlags | FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST);

        hr = pfd->Show(g_hWndMain);
        if (SUCCEEDED(hr))
        {
            IShellItem *psiResult = NULL;
            hr = pfd->GetResult(&psiResult);
            if (SUCCEEDED(hr))
            {
                LPWSTR pszPath = NULL;
                if (SUCCEEDED(psiResult->GetDisplayName(SIGDN_FILESYSPATH,
                                                        &pszPath)))
                {
                    LoadTextFile(pszPath);
                    SetFocus(g_hWndEdit);
                    CoTaskMemFree(pszPath);
                }
                psiResult->Release();
            }
        }
        pfd->Release();
        return SUCCEEDED(hr);
    }

    // Fallback: GetOpenFileName for systems where IFileOpenDialog is
    // unavailable or CoCreateInstance fails.
    OPENFILENAME ofn = {};
    WCHAR szFile[EXTENDED_PATH_MAX] = L"";
    if (pszPresetFile && pszPresetFile[0])
    {
        LPCWSTR pszName = PathFindFileNameW(pszPresetFile);
        wcsncpy_s(szFile, EXTENDED_PATH_MAX,
                  (pszName && pszName[0]) ? pszName : pszPresetFile, _TRUNCATE);
    }
    ofn.lStructSize     = sizeof(OPENFILENAME);
    ofn.hwndOwner       = g_hWndMain;
    ofn.lpstrFile       = szFile;
    ofn.nMaxFile        = EXTENDED_PATH_MAX;
    ofn.lpstrFilter     = szFilter;
    ofn.nFilterIndex    = 1;
    ofn.lpstrInitialDir = szDir;
    ofn.Flags           = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
    if (GetOpenFileName(&ofn))
    {
        LoadTextFile(szFile);
        SetFocus(g_hWndEdit);
        return TRUE;
    }
    return FALSE;
}

//============================================================================
// OpenUserPath - Resolve a user-typed path: open file directly, preset the
// Open dialog to a folder, or show an error and offer the dialog for a path
// that does not exist.  Prompts to save unsaved changes first.
//============================================================================
void OpenUserPath(LPCWSTR pszPath)
{
    if (!pszPath || !pszPath[0]) return;
    if (!PromptSaveChanges()) return;

    DWORD dw = GetFileAttributes(pszPath);
    if (dw == INVALID_FILE_ATTRIBUTES) {
        // Path does not exist: warn, then let the user correct it in the dialog
        ShowPathNotFound(g_hWndMain, pszPath);
        WCHAR szParent[EXTENDED_PATH_MAX];
        GetFirstExistingAncestor(pszPath, szParent, EXTENDED_PATH_MAX);
        ShowOpenDialogAt(szParent, pszPath);
    } else if (dw & FILE_ATTRIBUTE_DIRECTORY) {
        // It's a folder: open the dialog preset to it
        ShowOpenDialogAt(pszPath, NULL);
    } else {
        // It's an existing file: open it directly
        LoadTextFile(pszPath);
    }
}

//============================================================================
// FileOpen - Show Open File dialog and load selected file
//============================================================================
void FileOpen()
{
    if (!PromptSaveChanges()) return;
    ShowOpenDialogAt(NULL, NULL);
}

//============================================================================
// FileReload - Reload the current document from disk, discarding unsaved
// changes. For a normal file this re-reads g_szFileName. For a resumed
// document (g_bIsResumedFile) it re-reads the resume temp file itself
// (g_szResumeFilePath), not the original location — reload on a resumed
// document means "discard edits made since recovery, revert to the
// recovered/crash-time snapshot", not "abandon the recovery entirely".
// Caret position is restored using the same context-based relocation the
// bookmark system already uses, so it survives content shifting on disk.
//============================================================================
void FileReload()
{
    BOOL bCanReload = (g_szFileName[0] != L'\0') || g_bIsResumedFile;
    if (!bCanReload) return;  // defensive; menu/accelerator already gate this

    // Prompt whenever there are unsaved edits OR the document is resumed —
    // a resumed document can have g_bModified==FALSE (autosave can clear it
    // while intentionally leaving g_bIsResumedFile set), but the temp file
    // being reloaded may still be stale relative to what's on screen, so the
    // resumed case always warns regardless of the modified flag.
    if (g_bModified || g_bIsResumedFile) {
        WCHAR szMsg[512], szTitle[64];
        LoadStringResource(IDS_CONFIRM, szTitle, 64);
        LoadStringResource(g_bIsResumedFile ? IDS_RELOAD_CONFIRM_RESUMED
                                             : IDS_RELOAD_CONFIRM_NORMAL,
                            szMsg, 512);
        if (MessageBox(g_hWndMain, szMsg, szTitle,
                       MB_YESNO | MB_ICONWARNING) != IDYES) {
            return;
        }
    }

    // Capture the caret's line start + column offset (not the raw caret
    // position) — GetLineContextFromCharPos and the bookmark-matching
    // functions all anchor on line starts, matching how ToggleBookmark works.
    CHARRANGE crBefore = RE_GetSel(g_hWndEdit);
    LONG oldLineIndex = (LONG)SendMessage(g_hWndEdit, EM_EXLINEFROMCHAR, 0, crBefore.cpMin);
    LONG oldLineStart = (LONG)SendMessage(g_hWndEdit, EM_LINEINDEX, oldLineIndex, 0);
    LONG oldColumn = crBefore.cpMin - oldLineStart;
    WCHAR szContext[BOOKMARK_CONTEXT_LEN];
    GetLineContextFromCharPos(oldLineStart, szContext, BOOKMARK_CONTEXT_LEN);

    // Persist any bookmarks toggled this session before LoadTextFile's
    // internal LoadBookmarksForCurrentFile() clears/reloads them.
    SaveBookmarksForCurrentFile();

    BOOL bWasResumed = g_bIsResumedFile;
    WCHAR szTargetPath[EXTENDED_PATH_MAX];
    WCHAR szSavedFileName[EXTENDED_PATH_MAX];
    WCHAR szSavedFileTitle[MAX_PATH];
    WCHAR szSavedResumeFilePath[EXTENDED_PATH_MAX];
    WCHAR szSavedOriginalFilePath[EXTENDED_PATH_MAX];

    if (bWasResumed) {
        if (g_szResumeFilePath[0] == L'\0') {
            // Pre-existing gap: a cancelled shutdown can leave g_bIsResumedFile
            // true with an empty resume path. Nothing valid to reload from.
            WCHAR szMsg[256], szTitle[64];
            LoadStringResource(IDS_ERROR, szTitle, 64);
            LoadStringResource(IDS_RELOAD_NO_RESUME_FILE, szMsg, 256);
            MessageBox(g_hWndMain, szMsg, szTitle, MB_OK | MB_ICONWARNING);
            return;
        }
        // Reload from the resume temp file itself, not the original location.
        // Preserve the display name / resume-state globals across LoadTextFile,
        // which would otherwise overwrite them with the temp file's own path.
        wcscpy_s(szTargetPath, EXTENDED_PATH_MAX, g_szResumeFilePath);
        wcscpy_s(szSavedFileName, EXTENDED_PATH_MAX, g_szFileName);
        wcscpy_s(szSavedFileTitle, MAX_PATH, g_szFileTitle);
        wcscpy_s(szSavedResumeFilePath, EXTENDED_PATH_MAX, g_szResumeFilePath);
        wcscpy_s(szSavedOriginalFilePath, EXTENDED_PATH_MAX, g_szOriginalFilePath);
    } else {
        wcscpy_s(szTargetPath, EXTENDED_PATH_MAX, g_szFileName);
    }

    UINT uSavedEncoding = g_uEncoding;
    if (LoadTextFile(szTargetPath, FALSE)) {
        if (bWasResumed) {
            SetDocumentEncoding(uSavedEncoding);  // the recovery file is always UTF-8
            wcscpy_s(g_szFileName, EXTENDED_PATH_MAX, szSavedFileName);
            wcscpy_s(g_szFileTitle, MAX_PATH, szSavedFileTitle);
            wcscpy_s(g_szResumeFilePath, EXTENDED_PATH_MAX, szSavedResumeFilePath);
            wcscpy_s(g_szOriginalFilePath, EXTENDED_PATH_MAX, szSavedOriginalFilePath);
            g_bIsResumedFile = TRUE;
            g_bModified = TRUE;  // still an unsaved recovered document
            // Extension was already correctly derived from the resume file's
            // own name inside LoadTextFile; only recompute it from the real
            // original name when one is known, otherwise leave it alone (an
            // untitled resumed document has no original name to derive from).
            if (szSavedFileName[0] != L'\0') {
                UpdateFileExtension(szSavedFileName);
            }
            // g_szFileName is correct again now — re-read bookmarks for it,
            // since LoadTextFile's internal load happened under the temp path.
            LoadBookmarksForCurrentFile();
            UpdateTitle();
            UpdateStatusBar();
        }

        // Relocate the caret using the same fallback chain bookmarks use.
        LONG newLineStart = oldLineStart;
        if (!BookmarkContextMatchesAt(oldLineStart, szContext)) {
            LONG found = FindContextNearPos(oldLineStart, szContext, 8192);
            if (found < 0) found = FindContextInDocument(szContext);
            if (found >= 0) {
                newLineStart = found;
            } else {
                int newLen = GetWindowTextLength(g_hWndEdit);
                if (newLineStart > newLen) newLineStart = newLen;
            }
        }
        LONG newLineLength = (LONG)SendMessage(g_hWndEdit, EM_LINELENGTH, newLineStart, 0);
        LONG clampedColumn = (oldColumn < newLineLength) ? oldColumn : newLineLength;
        LONG finalPos = newLineStart + clampedColumn;
        RE_SetSel(g_hWndEdit, finalPos, finalPos);
        SendMessage(g_hWndEdit, EM_SCROLLCARET, 0, 0);
        SetFocus(g_hWndEdit);

        WCHAR szFlash[64];
        LoadStringResource(IDS_RELOADED_FLASH, szFlash, 64);
        FlashStatusBarMessage(szFlash, 1000);
    }
}

//============================================================================
// FileSave - Save current file (or show Save As if no filename)
//============================================================================
BOOL FileSave()
{
    if (g_bSaveInProgress) {
        return FALSE; // avoid reentrant save attempts
    }
    g_bSaveInProgress = TRUE;

    // If this is a resumed untitled file, force "Save As" dialog
    if (g_bIsResumedFile && g_szOriginalFilePath[0] == L'\0') {
        g_bSaveInProgress = FALSE;  // FileSaveAs owns the guard for its own execution
        return FileSaveAs();
    }
    
    // If this is a resumed saved file, ask user where to save
    if (g_bIsResumedFile && g_szOriginalFilePath[0] != L'\0') {
        WCHAR szPrompt[768];
        FormatResWithPath(IDS_RESUME_SAVE_PROMPT, g_szOriginalFilePath, szPrompt, 768);
        
        int result = MessageBox(g_hWndMain, szPrompt, L"RichEditor",
                               MB_YESNOCANCEL | MB_ICONQUESTION);
        
        if (result == IDCANCEL) {
            g_bSaveInProgress = FALSE;
            return FALSE;
        } else if (result == IDNO) {
            g_bSaveInProgress = FALSE;
            return FileSaveAs();  // User wants to choose new location
        } else {
            // IDYES - save to original location
            wcscpy(g_szFileName, g_szOriginalFilePath);
        }
    }
    
    if (g_szFileName[0] == L'\0') {
        g_bSaveInProgress = FALSE;  // FileSaveAs owns the guard for its own execution
        return FileSaveAs();
    }
    
    DWORD dwLastError = 0;
    SaveTextFailure failure = SAVE_TEXT_FAILURE_NONE;
    if (SaveTextFileOrConvert(g_szFileName, &dwLastError, &failure)) {
        g_bSaveInProgress = FALSE;
        return TRUE;
    }

    if ((failure == SAVE_TEXT_FAILURE_CREATE || failure == SAVE_TEXT_FAILURE_WRITE) &&
        dwLastError == ERROR_ACCESS_DENIED) {
        // Suppress the initial access-denied message; we'll prompt to elevate instead
        BOOL bResult = PerformElevatedSave(g_szFileName);
        g_bSaveInProgress = FALSE;
        return bResult;
    }

    ShowSaveTextFailure(failure, dwLastError);
    g_bSaveInProgress = FALSE;
    return FALSE;
}

//============================================================================
// FileSaveAs - Show Save As dialog and save file
//============================================================================
BOOL FileSaveAs()
{
    if (g_bSaveInProgress) {
        return FALSE; // avoid reentrant save attempts
    }
    g_bSaveInProgress = TRUE;

    // Setup file dialog
    OPENFILENAME ofn = {};
    WCHAR szFile[EXTENDED_PATH_MAX] = L"";
    WCHAR szInitialDir[EXTENDED_PATH_MAX];
    
    // Copy current filename if exists
    if (g_szFileName[0]) {
        wcscpy_s(szFile, EXTENDED_PATH_MAX, g_szFileName);
    }
    
    GetDocumentsPath(szInitialDir, EXTENDED_PATH_MAX);
    
    std::wstring filter = BuildFileDialogFilter(FALSE);

    // Determine default filter index and extension
    int nFilterIndex = 1;  // Default to first filter
    WCHAR szDefExt[MAX_TEMPLATE_FILEEXT] = L"txt";
    
    if (g_szFileName[0] == L'\0') {
        // Untitled file - use current file extension from g_szCurrentFileExtension
        // (This is set when creating new file from template, e.g., Markdown document)
        wcscpy(szDefExt, g_szCurrentFileExtension);
    } else {
        // Existing file - extract extension from filename
        ExtractFileExtension(g_szFileName, szDefExt, MAX_TEMPLATE_FILEEXT);
    }
    
    // Preselect the type of the document; an unknown extension gets All Files,
    // the entry after the types, so that the dialog does not change it
    if (szDefExt[0] == L'\0') wcscpy(szDefExt, L"txt");
    int nType = FindDocTypeOfExtension(szDefExt);
    nFilterIndex = (nType >= 0) ? nType + 1 : g_nDocTypes + 1;

    ofn.lStructSize = sizeof(OPENFILENAME);
    ofn.hwndOwner = g_hWndMain;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = EXTENDED_PATH_MAX;
    ofn.lpstrFilter = filter.c_str();
    ofn.nFilterIndex = nFilterIndex;  // Dynamic filter index based on file type
    ofn.lpstrInitialDir = szInitialDir;
    ofn.lpstrDefExt = szDefExt;  // Dynamic default extension based on current file
    // Avoid built-in test creates in protected folders; we handle overwrite/elevation ourselves.
    // Use NOTESTFILECREATE so the common dialog doesn't probe the path and pop
    // the OS "save to Documents" prompt in protected folders; we handle
    // overwrite and elevation ourselves after selection.
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOTESTFILECREATE;
    
    // Show dialog
    if (GetSaveFileName(&ofn)) {
        // Manual overwrite confirmation to avoid common dialog's protected-path prompt
        DWORD dwAttrib = GetFileAttributes(szFile);
        if (dwAttrib != INVALID_FILE_ATTRIBUTES) {
            WCHAR szPrompt[512];
            WCHAR szTitle[64];
            LoadStringResource(IDS_CONFIRM, szTitle, 64);
            _snwprintf(szPrompt, 512, L"%s\n\n%s", szFile, L"File already exists. Replace it?");
            int overwrite = MessageBox(g_hWndMain, szPrompt, szTitle, MB_YESNO | MB_ICONQUESTION);
            if (overwrite != IDYES) {
                g_bSaveInProgress = FALSE;
                return FALSE;
            }
        }

        DWORD dwLastError = 0;
        SaveTextFailure failure = SAVE_TEXT_FAILURE_NONE;
        if (SaveTextFileOrConvert(szFile, &dwLastError, &failure)) {
            SetFocus(g_hWndEdit);
            g_bSaveInProgress = FALSE;
            return TRUE;
        }

        if ((failure == SAVE_TEXT_FAILURE_CREATE || failure == SAVE_TEXT_FAILURE_WRITE) &&
            dwLastError == ERROR_ACCESS_DENIED) {
            // Suppress the initial access-denied message; we'll prompt to elevate instead
            if (PerformElevatedSave(szFile)) {
                SetFocus(g_hWndEdit);
                g_bSaveInProgress = FALSE;
                return TRUE;
            }
            g_bSaveInProgress = FALSE;
            return FALSE;
        }

        ShowSaveTextFailure(failure, dwLastError);
    }

    g_bSaveInProgress = FALSE;

    return FALSE;
}

//============================================================================
// PromptSaveChanges - Ask user to save changes if modified
//============================================================================
BOOL PromptSaveChanges()
{
    // Don't prompt if document is not modified
    if (!g_bModified) {
        return TRUE;
    }
    
    // ALWAYS prompt if document has been modified, even if it's now empty.
    // The user may have cut/deleted all text, and we should ask if they
    // want to save the now-empty document (which would delete the original content).
    
    WCHAR szPrompt[MAX_PATH + 100];
    WCHAR szTemplate[256];
    WCHAR szUntitled[64];
    
    LoadStringResource(IDS_SAVE_CHANGES_PROMPT, szTemplate, 256);
    LoadStringResource(IDS_UNTITLED, szUntitled, 64);
    
    if (g_szFileTitle[0]) {
        _snwprintf(szPrompt, MAX_PATH + 100, szTemplate, g_szFileTitle);
    } else {
        _snwprintf(szPrompt, MAX_PATH + 100, szTemplate, szUntitled);
    }
    
    int result = MessageBox(g_hWndMain, szPrompt, L"RichEditor",
                           MB_YESNOCANCEL | MB_ICONQUESTION);
    
    switch (result) {
        case IDYES:
            return FileSave(); // Save and continue if successful
        case IDNO:
            // User chose to discard changes
            // If this is a resumed file, clean up resume state now
            if (g_bIsResumedFile) {
                DeleteResumeFile(g_szResumeFilePath);
                g_bIsResumedFile = FALSE;
                g_szResumeFilePath[0] = L'\0';
                g_szOriginalFilePath[0] = L'\0';
            }
            // Clear modified flag so the caller does not re-prompt.
            // Do NOT set g_bSaveInProgress here: PromptSaveChanges is called
            // from FileNew/FileOpen/MRU as well as WM_CLOSE, and setting the
            // flag here permanently blocks saves in any session that survives
            // past this call (e.g. user presses No then cancels the Open dialog).
            // WM_CLOSE kills the autosave timer before reaching here, so no
            // stray autosave can fire in the shutdown path.
            g_bModified = FALSE;
            return TRUE; // Don't save, but continue
        case IDCANCEL:
        default:
            return FALSE; // Cancel operation
    }
}

//============================================================================
// EditUndo - Undo last operation
//============================================================================
void EditUndo()
{
    // Clear operation flags when undoing
    g_bLastOperationWasFilter = FALSE;
    g_bLastOperationWasReplace = FALSE;
    SendMessage(g_hWndEdit, EM_UNDO, 0, 0);
    
    // After undo, document may differ from saved file
    // (If autosave ran after an operation, then undo reverts but file still has the change)
    // Mark as modified to ensure save prompt appears
    g_bModified = TRUE;
    UpdateTitle();
}

//============================================================================
// EditRedo - Redo last undone operation
//============================================================================
void EditRedo()
{
    SendMessage(g_hWndEdit, EM_REDO, 0, 0);
    
    // After redo, document state changes
    // Mark as modified to ensure save prompt appears
    g_bModified = TRUE;
    UpdateTitle();
}

//============================================================================
// EditCut - Cut selected text to clipboard
//============================================================================
void EditCut()
{
    // No need to track - RichEdit reports this via EM_GETUNDONAME
    SendMessage(g_hWndEdit, WM_CUT, 0, 0);
}

//============================================================================
// EditCopy - Copy selected text to clipboard
//============================================================================
void EditCopy()
{
    SendMessage(g_hWndEdit, WM_COPY, 0, 0);
}

//============================================================================
// EditPaste - Paste text from clipboard
//============================================================================
void EditPaste()
{
    // No need to track - RichEdit reports this via EM_GETUNDONAME
    
    // Get selection before paste
    CHARRANGE crBefore = RE_GetSel(g_hWndEdit);
    
    // Perform paste
    SendMessage(g_hWndEdit, WM_PASTE, 0, 0);
    
    // If SelectAfterPaste is enabled, select the pasted text
    if (g_bSelectAfterPaste) {
        // Get selection after paste (cursor will be at end of pasted text)
        CHARRANGE crAfter = RE_GetSel(g_hWndEdit);
        
        // Select from start of paste to end
        RE_SetSel(g_hWndEdit, crBefore.cpMin, crAfter.cpMax);
    }
}

//============================================================================
// EditSelectAll - Select all text in editor
//============================================================================
void EditSelectAll()
{
    RE_SetSel(g_hWndEdit, 0, -1);
}

//============================================================================
// EditInsertTimeDate - Insert date/time at cursor (F5 key / menu)
// Now uses configurable DateTimeTemplate setting (Phase 2.10, ToDo #3)
//============================================================================
void EditInsertTimeDate()
{
    // Expand configured template (uses internal variables, e.g., "%shortdate% %shorttime%")
    LONG nCursorOffset = -1;
    LPWSTR pszExpanded = ExpandTemplateVariables(g_szDateTimeTemplate, &nCursorOffset);
    
    if (pszExpanded) {
        // Insert at current cursor position (replaces selection if any)
        SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)pszExpanded);
        free(pszExpanded);
    }
}

//============================================================================
// SetRichEditWordWrap - Set RichEdit wrap width in twips
//============================================================================
void SetRichEditWordWrap(HWND hEdit, LONG widthTwips)
{
    if (!hEdit) return;

    if (g_fRichEditVersion >= 8.0f) {
        // RichEdit 8+ behaves more predictably with NULL HDC (Notepad-like behavior)
        SendMessage(hEdit, EM_SETTARGETDEVICE, 0, (LPARAM)widthTwips);
        return;
    }

    HDC hdc = GetDC(hEdit);
    if (!hdc) return;
    SendMessage(hEdit, EM_SETTARGETDEVICE, (WPARAM)hdc, (LPARAM)widthTwips);
    ReleaseDC(hEdit, hdc);
}

//============================================================================
// GetTwipsForPixels - Convert pixel width to twips (1/1440 inch)
//============================================================================
LONG GetTwipsForPixels(HWND hWnd, int widthPx)
{
    HDC hdc = GetDC(hWnd);
    if (!hdc) return 0;
    int dpiX = GetDeviceCaps(hdc, LOGPIXELSX);
    ReleaseDC(hWnd, hdc);
    return MulDiv(widthPx, 1440, dpiX);
}

//============================================================================
// ApplyWordWrap - Apply current word wrap setting to an edit control
//============================================================================
void ApplyWordWrap(HWND hEdit)
{
    if (!hEdit) return;
    
    LONG_PTR style = GetWindowLongPtr(hEdit, GWL_STYLE);
    
    if (g_bWordWrap) {
        style &= ~(WS_HSCROLL | ES_AUTOHSCROLL);
        SetWindowLongPtr(hEdit, GWL_STYLE, style);
        SetWindowPos(hEdit, NULL, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);

        if (g_fRichEditVersion >= 8.0f) {
            // RichEdit 8+ uses a Notepad-like internal wrap; widthTwips=0 uses window width
            SetRichEditWordWrap(hEdit, 0);
        } else {
            RECT rcClient;
            GetClientRect(hEdit, &rcClient);
            LONG widthTwips = GetTwipsForPixels(hEdit, rcClient.right - rcClient.left);
            // Adjust for zoom: EM_GETZOOM returns FALSE (and leaves params 0) at 100%.
            // When zoomed, the same twip count occupies more screen pixels, so we divide.
            DWORD nNum = 0, nDen = 0;
            BOOL bZoomed = (BOOL)SendMessage(hEdit, EM_GETZOOM, (WPARAM)&nNum, (LPARAM)&nDen);
            if (bZoomed && nNum > 0 && nDen > 0 && nNum != nDen) {
                widthTwips = MulDiv(widthTwips, nDen, nNum);
            }
            SetRichEditWordWrap(hEdit, widthTwips);
        }
    } else {
        style |= (WS_HSCROLL | ES_AUTOHSCROLL);
        SetWindowLongPtr(hEdit, GWL_STYLE, style);
        SetWindowPos(hEdit, NULL, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);

        // RichEdit 8+ may still visually segment long lines (~1000 chars) without hard breaks
        const LONG kNoWrapTwips = 0x7FFFFFFF;
        SetRichEditWordWrap(hEdit, kNoWrapTwips);
    }
}

//============================================================================
// ViewWordWrap - Toggle word wrap on/off
//============================================================================
void ViewWordWrap()
{
    // Toggle word wrap state
    g_bWordWrap = !g_bWordWrap;

    g_nLastWrapWidthPx = -1;  // mode changed — force reflow on next WM_SIZE
    ApplyWordWrap(g_hWndEdit);
    
    // Update menu checkmark
    HMENU hMenu = GetMenu(g_hWndMain);
    CheckMenuItem(hMenu, ID_VIEW_WORDWRAP, g_bWordWrap ? MF_CHECKED : MF_UNCHECKED);
    
    // Set focus back to edit control
    SetFocus(g_hWndEdit);

    g_bBookmarksDirty = TRUE;
}

//============================================================================
// ViewZoomReset - Reset zoom to 100% (Ctrl+0 / View → Reset Zoom)
//============================================================================
void ViewZoomReset()
{
    // EM_SETZOOM(0,0) resets to default (100%)
    SendMessage(g_hWndEdit, EM_SETZOOM, 0, 0);
    g_nZoomPercent = 100;
    g_nLastWrapWidthPx = -1;  // zoom changed — force reflow regardless of width
    ApplyWordWrap(g_hWndEdit);
    UpdateStatusBar();
    SetFocus(g_hWndEdit);
}

//============================================================================
// AboutDlgProc - About dialog procedure
//============================================================================
INT_PTR CALLBACK AboutDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM /* lParam */)
{
    switch (msg) {
        case WM_INITDIALOG:
            {
                // Display RichEdit version information (Phase 2.8.5)
                // Line 1: Version + Class name
                // Line 2: Full DLL path
                
                // Extract just the filename from full path (e.g., "C:\...\RICHED20.DLL" → "RICHED20.DLL")
                const WCHAR* pszFileName = wcsrchr(g_szRichEditLibPath, L'\\');
                if (pszFileName) {
                    pszFileName++;  // Skip backslash
                } else {
                    pszFileName = g_szRichEditLibPath;  // No path separator, use as-is
                }
                
                // Build Line 1: "RichEdit X.X (FILENAME.DLL, ClassName)"
                // Using wcscpy/wcscat instead of swprintf (safer with MinGW, per AGENTS.md)
                WCHAR szVersionText[256];
                wcscpy(szVersionText, L"RichEdit ");
                
                // Append version number
                WCHAR szVersion[16];
                _snwprintf(szVersion, 16, L"%.1f", g_fRichEditVersion);
                wcscat(szVersionText, szVersion);
                
                wcscat(szVersionText, L" (");
                wcscat(szVersionText, pszFileName);
                wcscat(szVersionText, L", ");
                wcscat(szVersionText, g_szRichEditClassName);
                wcscat(szVersionText, L")");
                
                // Set Line 1 in the IDC_RICHEDIT_VERSION control
                SetDlgItemText(hwnd, IDC_RICHEDIT_VERSION, szVersionText);
                
                // Set Line 2: Full DLL path in IDC_RICHEDIT_VERSION_PATH control
                SetDlgItemText(hwnd, IDC_RICHEDIT_VERSION_PATH, g_szRichEditLibPath);
            }
            return TRUE;
            
        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL) {
                EndDialog(hwnd, LOWORD(wParam));
                return TRUE;
            }
            break;
            
        case WM_CLOSE:
            EndDialog(hwnd, 0);
            return TRUE;
    }
    
    return FALSE;
}

//============================================================================
//============================================================================
// ResolveFilterCommand - Build a command line with absolute executable path
// When pszSourceDir is non-empty and the executable in pszCommand is a
// relative path, prepends pszSourceDir so CreateProcess can find the binary.
// CreateProcess lpCurrentDirectory only sets the child's CWD — it does NOT
// affect where the OS searches for the executable.
// pszOut must be at least (MAX_FILTER_COMMAND + MAX_PATH + 4) WCHARs.
//============================================================================
static void ResolveFilterCommand(const WCHAR* pszCommand, LPCWSTR pszSourceDir,
                                 WCHAR* pszOut, int nOutSize)
{
    if (pszSourceDir && pszSourceDir[0]) {
        // Extract the executable token (respecting a leading quote)
        const WCHAR* pCmd = pszCommand;
        WCHAR szExe[MAX_FILTER_COMMAND] = L"";
        const WCHAR* pArgs = NULL;
        if (*pCmd == L'"') {
            const WCHAR* pEnd = wcschr(pCmd + 1, L'"');
            if (pEnd) {
                int len = (int)(pEnd - pCmd - 1);
                wcsncpy(szExe, pCmd + 1, len);
                szExe[len] = L'\0';
                pArgs = pEnd + 1;
            }
        }
        if (szExe[0] == L'\0') {
            // Unquoted: token up to first space
            const WCHAR* pSpace = wcschr(pCmd, L' ');
            if (pSpace) {
                int len = (int)(pSpace - pCmd);
                wcsncpy(szExe, pCmd, len);
                szExe[len] = L'\0';
                pArgs = pSpace;
            } else {
                wcscpy(szExe, pCmd);
                pArgs = L"";
            }
        }
        // Resolve only if the exe is a relative *path* (contains \ or /).
        // Bare names like "powershell.exe" have no separator and should be
        // left to the OS PATH search; only "subdir\tool.exe" style commands
        // need the source directory prepended.
        BOOL bIsRelativePath = !(szExe[0] == L'\\' ||
                                (szExe[0] && szExe[1] == L':')) &&
                               (wcschr(szExe, L'\\') || wcschr(szExe, L'/'));
        if (bIsRelativePath) {
            // Build: "sourceDir\exe" + args  (quoted for spaces in path)
            WCHAR szResolved[MAX_FILTER_COMMAND + MAX_PATH];
            _snwprintf(szResolved, MAX_FILTER_COMMAND + MAX_PATH,
                       L"%s\\%s", pszSourceDir, szExe);
            szResolved[MAX_FILTER_COMMAND + MAX_PATH - 1] = L'\0';
            _snwprintf(pszOut, nOutSize, L"\"%s\"%s", szResolved, pArgs);
            pszOut[nOutSize - 1] = L'\0';
            return;
        }
    }
    // Absolute path or no source dir — copy as-is
    wcsncpy(pszOut, pszCommand, nOutSize);
    pszOut[nOutSize - 1] = L'\0';
}

// RunFilterCommand - Execute filter command and capture output
// Returns: true on success, false on failure
//============================================================================
bool RunFilterCommand(const WCHAR* pszCommand, const char* pszInputUTF8, 
                      std::string& outputData, std::string& errorData, DWORD& dwExitCode,
                      LPCWSTR pszWorkingDir)
{
    // Create pipes for stdin, stdout, stderr
    HANDLE hStdinRead, hStdinWrite;
    HANDLE hStdoutRead, hStdoutWrite;
    HANDLE hStderrRead, hStderrWrite;
    
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;
    
    if (!CreatePipe(&hStdinRead, &hStdinWrite, &sa, 0) ||
        !CreatePipe(&hStdoutRead, &hStdoutWrite, &sa, 0) ||
        !CreatePipe(&hStderrRead, &hStderrWrite, &sa, 0)) {
        MsgBoxRes(g_hWndMain, IDS_PIPE_CREATE_FAILED, IDS_ERROR, MB_ICONERROR);
        return false;
    }
    
    // Ensure write handles aren't inherited
    SetHandleInformation(hStdinWrite, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hStdoutRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hStderrRead, HANDLE_FLAG_INHERIT, 0);
    
    // Setup process startup info
    STARTUPINFO si = {};
    si.cb = sizeof(STARTUPINFO);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = hStdinRead;
    si.hStdOutput = hStdoutWrite;
    si.hStdError = hStderrWrite;
    
    PROCESS_INFORMATION pi = {};
    
    // Resolve relative executable paths against the addon source directory
    WCHAR szCommandCopy[MAX_FILTER_COMMAND + MAX_PATH + 4];
    ResolveFilterCommand(pszCommand, pszWorkingDir, szCommandCopy,
                         MAX_FILTER_COMMAND + MAX_PATH + 4);
    
    // Resolve working directory: use addon source dir if non-empty, else NULL (inherit)
    LPCWSTR pszCwd = (pszWorkingDir && pszWorkingDir[0]) ? pszWorkingDir : NULL;

    // Log resolved command to output pane
    {
        WCHAR szLog[MAX_FILTER_COMMAND + MAX_PATH + 64];
        _snwprintf(szLog, MAX_FILTER_COMMAND + MAX_PATH + 64,
                   L"[Filter] Command: %s\r\n", szCommandCopy);
        szLog[MAX_FILTER_COMMAND + MAX_PATH + 63] = L'\0';
        LogFilterDebug(szLog);
        if (pszCwd) {
            WCHAR szCwdLog[MAX_PATH + 32];
            _snwprintf(szCwdLog, MAX_PATH + 32, L"[Filter] Working dir: %s\r\n", pszCwd);
            szCwdLog[MAX_PATH + 31] = L'\0';
            LogFilterDebug(szCwdLog);
        }
    }

    if (!CreateProcess(NULL, szCommandCopy, NULL, NULL, TRUE, 
                       CREATE_NO_WINDOW, NULL, pszCwd, &si, &pi)) {
        DWORD dwErr = GetLastError();

        // Log failure to output pane
        {
            WCHAR szLog[128];
            _snwprintf(szLog, 128, L"[Filter] CreateProcess failed, error %d\r\n", dwErr);
            szLog[127] = L'\0';
            LogFilterDebug(szLog);
        }

        WCHAR szError[1024], szTitle[64], szTemplate[256];
        LoadStringResource(IDS_FILTER_EXEC_FAILED, szTemplate, 256);
        _snwprintf(szError, 1024, szTemplate, szCommandCopy, dwErr);
        szError[1023] = L'\0';
        LoadStringResource(IDS_FILTER_EXEC_ERROR, szTitle, 64);
        MessageBox(g_hWndMain, szError, szTitle, MB_ICONERROR);
        CloseHandle(hStdinRead);
        CloseHandle(hStdinWrite);
        CloseHandle(hStdoutRead);
        CloseHandle(hStdoutWrite);
        CloseHandle(hStderrRead);
        CloseHandle(hStderrWrite);
        return false;
    }
    
    // Close unused pipe ends
    CloseHandle(hStdinRead);
    CloseHandle(hStdoutWrite);
    CloseHandle(hStderrWrite);
    
    // Write input to process stdin
    DWORD dwWritten;
    WriteFile(hStdinWrite, pszInputUTF8, strlen(pszInputUTF8), &dwWritten, NULL);
    CloseHandle(hStdinWrite);
    
    // Read stdout
    char bufferOut[4096];
    DWORD dwRead;
    outputData.clear();
    while (ReadFile(hStdoutRead, bufferOut, sizeof(bufferOut) - 1, &dwRead, NULL) && dwRead > 0) {
        bufferOut[dwRead] = '\0';
        outputData.append(bufferOut, dwRead);
    }
    CloseHandle(hStdoutRead);
    
    // Read stderr
    char bufferErr[4096];
    errorData.clear();
    while (ReadFile(hStderrRead, bufferErr, sizeof(bufferErr) - 1, &dwRead, NULL) && dwRead > 0) {
        bufferErr[dwRead] = '\0';
        errorData.append(bufferErr, dwRead);
    }
    CloseHandle(hStderrRead);
    
    // Wait for process to complete (with timeout)
    WaitForSingleObject(pi.hProcess, 30000);
    
    // Get exit code
    GetExitCodeProcess(pi.hProcess, &dwExitCode);
    
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    
    return true;
}

static inline void StripTrailingNewline(LPWSTR psz) {
    size_t len = wcslen(psz);
    if (len > 0 && psz[len - 1] == L'\n') {
        psz[len - 1] = L'\0';
        if (len > 1 && psz[len - 2] == L'\r')
            psz[len - 2] = L'\0';
    }
}

//============================================================================
// ExecuteFilterInsert - Handle insert action (replace, below, append)
//============================================================================
void ExecuteFilterInsert(const std::string& outputData, CHARRANGE crSel)
{
    if (outputData.empty()) return;
    
    // Track filter operation for undo
    g_bLastOperationWasFilter = TRUE;
    
    LPWSTR pszOutput = UTF8ToUTF16(outputData.c_str());
    if (!pszOutput) return;
    
    // Strip trailing newline from filter output
    StripTrailingNewline(pszOutput);
    
    FilterInsertMode insertMode = g_Filters[g_nCurrentFilter].insertMode;
    
    if (insertMode == FILTER_INSERT_REPLACE) {
        // Replace: Replace the selection with output
        SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)pszOutput);
        
    } else if (insertMode == FILTER_INSERT_APPEND) {
        // Append: Move to end of selection and append
        crSel.cpMin = crSel.cpMax;
        RE_SetSel(g_hWndEdit, crSel.cpMin, crSel.cpMax);
        SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)pszOutput);
        
    } else {  // FILTER_INSERT_BELOW (default)
        // Below: Position cursor at end of selection, add newline, then output
        crSel.cpMin = crSel.cpMax;
        RE_SetSel(g_hWndEdit, crSel.cpMin, crSel.cpMax);
        
        // Insert newline
        WCHAR szNewline[] = L"\r\n";
        SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)szNewline);
        
        // Insert output
        SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)pszOutput);
    }
    
    free(pszOutput);
}

//============================================================================
// ExecuteFilterDisplay - Handle display action (statusbar, messagebox)
//============================================================================
void ExecuteFilterDisplay(const std::string& outputData)
{
    if (outputData.empty()) return;
    
    LPWSTR pszOutput = UTF8ToUTF16(outputData.c_str());
    if (!pszOutput) return;
    
    // Strip trailing newline
    StripTrailingNewline(pszOutput);
    
    FilterDisplayMode displayMode = g_Filters[g_nCurrentFilter].displayMode;
    
    if (displayMode == FILTER_DISPLAY_STATUSBAR) {
        // Show in status bar for 30 seconds
        wcscpy(g_szFilterStatusBarText, L"[");
        wcscat(g_szFilterStatusBarText, g_Filters[g_nCurrentFilter].szLocalizedName);
        wcscat(g_szFilterStatusBarText, L"]: ");
        wcscat(g_szFilterStatusBarText, pszOutput);
        g_szFilterStatusBarText[511] = L'\0';  // Ensure null termination
        
        g_bFilterStatusBarActive = TRUE;
        UpdateStatusBar();
        
        // Start 30-second timer
        SetTimer(g_hWndMain, IDT_FILTER_STATUSBAR, 30000, NULL);
        
    } else if (displayMode == FILTER_DISPLAY_PANE) {
        BOOL bAppend = g_Filters[g_nCurrentFilter].bPaneAppend;
        BOOL bFocus  = g_Filters[g_nCurrentFilter].bPaneFocus;
        BOOL bStart  = g_Filters[g_nCurrentFilter].bPaneStart;
        // Force append mode when debug logging is active to preserve debug output
        if (g_bFilterDebug) bAppend = TRUE;
        ExecuteFilterDisplayPane(pszOutput, bAppend, bFocus, bStart);

    } else {  // FILTER_DISPLAY_MESSAGEBOX
        // Show in message box
        WCHAR szTitle[MAX_FILTER_NAME + 64];
        WCHAR szResult[32];
        LoadStringResource(IDS_FILTER_RESULT_TITLE, szResult, 32);
        
        wcscpy(szTitle, g_Filters[g_nCurrentFilter].szLocalizedName);
        wcscat(szTitle, L" ");
        wcscat(szTitle, szResult);
        
        MessageBox(g_hWndMain, pszOutput, szTitle, MB_ICONINFORMATION);
    }
    
    free(pszOutput);
}

//============================================================================
// ExecuteFilterClipboard - Handle clipboard action (copy, append)
//============================================================================
void ExecuteFilterClipboard(const std::string& outputData)
{
    if (outputData.empty()) return;
    
    LPWSTR pszOutput = UTF8ToUTF16(outputData.c_str());
    if (!pszOutput) return;
    
    // Strip trailing newline
    StripTrailingNewline(pszOutput);
    
    FilterClipboardMode clipboardMode = g_Filters[g_nCurrentFilter].clipboardMode;
    
    if (!OpenClipboard(g_hWndMain)) {
        free(pszOutput);
        return;
    }
    
    if (clipboardMode == FILTER_CLIPBOARD_APPEND) {
        // Append mode: Get existing clipboard text and append
        HANDLE hData = GetClipboardData(CF_UNICODETEXT);
        if (hData) {
            LPWSTR pszExisting = (LPWSTR)GlobalLock(hData);
            if (pszExisting) {
                size_t existingLen = wcslen(pszExisting);
                size_t newLen = wcslen(pszOutput);
                size_t totalLen = existingLen + newLen + 1;
                
                LPWSTR pszCombined = (LPWSTR)malloc(totalLen * sizeof(WCHAR));
                if (pszCombined) {
                    wcscpy(pszCombined, pszExisting);
                    wcscat(pszCombined, pszOutput);
                    
                    GlobalUnlock(hData);
                    
                    // Set combined text to clipboard
                    HGLOBAL hGlobal = GlobalAlloc(GMEM_MOVEABLE, totalLen * sizeof(WCHAR));
                    if (hGlobal) {
                        LPWSTR pszGlobal = (LPWSTR)GlobalLock(hGlobal);
                        if (pszGlobal) {
                            wcscpy(pszGlobal, pszCombined);
                            GlobalUnlock(hGlobal);
                            
                            EmptyClipboard();
                            SetClipboardData(CF_UNICODETEXT, hGlobal);
                        }
                    }
                    
                    free(pszCombined);
                } else {
                    GlobalUnlock(hData);
                }
            }
        }
    } else {  // FILTER_CLIPBOARD_COPY
        // Copy mode: Replace clipboard contents
        size_t textLen = wcslen(pszOutput) + 1;
        HGLOBAL hGlobal = GlobalAlloc(GMEM_MOVEABLE, textLen * sizeof(WCHAR));
        if (hGlobal) {
            LPWSTR pszGlobal = (LPWSTR)GlobalLock(hGlobal);
            if (pszGlobal) {
                wcscpy(pszGlobal, pszOutput);
                GlobalUnlock(hGlobal);
                
                EmptyClipboard();
                SetClipboardData(CF_UNICODETEXT, hGlobal);
            }
        }
    }
    
    CloseClipboard();
    free(pszOutput);
}

//============================================================================
// EscapeJSString - Escape a wide string for embedding in a JS double-quoted
// string literal (used to inject INPUT into the script engine).
//============================================================================
static std::wstring EscapeJSString(const WCHAR* s)
{
    std::wstring r;
    for (; *s; ++s) {
        switch (*s) {
        case L'\\':   r += L"\\\\";    break;
        case L'"':    r += L"\\\"";    break;
        case L'\r':   r += L"\\r";     break;
        case L'\n':   r += L"\\n";     break;
        case L'\t':   r += L"\\t";     break;
        case L'\0':   r += L"\\0";     break;
        case 0x2028:  r += L"\\u2028"; break;  // JS line separator
        case 0x2029:  r += L"\\u2029"; break;  // JS paragraph separator
        default:      r += *s;         break;
        }
    }
    return r;
}

//============================================================================
// CScriptSite - Minimal IActiveScriptSite stub (Phase 2.12).
// Only OnScriptError is substantive; all other methods are no-ops.
//============================================================================
struct CScriptSite : public IActiveScriptSite
{
    WCHAR szError[512];

    CScriptSite() { szError[0] = L'\0'; }

    // IUnknown
    ULONG   STDMETHODCALLTYPE AddRef()  override { return 1; }
    ULONG   STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
    {
        if (IsEqualIID(riid, IID_IUnknown_) ||
            IsEqualIID(riid, IID_IActiveScriptSite_))
        {
            *ppv = this; return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }

    // IActiveScriptSite — stubs
    HRESULT STDMETHODCALLTYPE GetLCID(LCID*) override
        { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetItemInfo(LPCOLESTR, DWORD, IUnknown**, ITypeInfo**) override
        { return TYPE_E_ELEMENTNOTFOUND; }
    HRESULT STDMETHODCALLTYPE GetDocVersionString(BSTR*) override
        { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE OnScriptTerminate(const VARIANT*, const EXCEPINFO*) override
        { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnStateChange(SCRIPTSTATE) override
        { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnEnterScript() override
        { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnLeaveScript() override
        { return S_OK; }

    // IActiveScriptSite — error capture
    HRESULT STDMETHODCALLTYPE OnScriptError(IActiveScriptError* pError) override
    {
        EXCEPINFO ei = {};
        pError->GetExceptionInfo(&ei);
        DWORD ctx = 0; ULONG ulLine = 0; LONG lCol = 0;
        pError->GetSourcePosition(&ctx, &ulLine, &lCol);
        _snwprintf(szError, 512, L"%s (line %lu, col %ld)",
                   ei.bstrDescription ? ei.bstrDescription : L"Script error",
                   ulLine + 1, lCol + 1);
        if (ei.bstrDescription) SysFreeString(ei.bstrDescription);
        if (ei.bstrSource)      SysFreeString(ei.bstrSource);
        if (ei.bstrHelpFile)    SysFreeString(ei.bstrHelpFile);
        return S_OK;
    }
};

//============================================================================
// ExecuteScriptFilter - Run a script: filter via the embedded JScript engine.
// szScript : JScript expression (everything after the "script:" prefix)
// pszInput : selected text in UTF-16
// result   : receives the string result on success
// Returns TRUE on success; on error shows a MessageBox and returns FALSE.
//============================================================================
static BOOL ExecuteScriptFilter(const WCHAR* szScript, const WCHAR* pszInput,
                                 std::wstring& result)
{
    IActiveScript*      pAS  = nullptr;
    IActiveScriptParse* pASP = nullptr;
    BOOL bOk = FALSE;

    if (FAILED(CoCreateInstance(CLSID_JScript_, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IActiveScript_, (void**)&pAS)))
    {
        WCHAR szTitle[64];
        LoadStringResource(IDS_SCRIPT_ERROR, szTitle, 64);
        MessageBox(g_hWndMain, L"JScript engine unavailable (jscript.dll).",
                   szTitle, MB_ICONERROR);
        return FALSE;
    }

    CScriptSite site;
    pAS->SetScriptSite(&site);
    pAS->QueryInterface(IID_IActiveScriptParse_, (void**)&pASP);
    pASP->InitNew();
    pAS->SetScriptState(SCRIPTSTATE_STARTED);  // Run pending script; required before ISEXPRESSION eval

    // Inject INPUT variable: var INPUT="<escaped text>";
    std::wstring wsInject = L"var INPUT=\"" + EscapeJSString(pszInput) + L"\";";
    EXCEPINFO ei1 = {};
    pASP->ParseScriptText(wsInject.c_str(), nullptr, nullptr, nullptr, 0, 0,
                          SCRIPTTEXT_ISVISIBLE, nullptr, &ei1);

    // Evaluate the user expression
    VARIANT varResult;
    VariantInit(&varResult);
    EXCEPINFO ei2 = {};
    HRESULT hr = pASP->ParseScriptText(szScript, nullptr, nullptr, nullptr, 0, 0,
                                       SCRIPTTEXT_ISEXPRESSION, &varResult, &ei2);

    if (SUCCEEDED(hr) && site.szError[0] == L'\0') {
        // Coerce result to BSTR
        VARIANT varStr;
        VariantInit(&varStr);
        if (SUCCEEDED(VariantChangeType(&varStr, &varResult, 0, VT_BSTR))
            && varStr.bstrVal)
        {
            result = varStr.bstrVal;
            bOk = TRUE;
        }
        VariantClear(&varStr);
    } else {
        WCHAR szTitle[64];
        LoadStringResource(IDS_SCRIPT_ERROR, szTitle, 64);
        const WCHAR* pMsg = site.szError[0] ? site.szError
            : (ei2.bstrDescription ? ei2.bstrDescription
                                   : L"Script execution failed.");
        MessageBox(g_hWndMain, pMsg, szTitle, MB_ICONERROR);
        if (ei2.bstrDescription) SysFreeString(ei2.bstrDescription);
        if (ei2.bstrSource)      SysFreeString(ei2.bstrSource);
        if (ei2.bstrHelpFile)    SysFreeString(ei2.bstrHelpFile);
    }

    VariantClear(&varResult);
    pASP->Release();
    pAS->Close();
    pAS->Release();
    return bOk;
}

//============================================================================
// ExecuteFilter - Execute current filter on selected text or current line
//============================================================================
void ExecuteFilter()
{
    // Check if a filter is selected
    if (g_nCurrentFilter < 0 || g_nCurrentFilter >= g_nFilterCount) {
        MsgBoxRes(g_hWndMain, IDS_NO_FILTER_SELECTED_MSG, IDS_NO_FILTER_SELECTED, MB_ICONEXCLAMATION);
        return;
    }
    
    // Block insert filters in read-only mode
    if (g_bReadOnly && g_Filters[g_nCurrentFilter].action == FILTER_ACTION_INSERT) {
        return;  // Silently fail (menu item should be disabled anyway)
    }
    
    // Get selected text range
    CHARRANGE crSel = RE_GetSel(g_hWndEdit);
    
    // If no selection, select current line (excluding newline)
    if (crSel.cpMin == crSel.cpMax) {
        // Get line number
        LONG lineNum = SendMessage(g_hWndEdit, EM_LINEFROMCHAR, crSel.cpMin, 0);
        // Get line start
                LONG lineStart = SendMessage(g_hWndEdit, EM_LINEINDEX, lineNum, 0);
                // Get line length (excluding newline characters)
                LONG lineLength = SendMessage(g_hWndEdit, EM_LINELENGTH, lineStart, 0);
        
        crSel.cpMin = lineStart;
        crSel.cpMax = lineStart + lineLength;
        // Apply the selection to the editor
        RE_SetSel(g_hWndEdit, crSel.cpMin, crSel.cpMax);
    }
    
    // Get selected text
    int textLen = crSel.cpMax - crSel.cpMin;
    if (textLen <= 0) {
        MsgBoxRes(g_hWndMain, IDS_NO_TEXT_TO_PROCESS, IDS_FILTER_EXECUTION, MB_ICONEXCLAMATION);
        return;
    }
    
    LPWSTR pszInput = (LPWSTR)malloc((textLen + 1) * sizeof(WCHAR));
    if (!pszInput) return;
    
    RE_GetTextRange(g_hWndEdit, crSel.cpMin, crSel.cpMax, pszInput);
    pszInput[textLen] = L'\0';

    // script: prefix — run via embedded JScript engine (Phase 2.12, ToDo #4)
    if (wcsncmp(g_Filters[g_nCurrentFilter].szCommand, L"script:", 7) == 0) {
        const WCHAR* szExpr = g_Filters[g_nCurrentFilter].szCommand + 7;
        std::wstring wsResult;
        BOOL bOk = ExecuteScriptFilter(szExpr, pszInput, wsResult);
        free(pszInput);
        if (bOk) {
            LPSTR pszOut = UTF16ToUTF8(wsResult.c_str());
            if (pszOut) {
                std::string sResult(pszOut);
                free(pszOut);
                FilterAction action = g_Filters[g_nCurrentFilter].action;
                switch (action) {
                    case FILTER_ACTION_INSERT:
                        ExecuteFilterInsert(sResult, crSel); break;
                    case FILTER_ACTION_DISPLAY:
                        ExecuteFilterDisplay(sResult); break;
                    case FILTER_ACTION_CLIPBOARD:
                        ExecuteFilterClipboard(sResult); break;
                    default: break;
                }
            }
        }
        return;
    }

    // Convert to UTF-8 for pipe
    LPSTR pszInputUTF8 = UTF16ToUTF8(pszInput);
    free(pszInput);
    if (!pszInputUTF8) return;
    
    // Run the filter command
    std::string outputData, errorData;
    DWORD dwExitCode;
    
    if (!RunFilterCommand(g_Filters[g_nCurrentFilter].szCommand, pszInputUTF8, 
                          outputData, errorData, dwExitCode,
                          g_Filters[g_nCurrentFilter].szSourceDir)) {
        free(pszInputUTF8);
        return;
    }
    
    free(pszInputUTF8);
    
    // Log exit code to output pane
    {
        WCHAR szLog[128];
        _snwprintf(szLog, 128, L"[Filter] Exit code: %d\r\n", dwExitCode);
        szLog[127] = L'\0';
        LogFilterDebug(szLog);
    }

    // Log stderr to output pane (if any)
    if (!errorData.empty()) {
        LPWSTR pszStderr = UTF8ToUTF16(errorData.c_str());
        if (pszStderr) {
            WCHAR szHdr[] = L"[Filter] stderr:\r\n";
            LogFilterDebug(szHdr);
            LogFilterDebug(pszStderr);
            LogFilterDebug(L"\r\n");
            free(pszStderr);
        }
    }

    // Show errors if any
    if (!errorData.empty()) {
        LPWSTR pszError = UTF8ToUTF16(errorData.c_str());
        if (pszError) {
            WCHAR szMsg[2048], szTitle[64], szTemplate[256];
            LoadStringResource(IDS_FILTER_STDERR_OUTPUT, szTemplate, 256);
            _snwprintf(szMsg, 2048, szTemplate, pszError);
            LoadStringResource(IDS_FILTER_ERROR, szTitle, 64);
            MessageBox(g_hWndMain, szMsg, szTitle, MB_ICONWARNING);
            free(pszError);
        }
    }
    
    // Dispatch based on action type
    FilterAction action = g_Filters[g_nCurrentFilter].action;
    
    switch (action) {
        case FILTER_ACTION_INSERT:
            ExecuteFilterInsert(outputData, crSel);
            break;
            
        case FILTER_ACTION_DISPLAY:
            ExecuteFilterDisplay(outputData);
            break;
            
        case FILTER_ACTION_CLIPBOARD:
            ExecuteFilterClipboard(outputData);
            break;
            
        case FILTER_ACTION_NONE:
            // Do nothing with output - command was run for side effects
            break;
            
        case FILTER_ACTION_REPL:
            // REPL filters don't use ExecuteFilter - they use StartREPLFilter instead
            // This case should never be reached
            break;
    }
    
    // Handle case where filter produced no output and exited with error
    if (outputData.empty() && dwExitCode != 0 && action == FILTER_ACTION_INSERT) {
        WCHAR szMsg[256], szTitle[64], szTemplate[256];
        LoadStringResource(IDS_FILTER_EXIT_CODE, szTemplate, 256);
        _snwprintf(szMsg, 256, szTemplate, dwExitCode);
        LoadStringResource(IDS_FILTER_RESULT, szTitle, 64);
        MessageBox(g_hWndMain, szMsg, szTitle, MB_ICONINFORMATION);
    }
}

//============================================================================
// CreateDefaultINI - Create default INI file with example filters
//============================================================================
void CreateDefaultINI()
{
    // Get path to INI file (in same directory as executable)
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    // Check if file already exists
    DWORD dwAttrib = GetFileAttributes(szIniPath);
    if (dwAttrib != INVALID_FILE_ATTRIBUTES) {
        return;  // File exists, don't overwrite
    }
    
    // Create default INI file with UTF-8 encoding
    HANDLE hFile = CreateFile(szIniPath, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        return;  // Failed to create file
    }
    
    // Write UTF-8 BOM (optional, but helps some text editors)
    const char utf8bom[] = "\xEF\xBB\xBF";
    DWORD dwWritten;
    WriteFile(hFile, utf8bom, 3, &dwWritten, NULL);
    
    // Write default configuration
    const char* szDefaultINI = 
        "[Settings]\r\n"
        "; Editor settings\r\n"
        "WordWrap=1                    ; 1=enabled, 0=disabled (default: 1)\r\n"
        "\r\n"
        "; RichEdit library configuration (Phase 2.8)\r\n"
        "; RichEditLibraryPath=         ; Path to custom RichEdit DLL (optional, leave empty for default)\r\n"
        ";                              ; Examples:\r\n"
        ";                              ;   Relative: RICHED20.DLL  or  libs\\RICHED20.DLL\r\n"
        ";                              ;   Absolute: C:\\Program Files\\Microsoft Office\\root\\Office16\\RICHED20.DLL\r\n"
        ";                              ; Default cascade: MSFTEDIT.DLL (v4.1+) → RICHED20.DLL (v2.0+) → RICHED32.DLL (v1.0)\r\n"
        ";                              ; Office 365/2019+: C:\\Program Files\\Microsoft Office\\root\\Office16\\RICHED20.DLL (v6.0+)\r\n"
        ";                              ; Office 2016:      C:\\Program Files (x86)\\Microsoft Office\\Office16\\RICHED20.DLL (v6.0)\r\n"
        ";                              ; Office 2013:      C:\\Program Files (x86)\\Microsoft Office\\Office15\\RICHED20.DLL (v8.0)\r\n"
        ";                              ; Why? Office versions use UI Automation (faster with NVDA) instead of legacy MSAA\r\n"
        "; RichEditClassName=           ; Window class override (optional, leave empty for auto-detection)\r\n"
        ";                              ; Available classes:\r\n"
        ";                              ;   RichEditD2DPT - Direct2D + UI Automation (v8.0+, Windows 11/Office 365)\r\n"
        ";                              ;   RichEditD2D   - Direct2D without Paint Through (v8.0+)\r\n"
        ";                              ;   RichEdit60W   - Office 2007+ (v6.0+)\r\n"
        ";                              ;   RichEdit20W   - Office 2003+ (v5.0+)\r\n"
        ";                              ;   RICHEDIT50W   - MSFTEDIT.DLL (v4.0+)\r\n"
        ";                              ;   RICHEDIT      - Legacy ANSI (v1.0)\r\n"
        ";                              ; Default: Auto-detects best class (prefers RichEditD2DPT for v8.0+)\r\n"
        ";                              ; Why override? Some DLLs report v8.0 but don't support RichEditD2DPT\r\n"
        ";                              ; Example: RichEditClassName=RichEdit60W\r\n"
        "\r\n"
        "; Autocorrection sound (Phase 2.14)\r\n"
        "; AutocorrectionSound=         ; WAV file played after each typing autocorrection (optional)\r\n"
        ";                              ; Relative paths are resolved from the RichEditor.exe directory\r\n"
        ";                              ; Example: AutocorrectionSound=sounds\\autocorr.wav\r\n"
        "; SmartPairAssist=1            ; 1=skip-over closing char and Backspace-delete both pair chars\r\n"
        ";                              ; when a typing autocorrection with \\c (cursor placement) fires\r\n"
        ";                              ; Set to 0 to disable these helpers (\\c cursor placement still works)\r\n"
        "\r\n"
        "; Autosave settings\r\n"
        "AutosaveEnabled=1             ; 1=enabled, 0=disabled (default: 1)\r\n"
        "AutosaveIntervalMinutes=1     ; Autosave interval in minutes, 0=disabled (default: 1)\r\n"
        "AutosaveOnFocusLoss=1         ; 1=save when window loses focus, 0=don't (default: 1)\r\n"
        "\r\n"
        "; Accessibility settings\r\n"
        "ShowMenuDescriptions=1        ; 1=show descriptions in menus (accessible), 0=names only (default: 1)\r\n"
        "\r\n"
        "; Editor behavior settings\r\n"
        "SelectAfterPaste=0            ; 1=select pasted text, 0=cursor after paste (default: 0)\r\n"
        "AutoSaveUntitledOnClose=0     ; 1=auto-save untitled files on close (no prompt), 0=prompt as usual (default: 0)\r\n"
        "AutoSaveTempDir=              ; Custom folder for session recovery and elevated-save staging files\r\n"
        ";   Leave empty to use the Windows temporary folder (%TEMP%\\RichEditor\\).\r\n"
        ";   Use a raw absolute path, e.g. C:\\Users\\name\\AppData\\Local\\MyBackups\\RichEditor\r\n"
        ";   Useful when RichEditor is a portable app that roams between machines\r\n"
        ";   and you want recovery files to travel with it.\r\n"
        "\r\n"
        "; URL detection (accessibility: screen reader link roles, context menu 'Open URL', click-to-open)\r\n"
        "; Set DetectURLs=0 if cursor movement is slow on very large files (RichEdit scans per keystroke when enabled)\r\n"
        "DetectURLs=1                  ; 1=detect URLs (default), 0=disable for large-file performance\r\n"
        "\r\n"
        "; Display settings\r\n"
        "TabSize=8                     ; Tab size in spaces for column calculation (default: 8)\r\n"
        "Zoom=100                      ; Zoom percentage (100 = default, range 1-6400)\r\n"
        "\r\n"
        "; Date/Time formatting (Phase 2.10, ToDo #3)\r\n"
        "; DateTimeTemplate: Format for F5 key and Edit→Insert Time/Date menu (default: %date% %time%)\r\n"
        ";                   Uses %date% and %time% variables, which respect DateFormat/TimeFormat settings below\r\n"
        "; DateFormat: Format for %date% variable in templates (default: %shortdate%)\r\n"
        "; TimeFormat: Format for %time% variable in templates (default: HH:mm)\r\n"
        ";\r\n"
        "; Internal variables (use dwFlags, locale-aware):\r\n"
        ";   %shortdate%  - Short date (e.g., 1/20/2026)\r\n"
        ";   %longdate%   - Long date (e.g., Monday, January 20, 2026)\r\n"
        ";   %yearmonth%  - Year and month (e.g., January 2026)\r\n"
        ";   %monthday%   - Month and day (e.g., January 20)\r\n"
        ";   %shorttime%  - Short time without seconds (e.g., 10:30 PM)\r\n"
        ";   %longtime%   - Long time with seconds (e.g., 10:30:45 PM)\r\n"
        ";\r\n"
        "; Custom format strings (see https://learn.microsoft.com/en-us/windows/win32/intl/day-month-year-and-era-format-pictures):\r\n"
        ";   Date: d dd ddd dddd M MM MMM MMMM y yy yyyy g gg (e.g., yyyy-MM-dd, dd.MM.yyyy, MMMM d, yyyy)\r\n"
        ";   Time: h hh H HH m mm s ss t tt (e.g., HH:mm, h:mm tt, HH:mm:ss)\r\n"
        ";   Literals: Use single quotes (e.g., 'Day 'dd' of 'MMMM → Day 20 of January)\r\n"
        ";\r\n"
        "; Examples:\r\n"
        ";   DateTimeTemplate=%date% 'at' %time%              → Uses your custom DateFormat and TimeFormat\r\n"
        ";   DateTimeTemplate=%longdate% 'at' %shorttime%     → Monday, January 20, 2026 at 10:30 PM\r\n"
        ";   DateFormat=yyyy-MM-dd                            → 2026-01-20 (ISO format)\r\n"
        ";   TimeFormat=HH:mm:ss                              → 22:30:45 (24-hour with seconds)\r\n"
        ";\r\n"
        "; See README.md for comprehensive documentation and more examples\r\n"
        "DateTimeTemplate=%date% %time%\r\n"
        "DateFormat=%shortdate%\r\n"
        "TimeFormat=HH:mm\r\n"
        "\r\n"
        "; Filter System\r\n"
        "; Filters transform text using external commands or the built-in script engine\r\n"
        "; Action types: insert, display, clipboard, none, repl\r\n"
        "; Insert modes: replace, below, append\r\n"
        "; Display modes: statusbar, messagebox\r\n"
        "; Clipboard modes: copy, append\r\n"
        "; Lines starting with ';' or '#' are comments\r\n"
        "; script: prefix — runs a JScript expression in-process; INPUT holds the selected text\r\n"
        ";   Example: script:INPUT.toLocaleUpperCase()\r\n"
        ";   JScript reference: https://learn.microsoft.com/en-us/previous-versions//hbxc2t98(v=vs.85)\r\n"
        "; REPL settings: PromptEnd, EOLDetection (auto/crlf/lf/cr), ExitNotification\r\n"
        ";   EOLDetection: auto=detect from output (defaults to LF), lf=Unix/Linux, crlf=Windows, cr=old Mac\r\n"
        ";   Use 'lf' for WSL/bash/python/node, 'auto' for PowerShell\r\n"
        ";   NOTE: REPL filters with PTY (script command) will echo input - this is normal terminal behavior\r\n"
        ";   You'll see: your typed command, then shell echo + output, then next prompt\r\n"
        "; ContextMenu: 1=show in right-click menu, 0=Tools menu only\r\n"
        "; ContextMenuOrder: Sort order in context menu (lower numbers first)\r\n"
        "\r\n"
        "[Filters]\r\n"
        "Count=10\r\n"
        "\r\n"
        "; === INSERT ACTION EXAMPLES ===\r\n"
        "; Filters that modify the document\r\n"
        "\r\n"
        "[Filter1]\r\n"
        "Name=Uppercase\r\n"
        "Name.cs=Velká písmena\r\n"
        "Command=script:INPUT.toLocaleUpperCase()\r\n"
        "Description=Converts selected text to UPPERCASE letters\r\n"
        "Description.cs=Převede vybraný text na VELKÁ PÍSMENA\r\n"
         "Category=Transform\r\n"
         "Category.cs=Transformace\r\n"
         "Action=insert\r\n"
         "Insert=replace\r\n"
         "ContextMenu=1\r\n"
         "ContextMenuOrder=1\r\n"
        "\r\n"
        "[Filter2]\r\n"
        "Name=Lowercase\r\n"
        "Name.cs=Malá písmena\r\n"
        "Command=script:INPUT.toLocaleLowerCase()\r\n"
        "Description=Converts selected text to lowercase letters\r\n"
        "Description.cs=Převede vybraný text na malá písmena\r\n"
        "Category=Transform\r\n"
        "Action=insert\r\n"
        "Insert=replace\r\n"
        "ContextMenu=1\r\n"
        "ContextMenuOrder=2\r\n"
        "\r\n"
        "[Filter3]\r\n"
        "Name=Sort Lines\r\n"
        "Name.cs=Seřadit řádky\r\n"
        "Command=script:INPUT.split('\\r').sort(function(a,b){return a.localeCompare(b)}).join('\\r')\r\n"
        "Description=Sorts selected lines alphabetically\r\n"
        "Description.cs=Seřadí vybrané řádky abecedně\r\n"
        "Category=Transform\r\n"
        "Action=insert\r\n"
        "Insert=replace\r\n"
        "ContextMenu=1\r\n"
        "ContextMenuOrder=3\r\n"
        "\r\n"
        "[Filter4]\r\n"
        "Name=Add Line Numbers\r\n"
        "Name.cs=Přidat čísla řádků\r\n"
        "Command=powershell -NoProfile -Command \"$input -split '\\r?\\n' | ForEach-Object -Begin { $i=0 } -Process { \\\"{0,4}: {1}\\\" -f (++$i), $_ } | Out-String\"\r\n"
        "Description=Inserts line numbers before each line\r\n"
        "Description.cs=Vloží čísla řádků před každý řádek\r\n"
        "Category=Transform\r\n"
        "Action=insert\r\n"
        "Insert=below\r\n"
        "ContextMenu=1\r\n"
        "ContextMenuOrder=4\r\n"
        "\r\n"
        "; === DISPLAY ACTION EXAMPLES ===\r\n"
        "; Filters that show information without modifying the document\r\n"
        "\r\n"
        "[Filter5]\r\n"
        "Name=Line Count\r\n"
        "Name.cs=Počet řádků\r\n"
        "Command=powershell -NoProfile -Command \"($input | Measure-Object -Line).Lines\"\r\n"
        "Description=Displays the number of lines in selected text\r\n"
        "Description.cs=Zobrazí počet řádků ve vybraném textu\r\n"
         "Category=Statistics\r\n"
         "Category.cs=Statistiky\r\n"
         "Action=display\r\n"
         "Display=messagebox\r\n"
         "ContextMenu=0\r\n"
         "ContextMenuOrder=999\r\n"
        "\r\n"
        "[Filter6]\r\n"
        "Name=Word Count\r\n"
        "Name.cs=Počet slov\r\n"
        "Command=powershell -NoProfile -Command \"($input -split '\\s+' | Where-Object {$_ -ne ''} | Measure-Object).Count\"\r\n"
        "Description=Shows word count in status bar for 30 seconds\r\n"
        "Description.cs=Zobrazí počet slov ve stavovém řádku na 30 sekund\r\n"
        "Category=Statistics\r\n"
        "Action=display\r\n"
        "Display=statusbar\r\n"
        "ContextMenu=0\r\n"
        "ContextMenuOrder=999\r\n"
        "\r\n"
        "; === CLIPBOARD ACTION EXAMPLES ===\r\n"
        "; Filters that copy results to clipboard silently\r\n"
        "\r\n"
        "[Filter7]\r\n"
        "Name=Copy Reversed\r\n"
        "Name.cs=Kopírovat obrácený text\r\n"
        "Command=powershell -NoProfile -Command \"-join (($input -join [Environment]::NewLine).ToCharArray() | Sort-Object {Get-Random})\"\r\n"
        "Description=Reverses text and copies result to clipboard\r\n"
        "Description.cs=Obrátí text a zkopíruje výsledek do schránky\r\n"
         "Category=Clipboard\r\n"
         "Category.cs=Schránka\r\n"
         "Action=clipboard\r\n"
        "Clipboard=copy\r\n"
        "ContextMenu=0\r\n"
        "ContextMenuOrder=999\r\n"
        "\r\n"
         "[Filter8]\r\n"
         "Name=Smart Continue\r\n"
         "Name.cs=Chytré pokračování\r\n"
         "Command=script:(function(){var s=INPUT,m,t,base,r,carry,k,v;m=s.match(/^([ \\t]*)([-+*])([ \\t]+)/);if(m)return'\\n'+m[1]+m[2]+m[3];m=s.match(/^([ \\t]*)(\\d+)([.)])([ \\t]+)/);if(m)return'\\n'+m[1]+(parseInt(m[2],10)+1)+m[3]+m[4];m=s.match(/^([ \\t]*)([a-zA-Z]+)([.)])([ \\t]+)/);if(m){t=m[2];base=(t===t.toUpperCase())?65:97;r='';carry=1;k=t.length-1;while(k>=0){v=t.charCodeAt(k)-base+carry;if(v>25){v=v-26;carry=1;}else{carry=0;}r=String.fromCharCode(base+v)+r;k=k-1;}if(carry===1)r=String.fromCharCode(base)+r;return'\\n'+m[1]+r+m[3]+m[4];}m=s.match(/^([ \\t]*)/);return'\\n'+m[1]})()\r\n"
         "Description=Appends a new line continuing the current indent, bullet, or ordered list\r\n"
         "Description.cs=Přidá nový řádek pokračující v odsazení, odrážce nebo číslovaném seznamu\r\n"
         "Category=Utility\r\n"
         "Category.cs=Utility\r\n"
         "Action=insert\r\n"
         "Insert=append\r\n"
         "ContextMenu=1\r\n"
         "ContextMenuOrder=5\r\n"
        "\r\n"
        "; === REPL ACTION EXAMPLE ===\r\n"
        "; Interactive filters that stay running for continuous input/output\r\n"
        "\r\n"
        "[Filter9]\r\n"
        "Name=PowerShell\r\n"
        "Name.cs=PowerShell\r\n"
        "Command=powershell -NoLogo -NoExit\r\n"
        "Description=PowerShell console (Enter to execute, Shift+Enter for newline)\r\n"
        "Description.cs=Konzole PowerShell (Enter pro spuštění, Shift+Enter pro nový řádek)\r\n"
        "Category=Interactive\r\n"
        "Category.cs=Interaktivní\r\n"
        "Action=repl\r\n"
        "PromptEnd=> \r\n"
        "EOLDetection=auto\r\n"
        "ExitNotification=1\r\n"
        "ContextMenu=0\r\n"
        "ContextMenuOrder=999\r\n"
        "\r\n"
        "[Filter10]\r\n"
        "Name=WSL Bash\r\n"
        "Name.cs=WSL Bash\r\n"
        "Command=wsl.exe script -qfc bash /dev/null\r\n"
        "Description=WSL Bash shell (script creates pseudo-TTY for prompts)\r\n"
        "Description.cs=WSL Bash shell (script vytvoří pseudo-TTY pro výzvy)\r\n"
        "Category=Interactive\r\n"
        "Action=repl\r\n"
        "PromptEnd=$ \r\n"
        "EOLDetection=lf\r\n"
        "ExitNotification=1\r\n"
        "ContextMenu=0\r\n"
        "ContextMenuOrder=999\r\n"
        "\r\n"
        "; Template System\r\n"
        "; Templates insert pre-defined text snippets with variable expansion\r\n"
        "; Variables: %cursor%, %selection%, %date%, %time%, %datetime%, %clipboard%\r\n"
        "; FileExtension: Empty=always available, or specify extension like 'md', 'txt'\r\n"
        "; Shortcut: Optional keyboard shortcut (e.g., Ctrl+1, Ctrl+Shift+C)\r\n"
        "; Escape sequences: \\n (newline), \\t (tab), \\r (carriage return), \\\\ (backslash)\r\n"
        ";\r\n"
        "; File types: Markdown (md, markdown), Text (txt) and HTML (html, htm) are built in.\r\n"
        "; Define more, or redefine those, in [FileType1], [FileType2], ... sections:\r\n"
        ";   Name=SQL                    ; also Name.cs=... for a translation\r\n"
        ";   Extensions=sql,ddl          ; the first one is used when saving\r\n"
        ";   UseTemplatesFrom=Markdown   ; optional: templates and shortcuts of other types\r\n"
        "\r\n"
        "[Templates]\r\n"
        "Count=15\r\n"
        "\r\n"
        "; === MARKDOWN TEMPLATES ===\r\n"
        "; Templates specific to Markdown files\r\n"
        "\r\n"
        "[Template1]\r\n"
        "Name=Heading 1\r\n"
        "Name.cs=Nadpis 1\r\n"
        "Description=Insert a level 1 heading\r\n"
        "Description.cs=Vložit nadpis úrovně 1\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=# %cursor%\r\n"
        "Shortcut=Ctrl+1\r\n"
        "\r\n"
        "[Template2]\r\n"
        "Name=Heading 2\r\n"
        "Name.cs=Nadpis 2\r\n"
        "Description=Insert a level 2 heading\r\n"
        "Description.cs=Vložit nadpis úrovně 2\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=## %cursor%\r\n"
        "Shortcut=Ctrl+2\r\n"
        "\r\n"
        "[Template3]\r\n"
        "Name=Heading 3\r\n"
        "Name.cs=Nadpis 3\r\n"
        "Description=Insert a level 3 heading\r\n"
        "Description.cs=Vložit nadpis úrovně 3\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=### %cursor%\r\n"
        "Shortcut=Ctrl+3\r\n"
        "\r\n"
        "[Template4]\r\n"
        "Name=Bold Text\r\n"
        "Name.cs=Tučný text\r\n"
        "Description=Make text bold (wraps selection or inserts template)\r\n"
        "Description.cs=Udělat text tučným (obalí výběr nebo vloží šablonu)\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=**%selection%%cursor%**\r\n"
        "Shortcut=Ctrl+B\r\n"
        "\r\n"
        "[Template5]\r\n"
        "Name=Italic Text\r\n"
        "Name.cs=Kurzíva\r\n"
        "Description=Make text italic (wraps selection or inserts template)\r\n"
        "Description.cs=Udělat text kurzívou (obalí výběr nebo vloží šablonu)\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=*%selection%%cursor%*\r\n"
        "Shortcut=Ctrl+I\r\n"
        "\r\n"
        "[Template6]\r\n"
        "Name=Bold Italic\r\n"
        "Name.cs=Tučná kurzíva\r\n"
        "Description=Make text bold and italic\r\n"
        "Description.cs=Udělat text tučným a kurzívou\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=***%selection%%cursor%***\r\n"
        "\r\n"
        "[Template7]\r\n"
        "Name=Strikethrough\r\n"
        "Name.cs=Přeškrtnutí\r\n"
        "Description=Strikethrough text\r\n"
        "Description.cs=Přeškrtnout text\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=~~%selection%%cursor%~~\r\n"
        "\r\n"
        "[Template8]\r\n"
        "Name=Inline Code\r\n"
        "Name.cs=Vložený kód\r\n"
        "Description=Insert inline code\r\n"
        "Description.cs=Vložit vložený kód\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=`%selection%%cursor%`\r\n"
        "\r\n"
        "[Template9]\r\n"
        "Name=Code Block\r\n"
        "Name.cs=Blok kódu\r\n"
        "Description=Insert a code block\r\n"
        "Description.cs=Vložit blok kódu\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=```\\n%cursor%\\n```\r\n"
        "Shortcut=Ctrl+Shift+C\r\n"
        "\r\n"
        "[Template10]\r\n"
        "Name=Unordered List\r\n"
        "Name.cs=Nečíslovaný seznam\r\n"
        "Description=Insert unordered list item\r\n"
        "Description.cs=Vložit položku nečíslovaného seznamu\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=- %cursor%\r\n"
        "\r\n"
        "[Template11]\r\n"
        "Name=Ordered List\r\n"
        "Name.cs=Číslovaný seznam\r\n"
        "Description=Insert ordered list item\r\n"
        "Description.cs=Vložit položku číslovaného seznamu\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=1. %cursor%\r\n"
        "\r\n"
        "[Template12]\r\n"
        "Name=Task List\r\n"
        "Name.cs=Seznam úkolů\r\n"
        "Description=Insert task list item (checkbox)\r\n"
        "Description.cs=Vložit položku seznamu úkolů (zaškrtávací pole)\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=- [ ] %cursor%\r\n"
        "\r\n"
        "[Template13]\r\n"
        "Name=Link\r\n"
        "Name.cs=Odkaz\r\n"
        "Description=Insert a hyperlink\r\n"
        "Description.cs=Vložit hypertextový odkaz\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=[%selection%%cursor%](url)\r\n"
        "\r\n"
        "[Template14]\r\n"
        "Name=Blockquote\r\n"
        "Name.cs=Citace\r\n"
        "Description=Insert a blockquote\r\n"
        "Description.cs=Vložit citaci\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=> %cursor%\r\n"
        "\r\n"
        "[Template15]\r\n"
        "Name=Front Matter\r\n"
        "Name.cs=Záhlaví\r\n"
        "Description=Insert YAML front matter with current date\r\n"
        "Description.cs=Vložit YAML záhlaví s aktuálním datem\r\n"
        "Category=Markdown\r\n"
        "FileExtension=md\r\n"
        "Template=---\\ntitle: %cursor%\\ndate: %date%\\nauthor: \\n---\\n\\n\r\n";
    
    
    WriteFile(hFile, szDefaultINI, strlen(szDefaultINI), &dwWritten, NULL);
    CloseHandle(hFile);

    // Invalidate cache so it reloads the new file
    g_IniCache.loaded = FALSE;
    g_IniCache.dirty = FALSE;
    g_IniCache.data.clear();
}

//============================================================================
// LoadSettings helpers — reduce repetitive read-or-write-default blocks
//============================================================================
static void LoadSettingBool(LPCWSTR pszIniPath, LPCWSTR pszKey,
                            BOOL* pVar, BOOL bDefault)
{
    WCHAR sz[256];
    ReadINIValue(pszIniPath, L"Settings", pszKey, sz, 256, L"");
    if (sz[0] == L'\0') {
        WriteINIValue(pszIniPath, L"Settings", pszKey, bDefault ? L"1" : L"0");
        *pVar = bDefault;
    } else {
        *pVar = ReadINIInt(pszIniPath, L"Settings", pszKey, bDefault);
    }
}

static void LoadSettingInt(LPCWSTR pszIniPath, LPCWSTR pszKey,
                           int* pVar, int nDefault, int nMin, int nMax)
{
    WCHAR sz[256];
    ReadINIValue(pszIniPath, L"Settings", pszKey, sz, 256, L"");
    if (sz[0] == L'\0') {
        WCHAR szDef[32];
        swprintf(szDef, 32, L"%d", nDefault);
        WriteINIValue(pszIniPath, L"Settings", pszKey, szDef);
        *pVar = nDefault;
    } else {
        int v = ReadINIInt(pszIniPath, L"Settings", pszKey, nDefault);
        if (v < nMin || v > nMax) {
            v = nDefault;
            WCHAR szDef[32];
            swprintf(szDef, 32, L"%d", nDefault);
            WriteINIValue(pszIniPath, L"Settings", pszKey, szDef);
        }
        *pVar = v;
    }
}

static void LoadSettingString(LPCWSTR pszIniPath, LPCWSTR pszKey,
                              LPWSTR pszVar, size_t cchVar, LPCWSTR pszDefault)
{
    WCHAR sz[256];
    ReadINIValue(pszIniPath, L"Settings", pszKey, sz, 256, L"");
    if (sz[0] == L'\0') {
        WriteINIValue(pszIniPath, L"Settings", pszKey, pszDefault);
        wcscpy(pszVar, pszDefault);
    } else {
        wcsncpy(pszVar, sz, cchVar - 1);
        pszVar[cchVar - 1] = L'\0';
    }
}

//============================================================================
// LoadSettings - Load application settings from INI file
//============================================================================
void LoadSettings()
{
    // Get path to INI file (in same directory as executable)
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    // Load settings from [Settings] section using direct file reading
    // Also ensure each setting exists in the INI file with its default value
    
    LoadSettingBool(szIniPath, L"WordWrap",               &g_bWordWrap, TRUE);
    
    // RichEditLibraryPath (Phase 2.8) - optional custom RichEdit DLL path
    // Don't auto-write — optional and well-documented in CreateDefaultINI comments
    WCHAR szRichEditPath[MAX_PATH];
    ReadINIValue(szIniPath, L"Settings", L"RichEditLibraryPath", szRichEditPath, MAX_PATH, L"");
    wcscpy(g_szRichEditLibPathINI, szRichEditPath);
    
    // RichEditClassName (Phase 2.8.5) - optional window class override
    // Don't auto-write — optional and well-documented in CreateDefaultINI comments
    WCHAR szClassName[64];
    ReadINIValue(szIniPath, L"Settings", L"RichEditClassName", szClassName, 64, L"");
    wcscpy(g_szRichEditClassNameINI, szClassName);

    // AutocorrectionSound (Phase 2.14) - optional WAV file played on typing autocorrection
    // Don't auto-write — optional, documented in CreateDefaultINI comments
    {
        WCHAR szACSound[MAX_PATH];
        ReadINIValue(szIniPath, L"Settings", L"AutocorrectionSound",
                     szACSound, MAX_PATH, L"");
        if (szACSound[0] != L'\0') {
            if (PathIsRelative(szACSound)) {
                WCHAR szExeDir[MAX_PATH];
                GetExeDirectory(szExeDir, MAX_PATH);
                PathCombine(g_szAutocorrSoundPath, szExeDir, szACSound);
            } else {
                wcscpy_s(g_szAutocorrSoundPath, MAX_PATH, szACSound);
            }
        } else {
            g_szAutocorrSoundPath[0] = L'\0';
        }
    }

    // SmartPairAssist - enable/disable skip-over and Backspace-delete-pair
    LoadSettingBool(szIniPath, L"SmartPairAssist", &g_bSmartPairAssist, TRUE);
    
    LoadSettingBool(szIniPath, L"AutosaveEnabled",        &g_bAutosaveEnabled, TRUE);
    LoadSettingInt (szIniPath, L"AutosaveIntervalMinutes", (int*)&g_nAutosaveIntervalMinutes, 1, 1, 1440);
    LoadSettingBool(szIniPath, L"AutosaveOnFocusLoss",    &g_bAutosaveOnFocusLoss, TRUE);
    LoadSettingBool(szIniPath, L"ShowMenuDescriptions",   &g_bShowMenuDescriptions, TRUE);
    LoadSettingBool(szIniPath, L"SelectAfterPaste",       &g_bSelectAfterPaste, FALSE);
    LoadSettingBool(szIniPath, L"AutoSaveUntitledOnClose", &g_bAutoSaveUntitledOnClose, FALSE);
    LoadSettingString(szIniPath, L"AutoSaveTempDir", g_szCustomTempDir,
                      _countof(g_szCustomTempDir), L"");
    LoadSettingBool(szIniPath, L"DetectURLs",             &g_bAutoURLEnabled, TRUE);
    LoadSettingInt (szIniPath, L"TabSize",                 (int*)&g_nTabSize, 8, 1, 32);
    LoadSettingInt (szIniPath, L"Zoom",                    &g_nZoomPercent, 100, 1, 6400);
    LoadSettingBool(szIniPath, L"SelectAfterFind",        &g_bSelectAfterFind, TRUE);
    LoadSettingBool(szIniPath, L"FindMatchCase",          &g_bFindMatchCase, FALSE);
    LoadSettingBool(szIniPath, L"FindWholeWord",          &g_bFindWholeWord, FALSE);
    LoadSettingBool(szIniPath, L"FindUseEscapes",         &g_bFindUseEscapes, FALSE);
    
    LoadSettingString(szIniPath, L"DateTimeTemplate", g_szDateTimeTemplate,
                      _countof(g_szDateTimeTemplate), L"%shortdate% %shorttime%");
    LoadSettingString(szIniPath, L"DateFormat", g_szDateFormat,
                      _countof(g_szDateFormat), L"%shortdate%");
    LoadSettingString(szIniPath, L"TimeFormat", g_szTimeFormat,
                      _countof(g_szTimeFormat), L"HH:mm");

    // OutputPaneLines - output pane height as integer lines or percentage (e.g. "5" or "20%")
    {
        WCHAR szValue[256];
        ReadINIValue(szIniPath, L"Settings", L"OutputPaneLines", szValue, 256, L"");
        if (szValue[0] == L'\0') {
            WriteINIValue(szIniPath, L"Settings", L"OutputPaneLines", L"5");
            g_nOutputPaneSizeValue     = 5;
            g_bOutputPaneSizeIsPercent = FALSE;
        } else {
            int nLen = (int)wcslen(szValue);
            if (nLen > 0 && szValue[nLen - 1] == L'%') {
                g_bOutputPaneSizeIsPercent = TRUE;
                g_nOutputPaneSizeValue = _wtoi(szValue);
                if (g_nOutputPaneSizeValue < 1)  g_nOutputPaneSizeValue = 1;
                if (g_nOutputPaneSizeValue > 90) g_nOutputPaneSizeValue = 90;
            } else {
                g_bOutputPaneSizeIsPercent = FALSE;
                g_nOutputPaneSizeValue = _wtoi(szValue);
                if (g_nOutputPaneSizeValue < 1)  g_nOutputPaneSizeValue = 1;
                if (g_nOutputPaneSizeValue > 200) g_nOutputPaneSizeValue = 200;
            }
        }
    }

    // OutputPaneReadOnly - 0 = editable (default), 1 = read-only
    {
        int nRO = ReadINIInt(szIniPath, L"Settings", L"OutputPaneReadOnly", -1);
        if (nRO < 0) {
            WriteINIValue(szIniPath, L"Settings", L"OutputPaneReadOnly", L"0");
            g_bOutputPaneReadOnly = FALSE;
        } else {
            g_bOutputPaneReadOnly = (nRO != 0);
        }
    }

    // FilterDebug - 0 = off (default), 1 = log filter/REPL execution to output pane
    // Not written to INI by default — only present when user explicitly enables
    {
        int nDbg = ReadINIInt(szIniPath, L"Settings", L"FilterDebug", -1);
        if (nDbg < 0) {
            g_bFilterDebug = FALSE;
        } else {
            g_bFilterDebug = (nDbg != 0);
        }
    }
    
    // Load find history
    LoadFindHistory();
    
    // Load replace history
    LoadReplaceHistory();
}

//============================================================================
// LoadFilters - Load filter configurations from INI sources
// Accepts a list of INI data sources (main INI + addons).
// When called with an empty list, reads from the main INI cache only.
//============================================================================
void LoadFilters(const std::vector<INISource>& sources)
{
    g_nFilterCount = 0;

    // Pre-compute language code once (used for every filter)
    WCHAR szLangCode[16];
    GetSystemLanguageCode(szLangCode, 16);
    WCHAR szLangOnly[4] = L"";
    wcsncpy(szLangOnly, szLangCode, 2);
    szLangOnly[2] = L'\0';

    for (size_t src = 0; src < sources.size(); src++) {
        const WCHAR* pszData = sources[src].pszData;
        if (!pszData || !pszData[0]) continue;

        // Read Count= from [Filters] — if present and > 0, use as bound; otherwise probe
        int nCount = ReadINIIntFromData(pszData, L"Filters", L"Count", 0);
        BOOL bProbeMode = (nCount <= 0);
        if (nCount > MAX_FILTERS) nCount = MAX_FILTERS;

        for (int idx = 1; /* break below */; idx++) {
            if (!bProbeMode && idx > nCount) break;
            if (g_nFilterCount >= MAX_FILTERS) {
                WCHAR szWarn[256];
                swprintf(szWarn, 256, L"[Addons] Filter limit (%d) reached, skipping remaining filters.\r\n", MAX_FILTERS);
                LogAddonMessage(szWarn);
                break;
            }

            WCHAR szSection[32];
            swprintf(szSection, 32, L"Filter%d", idx);

            // Read Name first — in probe mode, empty name = end of list
            WCHAR szName[MAX_FILTER_NAME] = L"";
            ReadINIValueFromData(pszData, szSection, L"Name", szName, MAX_FILTER_NAME, L"");
            if (szName[0] == L'\0') {
                if (bProbeMode) break;  // end of sequential entries
                continue;               // skip holes in counted mode
            }

            // Duplicate check: find existing filter with same Name
            int nSlot = -1;
            for (int d = 0; d < g_nFilterCount; d++) {
                if (wcscmp(g_Filters[d].szName, szName) == 0) {
                    nSlot = d;
                    break;
                }
            }
            if (nSlot >= 0) {
                // Overwrite in place — log the override
                WCHAR szMsg[512];
                WCHAR szTemplate[256];
                WCHAR szFilterType[32];
                LoadStringResource(IDS_FILTER, szFilterType, 32);
                LoadStringResource(IDS_ADDON_OVERRIDE_FLT, szTemplate, 256);
                _snwprintf(szMsg, 512, szTemplate, szFilterType, szName, sources[src].szSourceDir);
                szMsg[511] = L'\0';
                // Append newline
                size_t len = wcslen(szMsg);
                if (len + 2 < 512) { szMsg[len] = L'\r'; szMsg[len+1] = L'\n'; szMsg[len+2] = L'\0'; }
                LogAddonMessage(szMsg);
            } else {
                nSlot = g_nFilterCount;
                g_nFilterCount++;
            }

            // Zero-init the slot
            ZeroMemory(&g_Filters[nSlot], sizeof(FilterInfo));

            // Copy name
            wcscpy(g_Filters[nSlot].szName, szName);

            // Set source directory
            wcscpy(g_Filters[nSlot].szSourceDir, sources[src].szSourceDir);

            // Read basic fields
            ReadINIValueFromData(pszData, szSection, L"Command",
                                 g_Filters[nSlot].szCommand, MAX_FILTER_COMMAND, L"");
            ReadINIValueFromData(pszData, szSection, L"Description",
                                 g_Filters[nSlot].szDescription, MAX_FILTER_DESC, L"");
            ReadINIValueFromData(pszData, szSection, L"Category",
                                 g_Filters[nSlot].szCategory, MAX_FILTER_CATEGORY, L"");

            // Localized category
            WCHAR szLocalizedKey[64];
            _snwprintf(szLocalizedKey, 64, L"Category.%s", szLangCode);
            ReadINIValueFromData(pszData, szSection, szLocalizedKey,
                                 g_Filters[nSlot].szLocalizedCategory, MAX_FILTER_CATEGORY, L"");
            if (g_Filters[nSlot].szLocalizedCategory[0] == L'\0') {
                _snwprintf(szLocalizedKey, 64, L"Category.%s", szLangOnly);
                ReadINIValueFromData(pszData, szSection, szLocalizedKey,
                                     g_Filters[nSlot].szLocalizedCategory, MAX_FILTER_CATEGORY, L"");
            }

            // Localized name
            _snwprintf(szLocalizedKey, 64, L"Name.%s", szLangCode);
            ReadINIValueFromData(pszData, szSection, szLocalizedKey,
                                 g_Filters[nSlot].szLocalizedName, MAX_FILTER_NAME, L"");
            if (g_Filters[nSlot].szLocalizedName[0] == L'\0') {
                _snwprintf(szLocalizedKey, 64, L"Name.%s", szLangOnly);
                ReadINIValueFromData(pszData, szSection, szLocalizedKey,
                                     g_Filters[nSlot].szLocalizedName, MAX_FILTER_NAME, L"");
            }
            if (g_Filters[nSlot].szLocalizedName[0] == L'\0') {
                wcscpy(g_Filters[nSlot].szLocalizedName, g_Filters[nSlot].szName);
            }

            // Localized description
            _snwprintf(szLocalizedKey, 64, L"Description.%s", szLangCode);
            ReadINIValueFromData(pszData, szSection, szLocalizedKey,
                                 g_Filters[nSlot].szLocalizedDescription, MAX_FILTER_DESC, L"");
            if (g_Filters[nSlot].szLocalizedDescription[0] == L'\0') {
                _snwprintf(szLocalizedKey, 64, L"Description.%s", szLangOnly);
                ReadINIValueFromData(pszData, szSection, szLocalizedKey,
                                     g_Filters[nSlot].szLocalizedDescription, MAX_FILTER_DESC, L"");
            }
            if (g_Filters[nSlot].szLocalizedDescription[0] == L'\0') {
                wcscpy(g_Filters[nSlot].szLocalizedDescription, g_Filters[nSlot].szDescription);
            }

            // Read action type
            WCHAR szAction[32];
            ReadINIValueFromData(pszData, szSection, L"Action", szAction, 32, L"insert");

            if (_wcsicmp(szAction, L"display") == 0) {
                g_Filters[nSlot].action = FILTER_ACTION_DISPLAY;

                WCHAR szDisplay[32];
                ReadINIValueFromData(pszData, szSection, L"Display", szDisplay, 32, L"messagebox");

                if (_wcsicmp(szDisplay, L"statusbar") == 0) {
                    g_Filters[nSlot].displayMode = FILTER_DISPLAY_STATUSBAR;
                } else if (_wcsicmp(szDisplay, L"messagebox") == 0) {
                    g_Filters[nSlot].displayMode = FILTER_DISPLAY_MESSAGEBOX;
                } else if (_wcsicmp(szDisplay, L"pane") == 0) {
                    g_Filters[nSlot].displayMode = FILTER_DISPLAY_PANE;
                    g_Filters[nSlot].bPaneAppend = FALSE;
                    g_Filters[nSlot].bPaneFocus  = FALSE;
                    g_Filters[nSlot].bPaneStart  = FALSE;

                    WCHAR szPane[64];
                    ReadINIValueFromData(pszData, szSection, L"Pane", szPane, 64, L"");
                    if (szPane[0] != L'\0') {
                        WCHAR szTok[64];
                        wcscpy(szTok, szPane);
                        WCHAR *p = szTok;
                        while (p && *p) {
                            WCHAR *pComma = wcschr(p, L',');
                            if (pComma) *pComma = L'\0';
                            WCHAR *pToken = p;
                            while (*pToken == L' ' || *pToken == L'\t') pToken++;
                            WCHAR *pEnd = pToken + wcslen(pToken);
                            while (pEnd > pToken &&
                                   (*(pEnd-1) == L' ' || *(pEnd-1) == L'\t')) pEnd--;
                            *pEnd = L'\0';
                            if (_wcsicmp(pToken, L"append") == 0)
                                g_Filters[nSlot].bPaneAppend = TRUE;
                            else if (_wcsicmp(pToken, L"focus") == 0)
                                g_Filters[nSlot].bPaneFocus = TRUE;
                            else if (_wcsicmp(pToken, L"start") == 0)
                                g_Filters[nSlot].bPaneStart = TRUE;
                            p = pComma ? pComma + 1 : NULL;
                        }
                    }
                } else {
                    OutputDebugString(L"Filter: Invalid Display value, using 'messagebox'\n");
                    g_Filters[nSlot].displayMode = FILTER_DISPLAY_MESSAGEBOX;
                }

            } else if (_wcsicmp(szAction, L"clipboard") == 0) {
                g_Filters[nSlot].action = FILTER_ACTION_CLIPBOARD;

                WCHAR szClipboard[32];
                ReadINIValueFromData(pszData, szSection, L"Clipboard", szClipboard, 32, L"copy");

                if (_wcsicmp(szClipboard, L"append") == 0) {
                    g_Filters[nSlot].clipboardMode = FILTER_CLIPBOARD_APPEND;
                } else if (_wcsicmp(szClipboard, L"copy") == 0) {
                    g_Filters[nSlot].clipboardMode = FILTER_CLIPBOARD_COPY;
                } else {
                    OutputDebugString(L"Filter: Invalid Clipboard value, using 'copy'\n");
                    g_Filters[nSlot].clipboardMode = FILTER_CLIPBOARD_COPY;
                }

            } else if (_wcsicmp(szAction, L"none") == 0) {
                g_Filters[nSlot].action = FILTER_ACTION_NONE;

            } else if (_wcsicmp(szAction, L"repl") == 0) {
                g_Filters[nSlot].action = FILTER_ACTION_REPL;

                ReadINIValueFromData(pszData, szSection, L"PromptEnd",
                                     g_Filters[nSlot].szPromptEnd, 16, L"> ");

                WCHAR szEOL[32];
                ReadINIValueFromData(pszData, szSection, L"EOLDetection", szEOL, 32, L"auto");

                if (_wcsicmp(szEOL, L"crlf") == 0) {
                    g_Filters[nSlot].replEOLMode = REPL_EOL_CRLF;
                } else if (_wcsicmp(szEOL, L"lf") == 0) {
                    g_Filters[nSlot].replEOLMode = REPL_EOL_LF;
                } else if (_wcsicmp(szEOL, L"cr") == 0) {
                    g_Filters[nSlot].replEOLMode = REPL_EOL_CR;
                } else {
                    g_Filters[nSlot].replEOLMode = REPL_EOL_AUTO;
                }

                g_Filters[nSlot].bExitNotification =
                    (ReadINIIntFromData(pszData, szSection, L"ExitNotification", 1) != 0);

            } else {
                // Default: insert action
                g_Filters[nSlot].action = FILTER_ACTION_INSERT;

                WCHAR szInsert[32];
                ReadINIValueFromData(pszData, szSection, L"Insert", szInsert, 32, L"below");

                if (_wcsicmp(szInsert, L"replace") == 0) {
                    g_Filters[nSlot].insertMode = FILTER_INSERT_REPLACE;
                } else if (_wcsicmp(szInsert, L"append") == 0) {
                    g_Filters[nSlot].insertMode = FILTER_INSERT_APPEND;
                } else if (_wcsicmp(szInsert, L"below") == 0) {
                    g_Filters[nSlot].insertMode = FILTER_INSERT_BELOW;
                } else {
                    OutputDebugString(L"Filter: Invalid Insert value, using 'below'\n");
                    g_Filters[nSlot].insertMode = FILTER_INSERT_BELOW;
                }
            }

            // Context menu settings
            g_Filters[nSlot].bContextMenu =
                (ReadINIIntFromData(pszData, szSection, L"ContextMenu", 0) != 0);
            g_Filters[nSlot].nContextMenuOrder =
                ReadINIIntFromData(pszData, szSection, L"ContextMenuOrder", 999);

            // Validate filter configuration
            WCHAR szValidationError[512];
            if (!ValidateFilter(&g_Filters[nSlot], nSlot, szValidationError, 512)) {
                WCHAR szTitle[64];
                LoadStringResource(IDS_ERROR, szTitle, 64);
                MessageBox(g_hWndMain, szValidationError, szTitle, MB_ICONWARNING | MB_OK);
                g_Filters[nSlot].szName[0] = L'\0';
            } else if (wcslen(szValidationError) > 0) {
                OutputDebugString(L"Filter warning: ");
                OutputDebugString(szValidationError);
                OutputDebugString(L"\n");
            }
        }
    }

    // Restore last selected classic filter from main INI (always from cache)
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);

    WCHAR szLastFilter[MAX_FILTER_NAME] = L"";
    ReadINIValue(szIniPath, L"Settings", L"CurrentFilter", szLastFilter, MAX_FILTER_NAME, L"");
    g_nCurrentFilter = -1;
    if (szLastFilter[0] != L'\0') {
        for (int i = 0; i < g_nFilterCount; i++) {
            if (wcscmp(g_Filters[i].szName, szLastFilter) == 0) {
                g_nCurrentFilter = i;
                break;
            }
        }
    }

    WCHAR szLastREPLFilter[MAX_FILTER_NAME] = L"";
    ReadINIValue(szIniPath, L"Settings", L"CurrentREPLFilter", szLastREPLFilter, MAX_FILTER_NAME, L"");
    g_nSelectedREPLFilter = -1;
    if (szLastREPLFilter[0] != L'\0') {
        for (int i = 0; i < g_nFilterCount; i++) {
            if (wcscmp(g_Filters[i].szName, szLastREPLFilter) == 0) {
                g_nSelectedREPLFilter = i;
                break;
            }
        }
    }
}

// Legacy no-arg overload: loads from main INI cache only
void LoadFilters()
{
    EnsureIniCacheLoaded();
    std::vector<INISource> sources(1);
    sources[0].pszData = g_IniCache.data.c_str();
    sources[0].szSourceDir[0] = L'\0';
    LoadFilters(sources);
}

//============================================================================
// Autocorrection System — Loading and Application
//============================================================================

// LoadAutocorrectionTables - Load autocorrection tables from one or more INI sources.
// Each source provides [AutocorrectionTables] + [AutocorrectionTableN] metadata sections
// and a [<TableName>] section with search=replace pairs.
// After all tables are loaded, [AutocorrectionSettings] in the main INI cache is read
// to set the bTyping and bRepl flags, then the typing index is rebuilt.
void LoadAutocorrectionTables(const std::vector<INISource>& sources)
{
    for (size_t s = 0; s < sources.size(); s++) {
        const WCHAR* pszData = sources[s].pszData;
        if (!pszData) continue;

        // Read table count; fall back to probe mode if absent/zero
        WCHAR szCountStr[16] = L"";
        ReadINIValueFromData(pszData, L"AutocorrectionTables", L"Count", szCountStr, 16, L"0");
        int nCount = _wtoi(szCountStr);
        BOOL bProbeMode = (nCount <= 0);
        if (bProbeMode) nCount = MAX_AUTOCORRECTION_TABLES;

        for (int idx = 1; idx <= nCount; idx++) {
            WCHAR szSection[64];
            _snwprintf(szSection, 64, L"AutocorrectionTable%d", idx);
            szSection[63] = L'\0';

            // Read canonical name
            WCHAR szName[MAX_AUTOCORRECTION_NAME] = L"";
            ReadINIValueFromData(pszData, szSection, L"Name", szName, MAX_AUTOCORRECTION_NAME, L"");
            if (szName[0] == L'\0') {
                if (bProbeMode) break;
                continue;
            }

            // Check for duplicate by name — if found, overwrite (addon override logic)
            int targetIdx = -1;
            for (int i = 0; i < (int)g_AutocorrectionTables.size(); i++) {
                if (_wcsicmp(g_AutocorrectionTables[i].szName, szName) == 0) {
                    targetIdx = i;
                    break;
                }
            }

            AutocorrectionTable tbl;
            ZeroMemory(&tbl, sizeof(AutocorrectionTable) - sizeof(tbl.entries) - sizeof(tbl.szSourceDir));
            tbl.bTyping = FALSE;
            tbl.bRepl   = FALSE;
            wcscpy_s(tbl.szSourceDir, MAX_PATH, sources[s].szSourceDir);

            wcscpy_s(tbl.szName, MAX_AUTOCORRECTION_NAME, szName);

            // Localized name — two-pass: try full locale (e.g. Name.cs_CZ) then
            // language-only (Name.cs) before falling back to the base name.
            WCHAR szLangCode[16] = L"";
            GetSystemLanguageCode(szLangCode, 16);
            WCHAR szLangOnly[4] = L"";
            wcsncpy(szLangOnly, szLangCode, 2);
            szLangOnly[2] = L'\0';

            if (szLangCode[0] != L'\0') {
                WCHAR szLocalKey[MAX_AUTOCORRECTION_NAME + 16];
                _snwprintf(szLocalKey, MAX_AUTOCORRECTION_NAME + 16, L"Name.%s", szLangCode);
                szLocalKey[MAX_AUTOCORRECTION_NAME + 15] = L'\0';
                ReadINIValueFromData(pszData, szSection, szLocalKey,
                                     tbl.szLocalizedName, MAX_AUTOCORRECTION_NAME, L"");
                if (tbl.szLocalizedName[0] == L'\0' && szLangOnly[0] != L'\0') {
                    _snwprintf(szLocalKey, MAX_AUTOCORRECTION_NAME + 16, L"Name.%s", szLangOnly);
                    szLocalKey[MAX_AUTOCORRECTION_NAME + 15] = L'\0';
                    ReadINIValueFromData(pszData, szSection, szLocalKey,
                                         tbl.szLocalizedName, MAX_AUTOCORRECTION_NAME, L"");
                }
            }
            if (tbl.szLocalizedName[0] == L'\0') {
                wcscpy_s(tbl.szLocalizedName, MAX_AUTOCORRECTION_NAME, szName);
            }

            // Description
            ReadINIValueFromData(pszData, szSection, L"Description",
                                 tbl.szDescription, MAX_AUTOCORRECTION_DESC, L"");

            // Localized description — two-pass: full locale then language-only
            if (szLangCode[0] != L'\0') {
                WCHAR szLocalKey[MAX_AUTOCORRECTION_DESC + 16];
                _snwprintf(szLocalKey, MAX_AUTOCORRECTION_DESC + 16, L"Description.%s", szLangCode);
                szLocalKey[MAX_AUTOCORRECTION_DESC + 15] = L'\0';
                ReadINIValueFromData(pszData, szSection, szLocalKey,
                                     tbl.szLocalizedDescription, MAX_AUTOCORRECTION_DESC, L"");
                if (tbl.szLocalizedDescription[0] == L'\0' && szLangOnly[0] != L'\0') {
                    _snwprintf(szLocalKey, MAX_AUTOCORRECTION_DESC + 16, L"Description.%s", szLangOnly);
                    szLocalKey[MAX_AUTOCORRECTION_DESC + 15] = L'\0';
                    ReadINIValueFromData(pszData, szSection, szLocalKey,
                                         tbl.szLocalizedDescription, MAX_AUTOCORRECTION_DESC, L"");
                }
            }
            if (tbl.szLocalizedDescription[0] == L'\0') {
                wcscpy_s(tbl.szLocalizedDescription, MAX_AUTOCORRECTION_DESC, tbl.szDescription);
            }

            // Load search=replace pairs from [<TableName>] section
            // Walk lines manually because pairs can share keys (same search string twice is
            // unusual but the format allows it — we load in order as specified)
            const WCHAR* p = pszData;
            // Find [TableName] section header
            WCHAR szTableHeader[MAX_AUTOCORRECTION_NAME + 4];
            _snwprintf(szTableHeader, MAX_AUTOCORRECTION_NAME + 4, L"[%s]", szName);
            szTableHeader[MAX_AUTOCORRECTION_NAME + 3] = L'\0';
            const WCHAR* pSection = wcsstr(p, szTableHeader);
            if (pSection) {
                pSection += wcslen(szTableHeader);
                // Skip to end of line
                while (*pSection && *pSection != L'\n') pSection++;
                if (*pSection == L'\n') pSection++;

                while (*pSection) {
                    // Stop at next section header
                    if (*pSection == L'[') break;

                    // Skip blank lines and comment lines
                    if (*pSection == L'\r' || *pSection == L'\n' ||
                        *pSection == L';'  || *pSection == L'#') {
                        while (*pSection && *pSection != L'\n') pSection++;
                        if (*pSection == L'\n') pSection++;
                        continue;
                    }

                    // Find '=' separator; skip '\=' escape sequences in the key
                    const WCHAR* pEq = pSection;
                    while (*pEq && *pEq != L'\r' && *pEq != L'\n') {
                        if (*pEq == L'\\' && *(pEq + 1) == L'=') { pEq += 2; continue; }
                        if (*pEq == L'=') break;
                        pEq++;
                    }
                    if (*pEq != L'=') {
                        // No '=' on this line — skip
                        while (*pSection && *pSection != L'\n') pSection++;
                        if (*pSection == L'\n') pSection++;
                        continue;
                    }

                    // Extract raw search key (everything before '=')
                    int keyLen = (int)(pEq - pSection);
                    if (keyLen <= 0 || keyLen >= 512) {
                        while (*pSection && *pSection != L'\n') pSection++;
                        if (*pSection == L'\n') pSection++;
                        continue;
                    }
                    WCHAR szKeyRaw[512];
                    wcsncpy_s(szKeyRaw, 512, pSection, keyLen);
                    szKeyRaw[keyLen] = L'\0';
                    // Trim trailing whitespace from key
                    int k = keyLen - 1;
                    while (k >= 0 && (szKeyRaw[k] == L' ' || szKeyRaw[k] == L'\t')) szKeyRaw[k--] = L'\0';

                    // Extract raw replace value (everything after '=' to EOL, strip inline comments)
                    const WCHAR* pVal = pEq + 1;
                    const WCHAR* pEnd = pVal;
                    while (*pEnd && *pEnd != L'\r' && *pEnd != L'\n') pEnd++;
                    int valLen = (int)(pEnd - pVal);
                    WCHAR szValRaw[4096] = L"";
                    if (valLen > 0 && valLen < 4096) {
                        wcsncpy_s(szValRaw, 4096, pVal, valLen);
                        szValRaw[valLen] = L'\0';
                        // Strip inline comment: "; " preceded by space/tab (AGENTS.md rule)
                        for (int vi = 1; szValRaw[vi]; vi++) {
                            if (szValRaw[vi] == L';' &&
                                (szValRaw[vi-1] == L' ' || szValRaw[vi-1] == L'\t')) {
                                szValRaw[vi-1] = L'\0';
                                break;
                            }
                        }
                        // Trim trailing whitespace from value
                        int vi = (int)wcslen(szValRaw) - 1;
                        while (vi >= 0 && (szValRaw[vi] == L' ' || szValRaw[vi] == L'\t')) szValRaw[vi--] = L'\0';
                    }

                    // Strip leading flag prefixes from raw key:
                    //   '~' -> case-insensitive match
                    //   '<' -> whole-word match
                    // Any other leading character (including '\') stops the scan.
                    // A leading '\~' or '\<' is left untouched here; ParseEscapeSequences
                    // will turn it into a literal '~' or '<' in the search string.
                    LPCWSTR pszKeyFlags = szKeyRaw;
                    bool bCaseInsensitive = false;
                    bool bWholeWord       = false;
                    while (*pszKeyFlags == L'~' || *pszKeyFlags == L'<') {
                        if (*pszKeyFlags == L'~') bCaseInsensitive = true;
                        else                      bWholeWord       = true;
                        pszKeyFlags++;
                    }

                    // Parse escape sequences in both key and value
                    LPWSTR pszSearch  = ParseEscapeSequences(pszKeyFlags);
                    LPWSTR pszReplace = ParseEscapeSequences(szValRaw);

                    if (pszSearch && pszSearch[0] != L'\0') {
                        AutocorrectionEntry entry;
                        entry.search          = pszSearch;
                        entry.replace         = pszReplace ? pszReplace : L"";
                        entry.bCaseInsensitive = bCaseInsensitive;
                        entry.bWholeWord       = bWholeWord;
                        tbl.entries.push_back(entry);
                    }
                    if (pszSearch)  free(pszSearch);
                    if (pszReplace) free(pszReplace);

                    pSection = pEnd;
                    if (*pSection == L'\r') pSection++;
                    if (*pSection == L'\n') pSection++;
                }
            }

            // Log override warning if overwriting a previously loaded table
            if (targetIdx >= 0 && sources[s].szSourceDir[0] != L'\0') {
                WCHAR szTpl[256];
                LoadStringResource(IDS_ADDON_OVERRIDE_AC, szTpl, 256);
                WCHAR szMsg[512];
                _snwprintf(szMsg, 512, szTpl, szName, sources[s].szSourceDir);
                szMsg[511] = L'\0';
                LogAddonMessage(szMsg);
                g_AutocorrectionTables[targetIdx] = tbl;
            } else if (targetIdx < 0) {
                if ((int)g_AutocorrectionTables.size() < MAX_AUTOCORRECTION_TABLES) {
                    g_AutocorrectionTables.push_back(tbl);
                }
            }
        }
    }

    // Apply [AutocorrectionSettings] from main INI cache (only once, after all sources)
    // This runs after every call since we may be called multiple times (startup + addons).
    EnsureIniCacheLoaded();
    for (auto& tbl : g_AutocorrectionTables) {
        WCHAR szVal[64] = L"";
        ReadINIValueFromData(g_IniCache.data.c_str(),
                             L"AutocorrectionSettings", tbl.szName,
                             szVal, 64, L"");
        tbl.bTyping = FALSE;
        tbl.bRepl   = FALSE;
        if (szVal[0] != L'\0') {
            // Parse comma-separated values: "typing", "repl"
            WCHAR szCopy[64];
            wcscpy_s(szCopy, 64, szVal);
            WCHAR* pTok = wcstok(szCopy, L",");
            while (pTok) {
                // Trim spaces
                while (*pTok == L' ' || *pTok == L'\t') pTok++;
                WCHAR* pEnd = pTok + wcslen(pTok) - 1;
                while (pEnd > pTok && (*pEnd == L' ' || *pEnd == L'\t')) *pEnd-- = L'\0';
                if (_wcsicmp(pTok, L"typing") == 0) tbl.bTyping = TRUE;
                if (_wcsicmp(pTok, L"repl")   == 0) tbl.bRepl   = TRUE;
                pTok = wcstok(NULL, L",");
            }
        }
    }

    RebuildTypingAutocorrectionIndex();
}

// Convenience overload: loads from main INI cache only
void LoadAutocorrectionTables()
{
    EnsureIniCacheLoaded();
    std::vector<INISource> sources(1);
    sources[0].pszData = g_IniCache.data.c_str();
    sources[0].szSourceDir[0] = L'\0';
    LoadAutocorrectionTables(sources);
}

//============================================================================
// RebuildTypingAutocorrectionIndex - Flatten and sort all bTyping entries.
// Must be called after any change to g_AutocorrectionTables.
//============================================================================
void RebuildTypingAutocorrectionIndex()
{
    g_TypingAutocorrectionIndex.clear();
    g_nMaxTypingSearchLen = 0;
    g_SmartPairClosingChars.clear();

    for (int t = 0; t < (int)g_AutocorrectionTables.size(); t++) {
        if (!g_AutocorrectionTables[t].bTyping) continue;
        const auto& entries = g_AutocorrectionTables[t].entries;
        for (int e = 0; e < (int)entries.size(); e++) {
            if (entries[e].search.empty()) continue;
            AutocorrectionTypingEntry te;
            te.tableIdx  = t;
            te.entryIdx  = e;
            te.searchLen = (int)entries[e].search.size();
            g_TypingAutocorrectionIndex.push_back(te);
            if (te.searchLen > g_nMaxTypingSearchLen)
                g_nMaxTypingSearchLen = te.searchLen;

            // Collect single-char closing characters from \c entries for
            // positional skip-over.  Only bTyping tables contribute.
            // g_SmartPairClosingChars is a wstring bag (each char once).
            const std::wstring& repl = entries[e].replace;
            size_t sentPos = repl.find(L'\x02');  // STX sentinel from \c
            if (sentPos != std::wstring::npos) {
                std::wstring after = repl.substr(sentPos + 1);
                // Strip any further sentinels (shouldn't occur, but be safe)
                after.erase(std::remove(after.begin(), after.end(), L'\x02'), after.end());
                if (after.size() == 1)
                    if (g_SmartPairClosingChars.find(after[0]) == std::wstring::npos)
                        g_SmartPairClosingChars += after[0];
            }
        }
    }

    // Sort longest-to-shortest so we try longer matches first
    std::sort(g_TypingAutocorrectionIndex.begin(), g_TypingAutocorrectionIndex.end(),
              [](const AutocorrectionTypingEntry& a, const AutocorrectionTypingEntry& b) {
                  return a.searchLen > b.searchLen;
              });
}

//============================================================================
// AcFindNextMatch - Find next occurrence of ac.search in text starting at pos,
// respecting bCaseInsensitive and bWholeWord flags.
// Returns the match position, or std::wstring::npos if not found.
//============================================================================
static size_t AcFindNextMatch(const std::wstring& text, size_t pos,
                               const AutocorrectionEntry& ac)
{
    const size_t srchLen = ac.search.size();
    if (srchLen == 0) return std::wstring::npos;

    while (pos + srchLen <= text.size()) {
        // Compare at pos
        int cmp = ac.bCaseInsensitive
            ? _wcsnicmp(text.c_str() + pos, ac.search.c_str(), srchLen)
            : wcsncmp (text.c_str() + pos, ac.search.c_str(), srchLen);

        if (cmp == 0) {
            // Whole-word: check left boundary
            if (ac.bWholeWord && pos > 0) {
                WCHAR before = text[pos - 1];
                if (iswalnum(before) || before == L'_') { pos++; continue; }
            }
            // Whole-word: check right boundary
            if (ac.bWholeWord && pos + srchLen < text.size()) {
                WCHAR after = text[pos + srchLen];
                if (iswalnum(after) || after == L'_') { pos++; continue; }
            }
            return pos;
        }
        pos++;
    }
    return std::wstring::npos;
}

//============================================================================
// ApplyAutocorrectionTable - Apply one table to selected text (or whole doc)
//============================================================================
void ApplyAutocorrectionTable(int tableIdx)
{
    if (g_bReadOnly) return;
    if (tableIdx < 0 || tableIdx >= (int)g_AutocorrectionTables.size()) return;
    const AutocorrectionTable& tbl = g_AutocorrectionTables[tableIdx];
    if (tbl.entries.empty()) return;

    // If nothing is selected, select all
    CHARRANGE cr = RE_GetSel(g_hWndEdit);
    BOOL bWasEmpty = (cr.cpMin == cr.cpMax);
    if (bWasEmpty) {
        cr.cpMin = 0;
        cr.cpMax = -1;
        RE_SetSel(g_hWndEdit, 0, -1);
    }

    // Get selected text
    LONG nLen = RE_GetTextLen(g_hWndEdit);
    if (nLen <= 0) return;
    LPWSTR pszText = (LPWSTR)malloc((nLen + 2) * sizeof(WCHAR));
    if (!pszText) return;

    GETTEXTEX gt;
    ZeroMemory(&gt, sizeof(gt));
    gt.cb = (nLen + 1) * sizeof(WCHAR);
    gt.flags = GT_SELECTION;
    gt.codepage = 1200;
    LONG nGot = (LONG)SendMessage(g_hWndEdit, EM_GETTEXTEX, (WPARAM)&gt, (LPARAM)pszText);
    pszText[nGot] = L'\0';

    if (nGot <= 0) { free(pszText); return; }

    // Apply entries top-to-bottom (single-pass scan per entry)
    std::wstring result(pszText);
    free(pszText);

    // With a mark set, each pass is also written to the editor as it goes
    BOOL bKeepMark = BeginKeepingMark();
    for (const auto& entry : tbl.entries) {
        if (entry.search.empty()) continue;
        std::wstring out;
        out.reserve(result.size());
        size_t srchLen = entry.search.size();
        size_t pos = 0;
        size_t matchPos;
        std::vector<LONG> matches;
        // Expand %0/%% in replace string
        LPWSTR pszExpanded = ExpandReplacePlaceholder(entry.replace.c_str(), entry.search.c_str());
        std::wstring replace = pszExpanded ? pszExpanded : entry.replace;
        free(pszExpanded);
        // The cursor sentinel is removed below anyway; with a mark it has to go
        // now, so that the text here and in the editor stay the same
        if (bKeepMark)
            replace.erase(std::remove(replace.begin(), replace.end(), L'\x02'), replace.end());
        while ((matchPos = AcFindNextMatch(result, pos, entry)) != std::wstring::npos) {
            out.append(result, pos, matchPos - pos);
            out += replace;
            if (bKeepMark) matches.push_back((LONG)matchPos);
            pos = matchPos + srchLen;
        }
        out.append(result, pos, std::wstring::npos);
        result = out;
        if (bKeepMark) ReplaceMatchesKeepingMark(cr.cpMin, matches, (LONG)srchLen, replace.c_str());
    }

    // Strip any remaining cursor-placement sentinels (STX = U+0002).
    // Cursor positioning is meaningless in bulk apply; the sentinel has no
    // visible glyph but must not be left in the document.
    result.erase(std::remove(result.begin(), result.end(), L'\x02'), result.end());

    if (bKeepMark) {
        EndKeepingMark(cr.cpMin + (LONG)result.size());  // the passes already wrote the text
    } else {
        // Commit as a single undoable operation via EM_SETTEXTEX on the selection
        SETTEXTEX st;
        ZeroMemory(&st, sizeof(st));
        st.flags    = ST_SELECTION | ST_KEEPUNDO;
        st.codepage = 1200;
        SendMessage(g_hWndEdit, EM_SETTEXTEX, (WPARAM)&st, (LPARAM)result.c_str());
    }

    g_bModified = TRUE;
    UpdateTitle();
    UpdateStatusBar();
}

//============================================================================
// AcEntryMatchesTail - Case/whole-word aware tail match for typing autocorrection.
// buf[0..bufLen-1] holds the characters fetched before the caret (bufLen >= sLen).
// Returns true if the last sLen characters of buf match ac.search under ac's flags.
//============================================================================
static bool AcEntryMatchesTail(const WCHAR* buf, int bufLen,
                                const AutocorrectionEntry& ac, int sLen)
{
    const WCHAR* tail = buf + bufLen - sLen;

    // Compare sLen characters, case-sensitive or case-insensitive
    int cmp = ac.bCaseInsensitive
        ? _wcsnicmp(tail, ac.search.c_str(), (size_t)sLen)
        : wcsncmp (tail, ac.search.c_str(), (size_t)sLen);
    if (cmp != 0) return false;

    // Whole-word: the character immediately before the match (if any) must not
    // be a word character (letter, digit, or underscore).
    if (ac.bWholeWord && bufLen > sLen) {
        WCHAR before = buf[bufLen - sLen - 1];
        if (iswalnum(before) || before == L'_') return false;
    }

    return true;
}

//============================================================================
// ApplyTypingAutocorrectionAtCaret - Called after each WM_CHAR to check
// whether the characters immediately before the caret match a typing
// autocorrection entry.  If so, the matched text is replaced in-place.
//============================================================================
void ApplyTypingAutocorrectionAtCaret(HWND hwnd)
{
    if (g_TypingAutocorrectionIndex.empty() || g_nMaxTypingSearchLen == 0)
        return;

    // Only act on a bare caret (no selection)
    CHARRANGE cr = RE_GetSel(hwnd);
    if (cr.cpMin != cr.cpMax)
        return;

    int caretPos = (int)cr.cpMax;
    // Fetch one extra character beyond the longest search string so that
    // whole-word entries can check the character preceding the match.
    int fetchLen = (caretPos < g_nMaxTypingSearchLen + 1)
                 ? caretPos
                 : g_nMaxTypingSearchLen + 1;
    if (fetchLen == 0)
        return;

    // Fetch the characters immediately before the caret
    WCHAR* pszBuf = (WCHAR*)malloc((fetchLen + 1) * sizeof(WCHAR));
    if (!pszBuf) return;

    RE_GetTextRange(hwnd, caretPos - fetchLen, caretPos, pszBuf);
    pszBuf[fetchLen] = L'\0';

    int actualLen = (int)wcslen(pszBuf);

    // Walk index (longest-to-shortest); stop at first match
    for (const auto& idx : g_TypingAutocorrectionIndex)
    {
        const AutocorrectionTable& tbl = g_AutocorrectionTables[idx.tableIdx];
        if (!tbl.bTyping) continue;

        const AutocorrectionEntry& ac = tbl.entries[idx.entryIdx];
        int sLen = idx.searchLen;
        if (sLen > actualLen) continue;

        if (AcEntryMatchesTail(pszBuf, actualLen, ac, sLen))
        {
            LPWSTR pszExpanded = ExpandReplacePlaceholder(ac.replace.c_str(), ac.search.c_str());
            if (pszExpanded)
            {
                // Check for cursor-placement sentinel (STX = U+0002)
                LPWSTR pszSentinel = wcschr(pszExpanded, L'\x02');
                if (pszSentinel)
                {
                    // Split replacement at the sentinel
                    *pszSentinel = L'\0';  // terminate "before" part
                    LPCWSTR pszAfter  = pszSentinel + 1;
                    int beforeLen = (int)wcslen(pszExpanded);
                    int afterLen  = (int)wcslen(pszAfter);

                    // Build combined string (before + after, no sentinel)
                    size_t totalLen = (size_t)beforeLen + (size_t)afterLen;
                    LPWSTR pszCombined = (LPWSTR)malloc((totalLen + 1) * sizeof(WCHAR));
                    if (pszCombined)
                    {
                        wcscpy(pszCombined, pszExpanded);
                        wcscat(pszCombined, pszAfter);

                        RE_SetSel(hwnd, caretPos - sLen, caretPos);
                        SendMessage(hwnd, EM_REPLACESEL, TRUE, (LPARAM)pszCombined);
                        free(pszCombined);

                        // Move caret to the split point
                        LONG newCaret = (LONG)(caretPos - sLen + beforeLen);
                        RE_SetSel(hwnd, newCaret, newCaret);

                        // Record smart-pair state for single-char closings only
                        if (afterLen == 1) {
                            g_wchLastPairClosing = pszAfter[0];
                            g_nLastPairClosePos  = newCaret;
                        } else {
                            g_wchLastPairClosing = L'\0';
                            g_nLastPairClosePos  = -1;
                        }
                    }
                }
                else
                {
                    // No sentinel — plain replacement
                    g_wchLastPairClosing = L'\0';
                    g_nLastPairClosePos  = -1;
                    RE_SetSel(hwnd, caretPos - sLen, caretPos);
                    SendMessage(hwnd, EM_REPLACESEL, TRUE, (LPARAM)pszExpanded);
                }

                if (g_szAutocorrSoundPath[0] != L'\0')
                    PlaySound(g_szAutocorrSoundPath, NULL,
                              SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
                free(pszExpanded);
            }
            break;
        }
    }

    free(pszBuf);
}

//============================================================================
// ApplyReplAutocorrections - Apply all bRepl tables to REPL output buffer.
// Called from background threads before StripANSIEscapes.
// Reallocates pszText if the result differs from the input.
//============================================================================
void ApplyReplAutocorrections(LPWSTR& pszText)
{
    if (!pszText || g_AutocorrectionTables.empty()) return;

    // Check whether any repl table is active to avoid unnecessary work
    BOOL bAnyRepl = FALSE;
    for (const auto& tbl : g_AutocorrectionTables) {
        if (tbl.bRepl && !tbl.entries.empty()) { bAnyRepl = TRUE; break; }
    }
    if (!bAnyRepl) return;

    std::wstring result(pszText);

    for (const auto& tbl : g_AutocorrectionTables) {
        if (!tbl.bRepl) continue;
        for (const auto& entry : tbl.entries) {
            if (entry.search.empty()) continue;
            std::wstring out;
            out.reserve(result.size());
            size_t srchLen = entry.search.size();
            size_t pos = 0;
            size_t matchPos;
            while ((matchPos = AcFindNextMatch(result, pos, entry)) != std::wstring::npos) {
                out.append(result, pos, matchPos - pos);
                LPWSTR pszExpanded = ExpandReplacePlaceholder(entry.replace.c_str(), entry.search.c_str());
                if (pszExpanded) {
                    out += pszExpanded;
                    free(pszExpanded);
                } else {
                    out += entry.replace;
                }
                pos = matchPos + srchLen;
            }
            out.append(result, pos, std::wstring::npos);
            result = out;
        }
    }

    // Strip cursor-placement sentinels — they are meaningless in REPL output
    result.erase(std::remove(result.begin(), result.end(), L'\x02'), result.end());

    // Only reallocate if changed
    if (result != pszText) {
        free(pszText);
        pszText = (LPWSTR)malloc((result.size() + 1) * sizeof(WCHAR));
        if (pszText) {
            wcscpy(pszText, result.c_str());
        }
    }
}

//============================================================================
// BuildAutocorrectionMenu - Rebuild the "Apply Autocorrections" submenu in Tools
//============================================================================
void BuildAutocorrectionMenu(HWND hwnd)
{
    HMENU hMenu = GetMenu(hwnd);
    if (!hMenu) return;

    // Find Tools menu by locating the item containing ID_TOOLS_EXECUTEFILTER
    int toolsMenuPos = -1;
    int menuCount = GetMenuItemCount(hMenu);
    for (int i = 0; i < menuCount; i++) {
        HMENU hSub = GetSubMenu(hMenu, i);
        if (!hSub) continue;
        int n = GetMenuItemCount(hSub);
        for (int j = 0; j < n; j++) {
            if (GetMenuItemID(hSub, j) == ID_TOOLS_EXECUTEFILTER) {
                toolsMenuPos = i;
                break;
            }
        }
        if (toolsMenuPos != -1) break;
    }
    if (toolsMenuPos == -1) return;

    HMENU hToolsMenu = GetSubMenu(hMenu, toolsMenuPos);
    if (!hToolsMenu) return;

    // Find the "Apply Autocorrections" popup — identified by
    // ID_TOOLS_APPLY_AUTOCORRECTIONS or by searching for a popup whose first
    // item has an ID in the autocorrection range.
    // Strategy: iterate popups until we find one whose first item id is in
    // [ID_TOOLS_AUTOCORRECTION_BASE, ID_TOOLS_AUTOCORRECTION_BASE+MAX_AUTOCORRECTION_TABLES)
    // or equals ID_TOOLS_APPLY_AUTOCORRECTIONS; fall back to the third popup found.
    HMENU hAcMenu = NULL;
    int toolsItemCount = GetMenuItemCount(hToolsMenu);
    int popupCount = 0;
    for (int i = 0; i < toolsItemCount; i++) {
        HMENU hSub = GetSubMenu(hToolsMenu, i);
        if (!hSub) continue;
        popupCount++;
        if (popupCount == 3) {   // third popup = autocorrections (filter is 1st, template 2nd — but
                                  // template menu is added at runtime; check by item ID range)
            UINT firstId = GetMenuItemID(hSub, 0);
            if (firstId == (UINT)ID_TOOLS_AUTOCORRECTION_BASE ||
                (firstId >= (UINT)ID_TOOLS_AUTOCORRECTION_BASE &&
                 firstId < (UINT)(ID_TOOLS_AUTOCORRECTION_BASE + MAX_AUTOCORRECTION_TABLES))) {
                hAcMenu = hSub;
                break;
            }
        }
        // Check any popup whose first item is in the autocorrection ID range
        UINT firstId = GetMenuItemID(hSub, 0);
        if (firstId >= (UINT)ID_TOOLS_AUTOCORRECTION_BASE &&
            firstId <  (UINT)(ID_TOOLS_AUTOCORRECTION_BASE + MAX_AUTOCORRECTION_TABLES)) {
            hAcMenu = hSub;
            break;
        }
    }
    if (!hAcMenu) return;

    // Clear existing items
    while (GetMenuItemCount(hAcMenu) > 0) {
        DeleteMenu(hAcMenu, 0, MF_BYPOSITION);
    }

    if (g_AutocorrectionTables.empty()) {
        WCHAR szNoAc[128];
        LoadStringResource(IDS_NO_AUTOCORRECTIONS, szNoAc, 128);
        AppendMenu(hAcMenu, MF_STRING | MF_GRAYED, ID_TOOLS_AUTOCORRECTION_BASE, szNoAc);
        return;
    }

    for (int i = 0; i < (int)g_AutocorrectionTables.size() && i < MAX_AUTOCORRECTION_TABLES; i++) {
        const AutocorrectionTable& tbl = g_AutocorrectionTables[i];
        WCHAR szMenuText[MAX_AUTOCORRECTION_NAME + MAX_AUTOCORRECTION_DESC + 4];
        const WCHAR* pszName = tbl.szLocalizedName[0] ? tbl.szLocalizedName : tbl.szName;
        const WCHAR* pszDesc = tbl.szLocalizedDescription[0] ? tbl.szLocalizedDescription : tbl.szDescription;
        if (g_bShowMenuDescriptions && pszDesc[0] != L'\0') {
            _snwprintf(szMenuText, _countof(szMenuText), L"%s: %s", pszName, pszDesc);
        } else {
            wcscpy_s(szMenuText, _countof(szMenuText), pszName);
        }
        szMenuText[_countof(szMenuText) - 1] = L'\0';
        AppendMenu(hAcMenu, MF_STRING, ID_TOOLS_AUTOCORRECTION_BASE + i, szMenuText);
    }
}

//============================================================================
// LoadAddons - Scan addons/ subdirectory and load filters + templates
// Builds a unified source list (main INI first, then addons sorted by name)
// and calls LoadFilters/LoadTemplates with the combined list.
// Note: __attribute__((optimize("O1"))) works around a GCC LTO/DSE ICE that
// fires at -Os when this function contains three parallel vector sets of the
// same shape (filter/template/autocorrection).  No behaviour change.
//============================================================================
#ifdef __GNUC__
__attribute__((optimize("O1")))
#endif
void LoadAddons()
{
    EnsureIniCacheLoaded();

    // Reset warnings flag; LogAddonMessage will set it if needed
    g_bAddonWarnings = FALSE;

    // Source lists — main INI is always first
    std::vector<INISource> filterSources;
    std::vector<INISource> templateSources;
    std::vector<INISource> autocorrectionSources;

    // Buffers to keep addon INI data alive during loading
    std::vector<std::wstring> addonFilterBuffers;
    std::vector<std::wstring> addonTemplateBuffers;
    std::vector<std::wstring> addonAutocorrectionBuffers;

    // Main INI as first source
    {
        INISource mainSrc;
        mainSrc.pszData = g_IniCache.data.c_str();
        mainSrc.szSourceDir[0] = L'\0';
        filterSources.push_back(mainSrc);
        templateSources.push_back(mainSrc);
        autocorrectionSources.push_back(mainSrc);
    }

    // Get exe directory and build addons path
    WCHAR szExeDir[MAX_PATH];
    GetExeDirectory(szExeDir, MAX_PATH);

    WCHAR szAddonsDir[MAX_PATH];
    _snwprintf(szAddonsDir, MAX_PATH, L"%s\\addons", szExeDir);
    szAddonsDir[MAX_PATH - 1] = L'\0';

    // Scan addons directory for subdirectories
    WCHAR szSearchPath[MAX_PATH];
    _snwprintf(szSearchPath, MAX_PATH, L"%s\\*", szAddonsDir);
    szSearchPath[MAX_PATH - 1] = L'\0';

    WIN32_FIND_DATA fd;
    HANDLE hFind = FindFirstFile(szSearchPath, &fd);
    int nAddonPacks = 0;

    if (hFind != INVALID_HANDLE_VALUE) {
        // Collect directory names first, then sort alphabetically
        std::vector<std::wstring> addonDirs;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            addonDirs.push_back(fd.cFileName);
        } while (FindNextFile(hFind, &fd));
        FindClose(hFind);

        std::sort(addonDirs.begin(), addonDirs.end());

        for (size_t i = 0; i < addonDirs.size(); i++) {
            WCHAR szPackDir[MAX_PATH];
            _snwprintf(szPackDir, MAX_PATH, L"%s\\%s", szAddonsDir, addonDirs[i].c_str());
            szPackDir[MAX_PATH - 1] = L'\0';

            BOOL bHasContent = FALSE;

            // Try filters.ini
            WCHAR szFiltersIni[MAX_PATH];
            _snwprintf(szFiltersIni, MAX_PATH, L"%s\\filters.ini", szPackDir);
            szFiltersIni[MAX_PATH - 1] = L'\0';

            std::wstring filterBuf;
            if (LoadINIFileToBuffer(szFiltersIni, filterBuf) && !filterBuf.empty()) {
                addonFilterBuffers.push_back(filterBuf);
                INISource src;
                // pszData will be fixed below after all push_backs
                src.pszData = NULL;
                wcscpy(src.szSourceDir, szPackDir);
                filterSources.push_back(src);
                bHasContent = TRUE;
            }

            // Try templates.ini
            WCHAR szTemplatesIni[MAX_PATH];
            _snwprintf(szTemplatesIni, MAX_PATH, L"%s\\templates.ini", szPackDir);
            szTemplatesIni[MAX_PATH - 1] = L'\0';

            std::wstring templateBuf;
            if (LoadINIFileToBuffer(szTemplatesIni, templateBuf) && !templateBuf.empty()) {
                addonTemplateBuffers.push_back(templateBuf);
                INISource src;
                src.pszData = NULL;
                wcscpy(src.szSourceDir, szPackDir);
                templateSources.push_back(src);
                bHasContent = TRUE;
            }

            // Try autocorrections.ini
            WCHAR szAutocorrectionsIni[MAX_PATH];
            _snwprintf(szAutocorrectionsIni, MAX_PATH, L"%s\\autocorrections.ini", szPackDir);
            szAutocorrectionsIni[MAX_PATH - 1] = L'\0';

            std::wstring autocorrectionBuf;
            if (LoadINIFileToBuffer(szAutocorrectionsIni, autocorrectionBuf) && !autocorrectionBuf.empty()) {
                addonAutocorrectionBuffers.push_back(autocorrectionBuf);
                INISource src;
                src.pszData = NULL;
                wcscpy(src.szSourceDir, szPackDir);
                autocorrectionSources.push_back(src);
                bHasContent = TRUE;
            }

            if (bHasContent) nAddonPacks++;
        }
    }

    // Fix up pszData pointers now that vectors are stable
    // filterSources[0] is main INI (already correct)
    // filterSources[1..] correspond to addonFilterBuffers[0..]
    for (size_t i = 1; i < filterSources.size(); i++) {
        filterSources[i].pszData = addonFilterBuffers[i - 1].c_str();
    }
    for (size_t i = 1; i < templateSources.size(); i++) {
        templateSources[i].pszData = addonTemplateBuffers[i - 1].c_str();
    }
    for (size_t i = 1; i < autocorrectionSources.size(); i++) {
        autocorrectionSources[i].pszData = addonAutocorrectionBuffers[i - 1].c_str();
    }

    // Load filters, templates and autocorrections from all sources
    LoadFilters(filterSources);
    LoadTemplates(templateSources);
    LoadFileTypes(templateSources);  // needs the templates: their extensions are types too
    g_AutocorrectionTables.clear();
    LoadAutocorrectionTables(autocorrectionSources);

    // Show status bar summary
    if (nAddonPacks > 0) {
        // Count addon-sourced items (those with non-empty szSourceDir)
        int nAddonFilters = 0, nAddonTemplates = 0, nAddonAutocorrections = 0;
        for (int i = 0; i < g_nFilterCount; i++) {
            if (g_Filters[i].szSourceDir[0] != L'\0') nAddonFilters++;
        }
        for (int i = 0; i < g_nTemplateCount; i++) {
            if (g_Templates[i].szSourceDir[0] != L'\0') nAddonTemplates++;
        }
        for (int i = 0; i < (int)g_AutocorrectionTables.size(); i++) {
            if (g_AutocorrectionTables[i].szSourceDir[0] != L'\0') nAddonAutocorrections++;
        }

        WCHAR szTpl[256];
        LoadStringResource(IDS_ADDON_STATUS, szTpl, 256);
        _snwprintf(g_szAddonStatus, 256, szTpl, nAddonPacks, nAddonFilters, nAddonTemplates, nAddonAutocorrections);
        g_szAddonStatus[255] = L'\0';
        if (g_hWndStatus) {
            SendMessage(g_hWndStatus, SB_SETTEXT, 0, (LPARAM)g_szAddonStatus);
        }
    } else {
        g_szAddonStatus[0] = L'\0';
    }

    // Show output pane only if warnings were logged
    if (g_bAddonWarnings && g_hWndOutputPane) {
        ShowOutputPane();
    }
}

//============================================================================
// ReloadAddons - Full reload: clear all filters/templates, re-read main INI
// + all addons, rebuild menus, restore state.
//============================================================================
void ReloadAddons()
{
    // Preserve current selections by name (they will be restored by LoadFilters)
    // Save and re-read INI cache
    EnsureIniCacheLoaded();

    // Clear output pane for fresh log
    if (g_hWndOutputPane) {
        SetWindowText(g_hWndOutputPane, L"");
    }

    // LoadAddons does: LoadFilters + LoadTemplates with combined sources
    LoadAddons();

    // Rebuild menus and UI
    BuildFilterMenu(g_hWndMain);
    BuildTemplateMenu(g_hWndMain);
    BuildFileNewMenu(g_hWndMain);
    BuildAutocorrectionMenu(g_hWndMain);

    // Rebuild accelerator table (templates may have changed shortcuts)
    if (g_hAccel) {
        DestroyAcceleratorTable(g_hAccel);
        g_hAccel = NULL;
    }
    g_hAccel = BuildAcceleratorTable();

    UpdateFilterDisplay();
    UpdateMenuStates(g_hWndMain);
}


//============================================================================
// ValidateFilter - Validates a filter configuration and returns error message
//============================================================================
BOOL ValidateFilter(const FilterInfo* filter, int filterIndex, WCHAR* errorMsg, int errorMsgSize)
{
    // Ensure output buffer is always valid (callers may check wcslen on success)
    if (errorMsg && errorMsgSize > 0) errorMsg[0] = L'\0';

    // Check if filter has a name
    if (filter->szName[0] == L'\0') {
        _snwprintf(errorMsg, errorMsgSize,
                   L"Filter %d: Missing required 'Name' parameter", filterIndex + 1);
        errorMsg[errorMsgSize - 1] = L'\0';
        return FALSE;
    }
    
    // Check if filter has a command
    if (filter->szCommand[0] == L'\0') {
        _snwprintf(errorMsg, errorMsgSize,
                   L"Filter %d (%s): Missing required 'Command' parameter",
                   filterIndex + 1, filter->szName);
        errorMsg[errorMsgSize - 1] = L'\0';
        return FALSE;
    }
    
    // Validate action-specific parameters
    switch (filter->action) {
        case FILTER_ACTION_INSERT:
            // Insert mode should be valid (already validated during parsing)
            break;
            
        case FILTER_ACTION_DISPLAY:
            // Display mode should be valid (already validated during parsing)
            break;
            
        case FILTER_ACTION_CLIPBOARD:
            // Clipboard mode should be valid (already validated during parsing)
            break;
            
        case FILTER_ACTION_NONE:
            // No additional validation needed
            break;
            
        case FILTER_ACTION_REPL:
            // REPL filters should have a PromptEnd setting
            // (already loaded with default "> " if not specified)
            break;
            
        default:
            _snwprintf(errorMsg, errorMsgSize,
                       L"Filter %d (%s): Invalid action type",
                       filterIndex + 1, filter->szName);
            errorMsg[errorMsgSize - 1] = L'\0';
            return FALSE;
    }
    
    // Warn if description is missing (not an error, but recommended for accessibility)
    if (filter->szDescription[0] == L'\0') {
        _snwprintf(errorMsg, errorMsgSize,
                   L"Filter %d (%s): Warning - Missing 'Description' parameter (recommended for accessibility)",
                   filterIndex + 1, filter->szName);
        errorMsg[errorMsgSize - 1] = L'\0';
        // Return TRUE anyway - this is just a warning
    }
    
    return TRUE;
}

//============================================================================
// SaveCurrentFilter - Save currently selected filter to INI file
//============================================================================
void SaveCurrentFilter()
{
    // Get path to INI file
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    // Determine classic filter name to save
    WCHAR szFilterName[MAX_FILTER_NAME] = L"";
    if (g_nCurrentFilter >= 0 && g_nCurrentFilter < g_nFilterCount) {
        wcscpy_s(szFilterName, MAX_FILTER_NAME, g_Filters[g_nCurrentFilter].szName);
    }
    // If g_nCurrentFilter is -1 or invalid, szFilterName stays empty (means "None")
    
    // Determine REPL filter name to save
    WCHAR szREPLFilterName[MAX_FILTER_NAME] = L"";
    if (g_nSelectedREPLFilter >= 0 && g_nSelectedREPLFilter < g_nFilterCount) {
        wcscpy_s(szREPLFilterName, MAX_FILTER_NAME, g_Filters[g_nSelectedREPLFilter].szName);
    }
    
    WriteINIValue(szIniPath, L"Settings", L"CurrentFilter", szFilterName);
    WriteINIValue(szIniPath, L"Settings", L"CurrentREPLFilter", szREPLFilterName);
}

//============================================================================
// SaveCurrentREPLFilter - Save selected REPL filter to INI file
//============================================================================
void SaveCurrentREPLFilter()
{
    // Get path to INI file
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    // Determine REPL filter name to save
    WCHAR szREPLFilterName[MAX_FILTER_NAME] = L"";
    if (g_nSelectedREPLFilter >= 0 && g_nSelectedREPLFilter < g_nFilterCount) {
        wcscpy_s(szREPLFilterName, MAX_FILTER_NAME, g_Filters[g_nSelectedREPLFilter].szName);
    }
    
    WriteINIValue(szIniPath, L"Settings", L"CurrentREPLFilter", szREPLFilterName);
}

//============================================================================
// UpdateFilterDisplay - Update status bar with current filter info
//============================================================================
void UpdateFilterDisplay()
{
    if (!g_hWndStatus) return;
    
    WCHAR szFilter[512];
    WCHAR szInteractive[32], szFilterLabel[32], szNone[32];
    
    // Load localized labels
    LoadStringResource(IDS_STATUS_INTERACTIVE, szInteractive, 32);
    LoadStringResource(IDS_STATUS_FILTER, szFilterLabel, 32);
    LoadStringResource(IDS_STATUS_FILTER_NONE, szNone, 32);
    
    BOOL hasREPL = FALSE;
    BOOL hasClassic = FALSE;
    
    if (g_bREPLMode && g_nCurrentREPLFilter >= 0 && g_nCurrentREPLFilter < g_nFilterCount) {
        // Show running REPL filter
        hasREPL = TRUE;
    } else if (g_nSelectedREPLFilter >= 0 && g_nSelectedREPLFilter < g_nFilterCount) {
        // Show selected REPL filter (not yet started)
        hasREPL = TRUE;
    }
    
    if (g_nCurrentFilter >= 0 && 
        g_nCurrentFilter < g_nFilterCount &&
        g_Filters[g_nCurrentFilter].action != FILTER_ACTION_REPL) {
        // Show selected classic filter
        hasClassic = TRUE;
    }
    
    // Build display string
    if (hasREPL && hasClassic) {
        // Both REPL and classic filter
        if (g_bREPLMode) {
            _snwprintf(szFilter, 512, L"[%s: %s] [%s: %s]",
                szInteractive, g_Filters[g_nCurrentREPLFilter].szLocalizedName,
                szFilterLabel, g_Filters[g_nCurrentFilter].szLocalizedName);
        } else {
            _snwprintf(szFilter, 512, L"[%s: %s] [%s: %s]",
                szInteractive, g_Filters[g_nSelectedREPLFilter].szLocalizedName,
                szFilterLabel, g_Filters[g_nCurrentFilter].szLocalizedName);
        }
    } else if (hasREPL) {
        // REPL filter only
        if (g_bREPLMode) {
            _snwprintf(szFilter, 512, L"[%s: %s]",
                szInteractive, g_Filters[g_nCurrentREPLFilter].szLocalizedName);
        } else {
            _snwprintf(szFilter, 512, L"[%s: %s]",
                szInteractive, g_Filters[g_nSelectedREPLFilter].szLocalizedName);
        }
    } else if (hasClassic) {
        // Classic filter only
        _snwprintf(szFilter, 512, L"[%s: %s]", 
            szFilterLabel, g_Filters[g_nCurrentFilter].szLocalizedName);
    } else {
        // No filter selected
        _snwprintf(szFilter, 512, L"[%s: %s]", szFilterLabel, szNone);
    }
    
    SendMessage(g_hWndStatus, SB_SETTEXT, (WPARAM)1, (LPARAM)szFilter);
}

//============================================================================
// UpdateMenuStates - Enable/disable menu items based on current state
//============================================================================
void UpdateMenuStates(HWND hwnd)
{
    HMENU hMenu = GetMenu(hwnd);
    if (!hMenu) return;
    
    BOOL enableExecute = FALSE;
    BOOL enableStartREPL = FALSE;
    BOOL enableExitREPL = FALSE;
    
    if (g_bREPLMode) {
        // In REPL mode
        enableExitREPL = TRUE;
        
        // Allow executing classic filters while in REPL (but not in read-only mode)
        if (!g_bReadOnly &&
            g_nCurrentFilter >= 0 && 
            g_nCurrentFilter < g_nFilterCount &&
            g_Filters[g_nCurrentFilter].action != FILTER_ACTION_REPL) {
            enableExecute = TRUE;
        }
        
        // Can't start another REPL while one is running
        enableStartREPL = FALSE;
    } else {
        // Not in REPL mode
        
        // Enable Execute if a classic filter is selected and not in read-only mode
        // (display/clipboard/none filters work in read-only, insert filters don't)
        if (g_nCurrentFilter >= 0 && 
            g_nCurrentFilter < g_nFilterCount &&
            g_Filters[g_nCurrentFilter].action != FILTER_ACTION_REPL) {
            if (g_bReadOnly) {
                // Only enable non-insert filters in read-only mode
                if (g_Filters[g_nCurrentFilter].action != FILTER_ACTION_INSERT) {
                    enableExecute = TRUE;
                }
            } else {
                enableExecute = TRUE;
            }
        }
        
        // Enable Start Interactive if a REPL filter is selected and not in read-only mode
        if (!g_bReadOnly &&
            g_nSelectedREPLFilter >= 0 && 
            g_nSelectedREPLFilter < g_nFilterCount &&
            g_Filters[g_nSelectedREPLFilter].action == FILTER_ACTION_REPL) {
            enableStartREPL = TRUE;
        }
    }
    
    EnableMenuItem(hMenu, ID_TOOLS_EXECUTEFILTER, 
        enableExecute ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(hMenu, ID_TOOLS_START_INTERACTIVE, 
        enableStartREPL ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(hMenu, ID_TOOLS_EXIT_INTERACTIVE, 
        enableExitREPL ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(hMenu, ID_SEARCH_REPLACE,
        g_bReadOnly ? MF_GRAYED : MF_ENABLED);
    EnableMenuItem(hMenu, ID_SEARCH_GOTO_LINE,
        MF_ENABLED);
    EnableMenuItem(hMenu, ID_SEARCH_CLEAR_BOOKMARKS,
        g_nBookmarkCount > 0 ? MF_ENABLED : MF_GRAYED);
    
    DrawMenuBar(hwnd);
}

//============================================================================
// LoadMRU - Load Most Recently Used file list from INI
//============================================================================
void LoadMRU()
{
    // Get path to INI file
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    
    // Load up to MAX_MRU files
    g_nMRUCount = 0;
    for (int i = 0; i < MAX_MRU; i++) {
        WCHAR szKey[16];
        _snwprintf(szKey, 16, L"File%d", i + 1);
        
        WCHAR szPath[EXTENDED_PATH_MAX];
        ReadINIValue(szIniPath, L"MRU", szKey, szPath, EXTENDED_PATH_MAX, L"");
        
        if (szPath[0] != L'\0') {
            wcscpy_s(g_MRU[g_nMRUCount], EXTENDED_PATH_MAX, szPath);
            g_nMRUCount++;
        }
    }
}

//============================================================================
// SaveMRU - Save Most Recently Used file list to INI
//============================================================================
void SaveMRU()
{
    // Get path to INI file
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);

    std::wstring mruSection = L"[MRU]\r\n";
    for (int i = 0; i < g_nMRUCount; i++) {
        AppendIndexedLine(mruSection, L"File", i + 1, g_MRU[i]);
    }
    
    ReplaceINISection(szIniPath, L"MRU", mruSection);
}

//============================================================================
// AddToMRU - Add a file path to the MRU list
//============================================================================
void AddToMRU(LPCWSTR pszFilePath)
{
    if (!pszFilePath || pszFilePath[0] == L'\0') {
        return;
    }
    
    // Don't add to MRU if /nomru command-line option was specified
    if (g_bNoMRU) {
        return;
    }
    
    // Check if file already exists in MRU and remove it
    int existingIndex = -1;
    for (int i = 0; i < g_nMRUCount; i++) {
        if (_wcsicmp(g_MRU[i], pszFilePath) == 0) {
            existingIndex = i;
            break;
        }
    }
    
    // If found, remove it (we'll add it to the top)
    if (existingIndex != -1) {
        for (int i = existingIndex; i < g_nMRUCount - 1; i++) {
            wcscpy_s(g_MRU[i], EXTENDED_PATH_MAX, g_MRU[i + 1]);
        }
        g_nMRUCount--;
    }
    
    // Shift everything down to make room at the top
    if (g_nMRUCount >= MAX_MRU) {
        g_nMRUCount = MAX_MRU - 1;
    }
    
    for (int i = g_nMRUCount; i > 0; i--) {
        wcscpy_s(g_MRU[i], EXTENDED_PATH_MAX, g_MRU[i - 1]);
    }
    
    // Add new file at the top
    wcscpy_s(g_MRU[0], EXTENDED_PATH_MAX, pszFilePath);
    g_nMRUCount++;
    
    // Save to INI
    SaveMRU();
    
    // Update menu
    UpdateMRUMenu(g_hWndMain);
}

//============================================================================
// ClearAllResumeFiles - Delete every file in GetRichEditorTempDir() and clear
// the [Resume] INI entry. Extracted out of WndProc's WM_COMMAND switch (was
// declared inline with 3 EXTENDED_PATH_MAX / ~64 KB stack buffers, which,
// combined with other large inline buffers elsewhere in the same giant
// switch statement, could overflow the stack in unoptimized/debug builds —
// MSVC does not reuse stack slots across mutually-exclusive case blocks the
// way an optimizing release build does, so every such buffer's size is
// effectively summed into WndProc's single stack frame regardless of which
// case actually executes).
//============================================================================
void ClearAllResumeFiles(HWND hwnd)
{
    // If currently editing a resumed file, save or discard it first.
    if (g_bIsResumedFile && !PromptSaveChanges()) return;
    WCHAR szDir[EXTENDED_PATH_MAX];
    if (GetRichEditorTempDir(szDir, EXTENDED_PATH_MAX)) {
        // Delete every file in the directory (all are RichEditor-managed).
        WCHAR szPattern[EXTENDED_PATH_MAX];
        _snwprintf(szPattern, EXTENDED_PATH_MAX, L"%s*", szDir);
        szPattern[EXTENDED_PATH_MAX - 1] = L'\0';
        WIN32_FIND_DATA wfd;
        HANDLE hFind = FindFirstFile(szPattern, &wfd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(wfd.cFileName, L".") == 0 ||
                    wcscmp(wfd.cFileName, L"..") == 0) continue;
                if (wfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                WCHAR szFull[EXTENDED_PATH_MAX];
                _snwprintf(szFull, EXTENDED_PATH_MAX, L"%s%s",
                           szDir, wfd.cFileName);
                szFull[EXTENDED_PATH_MAX - 1] = L'\0';
                DeleteFile(szFull);
            } while (FindNextFile(hFind, &wfd));
            FindClose(hFind);
        }
        ClearResumeFromINI();
        BuildResumeFilesMenu(hwnd);
    }
}

//============================================================================
// SaveZoomLevelToINI - Persist the current RichEdit zoom percentage to the
// [Settings] Zoom= key. Extracted out of WndProc's WM_DESTROY handler for the
// same reason as ClearAllResumeFiles (see its comment): an EXTENDED_PATH_MAX
// stack buffer declared inline in a WndProc case block permanently occupies
// space in WndProc's stack frame in unoptimized/debug builds, regardless of
// whether that case ever executes.
//============================================================================
void SaveZoomLevelToINI()
{
    WCHAR szIniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(szIniPath, EXTENDED_PATH_MAX);
    DWORD nNum = 0, nDen = 0;
    BOOL bZoomed = (BOOL)SendMessage(g_hWndEdit, EM_GETZOOM, (WPARAM)&nNum, (LPARAM)&nDen);
    int zoomPct = 100;
    if (bZoomed && nNum > 0 && nDen > 0)
        zoomPct = MulDiv((int)nNum, 100, (int)nDen);
    WCHAR szZoom[16];
    _snwprintf(szZoom, 16, L"%d", zoomPct);
    WriteINIValue(szIniPath, L"Settings", L"Zoom", szZoom);
}

//============================================================================
// BuildResumeFilesMenu - Build (or refresh) the File→Open Resume File submenu.
// Enumerates all files in GetRichEditorTempDir() (every file there is
// RichEditor-managed) and populates the submenu, sorted alphabetically.
// When the directory is absent or empty the parent menu item is grayed.
// Also rebuilds g_szResumeFiles[] used by the WM_COMMAND dispatcher.
//============================================================================
void BuildResumeFilesMenu(HWND hwnd)
{
    HMENU hMenu = GetMenu(hwnd);
    if (!hMenu) return;
    HMENU hFileMenu = GetSubMenu(hMenu, 0);
    if (!hFileMenu) return;

    // Find the position of ID_FILE_OPENRESUME in the File menu.
    int parentPos = -1;
    int fileItemCount = GetMenuItemCount(hFileMenu);
    for (int i = 0; i < fileItemCount; i++) {
        if (GetMenuItemID(hFileMenu, i) == ID_FILE_OPENRESUME) {
            parentPos = i;
            break;
        }
    }
    if (parentPos == -1) return;  // item not found (unexpected)

    // Obtain or create the submenu attached to the parent item.
    HMENU hSub = GetSubMenu(hFileMenu, parentPos);
    if (!hSub) {
        hSub = CreatePopupMenu();
        if (!hSub) return;
        // Replace the flat MENUITEM with a POPUP.
        WCHAR szLabel[128];
        LoadStringResource(IDS_MENU_OPENRESUME, szLabel, 128);
        DeleteMenu(hFileMenu, parentPos, MF_BYPOSITION);
        InsertMenu(hFileMenu, parentPos,
                   MF_BYPOSITION | MF_STRING | MF_POPUP,
                   (UINT_PTR)hSub, szLabel);
    } else {
        // Clear existing items.
        while (GetMenuItemCount(hSub) > 0)
            DeleteMenu(hSub, 0, MF_BYPOSITION);
    }

    // Scan the temp directory.
    WCHAR szDir[EXTENDED_PATH_MAX];
    g_nResumeFileCount = 0;

    BOOL bHasDir = GetRichEditorTempDir(szDir, EXTENDED_PATH_MAX);
    if (bHasDir) {
        WCHAR szPattern[EXTENDED_PATH_MAX];
        _snwprintf(szPattern, EXTENDED_PATH_MAX, L"%s*", szDir);
        szPattern[EXTENDED_PATH_MAX - 1] = L'\0';

        WIN32_FIND_DATA wfd;
        HANDLE hFind = FindFirstFile(szPattern, &wfd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(wfd.cFileName, L".") == 0 ||
                    wcscmp(wfd.cFileName, L"..") == 0) continue;
                if (wfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                if (g_nResumeFileCount >= MAX_RESUME_FILES) break;
                _snwprintf(g_szResumeFiles[g_nResumeFileCount],
                           EXTENDED_PATH_MAX, L"%s%s", szDir, wfd.cFileName);
                g_szResumeFiles[g_nResumeFileCount][EXTENDED_PATH_MAX - 1] = L'\0';
                g_nResumeFileCount++;
            } while (FindNextFile(hFind, &wfd));
            FindClose(hFind);
        }

        // Sort alphabetically by filename (case-insensitive).
        for (int i = 0; i < g_nResumeFileCount - 1; i++) {
            for (int j = i + 1; j < g_nResumeFileCount; j++) {
                LPCWSTR pA = wcsrchr(g_szResumeFiles[i], L'\\');
                LPCWSTR pB = wcsrchr(g_szResumeFiles[j], L'\\');
                pA = pA ? pA + 1 : g_szResumeFiles[i];
                pB = pB ? pB + 1 : g_szResumeFiles[j];
                if (_wcsicmp(pA, pB) > 0) {
                    WCHAR szTmp[EXTENDED_PATH_MAX];
                    wcscpy(szTmp, g_szResumeFiles[i]);
                    wcscpy(g_szResumeFiles[i], g_szResumeFiles[j]);
                    wcscpy(g_szResumeFiles[j], szTmp);
                }
            }
        }
    }

    if (g_nResumeFileCount == 0) {
        // No files — gray the parent item so the submenu arrow is not shown.
        EnableMenuItem(hFileMenu, parentPos,
                       MF_BYPOSITION | MF_GRAYED);
        DrawMenuBar(hwnd);
        return;
    }

    // Populate submenu with filenames only (no path).
    EnableMenuItem(hFileMenu, parentPos, MF_BYPOSITION | MF_ENABLED);
    for (int i = 0; i < g_nResumeFileCount; i++) {
        LPCWSTR pszName = wcsrchr(g_szResumeFiles[i], L'\\');
        pszName = pszName ? pszName + 1 : g_szResumeFiles[i];
        AppendMenu(hSub, MF_STRING, ID_FILE_OPENRESUME_BASE + i, pszName);
    }

    // Separator + Delete item.
    AppendMenu(hSub, MF_SEPARATOR, 0, NULL);
    WCHAR szClear[128];
    LoadStringResource(IDS_OPENRESUME_CLEAR, szClear, 128);
    AppendMenu(hSub, MF_STRING, ID_FILE_OPENRESUME_CLEAR, szClear);

    DrawMenuBar(hwnd);
}

//============================================================================
// UpdateMRUMenu - Update the File menu with MRU items
//============================================================================
void UpdateMRUMenu(HWND hwnd)
{
    HMENU hMenu = GetMenu(hwnd);
    if (!hMenu) return;
    
    // Find File menu (first submenu)
    HMENU hFileMenu = GetSubMenu(hMenu, 0);
    if (!hFileMenu) return;
    
    // Remove existing MRU items and separator
    // Work backwards to avoid index shifting issues
    int itemCount = GetMenuItemCount(hFileMenu);
    for (int i = itemCount - 1; i >= 0; i--) {
        UINT itemID = GetMenuItemID(hFileMenu, i);
        if (itemID >= ID_FILE_MRU_BASE && itemID < ID_FILE_MRU_BASE + MAX_MRU) {
            DeleteMenu(hFileMenu, i, MF_BYPOSITION);
        } else if (itemID == (UINT)-1) {
            // Check if this is a separator just before Exit
            if (i < itemCount - 1) {
                UINT nextID = GetMenuItemID(hFileMenu, i + 1);
                if (nextID == ID_FILE_EXIT) {
                    DeleteMenu(hFileMenu, i, MF_BYPOSITION);
                }
            }
        }
    }
    
    // If no MRU items, nothing more to do
    if (g_nMRUCount == 0) {
        DrawMenuBar(hwnd);
        return;
    }
    
    // Find position of Exit menu item
    itemCount = GetMenuItemCount(hFileMenu);
    int exitPos = -1;
    for (int i = 0; i < itemCount; i++) {
        if (GetMenuItemID(hFileMenu, i) == ID_FILE_EXIT) {
            exitPos = i;
            break;
        }
    }
    
    if (exitPos == -1) return; // Exit not found
    
    // Add separator before Exit
    InsertMenu(hFileMenu, exitPos, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
    exitPos++; // Adjust for the separator we just added
    
    // Add MRU items (up to 10)
    for (int i = 0; i < g_nMRUCount; i++) {
        // Extract just the filename for display
        WCHAR szDisplay[MAX_PATH];
        LPCWSTR pszFileName = wcsrchr(g_MRU[i], L'\\');
        if (!pszFileName) {
            pszFileName = wcsrchr(g_MRU[i], L'/');
        }
        if (pszFileName) {
            pszFileName++; // Skip the slash
        } else {
            pszFileName = g_MRU[i]; // No path separator found
        }
        
        // Format as "&1 filename.txt" (with accelerator)
        _snwprintf(szDisplay, MAX_PATH, L"&%d %s", i + 1, pszFileName);
        
        // Insert before Exit
        InsertMenu(hFileMenu, exitPos + i, MF_BYPOSITION | MF_STRING, 
                   ID_FILE_MRU_BASE + i, szDisplay);
    }
    
    DrawMenuBar(hwnd);
}

//============================================================================
// BuildFilterMenu - Build dynamic filter submenu
//============================================================================
void BuildFilterMenu(HWND hwnd)
{
    HMENU hMenu = GetMenu(hwnd);
    if (!hMenu) return;
    
    // Find Tools menu by looking for the menu containing ID_TOOLS_EXECUTEFILTER
    int toolsMenuPos = -1;
    int menuCount = GetMenuItemCount(hMenu);
    for (int i = 0; i < menuCount; i++) {
        HMENU hSubMenu = GetSubMenu(hMenu, i);
        if (hSubMenu) {
            // Check if this submenu contains our Tools menu items
            int subItemCount = GetMenuItemCount(hSubMenu);
            for (int j = 0; j < subItemCount; j++) {
                if (GetMenuItemID(hSubMenu, j) == ID_TOOLS_EXECUTEFILTER) {
                    toolsMenuPos = i;
                    break;
                }
            }
            if (toolsMenuPos != -1) break;
        }
    }
    
    if (toolsMenuPos == -1) return;
    
    HMENU hToolsMenu = GetSubMenu(hMenu, toolsMenuPos);
    if (!hToolsMenu) return;
    
    // Find "Select Filter" submenu - it's the first submenu (popup) in Tools menu
    int selectFilterPos = -1;
    int toolsItemCount = GetMenuItemCount(hToolsMenu);
    for (int i = 0; i < toolsItemCount; i++) {
        HMENU hSubMenu = GetSubMenu(hToolsMenu, i);
        if (hSubMenu) {
            // This is the Select Filter submenu (first popup we find)
            selectFilterPos = i;
            break;
        }
    }
    
    if (selectFilterPos == -1) return;
    
    HMENU hFilterMenu = GetSubMenu(hToolsMenu, selectFilterPos);
    if (!hFilterMenu) return;
    
    // Clear existing filter menu items
    while (GetMenuItemCount(hFilterMenu) > 0) {
        DeleteMenu(hFilterMenu, 0, MF_BYPOSITION);
    }
    
    // Add filters or "No filters" message
    if (g_nFilterCount == 0) {
        WCHAR szNoFilters[128];
        LoadStringResource(IDS_NO_FILTERS_CONFIGURED, szNoFilters, 128);
        AppendMenu(hFilterMenu, MF_STRING | MF_GRAYED, ID_TOOLS_FILTER_BASE, szNoFilters);
    } else {
        // Build category map: category name -> list of filter indices
        struct CategoryInfo {
            WCHAR szName[MAX_FILTER_CATEGORY];         // plain name, used for grouping
            WCHAR szDisplayName[MAX_FILTER_CATEGORY];  // localized name, used for display
            int filterIndices[MAX_FILTERS];
            int count;
        };
        CategoryInfo categories[32];  // Max 32 categories
        int categoryCount = 0;
        int uncategorizedFilters[MAX_FILTERS];  // Filters with no category
        int uncategorizedCount = 0;
        
        // Group filters by category
        for (int i = 0; i < g_nFilterCount; i++) {
            // Check if filter has a category
            if (g_Filters[i].szCategory[0] == L'\0') {
                // No category - add to uncategorized list
                uncategorizedFilters[uncategorizedCount++] = i;
                continue;
            }
            
            // Find existing category or create new one
            int catIndex = -1;
            for (int c = 0; c < categoryCount; c++) {
                if (wcscmp(categories[c].szName, g_Filters[i].szCategory) == 0) {
                    catIndex = c;
                    break;
                }
            }
            
            // Create new category if not found
            if (catIndex == -1) {
                catIndex = categoryCount++;
                wcscpy(categories[catIndex].szName, g_Filters[i].szCategory);
                wcscpy(categories[catIndex].szDisplayName,
                       g_Filters[i].szLocalizedCategory[0] != L'\0'
                           ? g_Filters[i].szLocalizedCategory
                           : g_Filters[i].szCategory);
                categories[catIndex].count = 0;
            } else if (g_Filters[i].szLocalizedCategory[0] != L'\0') {
                // Last localized category name seen for this group wins
                wcscpy(categories[catIndex].szDisplayName, g_Filters[i].szLocalizedCategory);
            }
            
            // Add filter index to category
            categories[catIndex].filterIndices[categories[catIndex].count++] = i;
        }
        
        // Create submenu for each category
        for (int c = 0; c < categoryCount; c++) {
            HMENU hCategoryMenu = CreatePopupMenu();
            
            // Add filters in this category
            for (int f = 0; f < categories[c].count; f++) {
                int filterIndex = categories[c].filterIndices[f];
                UINT flags = MF_STRING;
                // Check both classic filter and REPL filter selection
                if (filterIndex == g_nCurrentFilter || filterIndex == g_nSelectedREPLFilter) {
                    flags |= MF_CHECKED;
                }
                
                // Gray out insert filters and REPL filters in read-only mode
                if (g_bReadOnly && (g_Filters[filterIndex].action == FILTER_ACTION_INSERT || 
                                     g_Filters[filterIndex].action == FILTER_ACTION_REPL)) {
                    flags |= MF_GRAYED;
                }
                
                // Build accessible menu text: "Name: Description" (using localized strings)
                // Add "[Interactive] " prefix for REPL filters
                WCHAR szMenuText[MAX_FILTER_NAME + MAX_FILTER_DESC + 32];
                
                // Check if this is a REPL filter and prepend localized indicator
                if (g_Filters[filterIndex].action == FILTER_ACTION_REPL) {
                    wcscpy(szMenuText, L"[");
                    WCHAR szInteractive[32];
                    LoadStringResource(IDS_STATUS_INTERACTIVE, szInteractive, 32);
                    wcscat(szMenuText, szInteractive);
                    wcscat(szMenuText, L"] ");
                } else {
                    szMenuText[0] = L'\0';
                }
                
                // Append localized name
                wcscat(szMenuText, g_Filters[filterIndex].szLocalizedName);
                
                // Append description if enabled
                if (g_bShowMenuDescriptions && g_Filters[filterIndex].szLocalizedDescription[0] != L'\0') {
                    wcscat(szMenuText, L": ");
                    wcscat(szMenuText, g_Filters[filterIndex].szLocalizedDescription);
                }
                
                AppendMenu(hCategoryMenu, flags, ID_TOOLS_FILTER_BASE + filterIndex, 
                           szMenuText);
            }
            
            // Add category submenu to main filter menu
            AppendMenu(hFilterMenu, MF_STRING | MF_POPUP, (UINT_PTR)hCategoryMenu, 
                       categories[c].szDisplayName);
        }
        
        // Add separator if we have both categorized and uncategorized filters
        if (categoryCount > 0 && uncategorizedCount > 0) {
            AppendMenu(hFilterMenu, MF_SEPARATOR, 0, NULL);
        }
        
        // Add uncategorized filters at root level (below categories)
        for (int i = 0; i < uncategorizedCount; i++) {
            int filterIndex = uncategorizedFilters[i];
            UINT flags = MF_STRING;
            // Check both classic filter and REPL filter selection
            if (filterIndex == g_nCurrentFilter || filterIndex == g_nSelectedREPLFilter) {
                flags |= MF_CHECKED;
            }
            
            // Gray out insert filters and REPL filters in read-only mode
            if (g_bReadOnly && (g_Filters[filterIndex].action == FILTER_ACTION_INSERT || 
                                 g_Filters[filterIndex].action == FILTER_ACTION_REPL)) {
                flags |= MF_GRAYED;
            }
            
            // Build accessible menu text: "Name: Description" (using localized strings)
            // Add "[Interactive] " prefix for REPL filters
            WCHAR szMenuText[MAX_FILTER_NAME + MAX_FILTER_DESC + 32];
            
            // Check if this is a REPL filter and prepend localized indicator
            if (g_Filters[filterIndex].action == FILTER_ACTION_REPL) {
                wcscpy(szMenuText, L"[");
                WCHAR szInteractive[32];
                LoadStringResource(IDS_STATUS_INTERACTIVE, szInteractive, 32);
                wcscat(szMenuText, szInteractive);
                wcscat(szMenuText, L"] ");
            } else {
                szMenuText[0] = L'\0';
            }
            
            // Append localized name
            wcscat(szMenuText, g_Filters[filterIndex].szLocalizedName);
            
            // Append description if enabled
            if (g_bShowMenuDescriptions && g_Filters[filterIndex].szLocalizedDescription[0] != L'\0') {
                wcscat(szMenuText, L": ");
                wcscat(szMenuText, g_Filters[filterIndex].szLocalizedDescription);
            }
            
            AppendMenu(hFilterMenu, flags, ID_TOOLS_FILTER_BASE + filterIndex, szMenuText);
        }
    }
    
    DrawMenuBar(hwnd);
}

//============================================================================
// StartAutosaveTimer - Start or restart the autosave timer
//============================================================================
void StartAutosaveTimer(HWND hwnd)
{
    // Kill existing timer if any
    KillTimer(hwnd, IDT_AUTOSAVE);
    
    // Start timer if interval is set and autosave is enabled
    if (g_bAutosaveEnabled && g_nAutosaveIntervalMinutes > 0) {
        // Convert minutes to milliseconds
        UINT interval = g_nAutosaveIntervalMinutes * 60 * 1000;
        SetTimer(hwnd, IDT_AUTOSAVE, interval, NULL);
    }
}

//============================================================================
// DoAutosave - Perform autosave if file has been modified and has a name
//============================================================================
//============================================================================
// FlashStatusBarMessage - Briefly show pszText in the status bar, restoring
// the previous text after durationMs. Shared by autosave and Reload flashes.
// If a flash is already in progress, the previously-saved text is kept as-is
// (not overwritten with the currently-flashed text), so a second flash
// firing before the first one expires doesn't lose the true original status.
//============================================================================
void FlashStatusBarMessage(LPCWSTR pszText, UINT durationMs)
{
    if (!g_hWndStatus) return;
    if (!g_bStatusFlashActive) {
        SendMessage(g_hWndStatus, SB_GETTEXT, 0, (LPARAM)g_szAutosaveFlashPrevStatus);
        g_bStatusFlashActive = TRUE;
    }
    SendMessage(g_hWndStatus, SB_SETTEXT, 0, (LPARAM)pszText);
    SetTimer(g_hWndMain, IDT_AUTOSAVE_FLASH, durationMs, NULL);
}

void DoAutosave(BOOL bMayNotify)
{
    // Only autosave if:
    // 1. Autosave is enabled
    // 2. Document has been modified
    // 3. Document has a filename (not "Untitled")
    // 4. Not in read-only mode
    // 5. No dialog from our app is currently in foreground
    
    // Check if a dialog from our app has foreground focus
    BOOL bDialogActive = FALSE;
    HWND hwndForeground = GetForegroundWindow();
    if (hwndForeground != NULL && hwndForeground != g_hWndMain) {
        // Check if foreground window is part of our app hierarchy
        if (GetAncestor(hwndForeground, GA_ROOT) == g_hWndMain) {
            bDialogActive = TRUE;  // One of our dialogs is active
        }
    }
    
    if (!g_bAutosaveEnabled || !g_bModified || g_szFileName[0] == L'\0' || g_bReadOnly || bDialogActive || g_bSaveInProgress) {
        return;
    }

    g_bSaveInProgress = TRUE;

    // Save the file silently (passing FALSE to preserve resume file and MRU behavior)
    DWORD dwLastError = 0;
    SaveTextFailure failure = SAVE_TEXT_FAILURE_NONE;
    if (SaveTextFileSilently(g_szFileName, FALSE, &dwLastError, &failure)) {
        // Autosave succeeded - clear the modified flag
        g_bModified = FALSE;
        UpdateTitle();  // Remove asterisk from title bar
        
        // Flash "[Autosaved]" in status bar for 1 second without blocking the UI thread
        WCHAR szFlash[64];
        LoadStringResource(IDS_AUTOSAVED_FLASH, szFlash, 64);
        FlashStatusBarMessage(szFlash, 1000);
    } else if (failure == SAVE_TEXT_FAILURE_ENCODING) {
        // Say it once per document, and only while the user is working here.
        // Otherwise the next timer tick in the foreground says it.
        if (bMayNotify && !g_bAutosaveEncodingTold && GetForegroundWindow() == g_hWndMain) {
            g_bAutosaveEncodingTold = TRUE;
            EncodingMsgBox(IDS_ENCODING_AUTOSAVE, MB_OK | MB_ICONWARNING);
        }
    } else {
        ShowSaveTextFailure(failure, dwLastError);
    }

    g_bSaveInProgress = FALSE;
}

//============================================================================
// REPL Filter Functions (Phase 2.5)
//============================================================================

//============================================================================
// StartREPLFilter - Start an interactive REPL filter session
//============================================================================
void StartREPLFilter(int filterIndex)
{
    // Check if filter index is valid
    if (filterIndex < 0 || filterIndex >= g_nFilterCount) {
        return;
    }
    
    // Check if filter is a REPL filter
    if (g_Filters[filterIndex].action != FILTER_ACTION_REPL) {
        return;
    }
    
    // Check if already in REPL mode
    if (g_bREPLMode) {
        WCHAR szMsg[256], szTitle[64];
        LoadStringResource(IDS_ERROR, szTitle, 64);
        wcscpy(szMsg, L"Already in Interactive Mode. Exit current session first.");
        MessageBox(g_hWndMain, szMsg, szTitle, MB_ICONWARNING);
        return;
    }
    
    // Create pipes for stdin, stdout, stderr
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;
    
    HANDLE hStdoutRead = NULL, hStdoutWrite = NULL;
    HANDLE hStdinRead = NULL, hStdinWrite = NULL;
    HANDLE hStderrRead = NULL, hStderrWrite = NULL;
    
    // Create stdout pipe
    if (!CreatePipe(&hStdoutRead, &hStdoutWrite, &sa, 0)) {
        MsgBoxRes(g_hWndMain, IDS_REPL_FAILED_PIPE_STDOUT, IDS_ERROR, MB_ICONERROR);
        return;
    }
    SetHandleInformation(hStdoutRead, HANDLE_FLAG_INHERIT, 0);
    
    // Create stdin pipe
    if (!CreatePipe(&hStdinRead, &hStdinWrite, &sa, 0)) {
        CloseHandle(hStdoutRead);
        CloseHandle(hStdoutWrite);
        MsgBoxRes(g_hWndMain, IDS_REPL_FAILED_PIPE_STDIN, IDS_ERROR, MB_ICONERROR);
        return;
    }
    SetHandleInformation(hStdinWrite, HANDLE_FLAG_INHERIT, 0);
    
    // Create stderr pipe
    if (!CreatePipe(&hStderrRead, &hStderrWrite, &sa, 0)) {
        CloseHandle(hStdoutRead);
        CloseHandle(hStdoutWrite);
        CloseHandle(hStdinRead);
        CloseHandle(hStdinWrite);
        MsgBoxRes(g_hWndMain, IDS_REPL_FAILED_PIPE_STDERR, IDS_ERROR, MB_ICONERROR);
        return;
    }
    SetHandleInformation(hStderrRead, HANDLE_FLAG_INHERIT, 0);
    
    // Set up process startup info
    STARTUPINFO si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdInput = hStdinRead;
    si.hStdOutput = hStdoutWrite;
    si.hStdError = hStderrWrite;
    si.wShowWindow = SW_HIDE;
    
    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));
    
    // Resolve relative executable paths against the addon source directory
    LPCWSTR pszWorkDir = g_Filters[filterIndex].szSourceDir;
    WCHAR szCommand[MAX_FILTER_COMMAND + MAX_PATH + 4];
    ResolveFilterCommand(g_Filters[filterIndex].szCommand, pszWorkDir,
                         szCommand, MAX_FILTER_COMMAND + MAX_PATH + 4);
    
    // Create the process
    LPCWSTR pszCwd = pszWorkDir[0] ? pszWorkDir : NULL;
    if (!CreateProcess(NULL, szCommand, NULL, NULL, TRUE, 
                       CREATE_NO_WINDOW, NULL, pszCwd, &si, &pi)) {
        CloseHandle(hStdoutRead);
        CloseHandle(hStdoutWrite);
        CloseHandle(hStdinRead);
        CloseHandle(hStdinWrite);
        CloseHandle(hStderrRead);
        CloseHandle(hStderrWrite);
        
        DWORD dwErr = GetLastError();
        WCHAR szMsg[1024];
        WCHAR szError[256];
        WCHAR szErrorTitle[64];
        LoadStringResource(IDS_REPL_FAILED_START, szError, 256);
        LoadStringResource(IDS_ERROR, szErrorTitle, 64);
        
        _snwprintf(szMsg, 1024, L"%s: %s\n\nCommand: %s\nError code: %d",
                   szError, g_Filters[filterIndex].szLocalizedName,
                   szCommand, dwErr);
        szMsg[1023] = L'\0';
        
        MessageBox(g_hWndMain, szMsg, szErrorTitle, MB_ICONERROR);
        return;
    }
    
    // Close child process handles we don't need
    CloseHandle(pi.hThread);
    CloseHandle(hStdinRead);
    CloseHandle(hStdoutWrite);
    CloseHandle(hStderrWrite);
    
    // Store REPL state
    g_hREPLProcess = pi.hProcess;
    g_hREPLStdin = hStdinWrite;
    g_hREPLStdout = hStdoutRead;
    g_hREPLStderr = hStderrRead;
    g_nCurrentREPLFilter = filterIndex;
    g_bREPLMode = TRUE;
    
    // Copy prompt end and EOL mode
    wcscpy(g_szREPLPromptEnd, g_Filters[filterIndex].szPromptEnd);
    g_REPLEOLMode = g_Filters[filterIndex].replEOLMode;
    
    g_hREPLStdoutThread = CreateThread(NULL, 0, REPLStdoutThread, NULL, 0, &g_dwREPLStdoutThreadId);
    if (g_hREPLStdoutThread == NULL) {
        ExitREPLMode();
        MsgBoxRes(g_hWndMain, IDS_REPL_FAILED_THREAD_STDOUT, IDS_ERROR, MB_ICONERROR);
        return;
    }
    
    g_hREPLStderrThread = CreateThread(NULL, 0, REPLStderrThread, NULL, 0, &g_dwREPLStderrThreadId);
    if (g_hREPLStderrThread == NULL) {
        ExitREPLMode();
        MsgBoxRes(g_hWndMain, IDS_REPL_FAILED_THREAD_STDERR, IDS_ERROR, MB_ICONERROR);
        return;
    }
    
    // Debug: log REPL start
    if (g_bFilterDebug) {
        WCHAR szLog[MAX_FILTER_COMMAND + MAX_PATH + 64];
        _snwprintf(szLog, _countof(szLog),
                   L"[REPL] Started: %s\r\n", szCommand);
        szLog[_countof(szLog) - 1] = L'\0';
        LogFilterDebug(szLog);
        if (pszCwd) {
            WCHAR szCwdLog[MAX_PATH + 32];
            _snwprintf(szCwdLog, _countof(szCwdLog),
                       L"[REPL] Working dir: %s\r\n", pszCwd);
            szCwdLog[_countof(szCwdLog) - 1] = L'\0';
            LogFilterDebug(szCwdLog);
        }
    }

    // Update title bar to show Interactive Mode
    UpdateTitle(g_hWndMain);
    
    // Update status bar
    UpdateStatusBar();
    
    // Update menu states
    UpdateMenuStates(g_hWndMain);
}

//============================================================================
// REPLStdoutThread - Background thread that reads REPL stdout
//============================================================================
DWORD WINAPI REPLStdoutThread(LPVOID /* lpParam */)
{
    char buffer[4096];
    DWORD dwRead;
    
    while (g_bREPLMode) {
        // Try to read from stdout
        BOOL bSuccess = ReadFile(g_hREPLStdout, buffer, sizeof(buffer) - 1, &dwRead, NULL);
        
        if (!bSuccess || dwRead == 0) {
            // Process exited or pipe closed
            PostMessage(g_hWndMain, WM_REPL_EXITED, 0, 0);
            break;
        }
        
        // Null-terminate
        buffer[dwRead] = '\0';
        
        // Auto-detect EOL mode on first output (for informational purposes only)
        // Note: We don't change g_REPLEOLMode from AUTO - it stays AUTO and uses LF
        // This is because output EOL (what we receive) can differ from input EOL (what shell expects)
        // Example: bash with PTY outputs CRLF but expects LF input
        if (g_REPLEOLMode == REPL_EOL_AUTO) {
            // Detect but don't store - AUTO mode always sends LF
            REPLEOLMode detected = DetectEOL(buffer, dwRead);
            (void)detected; // Suppress unused variable warning
        }
        
        // Convert UTF-8 to UTF-16
        LPWSTR pszOutput = UTF8ToUTF16(buffer);
        if (pszOutput) {
            // Debug: log raw output before stripping ANSI escapes
            if (g_bFilterDebug) {
                size_t dbgLen = wcslen(pszOutput) + 24;
                LPWSTR pszDbg = (LPWSTR)malloc(dbgLen * sizeof(WCHAR));
                if (pszDbg) {
                    _snwprintf(pszDbg, dbgLen, L"[REPL] << (raw) %s\r\n", pszOutput);
                    pszDbg[dbgLen - 1] = L'\0';
                    // Ownership of pszDbg transfers to the message handler (WM_FILTER_DEBUG),
                    // which is responsible for freeing it.
                    PostMessage(g_hWndMain, WM_FILTER_DEBUG, 0, (LPARAM)pszDbg);
                }
            }

            // Apply REPL autocorrections before stripping ANSI sequences
            ApplyReplAutocorrections(pszOutput);

            // Strip ANSI escape sequences (colors, cursor positioning, etc.)
            StripANSIEscapes(pszOutput);
            
            // Debug: log filtered output after stripping
            if (g_bFilterDebug) {
                size_t dbgLen = wcslen(pszOutput) + 16;
                LPWSTR pszDbg = (LPWSTR)malloc(dbgLen * sizeof(WCHAR));
                if (pszDbg) {
                    _snwprintf(pszDbg, dbgLen, L"[REPL] << %s\r\n", pszOutput);
                    pszDbg[dbgLen - 1] = L'\0';
                    // Ownership of pszDbg transfers to the message handler (WM_FILTER_DEBUG),
                    // which is responsible for freeing it.
                    PostMessage(g_hWndMain, WM_FILTER_DEBUG, 0, (LPARAM)pszDbg);
                }
            }

            // Allocate copy for message (will be freed by message handler)
            LPWSTR pszCopy = (LPWSTR)malloc((wcslen(pszOutput) + 1) * sizeof(WCHAR));
            if (pszCopy) {
                wcscpy(pszCopy, pszOutput);
                // Ownership of pszCopy transfers to the message handler (WM_REPL_OUTPUT),
                // which is responsible for freeing it.
                PostMessage(g_hWndMain, WM_REPL_OUTPUT, 0, (LPARAM)pszCopy);
            }
            free(pszOutput);
        }
    }
    
    return 0;
}

//============================================================================
// REPLStderrThread - Background thread that reads REPL stderr
//============================================================================
DWORD WINAPI REPLStderrThread(LPVOID /* lpParam */)
{
    char buffer[4096];
    DWORD dwRead;
    
    while (g_bREPLMode) {
        // Try to read from stderr
        BOOL bSuccess = ReadFile(g_hREPLStderr, buffer, sizeof(buffer) - 1, &dwRead, NULL);
        
        if (!bSuccess || dwRead == 0) {
            // Pipe closed - this is normal, stderr might close before stdout
            // Don't post WM_REPL_EXITED here, let stdout thread handle it
            break;
        }
        
        // Null-terminate
        buffer[dwRead] = '\0';
        
        // Convert UTF-8 to UTF-16
        LPWSTR pszOutput = UTF8ToUTF16(buffer);
        if (pszOutput) {
            // Debug: log raw stderr before stripping ANSI escapes
            if (g_bFilterDebug) {
                size_t dbgLen = wcslen(pszOutput) + 32;
                LPWSTR pszDbg = (LPWSTR)malloc(dbgLen * sizeof(WCHAR));
                if (pszDbg) {
                    _snwprintf(pszDbg, dbgLen, L"[REPL] << (stderr raw) %s\r\n", pszOutput);
                    pszDbg[dbgLen - 1] = L'\0';
                    // Ownership of pszDbg transfers to the message handler (WM_FILTER_DEBUG),
                    // which is responsible for freeing it.
                    PostMessage(g_hWndMain, WM_FILTER_DEBUG, 0, (LPARAM)pszDbg);
                }
            }

            // Apply REPL autocorrections before stripping ANSI sequences
            ApplyReplAutocorrections(pszOutput);

            // Strip ANSI escape sequences (colors, cursor positioning, etc.)
            StripANSIEscapes(pszOutput);
            
            // Debug: log filtered stderr after stripping
            if (g_bFilterDebug) {
                size_t dbgLen = wcslen(pszOutput) + 24;
                LPWSTR pszDbg = (LPWSTR)malloc(dbgLen * sizeof(WCHAR));
                if (pszDbg) {
                    _snwprintf(pszDbg, dbgLen, L"[REPL] << (stderr) %s\r\n", pszOutput);
                    pszDbg[dbgLen - 1] = L'\0';
                    // Ownership of pszDbg transfers to the message handler (WM_FILTER_DEBUG),
                    // which is responsible for freeing it.
                    PostMessage(g_hWndMain, WM_FILTER_DEBUG, 0, (LPARAM)pszDbg);
                }
            }

            // Allocate copy for message (will be freed by message handler)
            LPWSTR pszCopy = (LPWSTR)malloc((wcslen(pszOutput) + 1) * sizeof(WCHAR));
            if (pszCopy) {
                wcscpy(pszCopy, pszOutput);
                // Ownership of pszCopy transfers to the message handler (WM_REPL_OUTPUT),
                // which is responsible for freeing it.
                PostMessage(g_hWndMain, WM_REPL_OUTPUT, 0, (LPARAM)pszCopy);
            }
            free(pszOutput);
        }
    }
    
    return 0;
}

//============================================================================
// InsertREPLOutput - Insert REPL output at current cursor position
//============================================================================
void InsertREPLOutput(LPCWSTR pszOutput)
{
    if (!pszOutput || !g_hWndEdit) {
        return;
    }
    
    // Replace selection with output (cursor moves to end)
    SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)pszOutput);
    // Scroll to cursor
    SendMessage(g_hWndEdit, EM_SCROLLCARET, 0, 0);
    
    // Update status bar
    UpdateStatusBar();
}

//============================================================================
// ReplaceREPLInput - Apply tab-completion response
//
// Finds the overlap between the text before the caret and the beginning of
// pszCompletion (case-insensitive), selects only that overlapping portion,
// and replaces it with the full completion text.  Text after the caret is
// left intact.
//============================================================================
void ReplaceREPLInput(LPCWSTR pszCompletion)
{
    if (!pszCompletion || !g_hWndEdit) return;

    // Work on a mutable copy so we can strip trailing newline
    size_t len = wcslen(pszCompletion);
    LPWSTR pszComp = (LPWSTR)malloc((len + 1) * sizeof(WCHAR));
    if (!pszComp) return;
    wcscpy(pszComp, pszCompletion);

    // Strip trailing \r\n or \n
    while (len > 0 && (pszComp[len - 1] == L'\n' || pszComp[len - 1] == L'\r')) {
        pszComp[--len] = L'\0';
    }

    if (len == 0) { free(pszComp); return; }

    // Get caret position — should still be where user pressed Tab
    CHARRANGE cr = RE_GetSel(g_hWndEdit);
    LONG caretPos = cr.cpMin;

    LONG lineStart, lineEnd;
    RE_GetParagraphRange(g_hWndEdit, caretPos, &lineStart, &lineEnd);

    // Find where user input begins (after the prompt)
    int lineLen = lineEnd - lineStart;
    int inputStartOff = 0;  // offset within line
    if (lineLen > 0) {
        LPWSTR pszLine = (LPWSTR)malloc((lineLen + 1) * sizeof(WCHAR));
        if (pszLine) {
            RE_GetTextRange(g_hWndEdit, lineStart, lineEnd, pszLine);
            DetectPrompt(pszLine, g_szREPLPromptEnd, &inputStartOff);
            free(pszLine);
        }
    }

    LONG absInputStart = lineStart + inputStartOff;
    if (caretPos < absInputStart) { free(pszComp); return; }

    // Extract the text between inputStart and the caret
    int prefixLen = caretPos - absInputStart;
    if (prefixLen > 0) {
        LPWSTR pszPrefix = (LPWSTR)malloc((prefixLen + 1) * sizeof(WCHAR));
        if (pszPrefix) {
            RE_GetTextRange(g_hWndEdit, absInputStart, caretPos, pszPrefix);

            // Find the longest suffix of pszPrefix that case-insensitively
            // matches a prefix of pszComp.  Walk from the full prefix down
            // to length 1.
            int overlap = 0;
            for (int tryLen = prefixLen; tryLen >= 1; tryLen--) {
                if ((size_t)tryLen <= len &&
                    _wcsnicmp(pszPrefix + (prefixLen - tryLen), pszComp, tryLen) == 0) {
                    overlap = tryLen;
                    break;
                }
            }

            free(pszPrefix);

            // Select from (caret - overlap) to caret and replace
            RE_SetSel(g_hWndEdit, caretPos - overlap, caretPos);
        }
    } else {
        // No text before caret — just insert at caret position
        RE_SetSel(g_hWndEdit, caretPos, caretPos);
    }

    SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)pszComp);
    SendMessage(g_hWndEdit, EM_SCROLLCARET, 0, 0);

    // Advance sync point: the child now has input up to the end of the
    // completion text.  Get the new caret position after the replacement.
    CHARRANGE crAfter = RE_GetSel(g_hWndEdit);
    g_nREPLSyncPos = crAfter.cpMin;

    UpdateStatusBar();

    free(pszComp);
}

//============================================================================
// ExitREPLMode - Exit REPL mode and cleanup resources
//============================================================================
void ExitREPLMode()
{
    if (!g_bREPLMode) {
        return;
    }
    
    // Set flag first to stop thread
    g_bREPLMode = FALSE;
    
    // Terminate process if still running
    if (g_hREPLProcess) {
        TerminateProcess(g_hREPLProcess, 0);
        WaitForSingleObject(g_hREPLProcess, 1000);
        CloseHandle(g_hREPLProcess);
        g_hREPLProcess = NULL;
    }
    
    // Wait for threads to exit
    if (g_hREPLStdoutThread) {
        WaitForSingleObject(g_hREPLStdoutThread, 2000);
        CloseHandle(g_hREPLStdoutThread);
        g_hREPLStdoutThread = NULL;
    }
    if (g_hREPLStderrThread) {
        WaitForSingleObject(g_hREPLStderrThread, 2000);
        CloseHandle(g_hREPLStderrThread);
        g_hREPLStderrThread = NULL;
    }
    
    // Close pipes
    if (g_hREPLStdin) {
        CloseHandle(g_hREPLStdin);
        g_hREPLStdin = NULL;
    }
    if (g_hREPLStdout) {
        CloseHandle(g_hREPLStdout);
        g_hREPLStdout = NULL;
    }
    if (g_hREPLStderr) {
        CloseHandle(g_hREPLStderr);
        g_hREPLStderr = NULL;
    }
    
    // Reset state
    g_nCurrentREPLFilter = -1;
    g_szREPLPromptEnd[0] = L'\0';
    g_REPLEOLMode = REPL_EOL_AUTO;
    g_dwREPLStdoutThreadId = 0;
    g_dwREPLStderrThreadId = 0;
    // Note: g_bREPLIntentionalExit is NOT reset here - it's checked in WM_REPL_EXITED handler
    
    // Reset tab completion and echo cancellation state
    KillTimer(g_hWndMain, IDT_REPL_TAB);
    g_bREPLTabPending = FALSE;
    g_bREPLTabRedrawPending = FALSE;
    g_bREPLEchoActive = FALSE;
    g_bREPLEchoFromTab = FALSE;
    g_nREPLEchoMatched = 0;
    g_szREPLEchoExpected[0] = L'\0';
    g_nREPLSyncPos = -1;
    
    // Update title bar to remove Interactive Mode indicator
    UpdateTitle(g_hWndMain);
    
    // Update status bar
    UpdateStatusBar();
    
    // Update menu states
    UpdateMenuStates(g_hWndMain);
}

//============================================================================
// SendLineToREPL - Send a line of input to the REPL stdin
//============================================================================
void SendLineToREPL()
{
    if (!g_bREPLMode || !g_hREPLStdin) {
        return;
    }
    
    // Get current line text
    CHARRANGE cr = RE_GetSel(g_hWndEdit);
    
    // Get paragraph (physical line) boundaries
    LONG lineStart, lineEnd;
    RE_GetParagraphRange(g_hWndEdit, cr.cpMin, &lineStart, &lineEnd);
    
    // Extract line text
    int lineLen = lineEnd - lineStart;
    if (lineLen <= 0) {
        return;
    }
    
    LPWSTR pszLine = (LPWSTR)malloc((lineLen + 1) * sizeof(WCHAR));
    if (!pszLine) {
        return;
    }
    
    RE_GetTextRange(g_hWndEdit, lineStart, lineEnd, pszLine);
    
    // Try to detect prompt and extract input after it
    int inputStart = 0;
    DetectPrompt(pszLine, g_szREPLPromptEnd, &inputStart);
    
    // Get input portion
    LPCWSTR pszInput = pszLine + inputStart;
    
    // Raw debug send: \raw: prefix expands escape sequences, no automatic EOL
    // Skip leading whitespace — PromptEnd trailing space may be trimmed by INI parser,
    // leaving a residual space between the detected prompt end and the \raw: prefix.
    if (g_bFilterDebug) {
        LPCWSTR pszCheck = pszInput;
        while (*pszCheck == L' ' || *pszCheck == L'\t') pszCheck++;
        if (wcsncmp(pszCheck, L"\\raw:", 5) == 0) {
            LPCWSTR pszRaw = pszCheck + 5;
            LPWSTR pszExpanded = ParseEscapeSequences(pszRaw);
            if (pszExpanded) {
                if (g_hREPLStdin) {
                    LPSTR pszUTF8 = UTF16ToUTF8(pszExpanded);
                    if (pszUTF8) {
                        DWORD dwWritten;
                        WriteFile(g_hREPLStdin, pszUTF8, strlen(pszUTF8), &dwWritten, NULL);
                        FlushFileBuffers(g_hREPLStdin);
                        WCHAR szLog[2048];
                        _snwprintf(szLog, _countof(szLog), L"[REPL] >> (raw debug) %s\r\n", pszRaw);
                        szLog[_countof(szLog) - 1] = L'\0';
                        LogFilterDebug(szLog);
                        free(pszUTF8);
                    }
                }
                free(pszExpanded);
            }
            free(pszLine);
            RE_SetSel(g_hWndEdit, lineEnd, lineEnd);
            SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)L"\n");
            return;
        }
    }
    
    // Determine the effective send start: if sync point is valid and falls
    // within this prompt line's input region, send only from the sync point
    // (the child already has everything before it).  Otherwise send the full
    // input after the prompt.
    LONG absInputStart = lineStart + inputStart;
    LPCWSTR pszSend = pszInput;  // default: full input
    if (g_nREPLSyncPos >= 0 && g_nREPLSyncPos >= absInputStart && g_nREPLSyncPos <= lineEnd) {
        int syncOffset = (int)(g_nREPLSyncPos - lineStart);
        pszSend = pszLine + syncOffset;
    }

    // Determine EOL bytes
    const char* eol;
    const wchar_t* weol;
    if (g_REPLEOLMode == REPL_EOL_CRLF) {
        eol = "\r\n"; weol = L"\r\n";
    } else if (g_REPLEOLMode == REPL_EOL_CR) {
        eol = "\r";   weol = L"\r";
    } else {
        // Default to LF for AUTO and LF modes
        // LF works for most interactive shells (bash, python, node, etc.)
        // PowerShell also accepts LF even though it outputs CRLF
        eol = "\n";   weol = L"\n";
    }

    // Convert to UTF-8 and send
    LPSTR pszSendUTF8 = UTF16ToUTF8(pszSend);
    if (pszSendUTF8) {
        // Send input + EOL to stdin
        DWORD dwWritten;
        WriteFile(g_hREPLStdin, pszSendUTF8, strlen(pszSendUTF8), &dwWritten, NULL);
        WriteFile(g_hREPLStdin, eol, strlen(eol), &dwWritten, NULL);
        
        // Flush the pipe
        FlushFileBuffers(g_hREPLStdin);
        
        // Debug: log sent input
        if (g_bFilterDebug) {
            WCHAR szLog[2048];
            _snwprintf(szLog, _countof(szLog), L"[REPL] >> %s\r\n", pszSend);
            szLog[_countof(szLog) - 1] = L'\0';
            LogFilterDebug(szLog);
        }

        // Set up echo cancellation: expect the child to echo back the text
        // we actually sent (pszSend — may be a sync-point delta) plus EOL.
        size_t sendLen = wcslen(pszSend);
        if (sendLen > 0) {
            wcsncpy(g_szREPLEchoExpected, pszSend, _countof(g_szREPLEchoExpected) - 3);
            g_szREPLEchoExpected[_countof(g_szREPLEchoExpected) - 3] = L'\0';
            wcscat(g_szREPLEchoExpected, weol);
            g_nREPLEchoMatched = 0;
            g_bREPLEchoActive = TRUE;
            g_bREPLEchoFromTab = FALSE;
        }

        // Reset sync point — new prompt cycle after Enter
        g_nREPLSyncPos = -1;

        free(pszSendUTF8);
    }
    
    free(pszLine);
    
    // Move cursor to end of current line and insert newline
    // This ensures the shell's output appears right after the command line
    RE_SetSel(g_hWndEdit, lineEnd, lineEnd);
    SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)L"\n");
}

//============================================================================
// SendTabToREPL - Send partial input + \t for tab completion
//
// Sends text from the detected prompt to the caret position, followed by a
// tab character (no newline).  Sets g_bREPLTabPending so the next
// WM_REPL_OUTPUT is treated as a completion response.
//============================================================================
void SendTabToREPL()
{
    if (!g_bREPLMode || !g_hREPLStdin) return;

    CHARRANGE cr = RE_GetSel(g_hWndEdit);

    LONG lineStart, lineEnd;
    RE_GetParagraphRange(g_hWndEdit, cr.cpMin, &lineStart, &lineEnd);

    int lineLen = lineEnd - lineStart;
    if (lineLen <= 0) return;

    LPWSTR pszLine = (LPWSTR)malloc((lineLen + 1) * sizeof(WCHAR));
    if (!pszLine) return;

    RE_GetTextRange(g_hWndEdit, lineStart, lineEnd, pszLine);

    int inputStart = 0;
    DetectPrompt(pszLine, g_szREPLPromptEnd, &inputStart);

    // Extract text from inputStart to the caret position (not end-of-line)
    LONG caretOffset = cr.cpMin - lineStart;
    if (caretOffset <= inputStart) {
        // Caret is at or before the prompt end — nothing to complete
        free(pszLine);
        return;
    }

    // Isolate the partial input up to the caret
    WCHAR chSave = pszLine[caretOffset];
    pszLine[caretOffset] = L'\0';
    LPCWSTR pszPartial = pszLine + inputStart;

    // Determine effective send start: if sync point is valid and within this
    // line's input region, send only from sync pos to caret (child already has
    // everything before sync pos).
    LONG absInputStart = lineStart + inputStart;
    LPCWSTR pszSend = pszPartial;  // default: full partial from prompt
    if (g_nREPLSyncPos >= 0 && g_nREPLSyncPos >= absInputStart && g_nREPLSyncPos <= cr.cpMin) {
        int syncOffset = (int)(g_nREPLSyncPos - lineStart);
        pszSend = pszLine + syncOffset;
    }

    LPSTR pszUTF8 = UTF16ToUTF8(pszSend);

    if (pszUTF8) {
        DWORD dwWritten;
        WriteFile(g_hREPLStdin, pszUTF8, strlen(pszUTF8), &dwWritten, NULL);
        WriteFile(g_hREPLStdin, "\t", 1, &dwWritten, NULL);
        FlushFileBuffers(g_hREPLStdin);

        if (g_bFilterDebug) {
            WCHAR szLog[2048];
            _snwprintf(szLog, _countof(szLog), L"[REPL] >> (tab) %s\\t\r\n", pszSend);
            szLog[_countof(szLog) - 1] = L'\0';
            LogFilterDebug(szLog);
        }

        // Set up echo cancellation: the child will echo back the text we
        // actually sent (pszSend — may be a sync-point delta, not the full
        // partial input).  No tab char or newline in the echo.
        wcsncpy(g_szREPLEchoExpected, pszSend, _countof(g_szREPLEchoExpected) - 1);
        g_szREPLEchoExpected[_countof(g_szREPLEchoExpected) - 1] = L'\0';
        g_nREPLEchoMatched = 0;
        g_bREPLEchoActive = TRUE;
        g_bREPLEchoFromTab = TRUE;

        // Arm the tab-completion state; next WM_REPL_OUTPUT (after echo is
        // consumed) will be treated as completion response
        g_bREPLTabPending = TRUE;
        SetTimer(g_hWndMain, IDT_REPL_TAB, 3000, NULL);

        // Set sync point to caret — child now has input up to here
        g_nREPLSyncPos = cr.cpMin;

        free(pszUTF8);
    }

    pszLine[caretOffset] = chSave;  // restore before free
    free(pszLine);
}

//============================================================================
// DetectEOL - Auto-detect line ending style from output
//============================================================================
REPLEOLMode DetectEOL(LPCSTR pszOutput, size_t len)
{
    // Scan buffer for line endings
    for (size_t i = 0; i < len - 1; i++) {
        if (pszOutput[i] == '\r' && pszOutput[i + 1] == '\n') {
            return REPL_EOL_CRLF;
        }
        if (pszOutput[i] == '\n') {
            return REPL_EOL_LF;
        }
        if (pszOutput[i] == '\r') {
            return REPL_EOL_CR;
        }
    }
    
    // Check last character
    if (len > 0) {
        if (pszOutput[len - 1] == '\n') {
            return REPL_EOL_LF;
        }
        if (pszOutput[len - 1] == '\r') {
            return REPL_EOL_CR;
        }
    }
    
    // Default to CRLF (Windows)
    return REPL_EOL_CRLF;
}

//============================================================================
// StripANSIEscapes - Remove ANSI escape sequences from text (in-place)
//============================================================================
void StripANSIEscapes(LPWSTR pszText)
{
    if (!pszText) {
        return;
    }
    
    LPWSTR src = pszText;
    LPWSTR dst = pszText;
    
    while (*src) {
        if (*src == L'\x1B' || *src == L'\x9B') {
            // Found ESC or CSI - skip escape sequence
            src++;
            
            // Handle OSC (Operating System Command): ESC ] ... BEL or ESC ] ... ST
            // Used for window titles, etc. Example: ESC ] 0 ; title BEL
            if (*src == L']') {
                src++;
                // Skip until BEL (0x07), ST (ESC \), or newline
                while (*src && *src != L'\x07' && *src != L'\n' && *src != L'\r') {
                    if (*src == L'\x1B' && *(src + 1) == L'\\') {
                        // Found ST (String Terminator)
                        src += 2;
                        break;
                    }
                    src++;
                }
                // Skip BEL if present
                if (*src == L'\x07') {
                    src++;
                }
            }
            // Skip CSI sequence: ESC [ ... letter
            // Also handles: ESC ( ... letter, ESC ) ... letter, etc.
            else if (*src == L'[' || *src == L'(' || *src == L')' || *src == L'#' || 
                *src == L'?' || *src == L'>' || *src == L'=' || *src == L'<') {
                src++;
                
                // Skip parameter bytes (0x30-0x3F) and intermediate bytes (0x20-0x2F)
                while (*src && ((*src >= 0x30 && *src <= 0x3F) || (*src >= 0x20 && *src <= 0x2F))) {
                    src++;
                }
                
                // Skip final byte (0x40-0x7E)
                if (*src >= 0x40 && *src <= 0x7E) {
                    src++;
                }
            } else {
                // Other escape sequences (ESC followed by single char)
                if (*src) {
                    src++;
                }
            }
        } else {
            // Normal character - copy it
            *dst++ = *src++;
        }
    }
    
    *dst = L'\0';
}

//============================================================================
// DetectPrompt - Find prompt ending in line and return input start position
//============================================================================
BOOL DetectPrompt(LPCWSTR pszLine, LPCWSTR pszPromptEnd, int* pInputStart)
{
    *pInputStart = 0;
    
    if (!pszLine || !pszPromptEnd || pszPromptEnd[0] == L'\0') {
        return FALSE;
    }
    
    // Search for prompt end string in line
    LPCWSTR pPrompt = wcsstr(pszLine, pszPromptEnd);
    if (pPrompt) {
        // Found prompt - input starts after prompt end
        *pInputStart = (pPrompt - pszLine) + wcslen(pszPromptEnd);
        return TRUE;
    }
    
    return FALSE;
}
