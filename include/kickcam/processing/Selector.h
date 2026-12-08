#ifndef KICKCAM_PROCESSING_SELECTOR_H
#define KICKCAM_PROCESSING_SELECTOR_H

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/processing/Converter.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/Settings.h"
#include "kickcam/processing/VulkanDemosaic.h"

namespace kickcam::processing
{
    enum class Backend
    {
        automatic, // Vulkan when the library is built with it and a GPU takes it, else the CPU; JPEG on the CPU
        cpu,
        vulkan,    // any Vulkan device, never the CPU backend
    };

    // Use one selector per thread. Only JPEG decoding and a new largest output image allocate after creation. A lost
    // Vulkan device is opened again on the next frame. Under automatic, the CPU takes over for good when Vulkan fails
    // to open.
    class Selector : public Converter
    {
    public:
        // The backend takes frames up to max_width x max_height, both positive. Explicit Vulkan selection returns
        // not_available without a suitable device or not_implemented if built without Vulkan.
        static result<Selector> create(Backend backend, uint32_t max_width, uint32_t max_height);

        Selector(Selector&&) = default;
        // The GPU must release the pinned image before its storage is freed.
        Selector& operator=(Selector&&) = delete;

        // Returns "CPU" or "Vulkan, <device>", with ", zero-copy output" for in-place GPU output.
        std::string const& name() const;

        // Pins caller storage, such as a stream's frame buffers, for in-place input on Vulkan as VulkanDemosaic::pin
        // does, and pins it again on a reopened device that takes it. Does nothing on the CPU. Keep the buffer allocated
        // until unpin or destruction.
        result<void> pin(std::span<uint8_t> buffer);
        void unpin(std::span<uint8_t> buffer);

        // Fails as Converter::convert. Returns out_of_range for a frame larger than the maximum size, after checking
        // the format and a JPEG header, before any allocation.
        //
        // A frame already in the output's layout, depth and range, such as Bayer or YUV 4:2:2, is copied without
        // padding when not mirrored and, for RGB8, BGR8, mono, Bayer and depth, under default black, white, gains,
        // matrix and curve.
        result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out) override;

        // The returned image belongs to the selector and is valid until the next call. Its storage grows with the
        // largest image. An unpadded frame passed through as above is returned in place, valid while its buffer is.
        result<std::span<uint8_t const>> convert(Frame const& frame, Settings const& settings);

    private:
        Selector(Backend backend, uint32_t max_width, uint32_t max_height);

        result<Format> admit(Frame const& frame);
        result<void> open();
        result<void> run(Frame const& frame, Format format, Settings const& settings, std::span<uint8_t> out);

        Backend requested_;
        Backend backend_{Backend::cpu};
        std::string name_{"CPU"};
        uint32_t const max_width_;
        uint32_t const max_height_;
        Demosaic cpu_;
        Plan plan_{Settings{}, Depth::bits8};
        std::vector<uint8_t> image_; // pinned in gpu_ when there is one: only open reallocates it then
        std::vector<std::span<uint8_t>> pinned_; // the caller's, pinned again in a reopened gpu_
        std::unique_ptr<VulkanDemosaic> gpu_;
    };
}

#endif
