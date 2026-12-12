// Automated tests for RichEditor.
//
// The editor is a single file with no library to link against, so this file
// includes src/main.cpp and tests the real, unmodified functions. The test
// program is a console program with its own wmain; wWinMain is compiled but
// never called.
//
// The tests must be safe to run while somebody is using the computer with a
// screen reader. Every window is message-only (never shown, never activated),
// and the calls below that could open a dialog, take focus, play a sound or
// start a program are replaced before main.cpp is included.

#include <windows.h>
#include <richedit.h>
#include <richole.h>
#include <tom.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <mmsystem.h>
#include <oleacc.h>
#include <activscp.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <algorithm>

static int g_testDialogCount = 0;       // dialogs the editor tried to open
static bool g_testFailWrites = false;   // simulate a full disk

static int TestMessageBox(HWND, LPCWSTR, LPCWSTR, UINT)
{
    g_testDialogCount++;
    return IDCANCEL;  // the answer that never lets the editor go further
}

static INT_PTR TestDialogBoxParam(HINSTANCE, LPCWSTR, HWND, DLGPROC, LPARAM)
{
    g_testDialogCount++;
    return IDCANCEL;
}

static HWND TestSetFocus(HWND) { return NULL; }
static HWND TestSetActiveWindow(HWND) { return NULL; }
static BOOL TestSetForegroundWindow(HWND) { return FALSE; }
static BOOL TestPlaySound(LPCWSTR, HMODULE, DWORD) { return FALSE; }

static BOOL TestShellExecuteEx(SHELLEXECUTEINFOW*)
{
    SetLastError(ERROR_CANCELLED);  // as if the UAC prompt was declined
    return FALSE;
}

static HINSTANCE TestShellExecute(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT)
{
    return (HINSTANCE)SE_ERR_ACCESSDENIED;
}

static BOOL TestWriteFile(HANDLE hFile, LPCVOID data, DWORD size, LPDWORD written, LPOVERLAPPED overlapped)
{
    if (g_testFailWrites) {
        if (written) *written = 0;
        SetLastError(ERROR_DISK_FULL);
        return FALSE;
    }
    return WriteFile(hFile, data, size, written, overlapped);
}

#undef MessageBox
#undef DialogBoxParam
#undef DialogBox
#undef PlaySound
#undef ShellExecute
#undef ShellExecuteEx
#define MessageBox TestMessageBox
#define DialogBoxParam TestDialogBoxParam
#define DialogBox(inst, tmpl, parent, proc) TestDialogBoxParam(inst, tmpl, parent, proc, 0)
#define PlaySound TestPlaySound
#define ShellExecute TestShellExecute
#define ShellExecuteEx TestShellExecuteEx
#define SetFocus TestSetFocus
#define SetActiveWindow TestSetActiveWindow
#define SetForegroundWindow TestSetForegroundWindow
#define WriteFile TestWriteFile

#include "../src/main.cpp"

#undef WriteFile

//============================================================================
// Helpers
//============================================================================
static std::wstring g_testDir;
static std::string g_testFailure;  // empty = the current test passes so far

static void Check(bool condition, const std::string& message)
{
    if (!condition && g_testFailure.empty()) g_testFailure = message;
}

// Escaped, because the interesting bytes are exactly the unprintable ones.
static std::string Escape(const std::string& bytes)
{
    std::string out;
    for (size_t i = 0; i < bytes.size() && i < 80; i++) {
        unsigned char c = (unsigned char)bytes[i];
        if (c >= 0x20 && c < 0x7F && c != '\\') {
            out += (char)c;
        } else {
            char hex[8];
            snprintf(hex, sizeof(hex), "\\x%02X", c);
            out += hex;
        }
    }
    if (bytes.size() > 80) out += "...";
    return out;
}

static void CheckBytes(const std::string& actual, const std::string& expected, const std::string& what)
{
    Check(actual == expected, what + ": expected \"" + Escape(expected) + "\", got \"" + Escape(actual) + "\"");
}

static std::wstring WriteTestFile(const std::wstring& path, const std::string& bytes)
{
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written = 0;
    bool ok = hFile != INVALID_HANDLE_VALUE &&
              WriteFile(hFile, bytes.data(), (DWORD)bytes.size(), &written, NULL) &&
              written == bytes.size();
    if (hFile != INVALID_HANDLE_VALUE) CloseHandle(hFile);
    Check(ok, "test setup: could not write the test file");
    return path;
}

static std::string ReadTestFile(const std::wstring& path)
{
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        Check(false, "the file does not exist any more");
        return "";
    }
    std::string bytes(GetFileSize(hFile, NULL), '\0');
    DWORD read = 0;
    if (!bytes.empty()) ReadFile(hFile, &bytes[0], (DWORD)bytes.size(), &read, NULL);
    CloseHandle(hFile);
    bytes.resize(read);
    return bytes;
}

