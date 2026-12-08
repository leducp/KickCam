#ifndef KICKCAM_CAMERA_OPENING_H
#define KICKCAM_CAMERA_OPENING_H

#include <memory>

#include "kickcam/Opening.h"
#include "kickcam/camera.h"

namespace kickcam
{
    template<typename D>
    std::unique_ptr<Opening<AnyCamera>> camera_opening(std::unique_ptr<Opening<D>> opening, CameraOptions const& options);

    template<typename D>
    std::unique_ptr<Opening<AnyCamera>> camera_opening(std::unique_ptr<D> device, CameraOptions const& options);
}

#endif
