#ifndef KICKCAM_REALSENSE_WINDOW_H
#define KICKCAM_REALSENSE_WINDOW_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"
#include "kickcam/realsense/Calibration.h"
#include "realsense/Xu.h"
#include "uvc/Description.h"

namespace kickcam::realsense
{
    // Registers from uvc's address::EXTENSION: little-endian doubles, and the temperature selector on 4 bytes.
    namespace window
    {
        constexpr uint64_t FOCAL_LENGTH = 0x2000;
        constexpr uint64_t PRINCIPAL_POINT_U = 0x2008;
        constexpr uint64_t PRINCIPAL_POINT_V = 0x2010;
        constexpr uint64_t TEMPERATURE_SELECTOR = 0x2018;
        constexpr uint64_t TEMPERATURE = 0x2020;
        constexpr uint64_t COORDINATE_SCALE = 0x2028;
        constexpr uint64_t BASELINE = 0x2030;
    }

    // What the hardware monitor told about the device, for a source's features.
    struct Facts
    {
        std::string firmware;          // empty when the hardware monitor did not answer
        float coordinate_scale;        // mm per Z16 count
        float baseline;                // mm
        std::vector<Intrinsics> depth; // empty for a source without Scan3d features
    };

    // The registers and features a RealSense source adds to uvc's: the firmware version, the temperatures, and the
    // Scan3d features of the depth source.
    class Window : public genapi::Port
    {
    public:
        // node: the source's uvc registers, for its current Width and Height.
        Window(Xu& xu, genapi::Port& node, Facts facts);

        // The Scan3d registers fail with Errc::not_available for a frame size the calibration lacks, the temperature with
        // Errc::not_available while the device has no valid reading.
        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;

        // The calibration read again. The features stay those of the first.
        void update(Facts facts);

        // controls: the index of the first depth unit control in the source's model.
        uvc::Extension extension(std::size_t controls) const;

    private:
        result<double> value_at(uint64_t address);

        Xu& xu_;
        genapi::Port& node_;
        Facts facts_;
        bool temperatures_{false};
        uint32_t selector_{0};
    };
}

#endif
