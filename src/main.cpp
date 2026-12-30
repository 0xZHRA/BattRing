// BattRing.exe: reads wireless batteries and shows them on the taskbar and in Quick Settings.
#include <windows.h>
#include <thread>
#include "Log.h"
#include "Startup.h"
#include "Updates.h"
#include "panel/Loader.h"
#include "reader/Reader.h"
#include "taskbar/Taskbar.h"

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR arguments, int) {
    const auto asked = [&](PCWSTR option) { return !wcsncmp(arguments, option, wcslen(option)); };
    if (asked(L"--quit")) return startup::quitRunning(), 0;
    if (asked(L"--uninstall")) return startup::removeTraces(), 0;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Only one BattRing at a time. Opening it again shows its panel. WinBatt used the same name, so they never run together.
    const HANDLE single = CreateMutexW(nullptr, FALSE, L"Local\\QuickSettingsBatteries.Reader");
    if (!single || GetLastError() == ERROR_ALREADY_EXISTS) return showRunning(), 0;

    startup::firstRun();
    char started[40];
    wsprintfA(started, "BattRing %ls started", updates::kVersion);
    logLine(started);

    const HANDLE quit = CreateEventW(nullptr, TRUE, FALSE, startup::kQuitEvent);
    std::thread([quit] {
        WaitForSingleObject(quit, INFINITE);
        PostMessageW(FindWindowW(kTaskbarClass, nullptr), WM_CLOSE, 0, 0);
    }).detach();
    std::thread(runReader).detach();
    panel::start();

    const int result = runTaskbar(instance);
    // Device drivers can block the reader's threads, so don't wait for them.
    ExitProcess(result);
}
