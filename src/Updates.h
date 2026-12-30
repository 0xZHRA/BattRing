// Asks GitHub for the newest release. Only runs if the user turned it on or pressed Check now. Sends no personal details
// and downloads nothing.
#pragma once
#include <windows.h>
#include <winhttp.h>
#include <array>
#include <cstdio>
#include <string>

namespace updates {

#define BATTRING_TEXT_(x) L## #x
#define BATTRING_TEXT(x) BATTRING_TEXT_(x)
inline constexpr wchar_t kVersion[] = BATTRING_TEXT(BATTRING_VERSION);
inline constexpr wchar_t kPage[] = L"https://github.com/0xZHRA/BattRing/releases";

enum class State { UpToDate, Available, Private, Failed };
struct Result { State state; std::wstring version; };

using Number = std::array<int, 3>;
inline bool parse(const char* text, Number& n) { return sscanf(text, "v%d.%d.%d", &n[0], &n[1], &n[2]) == 3; }

// The highest version among the releases in GitHub's answer.
inline Number newest(const std::string& answer) {
    Number best{};
    constexpr char field[] = "\"tag_name\"";
    for (size_t at = 0; (at = answer.find(field, at)) != std::string::npos;) {
        at = answer.find_first_not_of(" :\"", at + sizeof(field) - 1);
        if (at == std::string::npos) break;
        if (Number n{}; parse(answer.c_str() + at, n) && n > best) best = n;
    }
    return best;
}

inline Result check() {
    struct Closer { HINTERNET h; ~Closer() { if (h) WinHttpCloseHandle(h); } };
    const Closer session{WinHttpOpen(L"BattRing", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
    if (!session.h) return {State::Failed, {}};
    WinHttpSetTimeouts(session.h, 8000, 8000, 8000, 8000);
    const Closer server{WinHttpConnect(session.h, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!server.h) return {State::Failed, {}};
    const Closer request{WinHttpOpenRequest(server.h, L"GET", L"/repos/0xZHRA/BattRing/releases?per_page=10", nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE)};
    DWORD status = 0, size = sizeof(status);
    if (!request.h || !WinHttpSendRequest(request.h, L"Accept: application/vnd.github+json", DWORD(-1), nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr) ||
        !WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr)) return {State::Failed, {}};
    if (status == 404) return {State::Private, {}}; // GitHub's answer for a private repository
    if (status != 200) return {State::Failed, {}};
    std::string answer;
    char block[4096];
    for (DWORD read = 0; answer.size() < 1024 * 1024 && WinHttpReadData(request.h, block, sizeof(block), &read) && read;) answer.append(block, read);

    Number mine{};
    char own[32]{};
    snprintf(own, sizeof(own), "v%ls", kVersion);
    const Number latest = newest(answer);
    if (!parse(own, mine) || latest == Number{}) return {State::Failed, {}};
    if (latest <= mine) return {State::UpToDate, {}};
    return {State::Available, std::to_wstring(latest[0]) + L"." + std::to_wstring(latest[1]) + L"." + std::to_wstring(latest[2])};
}

} // namespace updates
