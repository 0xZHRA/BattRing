// Finds a free spot on the taskbar for the rings.
#pragma once
#include <algorithm>
#include <climits>
#include <vector>

namespace placement {

struct Span { int left, right; };
inline constexpr int kNoRoom = INT_MIN;

// Starts at the chosen side and steps past everything in the way. trayLeft is where the notification area begins; it only
// matters on the right. May return kNoRoom.
inline int find(Span bar, int width, int margin, int gap, bool rightSide, int trayLeft, std::vector<Span> taken) {
    std::sort(taken.begin(), taken.end(), [&](Span a, Span b) { return rightSide ? a.right > b.right : a.left < b.left; });
    int x = rightSide ? trayLeft - margin - width : bar.left + margin;
    for (const Span t : taken)
        if (t.left < x + width && t.right > x) x = rightSide ? t.left - gap - width : t.right + gap;
    return x < bar.left || x + width > bar.right ? kNoRoom : x;
}

} // namespace placement
