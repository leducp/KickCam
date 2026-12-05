#ifndef KICKCAM_CAMERA_H
#define KICKCAM_CAMERA_H

#include <concepts>

#include "kickcam/Device.h"
#include "kickcam/genapi/NodeMap.h"

namespace kickcam
{
    // What a camera of every transport offers: its features, and the device they are read and written through.
    template<typename T>
    concept camera = requires(T& instance)
    {
        { instance.features() } -> std::same_as<genapi::NodeMap&>;
        { instance.device() } -> std::convertible_to<Device&>;
    };
}

#endif
