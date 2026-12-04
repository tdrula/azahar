// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Gamestream fork: gives the two 3DS screens to the Gamestream host (Windows only).
//
// A named shared memory section "Local\NAME" holds a small header (GsShareHeader below) and each
// screen is a D3D11 texture shared by name ("Local\NAME-top-G", "Local\NAME-bottom-G", G being
// its generation) with a keyed mutex. The renderer hands finished screen images (in CPU memory)
// to Publish(); a worker thread uploads them so that the emulation thread never waits on it.
// Contract: docs/emulator-screens.md in the Gamestream repository.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace Gamestream {

class ScreenPublisher {
public:
    static constexpr std::uint32_t FormatBGRA8 = 87; // DXGI_FORMAT_B8G8R8A8_UNORM
    static constexpr std::uint32_t FormatRGBA8 = 28; // DXGI_FORMAT_R8G8B8A8_UNORM

    explicit ScreenPublisher(const std::string& name);
    ~ScreenPublisher();

    /// False when the shared memory or the D3D11 device could not be created.
    bool IsReady() const;

    /// Queues the image of `screen` (0 top, 1 bottom): `height` rows of `width` pixels, rows
    /// `row_pitch` bytes apart. `pixels` must stay valid until `release` is called (on the worker
    /// thread, or right away when a newer image of that screen replaces this one).
    void Publish(int screen, std::uint32_t width, std::uint32_t height, std::uint32_t format,
                 const void* pixels, std::uint32_t row_pitch, std::function<void()> release);

    /// Resolution factor Gamestream asks for (Local\NAME-want, 'GSWT' v1: max(main, second)),
    /// read at most twice a second; 0 while it asks for nothing.
    std::uint32_t WantedScale();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace Gamestream
