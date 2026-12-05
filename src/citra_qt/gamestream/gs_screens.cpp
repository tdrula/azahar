// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#include <QCoreApplication>
#include <QGuiApplication>
#include <QMainWindow>
#include <QMenuBar>
#include <QMetaObject>
#include <QPointer>
#include <QRect>
#include <QScreen>
#include <QStatusBar>
#include <QString>
#include <QWidget>
#include "citra_qt/gamestream/gs_screens.h"
#include "citra_qt/uisettings.h"
#include "common/gamestream.h"
#include "common/logging/log.h"

#ifdef _WIN32
#include <algorithm>
#include <string>
#include <QAbstractNativeEventFilter>
#include <QSettings>
#include <QTimer>
#include <windows.h>
#include <windowsx.h>
#include "common/file_util.h"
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

#ifdef _WIN32
// The two windows stay movable and resizable without a visible border: Alt + drag moves one,
// Alt + drag near an edge resizes it. Without Alt, the mouse is the game's (touch screen).
// Where they were left is remembered per screen arrangement in gamestream-windows.ini.
HWND windows[2] = {nullptr, nullptr};
QPointer<QWidget> widgets[2];

void Place(QWidget* window, int which);

// Gamestream may resize the PC screen after Azahar started (the screen follows the device that
// connects): both windows are put back where they belong on the new screen.
void ReplaceAfterDisplayChange() {
    QTimer::singleShot(300, [] {
        for (int i = 0; i < 2; ++i) {
            if (widgets[i] && widgets[i]->isVisible()) {
                Place(widgets[i], i);
            }
        }
    });
}

struct Arrangement {
    QString key;      // e.g. "split-3840x1280" or "two-3840x2160-1920x1080"
    RECT monitor[2];  // display of the top screen's window, of the bottom screen's window
    RECT fallback[2]; // where each window goes the first time, in physical pixels
};

Arrangement CurrentArrangement() {
    Arrangement a;
    const RECT top = MonitorRect(DisplayName());
    const auto size = [](const RECT& r) {
        return QStringLiteral("%1x%2").arg(r.right - r.left).arg(r.bottom - r.top);
    };
    if (const auto bottom = BottomMonitorRect()) {
        a.key = QStringLiteral("two-%1-%2").arg(size(top), size(*bottom));
        a.monitor[0] = a.fallback[0] = top;
        a.monitor[1] = a.fallback[1] = *bottom;
    } else {
        a.key = QStringLiteral("split-%1").arg(size(top));
        a.monitor[0] = a.monitor[1] = top;
        const int split = top.left + TopWidth(top.right - top.left);
        a.fallback[0] = RECT{top.left, top.top, split, top.bottom};
        a.fallback[1] = RECT{split, top.top, top.right, top.bottom};
    }
    return a;
}

QString StorePath() {
    return QString::fromStdString(FileUtil::GetUserPath(FileUtil::UserPath::ConfigDir)) +
           QStringLiteral("gamestream-windows.ini");
}

// Saved rectangle of window `i`, relative to its display, or the fallback.
RECT WindowRect(const Arrangement& a, int i) {
    QSettings store(StorePath(), QSettings::IniFormat);
    const QRect saved =
        store.value(QStringLiteral("%1/%2").arg(a.key, i == 0 ? QStringLiteral("top")
                                                                : QStringLiteral("bottom")))
            .toRect();
    if (!saved.isValid() || saved.width() < 64 || saved.height() < 64) {
        return a.fallback[i];
    }
    const RECT& m = a.monitor[i];
    return RECT{m.left + saved.x(), m.top + saved.y(), m.left + saved.x() + saved.width(),
                m.top + saved.y() + saved.height()};
}

void SaveWindowRects() {
    const Arrangement a = CurrentArrangement();
    QSettings store(StorePath(), QSettings::IniFormat);
    for (int i = 0; i < 2; ++i) {
        RECT r;
        if (!windows[i] || !GetWindowRect(windows[i], &r)) {
            continue;
        }
        const RECT& m = a.monitor[i];
        store.setValue(
            QStringLiteral("%1/%2").arg(a.key, i == 0 ? QStringLiteral("top")
                                                      : QStringLiteral("bottom")),
            QRect(r.left - m.left, r.top - m.top, r.right - r.left, r.bottom - r.top));
    }
}

