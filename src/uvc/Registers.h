#ifndef KICKCAM_UVC_REGISTERS_H
#define KICKCAM_UVC_REGISTERS_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"
#include "uvc/Backend.h"
#include "uvc/Model.h"

namespace kickcam::uvc
{
    // Little-endian registers, 4 bytes unless noted. Only exact accesses succeed.
    namespace address
    {
        constexpr uint64_t PIXEL_FORMAT = 0x0000;
        constexpr uint64_t WIDTH = 0x0004;
        constexpr uint64_t HEIGHT = 0x0008;
        constexpr uint64_t WIDTH_MAX = 0x000C;
        constexpr uint64_t HEIGHT_MAX = 0x0010;
        constexpr uint64_t WIDTH_MIN = 0x0014;
        constexpr uint64_t HEIGHT_MIN = 0x0018;
        constexpr uint64_t PAYLOAD_SIZE = 0x001C;
        constexpr uint64_t FRAME_SIZE = 0x0020;          // (width << 16) | height
        constexpr uint64_t TL_PARAMS_LOCKED = 0x0024;
        constexpr uint64_t ACQUISITION_START = 0x0028;
        constexpr uint64_t ACQUISITION_STOP = 0x002C;
        constexpr uint64_t FRAME_RATE = 0x0030;          // double
        constexpr uint64_t FRAME_RATE_MIN = 0x0038;      // double
        constexpr uint64_t FRAME_RATE_MAX = 0x0040;      // double
        constexpr uint64_t FRAME_SIZE_AVAILABLE = 0x0100; // + 4 * entry
        constexpr uint64_t CONTROL = 0x1000;             // + 16 * control: 8 bytes for integer64
        constexpr uint64_t CONTROL_LOCKED = 0x1008;      // + 16 * control
        constexpr uint64_t CONTROL_STRIDE = 16;
        constexpr uint64_t EXTENSION = 0x2000;           // to END: the registers of a backend built on uvc
        constexpr uint64_t END = 0x10000;
    }

    struct Size
    {
        uint32_t width;
        uint32_t height;

        auto operator<=>(Size const&) const = default;
    };

    // Indexes in Model::formats a PixelFormat value selects: the first format of each PFNC value.
    std::vector<std::size_t> selectable_formats(Model const& model);

    // The sizes of the selectable formats, sorted, each once: the FrameSize entries.
    std::vector<Size> frame_sizes(Model const& model);

    // False when the model has more controls or sizes than the register space holds, or a size above 0xFFFF.
    bool fits(Model const& model);

    // The register space Description lays out, over a backend.
    class Registers : public genapi::Port
    {
    public:
        // Asserts that the model fits the register space.
        Registers(Model model, Backend& backend);

        Model const& model() const;

        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;

    private:
        struct Current
        {
            Mode mode;
            Format const* format; // nullptr when the backend's format is not selectable
        };

        // 0 when no register starts at this address.
        std::size_t size_of(uint64_t address) const;
        result<uint64_t> value_at(uint64_t address);
        result<Current> current();
        result<bool> control_locked(std::size_t index);
        Format const* selectable(uint32_t native) const;
        // Takes the interval of the size closest to the rate.
        result<void> set_mode(Current const& now, Format const& format, FrameSize const& size, double rate);

        Model model_;
        Backend& backend_;
        std::vector<std::size_t> formats_;
        std::vector<Size> sizes_;
    };
}

#endif
