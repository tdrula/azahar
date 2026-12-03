// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Gamestream fork: each 3DS screen in its own fullscreen window, on its own display.
//
// Gamestream launches Azahar with two environment variables naming Windows displays
// (the names Windows gives them, e.g. "\\.\DISPLAY25"):
//   GS_TOP_DISPLAY     display that gets the top screen (the main window)
//   GS_BOTTOM_DISPLAY  display that gets the bottom (touch) screen (the secondary window)
// When both are set, the "Separate Windows" layout is used for this run only (the layout saved
// in qt-config.ini is left as it was) and each window goes fullscreen on its display.
// When they are not set, Azahar behaves exactly like upstream.
//
// Everything lives in this file and gs_screens.cpp; upstream files only call these functions.

#pragma once

#include <optional>
#include "common/settings.h"

class QWidget;

namespace Gamestream {

/// True when Gamestream asked for one screen per display.
bool Active();

/// After qt-config.ini is read: remembers the saved layout and switches to Separate Windows.
void OnLayoutRead();

/// Around writing qt-config.ini: the saved layout is written, not the forced one.
class SavedLayoutScope {
public:
    SavedLayoutScope();
    ~SavedLayoutScope();

private:
    std::optional<Settings::LayoutOption> forced;
};

/// Puts `main` fullscreen on the top display and `secondary` fullscreen on the bottom one.
/// Returns false (and does nothing) when not Active(), so upstream code runs instead.
bool ShowFullscreen(QWidget* main, QWidget* secondary);

} // namespace Gamestream
