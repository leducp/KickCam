#ifndef KICKCAM_PROCESSING_VULKANDEMOSAIC_H
#define KICKCAM_PROCESSING_VULKANDEMOSAIC_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/duration.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::processing
{
    // Pinned buffers are accessed in place. Other buffers use staging memory.
    struct Completion
    {
        bool source_pinned;
        bool target_pinned;
        nanoseconds upload;   // copying the frame to the staging memory
        nanoseconds dispatch; // the shader, from the device's timestamps; 0 on a queue without them
        nanoseconds readback; // copying the image out of the staging memory
    };

    enum class Devices
    {
        any,
        gpu, // skips CPU implementations such as lavapipe
    };

    // Use submit then wait, one conversion at a time. Conversion allocates nothing after create and pin, but for the
    // first mlri frame and any larger one after it. Every function that returns a result returns not_implemented when
    // the library is built without Vulkan.
    class VulkanDemosaic
    {
    public:
        // Returns device names in create index order, or not_available without a Vulkan loader.
        static result<std::vector<std::string>> devices();

        // Reserves 3 * max_width * max_height staging bytes. Without an index, prefers a GPU. Returns not_available
        // without a loader or a Vulkan 1.1 device of the given kind with 16-bit storage buffer access and a compute
        // queue. Returns out_of_range for an invalid index or size beyond device limits.
        static result<VulkanDemosaic> create(uint32_t max_width, uint32_t max_height,
                                             std::optional<std::size_t> device = std::nullopt, Devices kind = Devices::any);

        VulkanDemosaic(VulkanDemosaic&& other) noexcept;
        VulkanDemosaic& operator=(VulkanDemosaic&& other) noexcept;
        ~VulkanDemosaic();

        std::string_view device() const;

        // Pins process-allocated memory for in-place input and even-addressed output. Driver mappings are unsupported.
        // The device can access every page the buffer spans. Keep it allocated until unpin or destruction. Returns
        // not_implemented if VK_EXT_external_memory_host is missing or the device refuses the memory.
        result<void> pin(std::span<uint8_t> buffer);
        void unpin(std::span<uint8_t> buffer);

        // Keep the frame buffer and out untouched until wait succeeds. Copies unpinned input to staging and returns
        // out_of_range if its rows exceed 3 * max_width * max_height bytes. Other errors are those of Settings.h.
        // Interpolation::bilinear runs Malvar-He-Cutler: same cost, better quality. mlri allocates 4 device bytes per
        // pixel of the largest frame so far.
        result<void> submit(Frame const& frame, Settings const& settings, std::span<uint8_t> out);

        // Returns Errc::timeout while conversion runs. Zero timeout polls. After another error, such as device_lost,
        // submit and convert return it: destroy the object. On success out holds the image, copied from staging if
        // unpinned.
        result<Completion> wait(nanoseconds timeout);

        // submit, then wait without a timeout.
        result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out);

    private:
        struct Context;

        VulkanDemosaic(std::unique_ptr<Context> context);

        std::unique_ptr<Context> context_;
    };
}

#endif
