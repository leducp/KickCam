#ifndef KICKCAM_PROCESSING_SELECTOR_H
#define KICKCAM_PROCESSING_SELECTOR_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/duration.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/Settings.h"
#include "kickcam/processing/VulkanDemosaic.h"

namespace kickcam::processing
{
    enum class Backend
    {
        // Vulkan when the library is built with it and a GPU takes it, else the CPU; on the CPU, JPEG and what the GPU
        // lacks the shared memory or invocations for
        automatic,
        cpu,
        vulkan,    // any Vulkan device, never the CPU backend
    };

    // Use one selector per thread. JPEG decoding and output growth can allocate. After device loss the next frame
    // retries Vulkan. Automatic selection falls back to CPU if opening Vulkan fails.
    class Selector
    {
    public:
        // The backend takes frames up to max_width x max_height, both positive; a scaled JPEG frame counts its output
        // size. Explicit Vulkan selection returns not_available without a suitable device or not_implemented if built
        // without Vulkan.
        static result<Selector> create(Backend backend, uint32_t max_width, uint32_t max_height);

        Selector(Selector&&) = default;
        // The GPU must release the pinned image before its storage is freed.
        Selector& operator=(Selector&&) = delete;

        // Returns "CPU" or "Vulkan, <device>".
        std::string const& name() const;

        // Keep pinned storage allocated until unpin or destruction. Vulkan pins again after device loss; a buffer the new
        // device refuses is staged until a later reopen takes it. CPU pinning succeeds without importing storage. One span
        // can hold many frames or outputs, such as a shared memory pool: Vulkan reads a frame and writes an output at an
        // even address anywhere inside it in place. Whether the driver imports shared file mappings (memfd, MAP_SHARED)
        // is the driver's: pin returns its refusal.
        result<void> pin(std::span<uint8_t> buffer);
        void unpin(std::span<uint8_t> buffer);

        // One conversion at a time: keep the frame buffer and out untouched until wait succeeds. The CPU and
        // passthrough convert here and wait returns at once. Format and scale checks precede the size limit
        // (out_of_range). Matching layout, depth and range pass through without row padding if neither axis is
        // mirrored, YUV at even width only. Except for YUV, levels, gains, matrix and curve must also be neutral.
        result<void> submit(Frame const& frame, Settings const& settings, std::span<uint8_t> out);

        // Returns where the image is once wait succeeds: the frame for unpadded passthrough, else selector storage
        // until the next submit. Vulkan writes that storage in place unless the device refused to pin it.
        result<std::span<uint8_t const>> submit(Frame const& frame, Settings const& settings);

        // The error submit returns for a frame of that format and size with these settings, unpadded, with output long
        // enough, on the backend in use: a UI can disable settings with Error::message(). Callable while a conversion
        // runs. Between device loss and the next submit, which opens Vulkan again, answers as the CPU, or device_lost
        // for explicit Vulkan selection.
        result<void> admits(uint32_t pixel_format, uint32_t width, uint32_t height, Settings const& settings) const;

        // Returns Errc::timeout while the conversion runs; zero timeout polls. After another error, such as device loss,
        // the next submit opens Vulkan again. Completion tells whether Vulkan read the frame and wrote the output in place: only then is
        // there no upload or readback copy.
        result<Completion> wait(nanoseconds timeout);

        // submit, then wait without a timeout. The output is zero-copy only when out lies inside a pinned span.
        result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out);

        // submit, then wait without a timeout. The output is zero-copy when the device pinned selector storage.
        result<std::span<uint8_t const>> convert(Frame const& frame, Settings const& settings);

    private:
        Selector(Backend backend, uint32_t max_width, uint32_t max_height);

        struct Job
        {
            Format format;
            std::size_t bytes; // of the output
            bool passthrough;
        };

        enum class Pending
        {
            none,
            done, // on the CPU or passed through
            gpu,
        };

        result<Job> job_of(Format format, uint32_t width, uint32_t height, Settings const& settings) const;
        result<Job> admit(Frame const& frame, Settings const& settings);
        result<void> open();
        result<void> start(Frame const& frame, Job const& job, Settings const& settings, std::span<uint8_t> out);

        Backend requested_;
        Backend backend_{Backend::cpu};
        std::string name_{"CPU"};
        uint32_t const max_width_;
        uint32_t const max_height_;
        Demosaic cpu_;
        std::vector<uint8_t> image_; // pinned in gpu_ when there is one: only open reallocates it then
        struct Pin
        {
            std::span<uint8_t> buffer;
            bool imported; // by gpu_
        };
        std::vector<Pin> pinned_; // the caller's until unpin, pinned again in a reopened gpu_
        std::unique_ptr<VulkanDemosaic> gpu_;
        Pending pending_{Pending::none};
    };
}

#endif
