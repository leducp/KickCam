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
    // KickCam's UVC, RealSense and Player One devices expose registers starting at 0x1000'0000.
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

    // Serves XML at 0x0001'0000 and forwards source registers unchanged at 0x1000'0000. Clearing CCP or losing the
    // heartbeat stops acquisition and clears TLParamsLocked.
    class Bridge
    {
    public:
        virtual ~Bridge() = default;

        // The source must outlive the bridge. Open reads its XML and PayloadSize, opens its stream and queues buffers.
        // Returns Errc::out_of_range for zero PayloadSize or queued + resend_history outside [1, 32]. If the XML cannot
        // be served it returns Errc::invalid_xml with details. Source and socket errors pass through.
        static result<std::unique_ptr<Bridge>, Error> open(BridgeSource source, BridgeOptions options);

        // Handles up to 8 GVCP commands, sends due packets, then starts at most one source frame. Blocks only for
        // source control transfers or to finish sending when a new frame arrives. A socket or fatal source error leaves
        // the bridge unusable, including Errc::device_lost during forwarded access. Invalid or locked client access
        // returns a GVCP status to that client.
        virtual result<void> step() = 0;

        struct Counters
        {
            uint64_t frames;      // frames sent
            uint64_t incomplete;  // incomplete source frames or JPEGs the sender cannot describe
            uint64_t unsent;      // frames dropped while the channel was closed
            uint64_t source_gaps; // gaps in source block IDs before wait() returned a frame
            uint64_t overruns;    // early arrivals that forced the previous frame to finish sending at once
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
