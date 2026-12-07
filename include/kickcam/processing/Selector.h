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

    // Converts with the backend asked for. Allocates on the first frame and on one larger than any before, re-creating
    // the backend for it; otherwise only JPEG decoding does, as Demosaic describes. One object per thread.
    class Selector : public Converter
    {
    public:
        // Sized for frames up to max_width x max_height, both above 0. For vulkan, not_available without a device that
        // takes it, not_implemented in a library built without Vulkan.
        static result<Selector> create(Backend backend, uint32_t max_width, uint32_t max_height);

        Selector(Selector&&) = default;
        // A move assignment would free the old pinned image before its device stops using it.
        Selector& operator=(Selector&&) = delete;

        // "CPU", or "Vulkan, " and the device, then ", zero-copy output" when the device writes the image in place.
        std::string const& name() const;

        // Fails as Converter::convert, without a maximum size.
        result<void> convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out) override;

        // Into an image of its own, valid until the next call.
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