class WindowFilter : public QAbstractNativeEventFilter {
public:
    bool nativeEventFilter(const QByteArray&, void* message, qintptr* result) override {
        const auto* msg = static_cast<const MSG*>(message);
        if (!msg || !msg->hwnd || (msg->hwnd != windows[0] && msg->hwnd != windows[1])) {
            return false;
        }
        switch (msg->message) {
        case WM_NCCALCSIZE:
            if (msg->wParam) {
                *result = 0; // the whole window is client area: no visible border
                return true;
            }
            break;
        case WM_NCHITTEST: {
            if (!(GetKeyState(VK_MENU) & 0x8000)) {
                *result = HTCLIENT;
                return true;
            }
            RECT r;
            GetWindowRect(msg->hwnd, &r);
            const int x = GET_X_LPARAM(msg->lParam), y = GET_Y_LPARAM(msg->lParam);
            const int edge = (std::max)(16, static_cast<int>((std::min)(r.right - r.left, r.bottom - r.top) / 20));
            const bool left = x < r.left + edge, right = x >= r.right - edge;
            const bool top = y < r.top + edge, bottom = y >= r.bottom - edge;
            *result = top && left       ? HTTOPLEFT
                      : top && right    ? HTTOPRIGHT
                      : bottom && left  ? HTBOTTOMLEFT
                      : bottom && right ? HTBOTTOMRIGHT
                      : left            ? HTLEFT
                      : right           ? HTRIGHT
                      : top             ? HTTOP
                      : bottom          ? HTBOTTOM
                                        : HTCAPTION;
            return true;
        }
        case WM_EXITSIZEMOVE:
            SaveWindowRects();
            break;
        case WM_DISPLAYCHANGE:
            if (msg->hwnd == windows[0]) {
                ReplaceAfterDisplayChange();
            }
            break;
        default:
            break;
        }
        return false;
    }
};
#endif

// `which` 0 = top screen (main window), 1 = bottom screen (secondary window).
void Place(QWidget* window, int which) {
    if (window->isFullScreen()) {
        window->showNormal();
    }
    window->show();
#ifdef _WIN32
    static WindowFilter* filter = [] {
        auto* f = new WindowFilter;
        QCoreApplication::instance()->installNativeEventFilter(f);
        return f;
    }();
    (void)filter;
    // Caption removed on the native window itself (Qt::FramelessWindowHint would recreate it, and
    // with it the renderer's surface); the sizing frame stays so that Windows can resize it, but
    // WM_NCCALCSIZE gives it no thickness.
    const auto hwnd = reinterpret_cast<HWND>(window->winId());
    windows[which] = hwnd;
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) { // was hidden (screen sharing that failed): back in the taskbar
        ShowWindow(hwnd, SW_HIDE);
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE,
                          (ex & ~(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) | WS_EX_APPWINDOW);
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    }
    widgets[which] = window;
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR borderless = (style & ~(WS_CAPTION | WS_SYSMENU | WS_MAXIMIZEBOX)) | WS_THICKFRAME;
    if (borderless != style) {
        SetWindowLongPtrW(hwnd, GWL_STYLE, borderless);
    }
    // Physical pixels: no rounding from Qt's high-DPI scaling, the windows meet exactly.
    const RECT r = WindowRect(CurrentArrangement(), which);
    SetWindowPos(hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_NOACTIVATE | SWP_FRAMECHANGED);
#else
    const QRect g = QGuiApplication::primaryScreen()->geometry();
    const int split = TopWidth(g.width());
    window->setGeometry(g.x() + (which == 0 ? 0 : split), g.y(),
                        which == 0 ? split : g.width() - split, g.height());
#endif
}

// Hidden mode: the window keeps rendering but sits outside every display, small, and out of
// the taskbar; Gamestream takes the screens from the shared textures instead.
void Hide(QWidget* window) {
    if (window->isFullScreen()) {
        window->showNormal();
    }
    // Placed out of sight before it is shown, so that it never appears on a display.
    window->setGeometry(-10000, -10000, 400, 240);
#ifdef _WIN32
    const auto hwnd = reinterpret_cast<HWND>(window->winId()); // native window, not shown yet
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const LONG_PTR hidden = (ex & ~WS_EX_APPWINDOW) | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    if (hidden != ex) {
        if (IsWindowVisible(hwnd)) {
            ShowWindow(hwnd, SW_HIDE); // the taskbar notices the new style on the next show
        }
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, hidden);
    }
