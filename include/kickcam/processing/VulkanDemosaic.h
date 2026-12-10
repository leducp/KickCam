#ifndef KICKCAM_PROCESSING_VULKANDEMOSAIC_H
#define KICKCAM_PROCESSING_VULKANDEMOSAIC_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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
        nanoseconds greens;   // mlri's first dispatch, part of dispatch
        nanoseconds filter;   // the false colour filter's dispatch after gbtf or mlri, part of dispatch
        nanoseconds readback; // copying the image out of the staging memory
    };

    // The shader's steps that probes time, in the order they run. mlri's green dispatch adds its load to load.
    enum class Stage
    {
        load,          // samples to shared memory
        gradients,     // GBTF
        greens,        // GBTF and mlri green
        colours,       // red and blue, or the area of colour differences for a false colour filter
        colour_fits,   // mlri's fits
        filter_fits,   // the guided filter's fits
        filter,        // median passes or the guided filter's averages
        write,
    };
    constexpr std::size_t STAGES = 8;

    // A pipeline's statistics as the driver names them, such as registers or occupancy.
    struct PipelineStatistics
    {
        std::string pipeline;
        std::vector<std::pair<std::string, double>> values;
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
        // pixel of the largest frame so far, gbtf and mlri with a false colour filter 8.
        result<void> submit(Frame const& frame, Settings const& settings, std::span<uint8_t> out);

        // Returns Errc::timeout while conversion runs. Zero timeout polls. After another error, such as device_lost,
        // submit and convert return it: destroy the object. On success out holds the image, copied from staging if
        // unpinned.
        result<Completion> wait(nanoseconds timeout);

        // submit, then wait without a timeout.
        result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out);

        // Debugging: from the next submit on, conversions run slower pipelines that record each workgroup's time per
        // Stage, in subgroup clock ticks of its first subgroup, from barrier to barrier. Returns not_implemented
        // without VK_KHR_shader_clock's subgroup clock.
        result<void> enable_probes();

        // STAGES ticks per workgroup of the last conversion waited for, row after row; 0 for a stage it skips.
        // Empty before probes are enabled.
        std::span<uint32_t const> probes() const;

        // Debugging: the statistics of every pipeline submit can run, and of "device" for VK_NV_shader_sm_builtins'
        // SM count and warps per SM. Returns not_implemented without VK_KHR_pipeline_executable_properties.
        result<std::vector<PipelineStatistics>> statistics() const;

        // Debugging: while enabled, Bayer conversions only load samples to shared memory as malvar does and write them
        // as grey codes: the memory floor of a dispatch.
        void copy_only(bool enabled);

        // Debugging: recreates the pipelines with at least `bytes` of shared memory each, unused past their own needs:
        // the occupancy shared memory alone allows. 0 restores their own sizes. A pipeline padded past the device's
        // limit is not created: submit returns not_implemented for it.
        result<void> pad_shared(uint32_t bytes);

    private:
        struct Context;

        VulkanDemosaic(std::unique_ptr<Context> context);

        std::unique_ptr<Context> context_;
    };
}

#endif
