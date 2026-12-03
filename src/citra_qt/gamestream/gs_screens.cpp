// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#include <QGuiApplication>
#include <QScreen>
#include <QString>
#include <QWidget>
#include <QWindow>
#include "citra_qt/gamestream/gs_screens.h"
#include "common/logging/log.h"

#ifdef _WIN32
#include <string>
#include <windows.h>
#endif

namespace Gamestream {
namespace {

std::optional<Settings::LayoutOption> saved_layout;

QString Display(const char* variable) {
    return qEnvironmentVariable(variable).trimmed();
}

#ifdef _WIN32
// Rectangle, in physical pixels, of the Windows display named `device` ("\\.\DISPLAY25").
std::optional<RECT> MonitorRect(const QString& device) {
    struct Search {
        std::wstring name;
        std::optional<RECT> rect;
    } search{device.toStdWString(), std::nullopt};
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM param) -> BOOL {
            auto* s = reinterpret_cast<Search*>(param);
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            if (GetMonitorInfoW(monitor, &info) && _wcsicmp(info.szDevice, s->name.c_str()) == 0) {
                s->rect = info.rcMonitor;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.rect;
}
#endif

QScreen* FindScreen(const QString& device) {
    for (QScreen* screen : QGuiApplication::screens()) {
        if (screen->name().compare(device, Qt::CaseInsensitive) == 0) {
            return screen;
        }
    }
    return nullptr;
}

void Place(QWidget* window, const QString& device) {
    window->winId(); // creates the native window, and with it the QWindow
    if (QScreen* screen = FindScreen(device); screen && window->windowHandle()) {
        window->windowHandle()->setScreen(screen);
        window->setGeometry(screen->geometry());
    }
    window->showFullScreen();
#ifdef _WIN32
    // Qt may not know the display by that name, or keep a stale position (a fullscreen window
    // that opened offset): the window is put exactly on the display, in physical pixels.
    if (const auto rect = MonitorRect(device)) {
        SetWindowPos(reinterpret_cast<HWND>(window->winId()), HWND_TOP, rect->left, rect->top,
                     rect->right - rect->left, rect->bottom - rect->top,
                     SWP_NOACTIVATE | SWP_FRAMECHANGED);
    } else {
        LOG_WARNING(Frontend, "Gamestream: display {} not found", device.toStdString());
    }
#endif
}

} // namespace

bool Active() {
    return !Display("GS_TOP_DISPLAY").isEmpty() && !Display("GS_BOTTOM_DISPLAY").isEmpty();
}

void OnLayoutRead() {
    if (!Active()) {
        return;
    }
    if (!saved_layout) {
        saved_layout = Settings::values.layout_option.GetValue();
    }
    Settings::values.layout_option.SetValue(Settings::LayoutOption::SeparateWindows);
    LOG_INFO(Frontend, "Gamestream: top screen on {}, bottom screen on {}",
             Display("GS_TOP_DISPLAY").toStdString(), Display("GS_BOTTOM_DISPLAY").toStdString());
}

SavedLayoutScope::SavedLayoutScope() {
    if (Active() && saved_layout) {
        forced = Settings::values.layout_option.GetValue();
        Settings::values.layout_option.SetValue(*saved_layout);
    }
}

SavedLayoutScope::~SavedLayoutScope() {
    if (forced) {
        Settings::values.layout_option.SetValue(*forced);
    }
}

bool ShowFullscreen(QWidget* main, QWidget* secondary) {
    if (!Active()) {
        return false;
    }
    Place(main, Display("GS_TOP_DISPLAY"));
    Place(secondary, Display("GS_BOTTOM_DISPLAY"));
    return true;
}

} // namespace Gamestream
