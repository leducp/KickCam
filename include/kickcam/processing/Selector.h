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

        // Returns "CPU" or "Vulkan, <device>", with ", zero-copy output" for in-place GPU output.
        std::string const& name() const;

        // Keep pinned storage allocated until unpin or destruction. Vulkan pins again after device loss; a buffer the new
        // device refuses is staged until a later reopen takes it. CPU pinning succeeds without importing storage.
        result<void> pin(std::span<uint8_t> buffer);
        void unpin(std::span<uint8_t> buffer);

        // Format and scale checks precede the size limit (out_of_range). Matching layout, depth and range pass
        // through without row padding if neither axis is mirrored, YUV at even width only. Except for YUV, levels, gains,
        // matrix and curve must also be neutral.
        result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out);

        // Unpadded passthrough borrows the frame. Other results borrow selector storage until the next conversion.
        result<std::span<uint8_t const>> convert(Frame const& frame, Settings const& settings);

    private:
        Selector(Backend backend, uint32_t max_width, uint32_t max_height);

        struct Job
        {
            Format format;
            std::size_t bytes; // of the output
            bool passthrough;
        };

        result<Job> admit(Frame const& frame, Settings const& settings);
        result<void> open();
        result<void> run(Frame const& frame, Job const& job, Settings const& settings, std::span<uint8_t> out);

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
    };
}

#endif
