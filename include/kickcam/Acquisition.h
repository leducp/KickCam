#ifndef KICKCAM_ACQUISITION_H
#define KICKCAM_ACQUISITION_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/FrameBuffer.h"
#include "kickcam/Opening.h"
#include "kickcam/Parameters.h"
#include "kickcam/Readiness.h"
#include "kickcam/Requests.h"
#include "kickcam/Stream.h"
#include "kickcam/camera.h"
#include "kickcam/duration.h"

namespace kickcam
{
    struct AcquisitionOptions
    {
        std::size_t buffers{4}; // sized from PayloadSize after the settings
        CameraOptions camera{};
    };

    // One camera from open to frames, stepped from the caller's thread. Each step is one open step, one setting, one
    // start step, or, once streaming, the heartbeat plus one request.
    class Acquisition
    {
    public:
        enum class State
        {
            opening,
            configuring, // the settings in order, through the camera's requests
            configured,  // the next step starts: check the geometry here, or destroy the acquisition to give up
            starting,    // PayloadSize, then the camera's start
            streaming,
            stopped, // after camera()->stop(): step until it ends, then destroy the acquisition or start the camera again
            failed,
        };

        // AnyCamera::open(spec, options.camera) errors pass through. Zero buffers returns Errc::out_of_range.
        static result<Acquisition> open(std::string_view spec, std::vector<Setting> settings, AcquisitionOptions const& options = {});

        // From an opening such as AnyCamera::open(VirtualDevice&); options.camera is unused.
        static result<Acquisition> open(result<std::unique_ptr<Opening<AnyCamera>>> opening, std::vector<Setting> settings,
                                        AcquisitionOptions const& options = {});

        Acquisition(Acquisition&&);
        ~Acquisition();

        // Errc::again until streaming: call again when readiness is due. Any other error is final: the state becomes
        // failed and later steps return the same error. Reopening is the caller's choice. A failure with
        // Errc::device_lost or Errc::timeout abandons the camera, as does a stream whose wait() returned
        // Errc::device_lost, at the next step or at destruction.
        result<void> step(steady_clock::time_point now = steady_clock::now());

        State state() const;

        // From the end of the open, also once failed, else nullptr.
        AnyCamera* camera();

        // While streaming, else nullptr. Queue each frame's buffer back.
        Stream* stream();

        // The stream's frame buffers, sized from PayloadSize. Empty until the start step allocates them, then valid
        // until destruction: pin them in a Selector once streaming and unpin them before destroying the acquisition.
        std::span<std::span<uint8_t> const> buffers() const;

        friend Readiness readiness(Acquisition const& acquisition);

    private:
        Acquisition(std::unique_ptr<Opening<AnyCamera>> opening, std::vector<Setting> settings, std::size_t buffers);

        result<void> open_step();
        result<void> configure(steady_clock::time_point now);
        result<void> start(steady_clock::time_point now);
        result<bool> run(steady_clock::time_point now);
        result<void> fail(Error error);

        std::vector<Setting> settings_;
        std::size_t written_{0};
        std::size_t buffer_count_;
        std::vector<FrameBuffer> storage_; // before camera_: its stream writes here until it is destroyed
        std::vector<std::span<uint8_t>> buffers_;
        std::unique_ptr<Opening<AnyCamera>> opening_;
        std::unique_ptr<AnyCamera> camera_;
        std::unique_ptr<Request> request_; // after camera_: destroyed before its queue
        State state_{State::opening};
        Error error_{};
    };
}

#endif
