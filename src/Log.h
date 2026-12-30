// A small log for finding problems: %LOCALAPPDATA%\BattRing\log.txt. Never write device names or addresses to it.
#pragma once
#include <windows.h>
#include <shlobj.h>
#include <mutex>
#include <string>

namespace files {

// The folder for files BattRing creates itself.
inline std::wstring folder() {
    wchar_t path[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, path))) return {};
    return std::wstring(path) + L"\\BattRing";
}

inline bool append(const std::wstring& name, const std::string& text) {
    const std::wstring where = folder();
    CreateDirectoryW(where.c_str(), nullptr);
    const HANDLE file = CreateFileW((where + L"\\" + name).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file, text.data(), DWORD(text.size()), &written, nullptr) && written == text.size();
    CloseHandle(file);
    return ok;
}

} // namespace files

inline void logLine(const std::string& text) {
    static std::mutex guard;
    std::lock_guard lock(guard);
    const std::wstring path = files::folder() + L"\\log.txt";
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) && info.nFileSizeLow > 128 * 1024)
        MoveFileExW(path.c_str(), (path + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char stamp[32];
    wsprintfA(stamp, "%04d-%02d-%02d %02d:%02d:%02d  ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    files::append(L"log.txt", stamp + text + "\r\n");
}
