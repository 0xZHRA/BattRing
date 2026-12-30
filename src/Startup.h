// Starting with Windows, and cleaning up when BattRing is replaced or removed.
#pragma once
#include <windows.h>
#include <shellapi.h>
#include <string>
#include "Batteries.h"
#include "Log.h"

namespace startup {

using std::wstring;

inline constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr wchar_t kRunName[] = L"BattRing";
inline constexpr wchar_t kQuitEvent[] = L"Local\\BattRing.Quit";

// BattRing was called WinBatt before 3.0.
inline constexpr wchar_t kOldKey[] = L"Software\\WinBatt", kOldName[] = L"WinBatt", kOldQuitEvent[] = L"Local\\WinBatt.Quit";
inline constexpr wchar_t kOldSettingsClass[] = L"WinBatt.Settings"; // 2.3 had a settings window in a process of its own

inline bool enabled() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunName, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

inline void set(bool on) {
    if (!on) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunName);
        return;
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    const wstring command = L"\"" + wstring(path) + L"\"";
    RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunName, REG_SZ, command.c_str(), DWORD((command.size() + 1) * sizeof(wchar_t)));
}

// Deletes the files in one of our folders. Quick Settings keeps the panel file open until sign-out, so that one is moved
// out of the way.
inline void removeFiles(const wstring& folder) {
    for (PCWSTR own : {L"history.csv", L"history.csv.new", L"log.txt", L"log.txt.old"}) DeleteFileW((folder + L"\\" + own).c_str());
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    WIN32_FIND_DATAW file;
    const HANDLE search = FindFirstFileW((folder + L"\\*.dll").c_str(), &file);
    if (search != INVALID_HANDLE_VALUE) {
        do {
            const wstring path = folder + L"\\" + file.cFileName;
            if (!DeleteFileW(path.c_str())) MoveFileExW(path.c_str(), (temp + wstring(file.cFileName)).c_str(), MOVEFILE_REPLACE_EXISTING);
        } while (FindNextFileW(search, &file));
        FindClose(search);
    }
    RemoveDirectoryW(folder.c_str());
}

// Keeps the choices made in WinBatt, and removes what it left behind.
inline void takeOver() {
    HKEY old{};
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kOldKey, 0, KEY_READ | KEY_WRITE | DELETE, &old) != ERROR_SUCCESS) return;
    DWORD used = 0, size = sizeof(used);
    RegGetValueW(old, L"Settings", L"Installed", RRF_RT_REG_DWORD, nullptr, &used, &size);
    LSTATUS copied = ERROR_SUCCESS;
    if (used && !batteries::readDword(L"Installed", 0)) {
        RegDeleteKeyValueW(old, L"Settings", L"InstallPath"); // the installer has written the new one
        for (PCWSTR part : {L"Settings", L"History"}) {
            HKEY to{};
            if (RegCreateKeyExW(HKEY_CURRENT_USER, (L"Software\\BattRing\\" + wstring(part)).c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &to, nullptr)) continue;
            const LSTATUS result = RegCopyTreeW(old, part, to);
            if (result != ERROR_FILE_NOT_FOUND && result != ERROR_SUCCESS) copied = result;
            RegCloseKey(to);
        }
        set(RegGetValueW(HKEY_CURRENT_USER, kRunKey, kOldName, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS);
    }
    RegCloseKey(old);
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kOldName);
    if (copied != ERROR_SUCCESS) return;
    RegDeleteTreeW(HKEY_CURRENT_USER, kOldKey);
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\QuickSettingsBatteries");
    const wstring own = files::folder();
    if (!own.empty()) removeFiles(own.substr(0, own.find_last_of(L'\\') + 1) + kOldName);
}

// Turns on Start with Windows once. After that the user's choice stands.
inline void firstRun() {
    takeOver();
    if (batteries::readDword(L"Installed", 0)) return;
    set(true);
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, L"QuickSettingsBatteriesReader");
    const DWORD done = 1;
    RegSetKeyValueW(HKEY_CURRENT_USER, batteries::kSettingsKey, L"Installed", REG_DWORD, &done, sizeof(done));
}

// Closes a running BattRing, or an older WinBatt, and waits until it is gone. The installer calls this through --quit.
inline void quitRunning() {
    PostMessageW(FindWindowW(kOldSettingsClass, nullptr), WM_CLOSE, 0, 0);
    for (PCWSTR name : {kQuitEvent, kOldQuitEvent, L"Local\\QuickSettingsBatteries.Reader2.Quit"})
        if (const HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, name)) {
            SetEvent(event);
            CloseHandle(event);
        }
    for (int i = 0; i < 50; ++i) {
        const HANDLE running = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\QuickSettingsBatteries.Reader");
        if (!running && !FindWindowW(kOldSettingsClass, nullptr)) return;
        if (running) CloseHandle(running);
        Sleep(100);
    }
}

// Removes everything BattRing wrote. The installer calls this through --uninstall.
inline void removeTraces() {
    quitRunning();
    set(false);
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\BattRing");
    removeFiles(files::folder());
}

} // namespace startup