#endif
    window->show();
#ifdef _WIN32
    const int left = GetSystemMetrics(SM_XVIRTUALSCREEN) - 2000;
    const int top = GetSystemMetrics(SM_YVIRTUALSCREEN) - 2000;
    SetWindowPos(hwnd, HWND_BOTTOM, left, top, 400, 240, SWP_NOACTIVATE);
#endif
}

bool Flag(const char* name, const char* variable) {
    return QCoreApplication::arguments().contains(QStringLiteral("--%1").arg(QLatin1String(name))) ||
           qEnvironmentVariable(variable).trimmed() == QStringLiteral("1");
}

std::optional<bool> saved_rpc_server;
std::optional<bool> saved_vsync;
std::optional<bool> saved_background_pause;
std::optional<bool> saved_background_mute;
bool options_read = false;
bool share_requested = false;
QPointer<QWidget> last_main, last_secondary;

void ReadOptions() {
    if (options_read) {
        return;
    }
    options_read = true;
    Options options;
    const std::string share = Option("gs-share", "GS_SHARE").toStdString();
    if (!share.empty()) {
        if (IsValidShareName(share)) {
            options.share_name = share;
        } else {
            LOG_ERROR(Frontend, "Gamestream: share name {} refused ([A-Za-z0-9_-], 40 at most)",
                      share);
        }
    }
    if (!options.share_name.empty() &&
        Settings::values.graphics_api.GetValue() != Settings::GraphicsAPI::Vulkan) {
        LOG_ERROR(Frontend, "Gamestream: screen sharing needs the Vulkan renderer");
        options.share_name.clear();
    }
    // Hidden windows and RPC-only input only make sense while the screens are shared: without
    // them Gamestream captures the PC screen, so the windows must be there and the input normal.
    const bool sharing = !options.share_name.empty();
    options.hidden = sharing && Flag("gs-hidden", "GS_HIDDEN");
    options.rpc_input_only = sharing && Flag("gs-rpc-input-only", "GS_RPC_INPUT_ONLY");
    share_requested = !Option("gs-share", "GS_SHARE").isEmpty();
    SetOptions(options);
    if (!options.share_name.empty() || options.hidden || options.rpc_input_only) {
        LOG_INFO(Frontend, "Gamestream: share {}, hidden {}, RPC input only {}",
                 options.share_name.empty() ? "off" : options.share_name, options.hidden,
                 options.rpc_input_only);
    }
}

} // namespace

bool Active() {
    // Asked for, or the fallback of a screen sharing that would not start.
    return Flag("gs-split", "GS_SPLIT") || share_requested;
}

bool ManagesWindows() {
    return Active() || HiddenActive();
}

void OnConfigRead() {
    ReadOptions();
    const Options& options = GetOptions();
    if (Active()) {
        if (!saved_layout) {
            saved_layout = Settings::values.layout_option.GetValue();
            LOG_INFO(Frontend, "Gamestream: top and bottom screens in two borderless windows");
        }
        Settings::values.layout_option.SetValue(Settings::LayoutOption::SeparateWindows);
    }
    if (options.rpc_input_only) {
        if (!saved_rpc_server) {
            saved_rpc_server = Settings::values.enable_rpc_server.GetValue();
        }
        Settings::values.enable_rpc_server.SetValue(true);
    }
    if (!options.share_name.empty()) {
        // The windows are only for the PC screen, which Gamestream does not capture: presenting
        // to them must never wait for its vertical blank (it holds the GPU submissions meanwhile).
        if (!saved_vsync) {
            saved_vsync = Settings::values.use_vsync.GetValue();
        }
        Settings::values.use_vsync.SetValue(false);
    }
    if (!options.share_name.empty() || options.hidden) {
        // The game keeps running (and playing sound) while its window is never in front.
        if (!saved_background_pause) {
            saved_background_pause = UISettings::values.pause_when_in_background.GetValue();
            saved_background_mute = UISettings::values.mute_when_in_background.GetValue();
        }
        UISettings::values.pause_when_in_background.SetValue(false);
        UISettings::values.mute_when_in_background.SetValue(false);
    }
}

