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
#include "kickcam/processing/Converter.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::processing
{
    // How one conversion ran. A pinned buffer is read or written in place; any other goes through staging memory.
    struct Completion
    {
        bool source_pinned;
        bool target_pinned;
        nanoseconds upload;   // copying the frame to the staging memory
        nanoseconds dispatch; // the shader, from the device's timestamps; 0 on a queue without them
        nanoseconds readback; // copying the image out of the staging memory
    };

    // The Vulkan backend: Converter's results, computed by a compute shader. One conversion in flight at a time, driven
    // by the caller: submit, then wait. Nothing is allocated after create and pin.
    class VulkanDemosaic : public Converter
    {
    public:
        // The names of the Vulkan devices, in the order create indexes them. not_available without a Vulkan loader.
        static result<std::vector<std::string>> devices();

        // Sizes the staging memory for frames up to max_width x max_height with 3 bytes per pixel. Without a device
        // index it prefers a GPU to a CPU implementation. not_available without a Vulkan loader or a device with Vulkan
        // 1.1, 16-bit storage buffer access and a compute queue; out_of_range for a device index past the last, or for
        // sizes past the device's limits.
        static result<VulkanDemosaic> create(uint32_t max_width, uint32_t max_height,
                                             std::optional<std::size_t> device = std::nullopt);

        VulkanDemosaic(VulkanDemosaic&& other) noexcept;
        VulkanDemosaic& operator=(VulkanDemosaic&& other) noexcept;
        ~VulkanDemosaic() override;

        std::string_view device() const;

        // Maps the buffer into the device, so that a frame within it, or an output at an even address, is used in
        // place. The device then reaches the whole pages the buffer spans: keep it allocated until unpin or destruction.
        // For memory the process allocated, not a driver's mapping. not_implemented when the device cannot import host
        // memory (VK_EXT_external_memory_host) or refuses this memory.
        result<void> pin(std::span<uint8_t> buffer);
        void unpin(std::span<uint8_t> buffer);

        // Starts converting; the frame's buffer and `out` must stay untouched until wait succeeds. A frame outside the
        // pinned buffers is copied to the staging memory here, and fails with out_of_range when its lines take more than
        // 3 * max_width * max_height bytes. Otherwise fails as Converter::convert.
        result<void> submit(Frame const& frame, Settings const& settings, std::span<uint8_t> out);

        // Fails with Errc::timeout while the conversion runs, so a zero timeout polls. After any failure the conversion
        // is still in flight: wait again, or destroy the object. On success `out` holds the image, copied out of the
        // staging memory here when it is not pinned.
        result<Completion> wait(nanoseconds timeout);

        // submit, then wait without a timeout.
        result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out) override;

    private:
        struct Context;

        VulkanDemosaic(std::unique_ptr<Context> context);

        std::unique_ptr<Context> context_;
    };
}

#endif
