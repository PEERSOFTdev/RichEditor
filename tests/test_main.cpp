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
#include <sddl.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <algorithm>

static int g_testDialogCount = 0;       // dialogs the editor tried to open
static bool g_testFailWrites = false;   // simulate a full disk

static int g_testAnswer = IDCANCEL;     // the default never lets the editor go further
static HWND g_testForeground = NULL;    // what the editor believes is in the foreground

static std::wstring g_testLastMessage;

static int TestMessageBox(HWND, LPCWSTR text, LPCWSTR, UINT)
{
    g_testDialogCount++;
    g_testLastMessage = text;
    return g_testAnswer;
}

static HWND TestGetForegroundWindow() { return g_testForeground; }

static INT_PTR TestDialogBoxParam(HINSTANCE, LPCWSTR, HWND, DLGPROC, LPARAM)
{
    g_testDialogCount++;
    return IDCANCEL;
}

static HWND TestSetFocus(HWND) { return NULL; }
static HWND TestSetActiveWindow(HWND) { return NULL; }
static BOOL TestSetForegroundWindow(HWND) { return FALSE; }
static BOOL TestPlaySound(LPCWSTR, HMODULE, DWORD) { return FALSE; }
static int g_testBeepCount = 0;
static BOOL TestMessageBeep(UINT) { g_testBeepCount++; return TRUE; }

// The text of a menu on one line: "item|-|(grayed)|submenu>[item]"
static std::wstring MenuText(HMENU hMenu)
{
    std::wstring out;
    for (int i = 0; i < GetMenuItemCount(hMenu); i++) {
        if (i) out += L"|";
        WCHAR text[400] = L"";
        GetMenuStringW(hMenu, i, text, 400, MF_BYPOSITION);
        UINT state = GetMenuState(hMenu, i, MF_BYPOSITION);
        HMENU hSub = GetSubMenu(hMenu, i);
        if (hSub) out += std::wstring(text) + L">[" + MenuText(hSub) + L"]";
        else if (state & MF_SEPARATOR) out += L"-";
        else if (state & MF_GRAYED) out += std::wstring(L"(") + text + L")";
        else out += text;
    }
    return out;
}

static std::wstring g_testPopupMenu;  // the last popup menu, which is never shown

static BOOL TestTrackPopupMenu(HMENU hMenu, UINT, int, int, int, HWND, const RECT*)
{
    g_testPopupMenu = MenuText(hMenu);
    return FALSE;
}

static BOOL TestShellExecuteEx(SHELLEXECUTEINFOW*)
{
    SetLastError(ERROR_CANCELLED);  // as if the UAC prompt was declined
    return FALSE;
}

static HINSTANCE TestShellExecute(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT)
{
    return (HINSTANCE)SE_ERR_ACCESSDENIED;
}

// A crash cannot be staged, but what it would leave behind can be observed: the
// file is read just before every step that writes or replaces something.
static std::wstring g_testWatchedPath;      // empty = not watching
static std::string g_testWatchedContent;
static int g_testWatchedSteps = 0;
static bool g_testWatchedLost = false;

static void CheckWatchedFile()
{
    if (g_testWatchedPath.empty()) return;
    g_testWatchedSteps++;
    char buffer[256];
    DWORD read = 0;
    HANDLE hFile = CreateFileW(g_testWatchedPath.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE || !ReadFile(hFile, buffer, sizeof(buffer), &read, NULL) ||
        std::string(buffer, read) != g_testWatchedContent) {
        g_testWatchedLost = true;
    }
    if (hFile != INVALID_HANDLE_VALUE) CloseHandle(hFile);
}

static BOOL TestWriteFile(HANDLE hFile, LPCVOID data, DWORD size, LPDWORD written, LPOVERLAPPED overlapped)
{
    CheckWatchedFile();
    if (g_testFailWrites) {
        if (written) *written = 0;
        SetLastError(ERROR_DISK_FULL);
        return FALSE;
    }
    return WriteFile(hFile, data, size, written, overlapped);
}

enum TestReplaceMode {
    REPLACE_REAL,
    REPLACE_REFUSED,       // both files stay, as on a file system without support
    REPLACE_TARGET_GONE    // the documented ERROR_UNABLE_TO_MOVE_REPLACEMENT_2 case
};
static TestReplaceMode g_testReplaceMode = REPLACE_REAL;

static BOOL TestReplaceFile(LPCWSTR target, LPCWSTR replacement, LPCWSTR backup, DWORD flags, LPVOID, LPVOID)
{
    CheckWatchedFile();
    if (g_testReplaceMode == REPLACE_REFUSED) {
        SetLastError(ERROR_UNABLE_TO_REMOVE_REPLACED);
        return FALSE;
    }
    if (g_testReplaceMode == REPLACE_TARGET_GONE) {
        DeleteFileW(target);
        SetLastError(ERROR_UNABLE_TO_MOVE_REPLACEMENT_2);
        return FALSE;
    }
    return ReplaceFileW(target, replacement, backup, flags, NULL, NULL);
}

#undef MessageBox
#undef DialogBoxParam
#undef DialogBox
#undef PlaySound
#undef ShellExecute
#undef ShellExecuteEx
#undef ReplaceFile
#define ReplaceFile TestReplaceFile
#define TrackPopupMenu TestTrackPopupMenu
#define MessageBox TestMessageBox
#define DialogBoxParam TestDialogBoxParam
#define DialogBox(inst, tmpl, parent, proc) TestDialogBoxParam(inst, tmpl, parent, proc, 0)
#define PlaySound TestPlaySound
#define MessageBeep TestMessageBeep
#define ShellExecute TestShellExecute
#define ShellExecuteEx TestShellExecuteEx
#define SetFocus TestSetFocus
#define SetActiveWindow TestSetActiveWindow
#define SetForegroundWindow TestSetForegroundWindow
#define GetForegroundWindow TestGetForegroundWindow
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

static std::wstring EditorText()
{
    std::wstring text(GetWindowTextLengthW(g_hWndEdit) + 1, L'\0');
    text.resize(GetWindowTextW(g_hWndEdit, &text[0], (int)text.size()));
    return text;
}

// Opens a file, types at the end and lets autosave run. The file has to keep its
// encoding, so the saved bytes are compared with the edited original.
static void CheckAutosave(const std::string& original, LPCWSTR typed, const std::string& expected)
{
    std::wstring path = WriteTestFile(TestPath(), original);
    Check(LoadTextFile(path.c_str()), "could not open the file");
    TypeAtEnd(typed);
    DoAutosave();
    CheckBytes(ReadTestFile(path), expected, "file after autosave");
    Check(g_testDialogCount == 0, "an ordinary file opened a dialog");
}
//============================================================================
// Tests
//============================================================================
static const char kCzechUtf8[] = "P\xC5\x99\xC3\xADli\xC5\xA1 \xC5\xBElu\xC5\xA5ou\xC4\x8Dk\xC3\xBD";
static const char kCzech1250[] = "P\xF8\xEDli\x9A \x9Elu\x9Dou\xE8k\xFD";

// Text in the Windows code page of this computer that is not valid UTF-8
static std::string WindowsText()
{
    return GetWindowsCodePage() == 1250 ? kCzech1250 : "caf\xE9 \x80";
}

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
    Check(EditorText() == L"text", "the byte order mark became part of the text");
    Check(SaveTextFile(path.c_str()), "could not save the file");
    CheckBytes(ReadTestFile(path), "\xEF\xBB\xBFtext", "file after save");
}

static void TestWindowsCodePageKept()
{
    CheckAutosave(WindowsText(), L"!", WindowsText() + "!");
    // The Czech text can only be checked where Windows is set to its code page.
    if (GetWindowsCodePage() == 1250) {
        Check(EditorText() == L"P\x0159\x00EDli\x0161 \x017Elu\x0165ou\x010Dk\x00FD!", "Czech letters were read wrongly");
    }
}

static void TestUtf16LeKept()
{
    // U+0159 and U+1F600, which needs two UTF-16 units
    std::string original("\xFF\xFEt\0\x59\x01", 6);
    CheckAutosave(original, L"!\xD83D\xDE00", original + std::string("!\0\x3D\xD8\x00\xDE", 6));
    Check(EditorText() == L"t\x0159!\xD83D\xDE00", "the text was read wrongly");
}

static void TestUtf16BeKept()
{
    std::string original("\xFE\xFF\0t\x01\x59", 6);
    CheckAutosave(original, L"!\xD83D\xDE00", original + std::string("\0!\xD8\x3D\xDE\x00", 6));
    Check(EditorText() == L"t\x0159!\xD83D\xDE00", "the text was read wrongly");
}

