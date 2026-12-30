// Asks Windows to load BattRingPanel.dll into ShellHost.exe, the process that draws Quick Settings.
// This is the XAML diagnostics call that Visual Studio uses for its Live Visual Tree. It needs no administrator rights.
#include "Loader.h"
#include <windows.h>
#include <xamlom.h>
#include <tlhelp32.h>
#include <string>
#include <thread>
#include "Batteries.h"
#include "Log.h"
#include "Panel.h"

namespace {

using std::wstring;

HANDLE changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);

DWORD findShellHost() {
    DWORD session = 0, found = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (list == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(list, &entry); more && !found; more = Process32NextW(list, &entry)) {
        DWORD owner = 0;
        if (!_wcsicmp(entry.szExeFile, L"ShellHost.exe") && ProcessIdToSessionId(entry.th32ProcessID, &owner) && owner == session)
            found = entry.th32ProcessID;
    }
    CloseHandle(list);
    return found;
}

// Quick Settings holds the file open until sign-out, which would block updates. Give it a private copy instead.
wstring copyOfPanel() {
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const wstring source = wstring(self).substr(0, wstring(self).find_last_of(L'\\') + 1) + L"BattRingPanel.dll";
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(source.c_str(), GetFileExInfoStandard, &info)) return {};

    const wstring folder = files::folder();
    CreateDirectoryW(folder.c_str(), nullptr);
    const auto written = (ULONGLONG(info.ftLastWriteTime.dwHighDateTime) << 32) | info.ftLastWriteTime.dwLowDateTime;
    const wstring name = L"BattRingPanel-" + std::to_wstring(written) + L".dll", target = folder + L"\\" + name;

    // Delete copies left by earlier versions. One that is still open stays until next time.
    WIN32_FIND_DATAW file;
    const HANDLE search = FindFirstFileW((folder + L"\\BattRingPanel-*.dll").c_str(), &file);
    if (search != INVALID_HANDLE_VALUE) {
        do if (name != file.cFileName) DeleteFileW((folder + L"\\" + file.cFileName).c_str());
        while (FindNextFileW(search, &file));
        FindClose(search);
    }
    if (GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES && !CopyFileW(source.c_str(), target.c_str(), TRUE)) return {};
    return target;
}

// Returns once the panel confirms that it is running inside Quick Settings.
bool load(DWORD shellHost, const wstring& dll) {
    static const auto initialize = reinterpret_cast<decltype(&InitializeXamlDiagnosticsEx)>(reinterpret_cast<void*>(GetProcAddress(
        LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), "InitializeXamlDiagnosticsEx")));
    if (!initialize || dll.empty()) return false;
    const wstring self = std::to_wstring(GetCurrentProcessId());
    const HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, (kPanelReadyEvent + self).c_str());
    // Each connection name works once per process, so try them until one is free.
    HRESULT result = E_FAIL;
    for (int i = 1; i <= 1000; ++i) {
        const wstring endPoint = L"VisualDiagConnection" + std::to_wstring(i);
        result = initialize(endPoint.c_str(), shellHost, L"", dll.c_str(), kPanelClsid, self.c_str());
        if (result != HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) break;
    }
    const bool loaded = SUCCEEDED(result) && WaitForSingleObject(ready, 5000) == WAIT_OBJECT_0;
    CloseHandle(ready);
    return loaded;
}

void keepLoaded() {
    for (int failures = 0;;) {
        if (!(batteries::loadSettings().show & batteries::InPanel)) {
            WaitForSingleObject(changed, INFINITE); // switched off, so there is nothing to look for
            continue;
        }
        const DWORD pid = findShellHost();
        const HANDLE process = pid ? OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr;
        if (process && load(pid, copyOfPanel())) {
            failures = 0;
            const ULONGLONG since = GetTickCount64();
            WaitForSingleObject(process, INFINITE); // Quick Settings restarted, so load the panel again
            // Zero or one is an ordinary exit. Something like c0000005 is a crash.
            DWORD code = 0;
            GetExitCodeProcess(process, &code);
            char line[100];
            wsprintfA(line, "panel: Quick Settings ended with code %lx, %lu minutes after loading", code, DWORD((GetTickCount64() - since) / 60000));
            logLine(line);
        } else if (process) {
            if (failures == 2) logLine("panel: couldn't load into Quick Settings, still trying");
            // Windows may still be starting. Slow down if it keeps failing.
            WaitForSingleObject(changed, ++failures < 10 ? 3000 : 60000);
        } else {
            WaitForSingleObject(changed, 3000);
        }
        if (process) CloseHandle(process);
    }
}

} // namespace

void panel::start() { std::thread(keepLoaded).detach(); }
void panel::settingsChanged() { SetEvent(changed); }