SavedSettingsScope::SavedSettingsScope() {
    if (saved_layout) {
        forced_layout = Settings::values.layout_option.GetValue();
        Settings::values.layout_option.SetValue(*saved_layout);
    }
    if (saved_rpc_server) {
        forced_rpc_server = Settings::values.enable_rpc_server.GetValue();
        Settings::values.enable_rpc_server.SetValue(*saved_rpc_server);
    }
    if (saved_vsync) {
        forced_vsync = Settings::values.use_vsync.GetValue();
        Settings::values.use_vsync.SetValue(*saved_vsync);
    }
    if (const auto configured = ConfiguredResolution()) {
        forced_resolution = Settings::values.resolution_factor.GetValue();
        Settings::values.resolution_factor.SetValue(*configured);
    }
    if (saved_background_pause) {
        forced_background_pause = UISettings::values.pause_when_in_background.GetValue();
        forced_background_mute = UISettings::values.mute_when_in_background.GetValue();
        UISettings::values.pause_when_in_background.SetValue(*saved_background_pause);
        UISettings::values.mute_when_in_background.SetValue(*saved_background_mute);
    }
}

SavedSettingsScope::~SavedSettingsScope() {
    if (forced_layout) {
        Settings::values.layout_option.SetValue(*forced_layout);
    }
    if (forced_rpc_server) {
        Settings::values.enable_rpc_server.SetValue(*forced_rpc_server);
    }
    if (forced_vsync) {
        Settings::values.use_vsync.SetValue(*forced_vsync);
    }
    if (forced_resolution) {
        Settings::values.resolution_factor.SetValue(*forced_resolution);
    }
    if (forced_background_pause) {
        UISettings::values.pause_when_in_background.SetValue(*forced_background_pause);
        UISettings::values.mute_when_in_background.SetValue(*forced_background_mute);
    }
}

bool ShowMainWindow(QWidget* main) {
    ReadOptions();
    if (!HiddenActive()) {
        return false;
    }
    Hide(main);
    return true;
}

bool PlaceWindows(QWidget* main, QWidget* secondary) {
    if (!ManagesWindows()) {
        return false;
    }
    if (auto* main_window = qobject_cast<QMainWindow*>(main)) {
        main_window->menuBar()->hide();
        main_window->statusBar()->hide();
    }
    last_main = main;
    last_secondary = secondary;
    static const bool fallback_registered = [] {
        OnShareFailed([] {
            LOG_WARNING(Frontend, "Gamestream: screen sharing failed, windows shown on the screen");
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [] {
                    if (last_main) {
                        PlaceWindows(last_main, last_secondary);
                    }
                },
                Qt::QueuedConnection);
        });
        return true;
    }();
    (void)fallback_registered;
#ifdef _WIN32
    // Twice a second while sharing: are the windows on a display that is switched on?
    static QTimer* on_screen_timer = nullptr;
    if (!on_screen_timer && !GetOptions().share_name.empty()) {
        on_screen_timer = new QTimer(QCoreApplication::instance());
        QObject::connect(on_screen_timer, &QTimer::timeout, [] {
            bool on_screen = !ShareFailed();
            for (const QPointer<QWidget>& widget : {last_main, last_secondary}) {
                if (on_screen && widget && widget->isVisible()) {
                    const HWND hwnd = reinterpret_cast<HWND>(widget->winId());
                    on_screen = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL) != nullptr;
                }
            }
            if (ShareFailed()) {
                on_screen = true; // the windows are what Gamestream captures then
            }
            if (on_screen != WindowsOnScreen()) {
                LOG_INFO(Frontend, "Gamestream: game windows {}",
                         on_screen ? "on a screen again, drawn" : "on no screen, not drawn");
                SetWindowsOnScreen(on_screen);
            }
        });
        on_screen_timer->start(500);
    }
#endif
    if (HiddenActive()) {
        Hide(main);
        if (secondary && secondary->isVisible()) {
            Hide(secondary);
        }
        return true;
    }
    if (!secondary) {
        return false;
    }
    Place(main, 0);
    Place(secondary, 1);
    return true;
}

} // namespace Gamestream