static void TestEveryByteSurvives()
{
    // Through the conversions only: the edit control itself changes a few
    // control characters (HANDOFF 6.9).
    std::string all;
    for (int i = 1; i < 256; i++) all += (char)i;
    UINT encoding = 0;
    BOOL incomplete = TRUE, lossy = TRUE;
    DWORD size = 0;
    LPWSTR text = DecodeText(all.data(), (DWORD)all.size(), &encoding, &incomplete);
    Check(text && !incomplete && encoding == GetWindowsCodePage(), "the bytes were not accepted as Windows text");
    char* back = text ? EncodeText(text, (int)wcslen(text), encoding, &size, &lossy) : NULL;
    Check(back && !lossy && std::string(back, size) == all, "some bytes changed");
    free(back);
    free(text);
}

// Opens a file the editor cannot hold completely and checks its protection.
static void CheckProtected(const std::string& original, LPCWSTR expectedText)
{
    std::wstring path = WriteTestFile(TestPath(), original);
    g_testDialogCount = 0;
    Check(LoadTextFile(path.c_str()), "could not open the file");
    Check(g_testDialogCount == 1, "the user was not told why the file is read-only");
    Check(EditorText() == expectedText, "the readable part is wrong");
    Check(g_bReadOnly && (GetWindowLongW(g_hWndEdit, GWL_STYLE) & ES_READONLY), "the file can be edited");
    WndProc(g_hWndMain, WM_COMMAND, ID_FILE_READONLY, 0);
    Check(g_bReadOnly && g_testDialogCount == 2, "read-only mode could be switched off");
    TypeAtEnd(L"!");
    DoAutosave();
    CheckBytes(ReadTestFile(path), original, "protected file after autosave");
    g_bModified = FALSE;
}

static void TestIncompleteFilesProtected()
{
    CheckProtected(std::string("before\0after", 12), L"before\x2400" L"after");
    CheckProtected(std::string("\xFF\xFEt\0x", 5), L"t");            // half a character at the end
    CheckProtected(std::string("\xEF\xBB\xBF" "a\xFF", 5), L"a ");   // claims to be UTF-8 but is not
}

static void TestProtectionEndsWithTheFile()
{
    std::string zero("a\0b", 3);
    std::wstring path = WriteTestFile(TestPath(), zero);
    LoadTextFile(path.c_str());
    WriteTestFile(path, "text");
    LoadTextFile(path.c_str());
    Check(!g_bReadOnly && !(GetWindowLongW(g_hWndEdit, GWL_STYLE) & ES_READONLY), "the next file stayed read-only");

    WriteTestFile(path, zero);
    LoadTextFile(path.c_str());
    FileNew();
    Check(!g_bReadOnly, "a new document stayed read-only");

    // Read-only mode that the user chose must not end with it
    SetReadOnly(TRUE);
    LoadTextFile(path.c_str());
    WriteTestFile(path, "text");
    LoadTextFile(path.c_str());
    Check(g_bReadOnly, "the user's own read-only mode was switched off");
    SetReadOnly(FALSE);
}

static const WCHAR kEmoji[] = L"\xD83D\xDE00";

static void CheckMessageNamesEncoding()
{
    WCHAR name[32];
    GetEncodingName(GetWindowsCodePage(), name, 32);
    Check(g_testLastMessage.find(name) != std::wstring::npos, "the message does not name the encoding");
}

static void TestUnstorableCharacterPausesAutosave()
{
    std::wstring path = WriteTestFile(TestPath(), WindowsText());
    Check(LoadTextFile(path.c_str()), "could not open the file");
    TypeAtEnd(kEmoji);
    g_testForeground = g_hWndMain;
    DoAutosave(FALSE);
    Check(g_testDialogCount == 0, "a message appeared while switching to another application");
    g_testForeground = NULL;
    DoAutosave();
    Check(g_testDialogCount == 0, "a message appeared while another application was in use");
    g_testForeground = g_hWndMain;
    DoAutosave();
    Check(g_testDialogCount == 1, "the user was not told that autosave is paused");
    CheckMessageNamesEncoding();
    DoAutosave();
    Check(g_testDialogCount == 1, "the user was told again");
    CheckBytes(ReadTestFile(path), WindowsText(), "file after autosave");
    Check(g_bModified, "the unsaved change was forgotten");

    SendMessage(g_hWndEdit, EM_SETSEL, GetWindowTextLengthW(g_hWndEdit) - 2, -1);
    SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)L"!");
    DoAutosave();
    CheckBytes(ReadTestFile(path), WindowsText() + "!", "file after the character was removed");
}

static void TestSaveOffersUtf8()
{
    std::wstring path = WriteTestFile(TestPath(), "\xE9");
    Check(LoadTextFile(path.c_str()), "could not open the file");
    std::wstring letter = EditorText();
    TypeAtEnd(kEmoji);
    g_testAnswer = IDNO;
    Check(!FileSave(), "the declined save reported success");
    Check(g_testDialogCount == 1, "expected one question");
    CheckMessageNamesEncoding();
    CheckBytes(ReadTestFile(path), "\xE9", "file after the declined save");
    Check(g_bModified && g_uEncoding == GetWindowsCodePage(), "declining changed the document");

    g_testAnswer = IDYES;
    Check(FileSave(), "could not save as UTF-8");
    Check(g_testDialogCount == 2, "expected one more question");
    char* utf8 = UTF16ToUTF8((letter + kEmoji).c_str());
    CheckBytes(ReadTestFile(path), utf8, "file after the accepted save");
    free(utf8);
    Check(g_uEncoding == CP_UTF8, "the document is not marked as UTF-8");
    TypeAtEnd(L"!");
    Check(FileSave() && g_testDialogCount == 2, "the question came again");
}

static void TestNewDocumentIsUtf8()
{
    std::wstring path = WriteTestFile(TestPath(), WindowsText());
    Check(LoadTextFile(path.c_str()) && g_uEncoding != CP_UTF8, "could not open the file");
    FileNew();
    Check(g_uEncoding == CP_UTF8, "a new document inherited the encoding of the last file");
}

static void TestRecoveryKeepsEncoding()
{
    wcscpy(g_szCustomTempDir, g_testDir.c_str());  // not the user's recovery folder
    std::wstring path = WriteTestFile(TestPath(), WindowsText() + "\n");
    Check(LoadTextFile(path.c_str()), "could not open the file");
    UINT original = g_uEncoding;
    std::wstring line = EditorText();
    line.resize(line.size() - 2);  // without CRLF
    TypeAtEnd(kEmoji);
    std::wstring text = EditorText();
    Check(SaveToResumeFile(), "could not write the recovery file");
    Check(g_uEncoding == original, "writing the recovery file changed the encoding");
    char* utf8 = UTF16ToUTF8((line + L"\n" + kEmoji).c_str());
    CheckBytes(ReadTestFile(g_szResumeFilePath), utf8, "recovery file");
    free(utf8);
    Check(ReadResumeEncodingFromINI() == original, "the encoding was not stored for recovery");

    // Reload goes back to the recovery file, which is UTF-8 itself
    g_bIsResumedFile = TRUE;
    g_testAnswer = IDYES;
    FileReload();
    Check(EditorText() == text, "the recovered text is wrong");
    Check(g_uEncoding == original, "reloading the recovered document lost the encoding");
    Check(g_LineEnding == LINE_ENDING_LF, "the recovered document lost its line endings");

    WCHAR iniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(iniPath, EXTENDED_PATH_MAX);
    WriteINIValue(iniPath, L"Resume", L"Encoding", L"99999");
    Check(ReadResumeEncodingFromINI() == CP_UTF8, "an unknown encoding was accepted");
    DeleteFileW(iniPath);
    g_IniCache.data.clear();
    g_IniCache.dirty = FALSE;
    DeleteFileW(g_szResumeFilePath);
    g_bIsResumedFile = FALSE;
    g_szResumeFilePath[0] = L'\0';
    g_szCustomTempDir[0] = L'\0';
}

static std::wstring StatusText(const std::string& bytes)
{
    std::wstring path = WriteTestFile(TestPath(), bytes);
    Check(LoadTextFile(path.c_str()), "could not open the file");
    WCHAR text[512] = L"";
    SendMessage(g_hWndStatus, SB_GETTEXT, 0, (LPARAM)text);
    return text;
}

static void TestStatusBarShowsEncoding()
{
    g_hWndStatus = CreateWindowExW(0, STATUSCLASSNAMEW, L"", WS_CHILD, 0, 0, 0, 0, g_hWndMain, NULL, GetModuleHandle(NULL), NULL);
    Check(g_hWndStatus != NULL, "test setup: no status bar");
    int parts[] = { 300, -1 };
    SendMessage(g_hWndStatus, SB_SETPARTS, 2, (LPARAM)parts);
    WCHAR name[32];
    GetEncodingName(GetWindowsCodePage(), name, 32);
    Check(StatusText(WindowsText()).find(name) != std::wstring::npos, "the Windows encoding is not shown");
    Check(StatusText(std::string("\xFF\xFEt\0", 4)).find(L"UTF-16 LE") != std::wstring::npos, "UTF-16 is not shown");
    Check(StatusText("\xEF\xBB\xBFt").find(L"UTF-8 BOM") != std::wstring::npos, "the byte order mark is not shown");
    Check(StatusText("a\nb").find(L"    LF") != std::wstring::npos, "Unix line endings are not shown");
    std::wstring usual = StatusText("a\r\nb");
    Check(usual.find(L"UTF") == std::wstring::npos && usual.find(L"    LF") == std::wstring::npos,
          "the usual encoding and line endings should not be mentioned");
    DestroyWindow(g_hWndStatus);
    g_hWndStatus = NULL;
}

