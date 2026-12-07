#ifndef KICKCAM_TOOLS_VIEWER_BAYER_H
#define KICKCAM_TOOLS_VIEWER_BAYER_H

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/processing/Converter.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::viewer
{
    enum class Backend
    {
        automatic, // Vulkan when the viewer is built with it and a device takes it, else the CPU
        cpu,
        vulkan,
    };

    // Converts Bayer frames to RGB8 with the processing layer.
    class Bayer
    {
    public:
        // Fails for vulkan without a device that takes it.
        static result<std::unique_ptr<Bayer>, std::string> create(Backend backend);

        // "CPU", or "Vulkan, " and the device.
        std::string const& backend() const;

        // The image, 3 bytes per pixel without padding, valid until the next call. Fails as processing::Converter does.
        result<std::span<uint8_t const>, std::string> convert(Frame const& frame, processing::Settings const& settings);

    private:
        Bayer() = default;

        // Sized for frames up to width x height, the image pinned when the device can import it.
        result<void, std::string> open_vulkan(uint32_t width, uint32_t height);

        std::string backend_{"CPU"};
        bool vulkan_{false};
        std::unique_ptr<processing::Converter> gpu_; // null on the CPU, or after open_vulkan failed
        processing::Demosaic cpu_{0};
        std::optional<processing::Plan> plan_;
        uint32_t max_width_{0};
        uint32_t max_height_{0};
        std::vector<uint8_t> image_; // pinned in gpu_: reallocated only while gpu_ is null
    };
}

#endif
