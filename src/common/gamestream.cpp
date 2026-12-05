// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#include <algorithm>
#include <atomic>
#include <mutex>
#include "common/gamestream.h"

namespace Gamestream {

namespace {
Options options;
std::atomic<bool> share_failed{false};
std::mutex callback_mutex;
std::function<void()> failure_callback;
} // namespace

void ReportShareFailed() {
    if (share_failed.exchange(true)) {
        return;
    }
    std::function<void()> callback;
    {
        std::scoped_lock lock{callback_mutex};
        callback = std::move(failure_callback);
    }
    if (callback) {
        callback();
    }
}

bool ShareFailed() {
    return share_failed.load();
}

void OnShareFailed(std::function<void()> callback) {
    std::scoped_lock lock{callback_mutex};
    failure_callback = std::move(callback);
}

namespace {
std::atomic<std::uint32_t> configured_resolution{0}; // factor + 1, 0 = never changed
}

void RememberConfiguredResolution(std::uint32_t factor) {
    std::uint32_t expected = 0;
    configured_resolution.compare_exchange_strong(expected, factor + 1); // only the first one
}

std::optional<std::uint32_t> ConfiguredResolution() {
    const std::uint32_t value = configured_resolution.load();
    return value == 0 ? std::nullopt : std::optional<std::uint32_t>{value - 1};
}

namespace {
std::atomic<bool> windows_on_screen{true};
}

void SetWindowsOnScreen(bool on_screen) {
    windows_on_screen.store(on_screen);
}

bool WindowsOnScreen() {
    return windows_on_screen.load();
}

bool HiddenActive() {
    return options.hidden && !ShareFailed();
}

bool RpcInputOnlyActive() {
    return options.rpc_input_only && !ShareFailed();
}

const Options& GetOptions() {
    return options;
}

void SetOptions(const Options& new_options) {
    options = new_options;
}

bool IsValidShareName(const std::string& name) {
    return !name.empty() && name.size() <= 40 && std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '-';
    });
}

} // namespace Gamestream