static void TestLineEndingsUnchanged()
{
    CheckUnchangedBySave("one\ntwo\n\nthree");
    CheckUnchangedBySave("one\rtwo\r\rthree");
    CheckUnchangedBySave("one\r\ntwo\r\n\r\nthree");
    CheckUnchangedBySave(std::string("\xFF\xFE" "a\0\n\0b\0", 8));
    CheckUnchangedBySave(WindowsText() + "\n" + WindowsText());
}

static void TestTypedLineFollowsTheFile()
{
    CheckAutosave("one\ntwo", L"\r\nthree", "one\ntwo\nthree");
}

static void CheckSavedAs(const std::string& original, const std::string& expected)
{
    std::wstring path = WriteTestFile(TestPath(), original);
    Check(LoadTextFile(path.c_str()), "could not open the file");
    Check(SaveTextFile(path.c_str()), "could not save the file");
    CheckBytes(ReadTestFile(path), expected, "file after open and save");
}

static void TestMixedLineEndings()
{
    CheckSavedAs("a\nb\nc\r\nd", "a\nb\nc\nd");
    CheckSavedAs("a\r\nb\r\nc\nd", "a\r\nb\r\nc\r\nd");
    CheckSavedAs("a\nb\r\nc", "a\r\nb\r\nc");     // a tie
    // The edit control alone would join these two lines into "ab"
    CheckSavedAs("a\r\r\nb", "a\r\n\r\nb");
}

static void TestNewDocumentHasWindowsLineEndings()
{
    std::wstring path = WriteTestFile(TestPath(), "a\nb");
    Check(LoadTextFile(path.c_str()), "could not open the file");
    FileNew();
    TypeAtEnd(L"c\r\nd");
    Check(SaveTextFile(path.c_str()), "could not save the file");
    CheckBytes(ReadTestFile(path), "c\r\nd", "new document");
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

// Opens "original", types "!" and saves.
static std::wstring SaveEditedOriginal()
{
    std::wstring path = WriteTestFile(TestPath(), "original");
    Check(LoadTextFile(path.c_str()), "could not open the file");
    TypeAtEnd(L"!");
    Check(SaveTextFile(path.c_str()), "could not save the file");
    return path;
}

static void TestOriginalCompleteDuringSave()
{
    g_testWatchedPath = TestPath();
    g_testWatchedContent = "original";
    std::wstring path = SaveEditedOriginal();
    g_testWatchedPath.clear();
    Check(g_testWatchedSteps > 0, "the save was not observed");
    Check(!g_testWatchedLost, "the original was already gone before the new text was safe");
    CheckBytes(ReadTestFile(path), "original!", "file after save");
}

static void TestSaveWithoutReplaceSupport()
{
    g_testReplaceMode = REPLACE_REFUSED;
    CheckBytes(ReadTestFile(SaveEditedOriginal()), "original!", "file after save");
}

static void TestSaveWhenReplaceLosesTarget()
{
    g_testReplaceMode = REPLACE_TARGET_GONE;
    CheckBytes(ReadTestFile(SaveEditedOriginal()), "original!", "file after save");
}

static void TestFailedSaveOfNewFileLeavesNothing()
{
    g_testFailWrites = true;
    Check(!SaveTextFile(TestPath().c_str()), "the editor reported success although the disk was full");
    g_testFailWrites = false;
    Check(GetFileAttributesW(TestPath().c_str()) == INVALID_FILE_ATTRIBUTES, "an empty file was left behind");
}

static void TestHardLinkStaysLinked()
{
    std::wstring path = WriteTestFile(TestPath(), "original");
    std::wstring link = g_testDir + L"\\link.txt";
    Check(CreateHardLinkW(link.c_str(), path.c_str(), NULL) != 0, "test setup: could not create a hard link");
    Check(LoadTextFile(path.c_str()), "could not open the file");
    TypeAtEnd(L"!");
    g_testFailWrites = true;
    Check(!SaveTextFile(path.c_str()), "the editor reported success although the disk was full");
    g_testFailWrites = false;
    CheckBytes(ReadTestFile(path), "original", "linked file after a failed save");
    Check(SaveTextFile(path.c_str()), "could not save the file");
    CheckBytes(ReadTestFile(link), "original!", "the other name of the file");

    // Shorter text, because the file is written in place and must be cut.
    SetWindowText(g_hWndEdit, L"x");
    Check(SaveTextFile(path.c_str()), "could not save the shorter text");
    CheckBytes(ReadTestFile(link), "x", "the other name after a shorter save");
    DeleteFileW(link.c_str());
}

static void TestFilePropertiesKept()
{
    // Whatever Windows stores next to the text has to survive a save: a hidden
    // attribute, the creation time, an extra stream and the permissions.
    std::wstring path = WriteTestFile(TestPath(), "original");
    std::wstring stream = WriteTestFile(path + L":note", "stream");
    PSECURITY_DESCRIPTOR sd = NULL;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;WD)", SDDL_REVISION_1, &sd, NULL);
    Check(sd && SetFileSecurityW(path.c_str(), DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sd),
          "test setup: could not set permissions");
    LocalFree(sd);
    FILETIME created = { 0, 0x01C00000 };
    HANDLE hFile = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, 0, NULL, OPEN_EXISTING, 0, NULL);
    Check(SetFileTime(hFile, &created, NULL, NULL) != 0, "test setup: could not set the creation time");
    CloseHandle(hFile);
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_HIDDEN);

    Check(LoadTextFile(path.c_str()), "could not open the file");
    TypeAtEnd(L"!");
    Check(SaveTextFile(path.c_str()), "could not save the file");
    CheckBytes(ReadTestFile(path), "original!", "file after save");
    CheckBytes(ReadTestFile(stream), "stream", "extra stream after save");

    WIN32_FILE_ATTRIBUTE_DATA data = {};
    GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data);
    Check((data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0, "the hidden attribute was lost");
    Check(CompareFileTime(&data.ftCreationTime, &created) == 0, "the creation time was lost");

    BYTE buffer[1024];
    DWORD needed = 0;
    LPWSTR text = NULL;
    GetFileSecurityW(path.c_str(), DACL_SECURITY_INFORMATION, buffer, sizeof(buffer), &needed);
    ConvertSecurityDescriptorToStringSecurityDescriptorW(buffer, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, NULL);
    Check(text && wcsncmp(text, L"D:P", 3) == 0 && wcsstr(text, L"(A;;FA;;;WD)"), "the permissions were lost");
    LocalFree(text);
}

static void TestReadOnlyFileRefused()
{
    // Access denied is what makes the editor offer to save as administrator.
    std::wstring path = WriteTestFile(TestPath(), "original");
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY);
    DWORD error = 0;
    SaveTextFailure failure = SAVE_TEXT_FAILURE_NONE;
    Check(!SaveTextFileSilently(path.c_str(), TRUE, &error, &failure), "a read-only file was overwritten");
    Check(error == ERROR_ACCESS_DENIED && failure == SAVE_TEXT_FAILURE_CREATE, "wrong error for a read-only file");
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    CheckBytes(ReadTestFile(path), "original", "read-only file");
}

static void TestFailedSettingsSaveKeepsSettings()
{
    WCHAR iniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(iniPath, EXTENDED_PATH_MAX);
    WriteTestFile(iniPath, "[Settings]\r\n");
    g_IniCache.data = L"[Settings]\r\nWordWrap=0\r\n";
    g_IniCache.loaded = TRUE;
    g_IniCache.dirty = TRUE;
    g_testFailWrites = true;
    Check(!FlushIniCache(), "success reported although the disk was full");
    g_testFailWrites = false;
    CheckBytes(ReadTestFile(iniPath), "[Settings]\r\n", "settings after a failed save");
    Check(g_IniCache.dirty, "the unsaved settings would not be written again");
    Check(FlushIniCache(), "could not save the settings");
    CheckBytes(ReadTestFile(iniPath), "[Settings]\r\nWordWrap=0\r\n", "settings after save");
    DeleteFileW(iniPath);
    g_IniCache.data.clear();
    g_IniCache.dirty = FALSE;
}

