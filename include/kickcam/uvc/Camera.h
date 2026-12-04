#ifndef KICKCAM_UVC_CAMERA_H
#define KICKCAM_UVC_CAMERA_H

#include <memory>
#include <string_view>

#include "kickcam/Error.h"
#include "kickcam/camera.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/uvc/Device.h"

namespace kickcam::uvc
{
    // A UVC source with its features.
    class Camera
    {
    public:
        // Opens the source, generates its XML and parses it. Fails with Errc::invalid_xml when the XML does not
        // parse, the detail naming the node and construct.
        static result<Camera, Error> open(std::string_view id);

        Device& device();
        genapi::NodeMap& features();

    private:
        Camera(std::unique_ptr<Device> device, genapi::NodeMap features);

        std::unique_ptr<Device> device_; // declared first: features_ refers to its port
        genapi::NodeMap features_;
    };

    static_assert(kickcam::camera<Camera>);
}

#endif
