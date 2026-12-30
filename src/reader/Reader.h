#pragma once
#include <string>

// Reads every battery source and publishes the list until BattRing closes. Runs on its own thread.
void runReader();

// The latest published list, in the format described in docs/DEVELOPMENT.md. Empty until the first one is ready.
std::wstring latestSnapshot();

// How often to look: normally, on battery power, or while the screen is off.
enum class Pace { Normal, Saving, ScreenOff };
void setReaderPace(Pace pace);

// Looks again now.
void wakeReader();

// Whether to ask Logitech, Razer and SteelSeries receivers.
void setMoreReceivers(bool on);
