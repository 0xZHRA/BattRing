// How BattRing.exe and BattRingPanel.dll find each other.
#pragma once
#include <guiddef.h>
#include <string>

// The object Windows creates inside Quick Settings after loading BattRingPanel.dll.
inline constexpr CLSID kPanelClsid{0x6f3b1c52, 0x9a0e, 0x4d7b, {0x8c, 0x41, 0x2e, 0x5d, 0x90, 0xb7, 0xa6, 0x13}};

// The panel sets this event, followed by BattRing.exe's process ID, once it is running.
inline const std::wstring kPanelReadyEvent = L"Local\\BattRing.PanelReady.";