static void TestAdministratorSave()
{
    // Only the part that runs after the UAC prompt, here without elevation.
    std::wstring path = WriteTestFile(TestPath(), "original");
    std::wstring staged = WriteTestFile(g_testDir + L"\\staged.txt", "new text");
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY);
    g_testFailWrites = true;
    Check(!ElevatedSaveWorker(staged.c_str(), path.c_str()), "success reported although the disk was full");
    g_testFailWrites = false;
    CheckBytes(ReadTestFile(path), "original", "file after a failed administrator save");
    Check((GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_READONLY) != 0, "read-only lost after a failed save");

    // Backup and sync programs notice a change by the modification time, so it
    // must be new; the creation time must stay
    FILETIME old = { 0, 0x01C00000 };
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    HANDLE hFile = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, 0, NULL, OPEN_EXISTING, 0, NULL);
    Check(SetFileTime(hFile, &old, &old, &old) != 0, "test setup: could not set the times");
    CloseHandle(hFile);
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY);

    Check(ElevatedSaveWorker(staged.c_str(), path.c_str()), "the administrator save failed");
    CheckBytes(ReadTestFile(path), "new text", "file after an administrator save");
    Check((GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_READONLY) != 0, "read-only lost after a save");
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data);
    Check(CompareFileTime(&data.ftLastWriteTime, &old) > 0, "the modification time is still the old one");
    Check(CompareFileTime(&data.ftCreationTime, &old) == 0, "the creation time was lost");
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(staged.c_str());
}

// Everything that handles the path of a document, from opening to recovery
static void CheckDocumentPath(const std::wstring& path)
{
    WriteTestFile(path, "text");
    Check(LoadTextFile(path.c_str()), "could not open the file");
    Check(path == g_szFileName, "the editor lost the path of the open file");
    Check(wcscmp(g_szFileTitle, L"document.md") == 0, "wrong file name in the title");
    Check(wcscmp(g_szCurrentFileExtension, L"md") == 0, "the file type was not recognised");
    TypeAtEnd(L"!");
    DoAutosave();
    CheckBytes(ReadTestFile(path), "text!", "file after autosave");
    Check(SaveTextFile(path.c_str()) && path == g_szFileName, "saving lost the path of the open file");

    // Recovery: the path has to survive writing the recovery file and the settings
    wcscpy(g_szCustomTempDir, g_testDir.c_str());
    TypeAtEnd(L"?");
    Check(SaveToResumeFile(), "could not write the recovery file");
    Check(path == g_szFileName && wcscmp(g_szFileTitle, L"document.md") == 0,
          "writing the recovery file lost the path");
    std::vector<WCHAR> resumeFile(EXTENDED_PATH_MAX), original(EXTENDED_PATH_MAX);
    Check(ReadResumeFromINI(&resumeFile[0], EXTENDED_PATH_MAX, &original[0], EXTENDED_PATH_MAX) &&
          path == &original[0], "the path was not stored for recovery");

    // Saving a recovered document asks first, and the question names the path
    g_bIsResumedFile = TRUE;
    wcscpy(g_szOriginalFilePath, path.c_str());
    g_testAnswer = IDYES;
    Check(FileSave(), "could not save the recovered document");
    CheckBytes(ReadTestFile(path), "text!?", "recovered file after save");
    Check(g_testLastMessage.size() < 768 && g_testLastMessage.find(L"document.md") != std::wstring::npos,
          "the question does not name the file");
    Check(!g_testLastMessage.empty() && g_testLastMessage[g_testLastMessage.size() - 1] == L'?',
          "the end of the question is missing");

    WCHAR iniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(iniPath, EXTENDED_PATH_MAX);
    DeleteFileW(iniPath);
    g_IniCache.data.clear();
    g_IniCache.dirty = FALSE;
    g_szCustomTempDir[0] = L'\0';
    DeleteFileW(path.c_str());
}

static void TestLongPathIsKept()
{
    // Longer than the buffers of the messages that contain a path, too
    std::wstring dir = L"\\\\?\\" + g_testDir;
    std::vector<std::wstring> created;
    while (dir.size() < 1000) {
        dir += L"\\" + std::wstring(100, L'd');
        Check(CreateDirectoryW(dir.c_str(), NULL) != 0, "test setup: could not create a directory");
        created.push_back(dir);
    }
    CheckDocumentPath(dir + L"\\document.md");

    // Without the prefix, Windows accepts such a path only if our manifest declares
    // support and the computer has long paths enabled.
    DWORD enabled = 0, size = sizeof(enabled);
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\FileSystem",
                 L"LongPathsEnabled", RRF_RT_REG_DWORD, NULL, &enabled, &size);
    if (enabled) {
        CheckDocumentPath(dir.substr(4) + L"\\document.md");
    } else {
        printf("note: long paths are off in Windows, so only the prefixed form was tested\n");
    }

    while (!created.empty()) {
        RemoveDirectoryW(created.back().c_str());
        created.pop_back();
    }
}

static std::wstring Resource(UINT id)
{
    WCHAR text[256];
    LoadStringResource(id, text, 256);
    return text;
}

static void AddTemplate(LPCWSTR name, LPCWSTR category, LPCWSTR extension)
{
    TemplateInfo& t = g_Templates[g_nTemplateCount++];
    memset(&t, 0, sizeof(t));
    wcscpy(t.szName, name);
    wcscpy(t.szLocalizedName, name);
    wcscpy(t.szCategory, category);
    wcscpy(t.szFileExtension, extension);
    _snwprintf(t.szTemplate, 32, L"<%s>", name);
}

enum { TEMPLATE_HEADING, TEMPLATE_TABLE, TEMPLATE_LIST, TEMPLATE_SELECT, TEMPLATE_DATE, TEMPLATE_PARAGRAPH };

static void AddTestTemplates()
{
    g_nTemplateCount = 0;
    g_bShowMenuDescriptions = FALSE;
    AddTemplate(L"Heading", L"Structure", L"md");
    AddTemplate(L"Table", L"Structure", L"md");
    AddTemplate(L"List", L"", L"md");
    AddTemplate(L"Select", L"Queries", L"sql");
    AddTemplate(L"Date", L"", L"");             // for every file type
    AddTemplate(L"Paragraph", L"Structure", L"MD");
    LoadFileTypes(std::vector<INISource>());
}

static std::wstring AllTemplatesText()
{
    // .sql has no definition, so the shared category of its templates names it
    return Resource(IDS_MENU_ALL_TEMPLATES) + L">[" +
           L"Markdown>[(Structure)|Heading|Table|Paragraph|-|List]|" +
           L"Queries>[Select]|-|Date]";
}

static void CheckMenu(const std::wstring& actual, const std::wstring& expected, const std::string& what)
{
    char* a = UTF16ToUTF8(actual.c_str());
    char* e = UTF16ToUTF8(expected.c_str());
    Check(actual == expected, what + ": expected \"" + e + "\", got \"" + a + "\"");
    free(a);
    free(e);
}

static void TestTemplateMenu()
{
    // A real menu bar needs a top-level window. It is never shown, so it cannot
    // take focus.
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 0, 0, NULL,
                                LoadMenuW(GetModuleHandle(NULL), MAKEINTRESOURCEW(IDR_MENU_MAIN)), NULL, NULL);
    AddTestTemplates();
    wcscpy(g_szCurrentFileExtension, L"md");
    BuildTemplateMenu(hwnd);
    CheckMenu(MenuText(g_hTemplateMenu),
              L"Structure>[Heading|Table|Paragraph]|-|List|Date|-|" + AllTemplatesText(), "Markdown file");
    wcscpy(g_szCurrentFileExtension, L"sql");
    BuildTemplateMenu(hwnd);
    CheckMenu(MenuText(g_hTemplateMenu),
              L"Select|Date|-|" + AllTemplatesText(), "SQL file");

    // A file type without any template of its own
    g_Templates[TEMPLATE_DATE].szFileExtension[0] = L'x';
    LoadFileTypes(std::vector<INISource>());
    wcscpy(g_szCurrentFileExtension, L"c");
    BuildTemplateMenu(hwnd);
    std::wstring text = MenuText(g_hTemplateMenu);
    Check(text.find(L"(" + Resource(IDS_NO_TEMPLATES_FOR_FILETYPE) + L")|-|" + Resource(IDS_MENU_ALL_TEMPLATES)) == 0,
          "a file type without templates does not offer the others");

    g_nTemplateCount = 0;
    BuildTemplateMenu(hwnd);
    CheckMenu(MenuText(g_hTemplateMenu), L"(" + Resource(IDS_NO_TEMPLATES) + L")", "no templates at all");
    DestroyWindow(hwnd);
    g_hTemplateMenu = NULL;
}

static void TestQuickTemplateList()
{
    AddTestTemplates();
    wcscpy(g_szCurrentFileExtension, L"sql");
    ShowTemplatePickerMenu(g_hWndMain);
    CheckMenu(g_testPopupMenu, L"Select|Date|-|" + AllTemplatesText(), "SQL file");

    g_Templates[TEMPLATE_DATE].szFileExtension[0] = L'x';
    LoadFileTypes(std::vector<INISource>());
    wcscpy(g_szCurrentFileExtension, L"c");
    g_testPopupMenu.clear();
    ShowTemplatePickerMenu(g_hWndMain);
    Check(g_testDialogCount == 0 && g_testPopupMenu.find(Resource(IDS_MENU_ALL_TEMPLATES)) != std::wstring::npos,
          "a file type without templates does not offer the others");
    g_nTemplateCount = 0;
}

