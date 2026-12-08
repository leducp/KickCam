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

    struct Setting
    {
        std::string feature;
        std::string value; // as genapi::set_from_text takes it
    };

    struct ServedSource
    {
        // For AnyCamera::open, or a label when open is set. A device path in it, as in uvc:/dev/video0 or /dev/video0, is
        // checked every period: a replug reopens the source.
        std::string spec;
        std::function<result<std::unique_ptr<Opening<AnyCamera, Error>>, Error>()> open{};
        Ipv4 address{};            // must be on an up local interface
        uint16_t port{GVCP_PORT};  // 0 picks a free port
        std::string name{};        // DeviceUserID, at most 16 printable ASCII bytes
        std::string serial{};      // the name when empty
        std::vector<Setting> settings{}; // written in order on every open, before serving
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
        nanoseconds period{1s};          // retry delay of a failed source; node presence and pacing checks
    };

    struct ServingEvent
    {
        enum class Kind
        {
            progress,  // an open step, a setting written, the bridge opening
            serving,   // detail: identity, address, packet size and pacing
            retrying,  // an attempt failed; the next one starts after the period
            stopped,   // a served source failed or its node is gone; reopened after the period
            abandoned, // a configuration error: never retried
            pacing,    // frames arrive before the previous one is paced out
        };

        std::size_t source;
        Kind kind;
        std::string detail;
        steady_clock::time_point at;
    };

    // Serves each source as a GigE Vision device from the caller's thread, and opens it again after a failure. Each
    // step does at most one device step per source: an open step, one setting, or one bridge step, so a slow or busy
    // source never holds back the GVCP answers and frames of the others.
    class Serving
    {
    public:
        // Validates the sources and options: Errc::out_of_range or Errc::invalid_parameter with the reason. Opens
        // nothing: the sources open in the steps.
        static result<Serving, Error> open(std::vector<ServedSource> sources, ServingOptions options);

        Serving(Serving&&);
        Serving& operator=(Serving&&);
        ~Serving();

        // Advances each source due or with a ready descriptor. Only a poll error fails the call.
        result<void> step();

        // What the last step did, in order.
        std::span<ServingEvent const> events() const;

        // The open camera of a source between its open and its failure, else nullptr.
        AnyCamera* camera(std::size_t source);

        // The bridge of a served source, else nullptr. Its counters restart with each open.
        Bridge* bridge(std::size_t source);

        // Due at the earliest source and check; the descriptors of every bridge.
        friend Readiness readiness(Serving const& serving);

    private:
        struct Source;

        Serving(std::vector<ServedSource> sources, ServingOptions options);

        Readiness readiness_of(Source const& source) const;
        void advance(std::size_t index, steady_clock::time_point now);
        void start(std::size_t index, steady_clock::time_point now);
        void configure(Source& source, std::size_t index, steady_clock::time_point now);
        void serve(Source& source, std::size_t index, steady_clock::time_point now);
        void check(steady_clock::time_point now);
        void fail(std::size_t index, ServingEvent::Kind kind, std::string detail, bool configuration, steady_clock::time_point now);
        void report(std::size_t index, ServingEvent::Kind kind, std::string detail);

        ServingOptions options_;
        std::vector<std::unique_ptr<Source>> sources_;
        std::vector<ServingEvent> events_;
        steady_clock::time_point check_at_;
        mutable std::array<pollfd, WAIT_ANY_FDS> descriptors_{};
    };
}

#endif
