// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#include "video_core/gamestream/screen_publisher.h"

#ifdef _WIN32

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <windows.h>
#include <wrl/client.h>
#include "common/logging/log.h"
#include "common/thread.h"

using Microsoft::WRL::ComPtr;

namespace Gamestream {

namespace {

#pragma pack(push, 1)
struct GsScreen {
    std::uint32_t generation; // +1 for each new texture; 0 = no image yet
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t format; // DXGI_FORMAT
    volatile LONG64 frame; // +1 for each finished image, written after ReleaseSync
    std::uint64_t qpc;
};
struct GsShareHeader {
    std::uint32_t magic; // 'GSSC'
    std::uint32_t version;
    std::uint32_t pid;
    std::uint32_t reserved;
    GsScreen screens[2];
};
#pragma pack(pop)
static_assert(sizeof(GsScreen) == 32 && sizeof(GsShareHeader) == 80);

constexpr std::uint32_t Magic = 0x43535347; // "GSSC" little-endian
constexpr DWORD HeaderSize = 4096;

struct Job {
    std::uint32_t width, height, format, row_pitch;
    const void* pixels;
    std::function<void()> release;
};

struct Screen {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<IDXGIKeyedMutex> mutex;
    HANDLE handle = nullptr;
    std::uint32_t generation = 0, width = 0, height = 0, format = 0;
};

std::wstring Widen(const std::string& s) {
    return std::wstring(s.begin(), s.end()); // the name is ASCII, checked by the frontend
}

} // namespace

struct ScreenPublisher::Impl {
    std::string name;
    HANDLE mapping = nullptr;
    GsShareHeader* header = nullptr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    std::array<Screen, 2> screens;

    std::mutex mutex;
    std::condition_variable cv;
    std::array<std::optional<Job>, 2> pending;
    bool stop = false;
    std::thread worker;

    HANDLE want_mapping = nullptr;
    const volatile std::uint32_t* want = nullptr;
    std::chrono::steady_clock::time_point next_want_check{};
    std::uint32_t wanted_scale = 0;

    std::uint32_t WantedScale() {
        const auto now = std::chrono::steady_clock::now();
        if (now < next_want_check) {
            return wanted_scale;
        }
        next_want_check = now + std::chrono::milliseconds(500);
        if (!want) { // Gamestream may create it after the launch
            const std::wstring section = L"Local\\" + Widen(name) + L"-want";
            want_mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, section.c_str());
            if (!want_mapping) {
                return wanted_scale = 0;
            }
            want = static_cast<const volatile std::uint32_t*>(
                MapViewOfFile(want_mapping, FILE_MAP_READ, 0, 0, 16));
            if (!want) {
                CloseHandle(want_mapping);
                want_mapping = nullptr;
                return wanted_scale = 0;
            }
        }
        if (want[0] != 0x54575347 /* 'GSWT' */ || want[1] != 1) {
            return wanted_scale = 0;
        }
        const std::uint32_t main = want[2], second = want[3];
        const std::uint32_t scale = (std::max)(main, second);
        return wanted_scale = scale == 0 ? 0 : (std::min)(scale, 10u);
    }