static std::wstring TestPath() { return g_testDir + L"\\document.txt"; }

// What a user does: type one character at the end. The message-only parent does
// not run WndProc, so the modified flag has to be set here.
static void TypeAtEnd(LPCWSTR text)
{
    SendMessage(g_hWndEdit, EM_SETSEL, (WPARAM)0x7FFFFFFE, (LPARAM)0x7FFFFFFE);
    SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)text);
    g_bModified = TRUE;
}

static void CheckUnchangedBySave(const std::string& original)
{
    std::wstring path = WriteTestFile(TestPath(), original);
    Check(LoadTextFile(path.c_str()), "could not open the file");
    Check(SaveTextFile(path.c_str()), "could not save the file");
    CheckBytes(ReadTestFile(path), original, "file after open and save");
}

// Opens a file the editor may not fully understand, types "!" and lets autosave
// run. Refusing to open or to autosave is fine, and so is saving the right text;
// losing any of the original text is not. The result may be stored in the
// original encoding or as UTF-8, because that choice belongs to the fix.
static void CheckAutosaveKeepsText(const std::string& original,
                                   const std::string& editedOriginalEncoding,
                                   const std::string& editedUtf8)
{
    std::wstring path = WriteTestFile(TestPath(), original);
    if (LoadTextFile(path.c_str())) {
        TypeAtEnd(L"!");
        DoAutosave();
    }
    std::string saved = ReadTestFile(path);
    Check(saved == original || saved == editedOriginalEncoding || saved == editedUtf8,
          "autosave damaged the file: it was \"" + Escape(original) +
          "\" and is now \"" + Escape(saved) + "\"");
}

//============================================================================
// Tests
//============================================================================
static const char kCzechUtf8[] = "P\xC5\x99\xC3\xADli\xC5\xA1 \xC5\xBElu\xC5\xA5ou\xC4\x8Dk\xC3\xBD";
static const char kCzech1250[] = "P\xF8\xEDli\x9A \x9Elu\x9Dou\xE8k\xFD";

static void TestUtf8Unchanged()
{
    CheckUnchangedBySave(std::string(kCzechUtf8) + " \xF0\x9F\x98\x80\r\nsecond line\r\n");
}

static void TestEmptyFileUnchanged()
{
    CheckUnchangedBySave("");
}

static void TestUtf8AutosaveWritesEdit()
{
    // Guards the damage tests: proves that autosave really runs in this harness,
    // so an unchanged file there means protection and not a test that does nothing.
    std::wstring path = WriteTestFile(TestPath(), kCzechUtf8);
    Check(LoadTextFile(path.c_str()), "could not open the file");
    TypeAtEnd(L"!");
    DoAutosave();
    CheckBytes(ReadTestFile(path), std::string(kCzechUtf8) + "!", "file after autosave");
}

static void TestUtf8BomIsNotText()
{
    std::wstring path = WriteTestFile(TestPath(), "\xEF\xBB\xBFtext");
    Check(LoadTextFile(path.c_str()), "could not open the file");
    WCHAR text[16] = L"";
    GetWindowText(g_hWndEdit, text, 16);
    Check(wcscmp(text, L"text") == 0, "the byte order mark became part of the text");
}

static void TestWindows1250NotDamaged()
{
    CheckAutosaveKeepsText(kCzech1250, std::string(kCzech1250) + "!", std::string(kCzechUtf8) + "!");
}

static void TestUtf16LeNotDamaged()
{
    std::string original("\xFF\xFEt\0e\0x\0t\0", 10);
    CheckAutosaveKeepsText(original, original + std::string("!\0", 2), "text!");
}

static void TestUtf16BeNotDamaged()
{
    std::string original("\xFE\xFF\0t\0e\0x\0t", 10);
    CheckAutosaveKeepsText(original, original + std::string("\0!", 2), "text!");
}

static void TestZeroByteNotDamaged()
{
    std::string original("before\0after", 12);
    CheckAutosaveKeepsText(original, original + "!", original + "!");
}

static void TestUnixLineEndingsUnchanged()
{
    CheckUnchangedBySave("one\ntwo\n");
}

static void TestFailedSaveKeepsOriginal()
{
    std::wstring path = WriteTestFile(TestPath(), "original");
    Check(LoadTextFile(path.c_str()), "could not open the file");
    TypeAtEnd(L"!");
    g_testFailWrites = true;
    BOOL saved = SaveTextFile(path.c_str());
    g_testFailWrites = false;
    Check(!saved, "the editor reported success although the disk was full");
    Check(g_testDialogCount == 1, "the failed save was not reported to the user");
    CheckBytes(ReadTestFile(path), "original", "file after a failed save");
}

