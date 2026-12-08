#ifndef KICKCAM_REALSENSE_FEATURES_H
#define KICKCAM_REALSENSE_FEATURES_H

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/realsense/Calibration.h"
#include "realsense/Xu.h"
#include "uvc/Registers.h"

namespace kickcam::realsense
{
    struct Facts
    {
        std::string firmware;          // empty when the hardware monitor did not answer
        float coordinate_scale;        // mm per Z16 count
        float baseline;                // m
        std::vector<Intrinsics> depth; // empty for a source without Scan3d features
    };

    constexpr std::array<std::string_view, 15> FEATURE_NAMES
    {
        "DeviceFirmwareVersion", "DeviceTemperatureSelector", "DeviceTemperature", "Scan3dDistanceUnit", "Scan3dOutputMode",
        "Scan3dCoordinateSelector", "Scan3dCoordinateScale", "Scan3dCoordinateOffset", "Scan3dInvalidDataFlag",
        "Scan3dInvalidDataValue", "Scan3dFocalLength", "Scan3dAspectRatio", "Scan3dPrincipalPointU", "Scan3dPrincipalPointV",
        "Scan3dBaseline",
    };

    class Features
    {
    public:
        // Returns Errc::not_available for Scan3d without calibration at this frame size, or temperature without a valid
        // reading.
        Features(Xu& xu, uvc::Registers& registers, Facts facts);
        Features(Features const&) = delete; // the features capture this

        // Rereading calibration keeps the original set of features.
        void update(Facts facts);

    private:
        result<double> temperature();
        result<double> intrinsic(double (*of)(Intrinsics const&));

        Xu& xu_;
        uvc::Registers& registers_;
        Facts facts_;
        uint32_t selector_{0};
    };
}

#endif
