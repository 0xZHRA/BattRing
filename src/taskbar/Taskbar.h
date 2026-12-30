#pragma once
#include <windows.h>

inline constexpr wchar_t kTaskbarClass[] = L"BattRing.Taskbar";

// Shows the rings and the tray icon until the user chooses Exit or the installer closes BattRing.
int runTaskbar(HINSTANCE instance);

// Shows the panel of a BattRing that is already running.
void showRunning();
