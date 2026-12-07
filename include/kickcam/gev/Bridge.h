#ifndef KICKCAM_GEV_BRIDGE_H
#define KICKCAM_GEV_BRIDGE_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/Stream.h"
#include "kickcam/Readiness.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Server.h"

namespace kickcam::gev
{
    // A camera KickCam describes itself (UVC, RealSense, Player One): registers from 0x1000'0000.
    struct BridgeSource
    {
        kickcam::Device& device;
        genapi::NodeMap& features;
        std::function<result<std::unique_ptr<kickcam::Stream>>()> open_stream;
    };

    struct BridgeOptions
    {
        ServerOptions server;  // all but the URLs and extended_ids_only, which the bridge sets
        std::size_t queued{4}; // buffers queued on the source stream, besides the resend history
    };

    // Serves a source as a GigE Vision device, behind one non-blocking step. The XML is served at 0x0001'0000 and the
    // source registers at 0x1000'0000 unchanged. Losing control (CCP cleared, heartbeat expired) stops the source's
    // acquisition and clears TLParamsLocked.
    class Bridge
    {
    public:
        virtual ~Bridge() = default;

        // The source must outlive the bridge. Reads its XML and PayloadSize, opens its stream and queues the buffers.
        // Fails with Errc::out_of_range when PayloadSize is 0 or queued + resend_history is 0 or above 32 (every
        // backend stream's limit), Errc::invalid_xml when the XML cannot be served (the detail says why), or with
        // the source's or a socket's error.
        static result<std::unique_ptr<Bridge>, Error> open(BridgeSource source, BridgeOptions options);

        // Serves up to 8 pending GVCP commands, sends the packets due of the frame in progress, then starts at most
        // one source frame. Blocks only in the source's control transfers, and to send at once what is left of the
        // frame in progress when the next one comes. Fails on a socket error or the first fatal source error,
        // including one a forwarded feature access met (Errc::device_lost once unplugged); the bridge is then
        // unusable. A client's invalid or locked access is only its GVCP status.
        virtual result<void> step() = 0;

        struct Counters
        {
            uint64_t frames;      // sent
            uint64_t incomplete;  // dropped: incomplete at the source, or a JPEG the sender cannot describe
            uint64_t unsent;      // dropped: no channel open
            uint64_t source_gaps; // lost before wait() returned: gaps in the source block ids
            uint64_t overruns;    // frames that came before the previous one was paced out, which then left at once
            uint64_t bytes;
        };
        virtual Counters counters() const = 0;
        virtual Server& server() = 0;

        friend Readiness readiness(Bridge const& bridge);

    private:
        virtual Readiness current_readiness() const = 0;
    };
}

#endif
