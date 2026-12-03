// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Gamestream fork: the two 3DS screens as two separate borderless windows, the top screen on the
// left 400/720 of the PC screen and the bottom (touch) screen on the right 320/720. Gamestream encodes
// that one PC screen and each device shows its half.
//
// Enabled by the command-line flag --gs-split (or the environment variable GS_SPLIT=1). Optional:
// --gs-display=NAME (GS_DISPLAY) names the Windows display to use ("\\.\DISPLAY25"), the primary
// one otherwise. --gs-bottom-display=NAME|auto (GS_BOTTOM_DISPLAY): on a PC with several
// displays, the top screen fills its display and the bottom screen fills that other one
// ("auto": the first display that is not the top screen's).
// The "Separate Windows" layout is then used for this run only (the layout saved in
// qt-config.ini is left as it was) and fullscreen is not used. Without the flag, Azahar behaves
// exactly like upstream.
//
// The windows have no visible border but stay movable (Alt + drag) and resizable (Alt + drag near
// an edge); where they were left is remembered per screen arrangement in
// user/config/gamestream-windows.ini (delete it to go back to the default placement).
//
// Everything lives in this file and gs_screens.cpp; upstream files only call these functions.

#pragma once

#include <optional>
#include "common/settings.h"

class QWidget;

namespace Gamestream {

/// True when Gamestream asked for the split mode.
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

/// Puts `main` (top screen) on the left 400/720 and `secondary` (bottom screen) on the right 320/720,
/// both borderless. Returns false (and does nothing) when not Active().
bool PlaceWindows(QWidget* main, QWidget* secondary);

} // namespace Gamestream
