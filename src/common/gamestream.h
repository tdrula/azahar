// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Gamestream fork: options given by the Gamestream host when it launches Azahar. Filled once by
// the frontend (src/citra_qt/gamestream) from the command line and the environment, read by the
// core (input, RPC) and the renderer (screen sharing). All defaults mean "behave like upstream".
// Contract with the host: docs/emulator-screens.md in the Gamestream repository.

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace Gamestream {

struct Options {
    /// --gs-share=NAME: both 3DS screens shared with Gamestream as D3D11 textures (Local\NAME-*).
    std::string share_name;
    /// --gs-hidden: no game window visible on the desktop, rendering continues.
    bool hidden = false;
    /// --gs-rpc-input-only: only the RPC SetInput request drives the game (it replaces, not adds),
    /// the RPC server is on for this run and listens on 127.0.0.1 only.
    bool rpc_input_only = false;
};

/// The options of this run (all off until the frontend sets them).
const Options& GetOptions();
void SetOptions(const Options& options);

/// Sharing could not start (D3D11, renderer...): Gamestream falls back to capturing the PC
/// screen, so hidden windows and RPC-only input are dropped for the rest of the run.
void ReportShareFailed();
bool ShareFailed();
/// Called once, from the thread that reports the failure.
void OnShareFailed(std::function<void()> callback);

/// Options in effect now: hidden and RPC-only input only while sharing has not failed.
bool HiddenActive();
bool RpcInputOnlyActive();

/// The resolution factor of qt-config.ini, once Gamestream changed it for this run (section 6
/// of the contract); the frontend writes this one back instead of the session's.
void RememberConfiguredResolution(std::uint32_t factor);
std::optional<std::uint32_t> ConfiguredResolution();

/// While the screens are shared, whether the game windows are on a display that is switched on.
/// Without one (Gamestream unplugs its virtual screen), presenting to them blocks the GPU
/// submissions for long stretches, so the renderer stops drawing them. True by default.
void SetWindowsOnScreen(bool on_screen);
bool WindowsOnScreen();

/// Name accepted for --gs-share: [A-Za-z0-9_-], 1 to 40 characters.
bool IsValidShareName(const std::string& name);

} // namespace Gamestream
