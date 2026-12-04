// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Gamestream fork: each frame, the top and the bottom 3DS screens are drawn alone (same scale,
// no window layout around them) into two offscreen images, copied to host memory, and handed to
// Gamestream::ScreenPublisher once the GPU is done with them (one frame later, never waiting).

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include "common/gamestream.h"
#include "common/logging/log.h"
#include "common/settings.h"
#include "core/frontend/framebuffer_layout.h"
#include "core/perf_stats.h"
#include "video_core/gamestream/screen_publisher.h"
#include "video_core/renderer_vulkan/renderer_vulkan.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_present_window.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

#include <vk_mem_alloc.h>

namespace Vulkan {

namespace {

enum SlotState : int { Free, Gpu, Queued };

struct Slot {
    vk::Buffer buffer{};
    VmaAllocation allocation{};
    void* mapped = nullptr;
    std::uint64_t size = 0;
    std::uint64_t tick = 0;
    std::uint32_t width = 0, height = 0;
    std::atomic<int> state{Free};
};

constexpr std::array<std::uint32_t, 2> NativeWidth{400, 320};
constexpr std::uint32_t NativeHeight = 240;

} // namespace

struct GamestreamShareState {
    const Instance& instance;
    std::array<Frame, 2> frames{};
    std::array<std::array<Slot, 3>, 2> slots;
    std::uint32_t format = 0;
    bool disabled = false;
    // Last member: destroyed first, its worker stops before the buffers it reads go away.
    std::unique_ptr<Gamestream::ScreenPublisher> publisher;

    explicit GamestreamShareState(const Instance& instance_) : instance{instance_} {}

    ~GamestreamShareState() {
        publisher.reset();
        const vk::Device device = instance.GetDevice();
        for (auto& screen : slots) {
            for (auto& slot : screen) {
                if (slot.buffer) {
                    vmaDestroyBuffer(instance.GetAllocator(), slot.buffer, slot.allocation);
                }
            }
        }
        for (auto& frame : frames) {
            if (frame.framebuffer) {
                device.destroyFramebuffer(frame.framebuffer);
            }
            if (frame.image_view) {
                device.destroyImageView(frame.image_view);
            }
            if (frame.image) {
                vmaDestroyImage(instance.GetAllocator(), frame.image, frame.allocation);
            }
        }
    }

    bool Allocate(Slot& slot, std::uint64_t size) {
        if (slot.buffer) {
            vmaDestroyBuffer(instance.GetAllocator(), slot.buffer, slot.allocation);
            slot.buffer = vk::Buffer{};
        }
        const VkBufferCreateInfo buffer_info = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = size,
            .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        };
        const VmaAllocationCreateInfo alloc_create_info = {
            .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
            .usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
        };
        VkBuffer buffer{};
        VmaAllocationInfo alloc_info{};
        if (vmaCreateBuffer(instance.GetAllocator(), &buffer_info, &alloc_create_info, &buffer,
                            &slot.allocation, &alloc_info) != VK_SUCCESS) {
            return false;
        }
        slot.buffer = vk::Buffer{buffer};
        slot.mapped = alloc_info.pMappedData;
        slot.size = size;
        return true;
    }
};