static void TestLongPathIsKept()
{
    // The \\?\ prefix is what lets a path over 259 characters be opened at all
    // without a long path opt-in, which the manifest does not declare.
    std::wstring dir = L"\\\\?\\" + g_testDir;
    std::vector<std::wstring> created;
    while (dir.size() < 300) {
        dir += L"\\" + std::wstring(50, L'd');
        Check(CreateDirectoryW(dir.c_str(), NULL) != 0, "test setup: could not create a directory");
        created.push_back(dir);
    }
    std::wstring path = WriteTestFile(dir + L"\\document.txt", "text");
    if (LoadTextFile(path.c_str())) {
        Check(path == g_szFileName, "the editor lost the path of the open file");
    }
    DeleteFileW(path.c_str());
    while (!created.empty()) {
        RemoveDirectoryW(created.back().c_str());
        created.pop_back();
    }
}

//============================================================================
// Runner
//============================================================================
struct TestCase {
    const char* name;
    void (*run)();
    // Bead of a known, still open bug. Such a test must fail; when it starts
    // passing the run fails until the bead is removed from here, so a fix is
    // always recorded.
    const char* knownBug;
};

static const TestCase kTests[] = {
    { "UTF-8 file is unchanged by open and save",        TestUtf8Unchanged,            NULL },
    { "empty file is unchanged by open and save",        TestEmptyFileUnchanged,       NULL },
    { "autosave writes an edit to a UTF-8 file",         TestUtf8AutosaveWritesEdit,   NULL },
    { "UTF-8 byte order mark is not part of the text",   TestUtf8BomIsNotText,         "re-34u" },
    { "autosave does not damage a Windows-1250 file",    TestWindows1250NotDamaged,    "re-i98" },
    { "autosave does not damage a UTF-16 LE file",       TestUtf16LeNotDamaged,        "re-i98" },
    { "autosave does not damage a UTF-16 BE file",       TestUtf16BeNotDamaged,        "re-i98" },
    { "autosave does not damage a file with a zero byte", TestZeroByteNotDamaged,      "re-i98" },
    { "Unix line endings are unchanged by open and save", TestUnixLineEndingsUnchanged, "re-2yy" },
    { "failed save keeps the original file",             TestFailedSaveKeepsOriginal,  "re-emo" },
    { "path over 259 characters is kept",                TestLongPathIsKept,           "re-yys" },
};

static void ResetEditor()
{
    g_testFailure.clear();
    g_testDialogCount = 0;
    g_testFailWrites = false;
    g_szFileName[0] = L'\0';
    g_szFileTitle[0] = L'\0';
    g_bModified = FALSE;
    g_bSaveInProgress = FALSE;
    SetWindowText(g_hWndEdit, L"");
}

int wmain()
{
    // Without this a crash would open a Windows error dialog.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    // Unbuffered, so that the last line before a crash is not lost.
    setvbuf(stdout, NULL, _IONBF, 0);

    WCHAR tempPath[MAX_PATH];
    GetTempPathW(MAX_PATH, tempPath);
    g_testDir = std::wstring(tempPath) + L"RichEditorTests-" + std::to_wstring(GetCurrentProcessId());

    g_bNoMRU = TRUE;  // the recent files list needs the real menu bar
    g_hWndMain = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, GetModuleHandle(NULL), NULL);
    if (!CreateDirectoryW(g_testDir.c_str(), NULL) || !g_hWndMain || !LoadRichEditLibrary() ||
        !(g_hWndEdit = CreateRichEditControl(g_hWndMain))) {
        printf("FAIL: could not prepare the test environment, error %lu\n", GetLastError());
        return 2;
    }
    printf("RichEdit version %.1f, class %ls\n", g_fRichEditVersion, g_szRichEditClassName);

    int ran = 0, bad = 0, known = 0;
    for (size_t i = 0; i < _countof(kTests); i++) {
        ResetEditor();
        kTests[i].run();
        DeleteFileW(TestPath().c_str());
        ran++;
        bool passed = g_testFailure.empty();
        if (passed && !kTests[i].knownBug) {
            printf("ok: %s\n", kTests[i].name);
        } else if (passed) {
            bad++;
            printf("FAIL: %s: passes now, so remove the known bug %s from the test\n", kTests[i].name, kTests[i].knownBug);
        } else if (kTests[i].knownBug) {
            known++;
            printf("known bug %s: %s: %s\n", kTests[i].knownBug, kTests[i].name, g_testFailure.c_str());
        } else {
            bad++;
            printf("FAIL: %s: %s\n", kTests[i].name, g_testFailure.c_str());
        }
    }

    DestroyWindow(g_hWndMain);
    RemoveDirectoryW(g_testDir.c_str());
    printf("SUMMARY: ran=%d known=%d failed=%d\n", ran, known, bad);
    return bad ? 1 : 0;
}