    explicit Impl(const std::string& name_) : name{name_} {
        const std::wstring section = L"Local\\" + Widen(name);
        mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, HeaderSize,
                                     section.c_str());
        if (!mapping) {
            LOG_ERROR(Render, "Gamestream: shared memory {} not created ({})", name,
                      GetLastError());
            return;
        }
        header = static_cast<GsShareHeader*>(
            MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, HeaderSize));
        if (!header) {
            LOG_ERROR(Render, "Gamestream: shared memory {} not mapped", name);
            return;
        }
        std::memset(header, 0, HeaderSize);
        header->version = 1;
        header->pid = GetCurrentProcessId();
        MemoryBarrier();
        header->magic = Magic;

        // Adapter 0 = the one the desktop and Gamestream's encoder use.
        const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                             D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                             D3D11_SDK_VERSION, &device, nullptr, &context);
        if (FAILED(hr)) {
            LOG_ERROR(Render, "Gamestream: D3D11 device not created ({:08x})",
                      static_cast<std::uint32_t>(hr));
            device.Reset();
            return;
        }
        worker = std::thread([this] { Run(); });
        LOG_INFO(Render, "Gamestream: sharing the 3DS screens as {}", name);
    }

    ~Impl() {
        {
            std::scoped_lock lock{mutex};
            stop = true;
        }
        cv.notify_all();
        if (worker.joinable()) {
            worker.join();
        }
        for (auto& job : pending) {
            if (job && job->release) {
                job->release();
            }
        }
        for (auto& screen : screens) {
            if (screen.handle) {
                CloseHandle(screen.handle);
            }
        }
        if (want) {
            UnmapViewOfFile(const_cast<std::uint32_t*>(want));
        }
        if (want_mapping) {
            CloseHandle(want_mapping);
        }
        if (header) {
            header->magic = 0;
            UnmapViewOfFile(header);
        }
        if (mapping) {
            CloseHandle(mapping);
        }
    }

    bool Ready() const {
        return header && device;
    }

    // New texture for `index` at this size and format, shared under a new generation's name.
    bool Recreate(int index, const Job& job) {
        Screen& s = screens[index];
        if (s.handle) {
            CloseHandle(s.handle);
            s.handle = nullptr;
        }
        s.mutex.Reset();
        s.texture.Reset();

        const D3D11_TEXTURE2D_DESC desc = {
            .Width = job.width,
            .Height = job.height,
            .MipLevels = 1,
            .ArraySize = 1,
            .Format = static_cast<DXGI_FORMAT>(job.format),
            .SampleDesc = {1, 0},
            .Usage = D3D11_USAGE_DEFAULT,
            .BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET,
            .CPUAccessFlags = 0,
            .MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX,
        };
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &s.texture)) ||
            FAILED(s.texture.As(&s.mutex))) {
            LOG_ERROR(Render, "Gamestream: texture {}x{} not created", job.width, job.height);
            return false;
        }
        ComPtr<IDXGIResource1> resource;
        const std::uint32_t generation = s.generation + 1;
        const std::wstring shared = L"Local\\" + Widen(name) + (index == 0 ? L"-top-" : L"-bottom-") +
                                    std::to_wstring(generation);
        if (FAILED(s.texture.As(&resource)) ||
            FAILED(resource->CreateSharedHandle(nullptr,
                                                DXGI_SHARED_RESOURCE_READ |
                                                    DXGI_SHARED_RESOURCE_WRITE,
                                                shared.c_str(), &s.handle))) {
            LOG_ERROR(Render, "Gamestream: texture not shared by name");
            return false;
        }
        s.generation = generation;
        s.width = job.width;
        s.height = job.height;
        s.format = job.format;

        GsScreen& h = header->screens[index];
        h.width = job.width;
        h.height = job.height;
        h.format = job.format;
        MemoryBarrier();
        h.generation = generation;
        MemoryBarrier();
        return true;
    }

    void Upload(int index, const Job& job) {
        Screen& s = screens[index];
        if ((!s.texture || s.width != job.width || s.height != job.height ||
             s.format != job.format) &&
            !Recreate(index, job)) {
            return;
        }
        // Gamestream only holds the key for one CopyResource: a short wait at most.
        if (s.mutex->AcquireSync(0, 100) != S_OK) {
            return;
        }
        context->UpdateSubresource(s.texture.Get(), 0, nullptr, job.pixels, job.row_pitch, 0);
        s.mutex->ReleaseSync(0);

        LARGE_INTEGER qpc;
        QueryPerformanceCounter(&qpc);
        GsScreen& h = header->screens[index];
        h.qpc = static_cast<std::uint64_t>(qpc.QuadPart);
        InterlockedIncrement64(&h.frame);
    }

    void Run() {
        Common::SetCurrentThreadName("GamestreamShare");
        std::unique_lock lock{mutex};
        while (true) {
            cv.wait(lock, [this] { return stop || pending[0] || pending[1]; });
            if (stop) {
                return;
            }
            for (int i = 0; i < 2; ++i) {
                if (!pending[i]) {
                    continue;
                }
                Job job = std::move(*pending[i]);
                pending[i].reset();
                lock.unlock();
                Upload(i, job);
                if (job.release) {
                    job.release();
                }
                lock.lock();
            }
        }
    }
};

ScreenPublisher::ScreenPublisher(const std::string& name) : impl{std::make_unique<Impl>(name)} {}

ScreenPublisher::~ScreenPublisher() = default;

bool ScreenPublisher::IsReady() const {
    return impl->Ready();
}

std::uint32_t ScreenPublisher::WantedScale() {
    return impl->WantedScale();
}

void ScreenPublisher::Publish(int screen, std::uint32_t width, std::uint32_t height,
                              std::uint32_t format, const void* pixels, std::uint32_t row_pitch,
                              std::function<void()> release) {
    std::function<void()> replaced;
    {
        std::scoped_lock lock{impl->mutex};
        auto& slot = impl->pending[screen];
        if (slot) {
            replaced = std::move(slot->release); // a newer image of this screen wins
        }
        slot = Job{width, height, format, row_pitch, pixels, std::move(release)};
    }
    impl->cv.notify_one();
    if (replaced) {
        replaced();
    }
}

} // namespace Gamestream

#else // !_WIN32

namespace Gamestream {

struct ScreenPublisher::Impl {};

ScreenPublisher::ScreenPublisher(const std::string&) {}
ScreenPublisher::~ScreenPublisher() = default;
bool ScreenPublisher::IsReady() const {
    return false;
}
std::uint32_t ScreenPublisher::WantedScale() {
    return 0;
}
void ScreenPublisher::Publish(int, std::uint32_t, std::uint32_t, std::uint32_t, const void*,
                              std::uint32_t, std::function<void()> release) {
    if (release) {
        release();
    }
}

} // namespace Gamestream

#endif
