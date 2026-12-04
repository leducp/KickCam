#ifndef KICKCAM_GEV_CAMERA_H
#define KICKCAM_GEV_CAMERA_H

#include <expected>
#include <memory>
#include <system_error>

#include "kickcam/Error.h"
#include "kickcam/camera.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Device.h"

namespace kickcam::gev
{
    // A GigE Vision device with its features: the usual sequence of the low layer, written once.
    class Camera
    {
    public:
        // Opens the device, reads and parses its XML, and tells the device the XML's schema version. Fails with
        // Errc::invalid_xml when the XML does not parse, the detail naming the node and construct.
        static result<Camera, Error> open(Endpoint endpoint, ControlOptions options = {});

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