static void TestTemplateFileTypeBoundary()
{
    AddTestTemplates();
    wcscpy(g_szCurrentFileExtension, L"sql");
    // The command of a shortcut and of the ordinary menu
    WndProc(g_hWndMain, WM_COMMAND, ID_TOOLS_TEMPLATE_BASE + TEMPLATE_TABLE, 0);
    Check(EditorText().empty(), "a Markdown shortcut worked in an SQL file");
    WndProc(g_hWndMain, WM_COMMAND, ID_TOOLS_TEMPLATE_BASE + TEMPLATE_SELECT, 0);
    Check(EditorText() == L"<Select>", "an SQL shortcut did not work in an SQL file");
    // The command of the All templates submenu
    WndProc(g_hWndMain, WM_COMMAND, ID_TOOLS_ALL_TEMPLATES_BASE + TEMPLATE_TABLE, 0);
    Check(EditorText() == L"<Select><Table>", "the All templates submenu did not insert a Markdown template");
    Check(wcscmp(g_szCurrentFileExtension, L"sql") == 0, "inserting changed the file type");
    SetReadOnly(TRUE);
    WndProc(g_hWndMain, WM_COMMAND, ID_TOOLS_ALL_TEMPLATES_BASE + TEMPLATE_TABLE, 0);
    Check(EditorText() == L"<Select><Table>", "a template was inserted in read-only mode");
    g_nTemplateCount = 0;
}

static void TestManyTemplateCategories()
{
    // More categories than the menu can group; the rest must still be listed.
    g_nTemplateCount = 0;
    for (int i = 0; i < 40; i++) {
        std::wstring name = L"T" + std::to_wstring(i);
        AddTemplate(name.c_str(), (L"C" + std::to_wstring(i)).c_str(), L"md");
    }
    wcscpy(g_szCurrentFileExtension, L"md");
    ShowTemplatePickerMenu(g_hWndMain);
    Check(g_testPopupMenu.find(L"|T39|") != std::wstring::npos, "the last template is missing");
    g_nTemplateCount = 0;
}

// File types from a main INI and one addon, as LoadAddons passes them
static void LoadTestFileTypes(LPCWSTR mainIni, LPCWSTR addonIni)
{
    std::vector<INISource> sources(addonIni ? 2 : 1);
    sources[0].pszData = mainIni;
    sources[0].szSourceDir[0] = L'\0';
    if (addonIni) {
        sources[1].pszData = addonIni;
        wcscpy(sources[1].szSourceDir, L"addon");
    }
    LoadFileTypes(sources);
}

static std::wstring OutputPaneText()
{
    std::wstring text(GetWindowTextLengthW(g_hWndOutputPane) + 1, L'\0');
    text.resize(GetWindowTextW(g_hWndOutputPane, &text[0], (int)text.size()));
    return text;
}

static void TestFileTypeDefinitions()
{
    WCHAR lang[16];
    GetSystemLanguageCode(lang, 16);
    std::wstring translated = L"Name." + std::wstring(lang, 2) + L"=Dotazy\r\n";
    std::wstring mainIni =
        L"[FileType1]\r\nName=SQL\r\n" + translated +
        L"Extensions=sql, .ddl\r\nUseTemplatesFrom=Markdown, Unknown\r\n"
        L"[FileType2]\r\nName=Markdown\r\nExtensions=md,mdx\r\n"   // replaces the built-in one
        L"[FileType3]\r\nName=Plain\r\nExtensions=txt\r\n";        // txt belongs to Text
    LPCWSTR addonIni =
        L"[FileType1]\r\nName=SQL\r\nExtensions=psql\r\n"           // RichEditor.ini wins
        L"[FileType2]\r\nName=Texy\r\nExtensions=texy\r\n";
    SetWindowTextW(g_hWndOutputPane, L"");
    g_nTemplateCount = 0;
    LoadTestFileTypes(mainIni.c_str(), addonIni);

    int sql = FindDocTypeByName(L"sql");
    Check(sql >= 0 && wcscmp(g_DocTypes[sql].szExtensions, L"sql;ddl") == 0, "the SQL extensions are wrong");
    Check(sql >= 0 && wcscmp(g_DocTypes[sql].szDisplayName, L"Dotazy") == 0, "the translated name was not used");
    Check(FindDocTypeOfExtension(L"mdx") == FindDocTypeByName(L"Markdown") && FindDocTypeOfExtension(L"markdown") < 0,
          "Markdown was not redefined");
    Check(FindDocTypeOfExtension(L"psql") < 0 && FindDocTypeOfExtension(L"texy") >= 0, "the addon types are wrong");
    int plain = FindDocTypeByName(L"Plain");
    Check(plain >= 0 && g_DocTypes[plain].szExtensions[0] == L'\0', "an extension belongs to two types");

    std::wstring log = OutputPaneText();
    Check(log.find(L"\"Unknown\"") != std::wstring::npos, "an unknown type name was not reported");
    Check(log.find(L"extension txt") != std::wstring::npos, "an extension in two types was not reported");
    Check(log.find(L"\"SQL\" is defined twice") != std::wstring::npos, "a duplicate definition was not reported");
}

static void TestBorrowedTemplates()
{
    AddTestTemplates();
    AddTemplate(L"Join", L"", L"sql");
    LoadTestFileTypes(L"[FileType1]\r\nName=SQL\r\nExtensions=sql\r\nUseTemplatesFrom=Markdown\r\n", NULL);
    wcscpy(g_szCurrentFileExtension, L"sql");
    ShowTemplatePickerMenu(g_hWndMain);
    // Own templates, then the borrowed ones under their type, then those for all files
    std::wstring expected = L"(Queries)|Select|-|Join|-|(Markdown)|(Structure)|Heading|Table|Paragraph|-|List|-|Date|-|";
    CheckMenu(g_testPopupMenu.substr(0, expected.size()), expected, "SQL file that borrows Markdown");
    g_nTemplateCount = 0;
}

static void TestShortcutOfSeveralTypes()
{
    // Ctrl+1 in Markdown, Texy and SQL, as in the built-in templates and the Texy pack
    g_nTemplateCount = 0;
    AddTemplate(L"MdHeading", L"", L"md");
    AddTemplate(L"TexyHeading", L"", L"texy");
    AddTemplate(L"SqlHeading", L"", L"sql");
    AddTemplate(L"PlainHeading", L"", L"txt");
    for (int i = 0; i < 4; i++) {
        g_Templates[i].wVirtualKey = '1';
        g_Templates[i].fModifiers = FCONTROL | FVIRTKEY;
    }
    LoadTestFileTypes(L"[FileType1]\r\nName=SQL\r\nExtensions=sql\r\nUseTemplatesFrom=Markdown\r\n"
                      L"[FileType2]\r\nName=Notes\r\nExtensions=notes\r\nUseTemplatesFrom=Markdown\r\n", NULL);
    const struct { LPCWSTR extension; LPCWSTR expected; } cases[] = {
        { L"md", L"<MdHeading>" }, { L"texy", L"<TexyHeading>" },
        { L"sql", L"<SqlHeading>" },     // its own template wins over the borrowed one
        { L"notes", L"<MdHeading>" },    // only borrowed
        { L"c", L"" },                   // no type at all
    };
    for (size_t c = 0; c < _countof(cases); c++) {
        SetWindowTextW(g_hWndEdit, L"");
        wcscpy(g_szCurrentFileExtension, cases[c].extension);
        // As the shortcut table sends it: the command of the first template with the key
        WndProc(g_hWndMain, WM_COMMAND, MAKEWPARAM(ID_TOOLS_TEMPLATE_BASE, 1), 0);
        char* ext = UTF16ToUTF8(cases[c].extension);
        Check(EditorText() == cases[c].expected, std::string("Ctrl+1 inserted the wrong template in a .") + ext + " file");
        free(ext);
    }
    g_nTemplateCount = 0;
}

static void TestFileDialogFilter()
{
    g_nTemplateCount = 0;
    AddTemplate(L"Heading", L"Texy!", L"texy");
    LoadTestFileTypes(L"[FileType1]\r\nName=SQL\r\nExtensions=sql,ddl\r\n", NULL);
    std::wstring filter = BuildFileDialogFilter(TRUE);
    std::replace(filter.begin(), filter.end(), L'\0', L'|');
    std::wstring type = Resource(IDS_TYPE_FILES);
    std::wstring sql = type.replace(type.find(L"%s"), 2, L"SQL");
    Check(filter.find(L"|" + sql + L" (*.sql;*.ddl)|*.sql;*.ddl|") != std::wstring::npos, "a type without templates is missing");
    Check(filter.find(L"(*.md;*.markdown;*.txt;*.html;*.htm;*.sql;*.ddl;*.texy)") != std::wstring::npos,
          "All Supported Types is incomplete");
    Check(filter.find(L"Texy! (*.texy)") != std::wstring::npos || filter.find(L"Texy!") != std::wstring::npos,
          "the Texy pack lost its name");
    Check(filter.find(Resource(IDS_TEXT_FILES) + L" (*.txt)|*.txt|") != std::wstring::npos, "Text Files changed");
    // The second zero at the end is the terminator of the string itself
    Check(filter.size() >= 5 && filter.substr(filter.size() - 5) == L"|*.*|", "All Files is not the last entry");
    g_nTemplateCount = 0;
}

