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
        // Timeout per reply and retry count for unanswered commands. With control, retries last at least the device's
        // Pending Timeout except for heartbeats. pending_limit caps both that Pending Timeout and the PENDING_ACK
        // extensions of one command, counted from its first send.
        milliseconds timeout{200};
        int retries{3};
        milliseconds pending_limit{5s};
    };

    // Reads accept any address and size. Writes require both to be multiples of 4 or return Errc::bad_alignment.
    // Bootstrap registers use READREG/WRITEREG. Other registers use READMEM/WRITEMEM in XML byte order. xml() tries
    // both URLs in order and returns the first error if both fail.
    class Device : public kickcam::Device
    {
    public:
        // Returns Errc::not_implemented for GigE Vision 1.x with little-endian bootstrap registers. Destruction
        // releases control and may wait for the device's Pending Timeout. Call abandon() first if the device is gone.
        static result<std::unique_ptr<Device>> open(Endpoint endpoint, ControlOptions options = {});

        // Set the XML schema version before feature access. Before 1.1, four-byte registers use big-endian
        // READREG/WRITEREG.
        virtual void set_schema_version(genapi::SchemaVersion version) = 0;

        // Returns Errc::access_denied if another application holds control. Exclusive control also blocks other
        // readers.
        virtual result<void> take_control(bool exclusive) = 0;

        // Keeps control when the release fails, unless the device answers that control is already lost.
        virtual result<void> release_control() = 0;

        // Gives up local control without contacting the device. has_control() becomes false. Destruction and stream
        // close then skip device access.
        virtual void abandon() = 0;

        // Call at least every third of GevHeartbeatTimeout (default 3 s) to keep control and streaming. Sends only
        // after that interval without a command. Writes to the timeout take effect immediately. Returns
        // Errc::access_denied on lost control. With control, readiness(device) gives the next heartbeat time. Without
        // control it has no due time.
        virtual result<void> heartbeat() = 0;

        // Reports local control until release, abandon or a detected heartbeat loss. The device may have timed out. Its
        // device-wide CCP cannot reveal a later non-exclusive takeover.
        virtual bool has_control() const = 0;

        virtual Endpoint const& endpoint() const = 0;

        // Host address as seen by the device. Streams go here.
        virtual Ipv4 local_address() const = 0;

        friend Readiness readiness(Device const& device);

    private:
        virtual Readiness current_readiness() const = 0;
    };
}

#endif