void RendererVulkan::GamestreamShare() {
    const auto& options = Gamestream::GetOptions();
    if (options.share_name.empty()) {
        return;
    }
    if (!gs_share) {
        gs_share = decltype(gs_share){new GamestreamShareState(instance),
                                      [](GamestreamShareState* state) { delete state; }};
        switch (main_present_window.GetSurfaceFormat()) {
        case vk::Format::eB8G8R8A8Unorm:
        case vk::Format::eB8G8R8A8Srgb:
            gs_share->format = Gamestream::ScreenPublisher::FormatBGRA8;
            break;
        case vk::Format::eR8G8B8A8Unorm:
        case vk::Format::eR8G8B8A8Srgb:
            gs_share->format = Gamestream::ScreenPublisher::FormatRGBA8;
            break;
        default:
            LOG_ERROR(Render_Vulkan, "Gamestream: surface format {} not shareable",
                      static_cast<int>(main_present_window.GetSurfaceFormat()));
            gs_share->disabled = true;
            Gamestream::ReportShareFailed();
            return;
        }
        gs_share->publisher = std::make_unique<Gamestream::ScreenPublisher>(options.share_name);
        gs_share->disabled = !gs_share->publisher->IsReady();
        if (gs_share->disabled) {
            Gamestream::ReportShareFailed();
        }
    }
    if (gs_share->disabled) {
        return;
    }
    GamestreamShareState& share = *gs_share;

    // 1. Images the GPU has finished go to Gamestream.
    for (int s = 0; s < 2; ++s) {
        for (Slot& slot : share.slots[s]) {
            if (slot.state.load() != Gpu || !scheduler.IsFree(slot.tick)) {
                continue;
            }
            vmaInvalidateAllocation(instance.GetAllocator(), slot.allocation, 0, VK_WHOLE_SIZE);
            slot.state = Queued;
            share.publisher->Publish(s, slot.width, slot.height, share.format, slot.mapped,
                                     slot.width * 4, [&slot] { slot.state = Free; });
        }
    }

    // Section 6: drawn at the size the devices show (for this run only).
    if (const std::uint32_t wanted = share.publisher->WantedScale();
        wanted != 0 && wanted != Settings::values.resolution_factor.GetValue()) {
        Gamestream::RememberConfiguredResolution(Settings::values.resolution_factor.GetValue());
        LOG_INFO(Render_Vulkan, "Gamestream: resolution factor {} for the devices", wanted);
        Settings::values.resolution_factor.SetValue(wanted); // the rasterizer follows next frame
    }

    // Like the window: nothing new to show, nothing to draw.
    if (Settings::values.use_skip_duplicate_frames.GetValue() &&
        !Core::PerfStats::game_frames_updated) {
        return;
    }

    // 2. This frame's screens, drawn alone at the internal resolution.
    const std::uint32_t scale = std::max<std::uint32_t>(GetResolutionScaleFactor(), 1);
    for (int s = 0; s < 2; ++s) {
        const std::uint32_t width = NativeWidth[s] * scale;
        const std::uint32_t height = NativeHeight * scale;
        const std::uint64_t size = std::uint64_t{width} * height * 4;

        Slot* slot = nullptr;
        for (Slot& candidate : share.slots[s]) {
            if (candidate.state.load() == Free) {
                slot = &candidate;
                break;
            }
        }
        if (!slot) {
            continue; // Gamestream is behind: this screen skips a frame
        }
        if (slot->size != size && !share.Allocate(*slot, size)) {
            LOG_ERROR(Render_Vulkan, "Gamestream: staging buffer not allocated");
            share.disabled = true;
            Gamestream::ReportShareFailed();
            return;
        }

        Frame& frame = share.frames[s];
        if (frame.width != width || frame.height != height) {
            scheduler.Finish();
            main_present_window.RecreateFrame(&frame, width, height);
        }

        Layout::FramebufferLayout layout{};
        layout.width = width;
        layout.height = height;
        layout.top_screen_enabled = s == 0;
        layout.bottom_screen_enabled = s == 1;
        const Common::Rectangle<u32> full{0, 0, width, height};
        layout.top_screen = s == 0 ? full : Common::Rectangle<u32>{};
        layout.bottom_screen = s == 1 ? full : Common::Rectangle<u32>{};
        layout.is_rotated = true;
        layout.render_3d_mode = Settings::StereoRenderOption::Off; // left eye

        DrawScreens(&frame, layout, false);

        scheduler.Record([width, height, image = frame.image,
                          buffer = slot->buffer](vk::CommandBuffer cmdbuf) {
            const vk::ImageMemoryBarrier read_barrier = {
                .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
                .dstAccessMask = vk::AccessFlagBits::eTransferRead,
                .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
                .newLayout = vk::ImageLayout::eTransferSrcOptimal,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = image,
                .subresourceRange{
                    .aspectMask = vk::ImageAspectFlagBits::eColor,
                    .baseMipLevel = 0,
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
            };
            const vk::BufferImageCopy copy = {
                .bufferOffset = 0,
                .bufferRowLength = 0,
                .bufferImageHeight = 0,
                .imageSubresource{
                    .aspectMask = vk::ImageAspectFlagBits::eColor,
                    .mipLevel = 0,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
                .imageOffset = {0, 0, 0},
                .imageExtent = {width, height, 1},
            };
            const vk::MemoryBarrier host_barrier = {
                .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
                .dstAccessMask = vk::AccessFlagBits::eHostRead,
            };
            cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eColorAttachmentOutput,
                                   vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, read_barrier);
            cmdbuf.copyImageToBuffer(image, vk::ImageLayout::eTransferSrcOptimal, buffer, copy);
            cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                                   vk::PipelineStageFlagBits::eHost, {}, host_barrier, {}, {});
        });

        slot->width = width;
        slot->height = height;
        slot->tick = scheduler.CurrentTick();
        slot->state = Gpu;
    }
}

} // namespace Vulkan