static void TestNewDocumentOfType()
{
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 0, 0, NULL,
                                LoadMenuW(GetModuleHandle(NULL), MAKEINTRESOURCEW(IDR_MENU_MAIN)), NULL, NULL);
    g_nTemplateCount = 0;
    LoadTestFileTypes(L"[FileType1]\r\nName=SQL\r\nExtensions=sql,ddl\r\n", NULL);
    BuildFileNewMenu(hwnd);
    std::wstring menu = MenuText(GetSubMenu(GetMenu(hwnd), 0));
    Check(menu.find(L"|-|Markdown|HTML|SQL]") != std::wstring::npos, "File, New does not offer every type except Text");
    DestroyWindow(hwnd);

    SetWindowTextW(g_hWndEdit, L"text");
    g_bModified = TRUE;
    g_testAnswer = IDCANCEL;
    WndProc(g_hWndMain, WM_COMMAND, ID_FILE_NEW_TEMPLATE_BASE + FindDocTypeByName(L"SQL"), 0);
    Check(EditorText() == L"text" && wcscmp(g_szCurrentFileExtension, L"sql") != 0, "Cancel did not keep the document");
    g_testAnswer = IDNO;
    WndProc(g_hWndMain, WM_COMMAND, ID_FILE_NEW_TEMPLATE_BASE + FindDocTypeByName(L"SQL"), 0);
    Check(EditorText().empty() && !g_bModified, "the new document is not empty");
    Check(wcscmp(g_szCurrentFileExtension, L"sql") == 0, "the new document is not an SQL document");
}

// Registers a recovery file in the settings, as a Windows shutdown does, and
// returns the error that the start of RichEditor sees for it
static DWORD RegisterMissingResumeFile(const std::wstring& path)
{
    WriteResumeToINI(path.c_str(), L"");
    return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES ? GetLastError() : 0;
}

static BOOL ResumeEntryKept()
{
    std::vector<WCHAR> resumeFile(EXTENDED_PATH_MAX), original(EXTENDED_PATH_MAX);
    return ReadResumeFromINI(&resumeFile[0], EXTENDED_PATH_MAX, &original[0], EXTENDED_PATH_MAX);
}

static void TestMissingResumeFile()
{
    WCHAR iniPath[EXTENDED_PATH_MAX];
    GetINIFilePath(iniPath, EXTENDED_PATH_MAX);

    // Deleted from a folder that is still there: told once with the full path, then forgotten
    std::wstring gone = g_testDir + L"\\Untitled_resume.txt";
    DWORD error = RegisterMissingResumeFile(gone);
    Check(error == ERROR_FILE_NOT_FOUND, "test setup: unexpected error for a deleted file");
    ReportMissingResumeFile(gone.c_str(), error);
    Check(g_testDialogCount == 1 && g_testLastMessage.find(gone) != std::wstring::npos,
          "the user was not told the full path of the deleted file");
    Check(!ResumeEntryKept(), "the entry of a deleted file was kept");

    // A folder that cannot be reached, as on an unplugged drive: the user decides
    std::wstring away = g_testDir + L"\\unplugged\\Untitled_resume.txt";
    error = RegisterMissingResumeFile(away);
    Check(error != ERROR_FILE_NOT_FOUND, "test setup: an unreachable folder looks like a deleted file");
    g_testAnswer = IDYES;
    ReportMissingResumeFile(away.c_str(), error);
    Check(g_testLastMessage.find(away) != std::wstring::npos, "the message does not show the full path");
    Check(ResumeEntryKept(), "Yes did not keep looking for the file");
    g_testAnswer = IDNO;
    ReportMissingResumeFile(away.c_str(), error);
    Check(!ResumeEntryKept(), "No did not stop looking for the file");

    DeleteFileW(iniPath);
    g_IniCache.data.clear();
    g_IniCache.dirty = FALSE;
}

// The example in the File Types section of both user manuals, word for word,
// so that the manuals cannot drift away from the program
static void TestManualExample()
{
    LPCWSTR ini =
        L"[Template1]\r\nName=Table\r\nFileExtension=md\r\n"
        L"Template=| Column | Column |\\n|---|---|\\n| %cursor% | |\r\nShortcut=Ctrl+Shift+B\r\n\r\n"
        L"[FileType1]\r\nName=SQL\r\nExtensions=sql,ddl\r\nUseTemplatesFrom=Markdown\r\n";
    std::vector<INISource> sources(1);
    sources[0].pszData = ini;
    sources[0].szSourceDir[0] = L'\0';
    LoadTemplates(sources);
    LoadFileTypes(sources);
    Check(g_nTemplateCount == 1 && g_Templates[0].wVirtualKey == 'B', "the example template did not load");

    const struct { LPCWSTR extension; BOOL offered; } cases[] = {
        { L"md", TRUE }, { L"markdown", TRUE },      // step 1
        { L"sql", TRUE }, { L"ddl", TRUE },          // steps 2 and 3
        { L"txt", FALSE },                           // step 4
    };
    for (size_t c = 0; c < _countof(cases); c++) {
        SetWindowTextW(g_hWndEdit, L"");
        wcscpy(g_szCurrentFileExtension, cases[c].extension);
        WndProc(g_hWndMain, WM_COMMAND, MAKEWPARAM(ID_TOOLS_TEMPLATE_BASE, 1), 0);
        ShowTemplatePickerMenu(g_hWndMain);
        std::wstring beforeAll = g_testPopupMenu.substr(0, g_testPopupMenu.find(Resource(IDS_MENU_ALL_TEMPLATES)));
        char* ext = UTF16ToUTF8(cases[c].extension);
        Check(EditorText().empty() != (cases[c].offered != FALSE), std::string("the shortcut is wrong in .") + ext);
        Check((beforeAll.find(L"Table") != std::wstring::npos) == (cases[c].offered != FALSE),
              std::string("the menu is wrong in .") + ext);
        Check(g_testPopupMenu.find(L"Table") != std::wstring::npos, std::string("All Templates lacks it in .") + ext);
        free(ext);
    }
    wcscpy(g_szCurrentFileExtension, L"sql");
    ShowTemplatePickerMenu(g_hWndMain);
    Check(g_testPopupMenu.find(L"(Markdown)|Table") == 0, "in an SQL file the template is not under Markdown");
    g_nTemplateCount = 0;
}

static void TestCategoryNamedLikeItsType()
{
    // The built-in templates all have Category=Markdown
    g_nTemplateCount = 0;
    AddTemplate(L"Heading", L"Markdown", L"md");
    AddTemplate(L"Bold", L"markdown", L"md");
    AddTemplate(L"Rule", L"Markdown", L"rst");   // a category that is the name of another type
    LoadFileTypes(std::vector<INISource>());
    wcscpy(g_szCurrentFileExtension, L"md");
    ShowTemplatePickerMenu(g_hWndMain);
    Check(g_testPopupMenu.find(L"Heading|Bold|-|") == 0, "a category that repeats the type name is still shown");
    Check(FindDocTypeByName(L".rst") >= 0 && FindDocTypeOfExtension(L"md") == FindDocTypeByName(L"Markdown"),
          "a category replaced a built-in type");
    g_nTemplateCount = 0;
}

// In the language of this computer; a literal in the source would also depend
// on how the compiler reads it
static std::wstring ResString(UINT id)
{
    WCHAR text[256] = L"";
    LoadStringResource(id, text, 256);
    return text;
}

static void SetCaret(LONG cp) { SendMessage(g_hWndEdit, EM_SETSEL, cp, cp); }

static void ReplaceText(LONG cpMin, LONG cpMax, LPCWSTR text)
{
    SendMessage(g_hWndEdit, EM_SETSEL, cpMin, cpMax);
    SendMessage(g_hWndEdit, EM_REPLACESEL, TRUE, (LPARAM)text);
}

static std::wstring SelectedText()
{
    CHARRANGE cr = RE_GetSel(g_hWndEdit);
    std::wstring text(cr.cpMax - cr.cpMin + 1, L'\0');
    text.resize(RE_GetTextRange(g_hWndEdit, cr.cpMin, cr.cpMax, &text[0]));
    return text;
}

// The editor normally gets the text object model in WM_CREATE, which the
// hidden test window does not run
static void WithTextDocument(void (*run)())
{
    IRichEditOle* pRichOle = NULL;
    if (SendMessage(g_hWndEdit, EM_GETOLEINTERFACE, 0, (LPARAM)&pRichOle) && pRichOle) {
        pRichOle->QueryInterface(IID_ITextDocument_, (void**)&g_pTextDoc);
        pRichOle->Release();
    }
    Check(g_pTextDoc != NULL, "test setup: no text object model");
    if (g_pTextDoc) run();
    ClearSelectionMark();
    if (g_pTextDoc) { g_pTextDoc->Release(); g_pTextDoc = NULL; }
}

