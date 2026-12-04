#ifndef KICKCAM_GEV_DEVICE_H
#define KICKCAM_GEV_DEVICE_H

#include <expected>
#include <memory>
#include <system_error>

#include "kickcam/duration.h"
#include "kickcam/genapi/Port.h"
#include "kickcam/gev/Address.h"

namespace kickcam::gev
{
    struct ControlOptions
    {
        // How long to wait for each answer, and how many times to resend a command that got none.
        milliseconds timeout{200};
        int retries{3};
    };

    // GVCP control channel. The port moves bytes as the device stores them (READMEM, WRITEMEM), so the XML's
    // Endianess decodes registers of either byte order. Reads take any address and size; writes fail with
    // Errc::bad_alignment unless both are multiples of 4.
    class Device : public genapi::Port
    {
    public:
        // Fails with Errc::not_implemented for a GigE Vision 1.x device with little-endian bootstrap registers.
        static std::expected<std::unique_ptr<Device>, std::error_code> open(Endpoint endpoint, ControlOptions options = {});
    };
}

#endif
