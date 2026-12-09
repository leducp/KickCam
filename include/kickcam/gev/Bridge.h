#ifndef KICKCAM_GEV_BRIDGE_H
#define KICKCAM_GEV_BRIDGE_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/FrameBuffer.h"
#include "kickcam/Stream.h"
#include "kickcam/Readiness.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Server.h"

namespace kickcam::gev
{
    // Source registers must fit in the 64 KiB window at 0x1000'0000.
    struct BridgeSource
    {
        kickcam::Device& device;
        genapi::NodeMap& features;
        std::function<result<std::unique_ptr<kickcam::Stream>>()> open_stream;

        // Receives the buffers when the bridge is destroyed with a source stream it could not close: the source's
        // transfers may write into them until the source device is destroyed. Unset, the bridge leaks them.
        std::function<void(std::vector<FrameBuffer>)> keep{};
    };

    struct BridgeOptions
    {
        ServerOptions server;  // all but the URLs and extended_ids_only, which the bridge sets
        std::size_t queued{4}; // source stream buffers, besides the resend history and the frame being paced
    };

    // Serves XML at 0x0001'0000 and forwards source registers unchanged at 0x1000'0000. Clearing CCP or losing the
    // heartbeat stops acquisition and clears TLParamsLocked; if either fails, so does the step. A source AcquisitionStart
    // that answers Errc::busy succeeds for the client: step() executes it again from the source's ready_at() until it
    // ends, and fails if it fails. The client's AcquisitionStop ends that.
    class Bridge
    {
    public:
        virtual ~Bridge() = default;

        // Returns Errc::out_of_range for zero queued, queued + resend_history + 1 above 32 or max_packet_size below 576.
        static result<void> check(BridgeOptions const& options);

        // The source must outlive the bridge. Open checks the options, reads the source's XML and PayloadSize, opens its
        // stream and queues buffers. A GigE Vision or USB3 Vision source reads its XML in chunks: open returns
        // Errc::again until the last one, so call it again when the source device is ready. Returns Errc::out_of_range
        // for zero PayloadSize. If the XML cannot be served it returns Errc::invalid_xml with details. Source and socket
        // errors pass through.
        static result<std::unique_ptr<Bridge>> open(BridgeSource source, BridgeOptions options);

        // Handles up to 8 GVCP commands, sends due packets, then starts at most one source frame. Blocks only for
        // source control transfers or to finish sending when a new frame arrives. A receive or fatal source error
        // leaves the bridge unusable, including Errc::device_lost during forwarded access. Invalid or locked client
        // access returns a GVCP status to that client. A reply or packet the system refuses to send is lost.
        virtual result<void> step() = 0;

        struct Counters
        {
            uint64_t frames;      // frames sent
            uint64_t incomplete;  // incomplete source frames or JPEGs the sender cannot describe
            uint64_t unsent;      // dropped with the channel closed, or dropped or cut short by a send error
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