static void MarkFollowsEdits()
{
    SetWindowText(g_hWndEdit, L"0123456789");
    SetCaret(3);
    ToggleSelectionMark();
    // Edits before the mark, as the user makes them in between
    ReplaceText(0, 0, L"AB");            // insert
    ReplaceText(1, 2, L"");              // delete
    ReplaceText(0, 1, L"xyz");           // a selection replaced by longer text
    SendMessage(g_hWndEdit, EM_UNDO, 0, 0);
    SendMessage(g_hWndEdit, EM_REDO, 0, 0);
    LONG cpMark = (LONG)EditorText().find(L'3');
    ReplaceText(cpMark, cpMark, L"typed at the mark ");
    std::wstring text = EditorText();
    SetCaret((LONG)text.find(L'7'));
    ToggleSelectionMark();
    std::wstring selected = SelectedText();
    Check(selected == L"typed at the mark 3456",
          "selected \"" + std::string(selected.begin(), selected.end()) + "\" instead of the text from the mark");
    Check(g_pMarkRange == NULL, "the mark stayed after the selection");
    // Backspace at the mark: the mark moves back with the text after it
    SetWindowText(g_hWndEdit, L"0123456789");
    SetCaret(3);
    ToggleSelectionMark();
    ReplaceText(2, 3, L"");
    SetCaret(5);
    ToggleSelectionMark();
    Check(SelectedText() == L"345", "after Backspace at the mark the selection is wrong");
    // The same at the very start of the document, typed key by key
    SetWindowText(g_hWndEdit, L"abc");
    SetCaret(0);
    ToggleSelectionMark();
    for (LPCWSTR p = L"new "; *p; p++) SendMessage(g_hWndEdit, WM_CHAR, *p, 1);
    Check(EditorText() == L"new abc", "test setup: typing did not reach the editor");
    SetCaret(7);
    ToggleSelectionMark();
    Check(SelectedText() == L"new abc", "text typed at a mark at the start was not selected");
}

static void MarkSelectsBackwards()
{
    SetWindowText(g_hWndEdit, L"0123456789");
    SetCaret(8);
    ToggleSelectionMark();
    SetCaret(2);
    ToggleSelectionMark();
    Check(SelectedText() == L"234567", "the backward selection is wrong");
    Check(GetSelectionActiveEnd(RE_GetSel(g_hWndEdit)) == 2, "the caret moved to the mark");
}

static void MarkCancelledAndCleared()
{
    SetWindowText(g_hWndEdit, L"0123456789");
    SetCaret(4);
    ToggleSelectionMark();
    ToggleSelectionMark();
    Check(g_pMarkRange == NULL && SelectedText().empty(), "F8 at the mark did not cancel it");
    ToggleSelectionMark();
    FileNew();
    Check(g_pMarkRange == NULL, "File, New kept the mark");
    ToggleSelectionMark();
    std::wstring path = WriteTestFile(TestPath(), "abc");
    Check(LoadTextFile(path.c_str()), "could not open the file");
    Check(g_pMarkRange == NULL, "opening a file kept the mark");
    Check(g_testBeepCount == 0, "the mark could not be set");
}

// Applying a table rewrites the whole text at once
static void MarkFollowsAutocorrection()
{
    AutocorrectionTable table = {};
    AutocorrectionEntry entry;
    entry.search = L"ab";
    entry.replace = L"xyz";
    table.entries.push_back(entry);
    g_AutocorrectionTables.push_back(table);

    // Without a mark, on a selection: where the caret ends up
    SetWindowText(g_hWndEdit, L"ab ab MARK ab");
    SendMessage(g_hWndEdit, EM_SETSEL, 3, 13);
    ApplyAutocorrectionTable((int)g_AutocorrectionTables.size() - 1);
    CHARRANGE crUsual = RE_GetSel(g_hWndEdit);
    SetWindowText(g_hWndEdit, L"ab ab MARK ab");
    SetCaret(6);
    ToggleSelectionMark();
    SendMessage(g_hWndEdit, EM_SETSEL, 3, 13);
    ApplyAutocorrectionTable((int)g_AutocorrectionTables.size() - 1);
    CHARRANGE cr = RE_GetSel(g_hWndEdit);
    Check(cr.cpMin == crUsual.cpMin && cr.cpMax == crUsual.cpMax, "a mark changed where the caret ends up");
    SetCaret(11);   // "ab xyz MARK xyz"
    ToggleSelectionMark();
    Check(SelectedText() == L"MARK", "after the table on a selection, the mark moved");

    SetWindowText(g_hWndEdit, L"ab ab MARK ab");
    SetCaret(6);
    ToggleSelectionMark();
    SetCaret(0);
    ApplyAutocorrectionTable((int)g_AutocorrectionTables.size() - 1);
    Check(EditorText() == L"xyz xyz MARK xyz", "test setup: the table was not applied");
    SetCaret(12);
    ToggleSelectionMark();
    std::wstring selected = SelectedText();
    Check(selected == L"MARK", "after the table, selected \"" + std::string(selected.begin(), selected.end()) + "\"");

    SetCaret(8);
    ToggleSelectionMark();       // before the M again, now at 8
    SendMessage(g_hWndEdit, EM_UNDO, 0, 0);
    Check(EditorText() == L"ab ab MARK ab", "test setup: undo did not restore the text");
    SetCaret(10);
    ToggleSelectionMark();
    selected = SelectedText();
    Check(selected == L"MARK", "after undo, selected \"" + std::string(selected.begin(), selected.end()) + "\"");
    g_AutocorrectionTables.pop_back();
}

static void TestMarkFollowsAutocorrection() { WithTextDocument(MarkFollowsAutocorrection); }

static INT_PTR CALLBACK InertDialogProc(HWND, UINT, WPARAM, LPARAM) { return FALSE; }

// Replace All reads its words from the Find dialog, which is created here
// without being shown
static void MarkFollowsReplaceAll()
{
    g_hDlgFind = CreateDialogW(GetModuleHandle(NULL), MAKEINTRESOURCEW(IDD_FIND), NULL, InertDialogProc);
    Check(g_hDlgFind != NULL && !IsWindowVisible(g_hDlgFind), "test setup: no hidden Find dialog");
    if (!g_hDlgFind) return;
    SetDlgItemTextW(g_hDlgFind, IDC_FIND_WHAT, L"ab");
    SetDlgItemTextW(g_hDlgFind, IDC_REPLACE_WITH, L"xyz");

    SetWindowText(g_hWndEdit, L"ab ab MARK ab");
    SetCaret(2);
    DoReplaceAll();
    CHARRANGE crUsual = RE_GetSel(g_hWndEdit);
    SetWindowText(g_hWndEdit, L"ab ab MARK ab");
    SetCaret(6);
    ToggleSelectionMark();
    SetCaret(2);
    DoReplaceAll();
    CHARRANGE cr = RE_GetSel(g_hWndEdit);
    Check(cr.cpMin == crUsual.cpMin && cr.cpMax == crUsual.cpMax, "a mark changed where the caret ends up");
    Check(EditorText() == L"xyz xyz MARK xyz", "test setup: Replace All did not replace");
    SetCaret(12);
    ToggleSelectionMark();
    std::wstring selected = SelectedText();
    Check(selected == L"MARK", "after Replace All, selected \"" + std::string(selected.begin(), selected.end()) + "\"");

    SetCaret(8);
    ToggleSelectionMark();
    SendMessage(g_hWndEdit, EM_UNDO, 0, 0);
    Check(EditorText() == L"ab ab MARK ab", "test setup: one undo did not restore the text");
    SetCaret(10);
    ToggleSelectionMark();
    selected = SelectedText();
    Check(selected == L"MARK", "after undoing Replace All, selected \"" + std::string(selected.begin(), selected.end()) + "\"");

    // As the manuals say: undoing a Replace All made before the mark was set
    // moves the mark to the start of the replaced text
    SetWindowText(g_hWndEdit, L"ab ab MARK ab");
    DoReplaceAll();
    SetCaret(8);
    ToggleSelectionMark();
    SendMessage(g_hWndEdit, EM_UNDO, 0, 0);
    SetCaret(10);
    ToggleSelectionMark();
    Check(SelectedText() == L"ab ab MARK", "undoing an earlier Replace All does not do what the manuals say");
    DestroyWindow(g_hDlgFind);
    g_hDlgFind = NULL;
}

static void TestMarkFollowsReplaceAll() { WithTextDocument(MarkFollowsReplaceAll); }

