#ifndef KICKCAM_REALSENSE_FEATURES_H
#define KICKCAM_REALSENSE_FEATURES_H

#include <cstdint>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/realsense/Calibration.h"
#include "realsense/Xu.h"
#include "uvc/Registers.h"

namespace kickcam::realsense
{
    // What the hardware monitor told about the device, for a source's features.
    struct Facts
    {
        std::string firmware;          // empty when the hardware monitor did not answer
        float coordinate_scale;        // mm per Z16 count
        float baseline;                // m
        std::vector<Intrinsics> depth; // empty for a source without Scan3d features
    };

    // The features a RealSense source adds to uvc's: the firmware version, the temperatures, and the Scan3d features of
    // the depth source, in the categories DeviceControl and Scan3dControl.
    class Features
    {
    public:
        // The Scan3d features fail with Errc::not_available for a frame size the calibration lacks, the temperature with
        // Errc::not_available while the device has no valid reading.
        Features(Xu& xu, uvc::Registers& registers, Facts facts);
        Features(Features const&) = delete; // the features capture this

        // The calibration read again. The features stay those of the first.
        void update(Facts facts);

    private:
        result<double> temperature();
        // Of the current frame size.
        result<double> intrinsic(double (*of)(Intrinsics const&));

        Xu& xu_;
        uvc::Registers& registers_;
        Facts facts_;
        uint32_t selector_{0};
    };
}

#endif
