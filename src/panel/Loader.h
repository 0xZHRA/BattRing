#pragma once

namespace panel {

// Keeps the battery list in Quick Settings for as long as BattRing runs and the user wants it there.
void start();

// Call after the user changes where batteries are shown.
void settingsChanged();

} // namespace panel
