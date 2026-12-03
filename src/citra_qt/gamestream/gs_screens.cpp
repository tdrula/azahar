// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#include <QCoreApplication>
#include <QGuiApplication>
#include <QMainWindow>
#include <QMenuBar>
#include <QRect>
#include <QScreen>
#include <QStatusBar>
#include <QString>
#include <QWidget>
#include "citra_qt/gamestream/gs_screens.h"
#include "common/logging/log.h"

#ifdef _WIN32
#include <string>
#include <windows.h>
#endif

namespace Gamestream {
namespace {

std::optional<Settings::LayoutOption> saved_layout;

// --name=value on the command line, else the environment variable.
QString Option(const char* name, const char* variable) {
    const QString prefix = QStringLiteral("--%1=").arg(QLatin1String(name));
    for (const QString& arg : QCoreApplication::arguments()) {
        if (arg.startsWith(prefix)) {
            return arg.mid(prefix.size()).trimmed();
        }
    }
    return qEnvironmentVariable(variable).trimmed();
}

QString DisplayName() {
    return Option("gs-display", "GS_DISPLAY");
}

// Display for the bottom screen when the PC has more than one: a name, or "auto" for the first
// display that is not the top screen's. Empty: both screens share one display, half each.
QString BottomDisplayName() {
    return Option("gs-bottom-display", "GS_BOTTOM_DISPLAY");
}

#ifdef _WIN32
// Rectangle, in physical pixels, of the display named `device` ("\\.\DISPLAY25"), or of the
// primary display when `device` is empty or unknown.
RECT MonitorRect(const QString& device) {
    struct Search {
        std::wstring name;
        std::optional<RECT> rect;
    } search{device.toStdWString(), std::nullopt};
    if (!device.isEmpty()) {
        EnumDisplayMonitors(
            nullptr, nullptr,
            [](HMONITOR monitor, HDC, LPRECT, LPARAM param) -> BOOL {
                auto* s = reinterpret_cast<Search*>(param);
                MONITORINFOEXW info{};
                info.cbSize = sizeof(info);
                if (GetMonitorInfoW(monitor, &info) &&
                    _wcsicmp(info.szDevice, s->name.c_str()) == 0) {
                    s->rect = info.rcMonitor;
                    return FALSE;
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&search));
    }
    if (search.rect) {
        return *search.rect;
    }
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &info);
    return info.rcMonitor;
}

// The bottom screen's own display, if one was asked for and exists.
std::optional<RECT> BottomMonitorRect() {
    const QString name = BottomDisplayName();
    if (name.isEmpty()) {
        return std::nullopt;
    }
    const RECT top = MonitorRect(DisplayName());
    struct Search {
        std::wstring name;
        bool any;
        RECT top;
        std::optional<RECT> rect;
    } search{name.toStdWString(), name.compare(QStringLiteral("auto"), Qt::CaseInsensitive) == 0,
             top, std::nullopt};
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM param) -> BOOL {
            auto* s = reinterpret_cast<Search*>(param);
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            if (!GetMonitorInfoW(monitor, &info)) {
                return TRUE;
            }
            const bool is_top = EqualRect(&info.rcMonitor, &s->top);
            if ((s->any && !is_top) || (!s->any && _wcsicmp(info.szDevice, s->name.c_str()) == 0)) {
                s->rect = info.rcMonitor;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    if (!search.rect) {
        LOG_WARNING(Frontend, "Gamestream: no display {} for the bottom screen, sharing one",
                    name.toStdString());
    }
    return search.rect;
}
#endif

// Gamestream's DS/3DS screen is a 720x240 strip: the 400x240 top screen and the 320x240 bottom
// screen side by side at the same scale. Width of the top screen's part of a strip `width` wide.
int TopWidth(int width) {
    return (width * 400 + 360) / 720;
}

// `half` 0 = left (top screen), 1 = right (bottom screen).
void Place(QWidget* window, int half) {
    if (window->isFullScreen()) {
        window->showNormal();
    }
    window->show();
#ifdef _WIN32
    // Borders removed on the native window itself: Qt::FramelessWindowHint would recreate it,
    // and with it the renderer's surface.
    const auto hwnd = reinterpret_cast<HWND>(window->winId());
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR borderless = style & ~(WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX);
    if (borderless != style) {
        SetWindowLongPtrW(hwnd, GWL_STYLE, borderless);
    }
    // A display of its own for each screen when the PC has two.
    if (const auto bottom = BottomMonitorRect()) {
        const RECT r = half == 0 ? MonitorRect(DisplayName()) : *bottom;
        SetWindowPos(hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOACTIVATE | SWP_FRAMECHANGED);
        return;
    }
    // Physical pixels: no rounding from Qt's high-DPI scaling, the windows meet exactly.
    const RECT r = MonitorRect(DisplayName());
    const int width = r.right - r.left;
    const int split = TopWidth(width);
    const int left = r.left + (half == 0 ? 0 : split);
    const int w = half == 0 ? split : width - split;
    SetWindowPos(hwnd, HWND_TOP, left, r.top, w,
                 r.bottom - r.top, SWP_NOACTIVATE | SWP_FRAMECHANGED);
#else
    const QRect g = QGuiApplication::primaryScreen()->geometry();
    const int split = TopWidth(g.width());
    window->setGeometry(g.x() + (half == 0 ? 0 : split), g.y(),
                        half == 0 ? split : g.width() - split, g.height());
#endif
}

} // namespace

bool Active() {
    if (qEnvironmentVariable("GS_SPLIT").trimmed() == QStringLiteral("1")) {
        return true;
    }
    return QCoreApplication::arguments().contains(QStringLiteral("--gs-split"));
}

void OnLayoutRead() {
    if (!Active()) {
        return;
    }
    if (!saved_layout) {
        saved_layout = Settings::values.layout_option.GetValue();
        LOG_INFO(Frontend, "Gamestream: top screen on the left (400/720), bottom screen on the right (320/720)");
    }
    Settings::values.layout_option.SetValue(Settings::LayoutOption::SeparateWindows);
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

bool PlaceWindows(QWidget* main, QWidget* secondary) {
    if (!Active()) {
        return false;
    }
    if (auto* main_window = qobject_cast<QMainWindow*>(main)) {
        main_window->menuBar()->hide();
        main_window->statusBar()->hide();
    }
    Place(main, 0);
    Place(secondary, 1);
    return true;
}

} // namespace Gamestream
