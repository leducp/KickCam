#ifndef KICKCAM_GEV_SERVING_H
#define KICKCAM_GEV_SERVING_H

#include <poll.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "kickcam/Acquisition.h"
#include "kickcam/Error.h"
#include "kickcam/Opening.h"
#include "kickcam/Readiness.h"
#include "kickcam/camera.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Address.h"
#include "kickcam/gev/Bridge.h"

namespace kickcam::gev
{
    // Bridge readiness holds up to three descriptors: wait_any takes WAIT_ANY_FDS in all.
    constexpr std::size_t SERVING_MAX = 10;

    struct ServedSource
    {
        // A spec for AnyCamera::open, or a label for a custom open. Device paths are checked each period for replug.
        std::string spec;
        std::function<result<std::unique_ptr<Opening<AnyCamera>>>()> open{};
        Ipv4 address{};            // must be on an up local interface
        uint16_t port{GVCP_PORT};  // 0 picks a free port
        std::string name{};        // DeviceUserID, at most 16 printable ASCII bytes
        std::string serial{};      // the name when empty
        std::vector<Setting> settings{}; // written in order on every open, before serving, as Acquisition does
    };

    struct ServingOptions
    {
        uint16_t max_packet_size{65535}; // capped by the interface MTU
        std::size_t buffers{4};          // source buffers, besides the resend history and the frame being paced
        std::size_t resend_frames{2};
        int64_t pace_rate{-1};           // bytes per second as in ServerOptions; -1 for half the link speed
        int priority{-1};
        uint8_t dscp{0};
        CameraOptions camera{};
        nanoseconds period{1s};          // positive: reopen delay of a failed source; node presence and pacing checks
    };

    struct ServingEvent
    {
        enum class Kind
        {
            progress, // the opening, camera opened and settings written
            serving,  // detail: identity, address, packet size and pacing
            retrying, // an attempt failed; the next one starts after the period
            stopped,  // a served source failed or its node is gone; reopened after the period
            refused,  // the spec, a setting or the node was refused; retried after the period like any failure
            pacing,   // frames arrive before the previous one is paced out
        };

        std::size_t source;
        Kind kind;
        std::string detail;
        steady_clock::time_point at;
    };

    // Each step advances each ready source once on the caller's thread: an Acquisition until configured, then a Bridge.
    // A failure schedules a fresh open after the period. A device call that blocks (a UVC open or control write can
    // take seconds) stalls every source of this Serving: one Serving per thread keeps USB sources apart. A source index
    // must be below the number of sources.
    class Serving
    {
    public:
        // Validates configuration. Sources open during step(). Invalid options return Errc::out_of_range or
        // Errc::invalid_parameter with a reason.
        static result<Serving> open(std::vector<ServedSource> sources, ServingOptions options);

        Serving(Serving&&);
        Serving& operator=(Serving&&);
        ~Serving();

        // Advances each source due or with a ready descriptor. Only a poll error fails the call.
        result<void> step();

        // Events from the last step, in order.
        std::span<ServingEvent const> events() const;

        // Available after the camera opens, including while its settings are being applied. Otherwise nullptr. A step
        // that reports the source retrying, stopped or refused drops the camera, which lives until the next step():
        // destroy the requests attached to it before then.
        AnyCamera* camera(std::size_t source);

        // The bridge of a served source, else nullptr. Its counters restart with each open.
        Bridge* bridge(std::size_t source);

        // Closes the source and never opens it again. Destroy the requests attached to its camera first.
        void close(std::size_t source);

        // Due at the earliest source and check; the descriptors of every bridge.
        friend Readiness readiness(Serving const& serving);

    private:
        struct Source;

        Serving(std::vector<ServedSource> sources, ServingOptions options);

        Readiness readiness_of(Source& source) const;
        void advance(std::size_t index, steady_clock::time_point now);
        void start(std::size_t index, steady_clock::time_point now);
        void serve(Source& source, std::size_t index, steady_clock::time_point now);
        void check(steady_clock::time_point now);
        void fail(std::size_t index, ServingEvent::Kind kind, std::string detail, steady_clock::time_point now);
        void report(std::size_t index, ServingEvent::Kind kind, std::string detail);

        ServingOptions options_;
        std::vector<std::unique_ptr<Source>> sources_;
        std::vector<ServingEvent> events_;
        steady_clock::time_point check_at_;
        mutable std::array<pollfd, WAIT_ANY_FDS> descriptors_{};
    };
}

#endif
