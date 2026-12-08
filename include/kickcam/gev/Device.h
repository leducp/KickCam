#ifndef KICKCAM_GEV_DEVICE_H
#define KICKCAM_GEV_DEVICE_H

#include <expected>
#include <memory>
#include <system_error>

#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/Readiness.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Address.h"

namespace kickcam::gev
{
    struct ControlOptions
    {
        // How long to wait for each answer, and how many times to resend a command that got none. Once control was
        // taken, commands other than the heartbeat are resent for at least the device's Pending Timeout.
        milliseconds timeout{200};
        int retries{3};
    };

    // GVCP control channel. Reads take any address and size; writes fail with Errc::bad_alignment unless both are
    // multiples of 4. Bootstrap registers go through READREG and WRITEREG; other registers move as the device
    // stores them (READMEM, WRITEMEM), so the XML's Endianess decodes either byte order. The XML comes from the first
    // URL register, or from the second when the first fails; xml() fails with the first URL's error when both do.
    class Device : public kickcam::Device
    {
    public:
        // Fails with Errc::not_implemented for a GigE Vision 1.x device with little-endian bootstrap registers.
        // Releases control on destruction, waiting for the answer up to the device's Pending Timeout: abandon() a device
        // that is gone first.
        static result<std::unique_ptr<Device>> open(Endpoint endpoint, ControlOptions options = {});

        // Set it from the device's XML before accessing its features: before schema 1.1, 4-byte registers are
        // big-endian values that also go through READREG and WRITEREG.
        virtual void set_schema_version(genapi::SchemaVersion version) = 0;

        // Fails with Errc::access_denied while another application holds control. Exclusive control also stops
        // other applications from reading.
        virtual result<void> take_control(bool exclusive) = 0;

        // Keeps control when the release fails, unless the device answers that control is already lost.
        virtual result<void> release_control() = 0;

        // Forgets control without telling the device, for a device the caller considers gone: has_control() turns
        // false, so neither the destructor nor a stream's close sends anything to it.
        virtual void abandon() = 0;

        // Keeps control. Call it at least every third of the device's heartbeat timeout (GevHeartbeatTimeout, 3 s by
        // default), or the device drops control and stops streaming; calling it more often costs nothing, since it
        // sends a command only after that long without one. A heartbeat timeout written through this device applies
        // at once. Fails with Errc::access_denied once control is lost. readiness(device) is due when a heartbeat is,
        // never without control.
        virtual result<void> heartbeat() = 0;

        // False once released or abandoned, and once heartbeat found control lost. True means control was not given up,
        // not that the device still honours it: a device that hears nothing drops control after its heartbeat timeout.
        // CCP is device-wide: a non-exclusive takeover by another application after the device dropped control goes
        // unnoticed.
        virtual bool has_control() const = 0;

        virtual Endpoint const& endpoint() const = 0;

        // The host address the device answers to, as the device sees it: where its streams go.
        virtual Ipv4 local_address() const = 0;

        friend Readiness readiness(Device const& device);

    private:
        virtual Readiness current_readiness() const = 0;
    };
}

#endif