static void TemplateOnF8()
{
    g_nTemplateCount = 0;
    AddTemplate(L"Note", L"", L"md");
    g_Templates[0].wVirtualKey = VK_F8;
    g_Templates[0].fModifiers = FVIRTKEY;
    LoadFileTypes(std::vector<INISource>());
    SetWindowText(g_hWndEdit, L"");
    wcscpy(g_szCurrentFileExtension, L"md");
    WndProc(g_hWndMain, WM_COMMAND, MAKEWPARAM(ID_EDIT_MARK, 1), 0);   // as the shortcut sends it
    Check(EditorText() == L"<Note>" && g_pMarkRange == NULL, "F8 did not insert its template in its file type");
    wcscpy(g_szCurrentFileExtension, L"txt");
    WndProc(g_hWndMain, WM_COMMAND, MAKEWPARAM(ID_EDIT_MARK, 1), 0);
    Check(g_pMarkRange != NULL, "F8 did not set the mark in another file type");
    ClearSelectionMark();
    wcscpy(g_szCurrentFileExtension, L"md");
    WndProc(g_hWndMain, WM_COMMAND, MAKEWPARAM(ID_EDIT_MARK, 0), 0);   // the menu item
    Check(g_pMarkRange != NULL, "the menu item inserted the template instead of setting the mark");
    SetCaret(0);
    WndProc(g_hWndMain, WM_COMMAND, MAKEWPARAM(ID_EDIT_MARK, 1), 0);
    Check(g_pMarkRange == NULL && SelectedText() == L"<Note>", "F8 inserted its template instead of completing the mark");
    g_nTemplateCount = 0;
}

static void TestTemplateOnF8() { WithTextDocument(TemplateOnF8); }
static void TestMarkFollowsEdits()       { WithTextDocument(MarkFollowsEdits); }
static void TestMarkSelectsBackwards()   { WithTextDocument(MarkSelectsBackwards); }
static void TestMarkCancelledAndCleared() { WithTextDocument(MarkCancelledAndCleared); }

static void TestMarkShownInStatusBar()
{
    g_hWndStatus = CreateWindowExW(0, STATUSCLASSNAMEW, L"", WS_CHILD, 0, 0, 0, 0, g_hWndMain, NULL, GetModuleHandle(NULL), NULL);
    int parts[] = { 300, -1 };
    SendMessage(g_hWndStatus, SB_SETPARTS, 2, (LPARAM)parts);
    std::wstring mark = ResString(IDS_STATUS_MARK);
    WCHAR text[512] = L"";
    Check(!mark.empty(), "test setup: no status bar text for the mark");
    WithTextDocument(ToggleSelectionMark);
    // WithTextDocument cleared the mark at its end, but the status bar shows
    // what was there after F8
    SendMessage(g_hWndStatus, SB_GETTEXT, 0, (LPARAM)text);
    Check(wcsstr(text, mark.c_str()) != NULL, "the status bar does not show the mark");
    DestroyWindow(g_hWndStatus);
    g_hWndStatus = NULL;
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
    { "UTF-8 byte order mark is kept but is not text",   TestUtf8BomIsNotText,         NULL },
    { "Windows code page file keeps its encoding",       TestWindowsCodePageKept,      NULL },
    { "UTF-16 LE file keeps its encoding",               TestUtf16LeKept,              NULL },
    { "UTF-16 BE file keeps its encoding",               TestUtf16BeKept,              NULL },
    { "every byte survives in the Windows code page",    TestEveryByteSurvives,        NULL },
    { "files that cannot be held completely are protected", TestIncompleteFilesProtected, NULL },
    { "protection ends with the protected file",         TestProtectionEndsWithTheFile, NULL },
    { "character outside the encoding pauses autosave",  TestUnstorableCharacterPausesAutosave, NULL },
    { "save offers UTF-8 for such a character",          TestSaveOffersUtf8,           NULL },
    { "new document is UTF-8",                           TestNewDocumentIsUtf8,        NULL },
    { "session recovery keeps the encoding",             TestRecoveryKeepsEncoding,    NULL },
    { "status bar shows an unusual encoding",            TestStatusBarShowsEncoding,   NULL },
    { "line endings are unchanged by open and save",     TestLineEndingsUnchanged,     NULL },
    { "a typed line gets the line ending of the file",   TestTypedLineFollowsTheFile,  NULL },
    { "mixed line endings become the most common one",   TestMixedLineEndings,         NULL },
    { "new document has Windows line endings",           TestNewDocumentHasWindowsLineEndings, NULL },
    { "failed save keeps the original file",             TestFailedSaveKeepsOriginal,  NULL },
    { "original is complete at every step of a save",    TestOriginalCompleteDuringSave, NULL },
    { "save works where files cannot be swapped",        TestSaveWithoutReplaceSupport, NULL },
    { "new text survives a swap that loses the original", TestSaveWhenReplaceLosesTarget, NULL },
    { "failed save of a new file leaves nothing behind", TestFailedSaveOfNewFileLeavesNothing, NULL },
    { "hard link stays linked",                          TestHardLinkStaysLinked,      NULL },
    { "attributes, times, streams and permissions stay", TestFilePropertiesKept,       NULL },
    { "read-only file is refused with access denied",    TestReadOnlyFileRefused,      NULL },
    { "failed settings save keeps the settings file",    TestFailedSettingsSaveKeepsSettings, NULL },
    { "administrator save keeps the file when it fails", TestAdministratorSave,        NULL },
    { "path over 259 characters is kept",                TestLongPathIsKept,           NULL },
    { "template menu ends with all templates",           TestTemplateMenu,             NULL },
    { "quick template list ends with all templates",     TestQuickTemplateList,        NULL },
    { "only that submenu crosses the file type",         TestTemplateFileTypeBoundary, NULL },
    { "many template categories are all listed",         TestManyTemplateCategories,   NULL },
    { "file types are defined and checked",              TestFileTypeDefinitions,      NULL },
    { "a type uses the templates it borrows",            TestBorrowedTemplates,        NULL },
    { "a shared shortcut means the best fitting template", TestShortcutOfSeveralTypes, NULL },
    { "file dialogs list every type",                    TestFileDialogFilter,         NULL },
    { "File, New creates an empty document of a type",   TestNewDocumentOfType,        NULL },
    { "a category named like its type is left out",      TestCategoryNamedLikeItsType, NULL },
    { "the file type example in the manuals is true",    TestManualExample,            NULL },
    { "a missing recovery file is not reported forever", TestMissingResumeFile,        NULL },
    { "F8 selects from the mark however the text changed", TestMarkFollowsEdits,      NULL },
    { "F8 selects backwards, keeping the caret",         TestMarkSelectsBackwards,     NULL },
    { "F8 at the mark cancels it; a new text clears it", TestMarkCancelledAndCleared,  NULL },
    { "the status bar shows the mark",                   TestMarkShownInStatusBar,     NULL },
    { "the mark survives applying autocorrections and undo", TestMarkFollowsAutocorrection, NULL },
    { "the mark survives Replace All and its undo",      TestMarkFollowsReplaceAll,    NULL },
    { "a template on F8 wins in its own file type",      TestTemplateOnF8,             NULL },
};

static void ResetEditor()
{
    g_testFailure.clear();
    g_testDialogCount = 0;
    g_testFailWrites = false;
    g_testReplaceMode = REPLACE_REAL;
    g_testWatchedPath.clear();
    g_testWatchedSteps = 0;
    g_testWatchedLost = false;
    g_testAnswer = IDCANCEL;
    g_testForeground = NULL;
    g_testBeepCount = 0;
    SetDocumentEncoding(CP_UTF8);
    g_LineEnding = LINE_ENDING_CRLF;
    SetReadOnly(FALSE);
    g_szFileName[0] = L'\0';
    g_szFileTitle[0] = L'\0';
    g_bModified = FALSE;
    g_bSaveInProgress = FALSE;
    SetWindowText(g_hWndEdit, L"");
}

// No test may leave a file behind; a leftover is usually a temporary file that
// the editor forgot next to the user's document.
static void DeleteLeftovers()
{
    WIN32_FIND_DATAW found;
    HANDLE hFind = FindFirstFileW((g_testDir + L"\\*").c_str(), &found);
    if (hFind == INVALID_HANDLE_VALUE) return;
    do {
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        Check(false, "a temporary file was left behind");
        std::wstring path = g_testDir + L"\\" + found.cFileName;
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(path.c_str());
    } while (FindNextFileW(hFind, &found));
    FindClose(hFind);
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
        !(g_hWndEdit = CreateRichEditControl(g_hWndMain)) ||
        // Where addon messages go; a child of the hidden window, so never seen
        !(g_hWndOutputPane = CreateWindowExW(0, g_szRichEditClassName, L"", WS_CHILD | ES_MULTILINE,
                                             0, 0, 0, 0, g_hWndMain, NULL, GetModuleHandle(NULL), NULL))) {
        printf("FAIL: could not prepare the test environment, error %lu\n", GetLastError());
        return 2;
    }
    printf("RichEdit version %.1f, class %ls\n", g_fRichEditVersion, g_szRichEditClassName);

    int ran = 0, bad = 0, known = 0;
    for (size_t i = 0; i < _countof(kTests); i++) {
        ResetEditor();
        kTests[i].run();
        DeleteFileW(TestPath().c_str());
        DeleteLeftovers();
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
