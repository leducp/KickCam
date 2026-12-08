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
#include "kickcam/processing/Settings.h"

namespace kickcam::processing
{
    enum class Backend
    {
        automatic, // Vulkan when the library is built with it and a device takes it, else the CPU; JPEG on the CPU
        cpu,
        vulkan,    // never the CPU
    };

    // Use one selector per thread. The first frame and each new largest frame allocate a backend. Only JPEG decoding
    // may allocate between size changes.
    class Selector : public Converter
    {
    public:
        // Both dimensions must be positive. Explicit Vulkan selection returns not_available without a suitable device
        // or not_implemented if built without Vulkan.
        static result<Selector> create(Backend backend, uint32_t max_width, uint32_t max_height);

        Selector(Selector&&) = default;
        // The GPU must release the pinned image before its storage is freed.
        Selector& operator=(Selector&&) = delete;

        // Returns "CPU" or "Vulkan, <device>", with ", zero-copy output" for in-place GPU output.
        std::string const& name() const;

        // Fails as Converter::convert, without a maximum size.
        result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out) override;

        // The returned image belongs to the selector and is valid until the next call.
        result<std::span<uint8_t const>> convert(Frame const& frame, Settings const& settings);

    private:
        Selector(Backend backend, uint32_t max_width, uint32_t max_height);

        result<void> fit(uint32_t width, uint32_t height);
        result<void> open();

        Backend requested_;
        Backend backend_{Backend::cpu};
        std::string name_{"CPU"};
        uint32_t max_width_;
        uint32_t max_height_;
        Demosaic cpu_;
        Plan plan_{Settings{}, Depth::bits8};
        std::vector<uint8_t> image_; // pinned in gpu_ when there is one: only open reallocates it then
        std::unique_ptr<Converter> gpu_;
    };
}

#endif
