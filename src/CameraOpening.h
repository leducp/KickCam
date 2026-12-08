#ifndef KICKCAM_CAMERA_OPENING_H
#define KICKCAM_CAMERA_OPENING_H

#include <memory>

#include "kickcam/Opening.h"
#include "kickcam/camera.h"

namespace kickcam
{
    // The camera of a device being opened, or of an open device. Instantiated for every backend's Device.
    template<typename D>
    std::unique_ptr<Opening<AnyCamera, Error>> camera_opening(std::unique_ptr<Opening<D>> opening, CameraOptions const& options);

    template<typename D>
    std::unique_ptr<Opening<AnyCamera, Error>> camera_opening(std::unique_ptr<D> device, CameraOptions const& options);
}

#endif
