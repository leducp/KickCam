#ifndef KICKCAM_REALSENSE_STREAM_H
#define KICKCAM_REALSENSE_STREAM_H

#include <array>
#include <cstdint>
#include <memory>

#include "kickcam/Error.h"
#include "kickcam/Stream.h"
#include "kickcam/duration.h"
#include "kickcam/realsense/Device.h"

namespace kickcam::realsense
{
    // What the device reports about a frame. Each section holds the device's flags word: a field counts only when its
    // bit is set, and a section the device did not send has flags 0.
    struct Metadata
    {
        uint64_t block_id;
        nanoseconds system_timestamp; // CLOCK_MONOTONIC, when the frame's first packet arrived
        uint32_t pts_us;              // the device clock, the same for every source of the device

        struct Timing
        {
            uint32_t flags; // 0x1 frame counter, 0x2 optical time, 0x4 readout, 0x8 exposure, 0x10 interval, 0x20 latency
            uint32_t frame_counter;
            uint32_t optical_time_us;
            uint32_t readout_time_us;
            uint32_t exposure_us;
            uint32_t frame_interval_us;
            uint32_t pipe_latency_us;
        } timing;

        struct Depth
        {
            uint32_t flags; // 0x1 gain, 0x2 exposure, 0x4 laser power, 0x8 AE mode, 0x10 priority, 0x20 AE ROI,
                            // 0x40 preset, 0x80 emitter mode, 0x100 LED power
            uint32_t gain;
            uint32_t exposure_us;
            uint32_t laser_power;
            uint32_t ae_mode;
            uint32_t exposure_priority;
            std::array<uint32_t, 4> ae_roi; // left, right, top, bottom
            uint32_t preset;
            uint8_t emitter_mode;
            uint16_t led_power;
        } depth;

        struct Configuration
        {
            uint32_t flags; // 0x1 hardware type, 0x2 SKU, 0x8 format, 0x10 width, 0x20 height, 0x40 frame rate,
                            // 0x80 trigger, 0x100 calibration count
            uint8_t hardware_type;
            uint8_t sku;
            uint16_t format;
            uint16_t width;
            uint16_t height;
            uint16_t fps;
            uint16_t trigger; // bit 0: synchronised with the colour source
            uint16_t calibration_count;
        } configuration;
    };

    // The frames of a source, with the device's metadata next to them when the source has a metadata node. A frame
    // with metadata takes the device clock as its device_timestamp; one without keeps the driver's. The metadata node
    // streams from open() to close(). Buffers, AcquisitionStart and close() behave as in uvc::Stream.
    class Stream : public kickcam::Stream
    {
    public:
        // At most one stream per device. Fails as uvc::Stream::open does.
        static result<std::unique_ptr<Stream>> open(Device& device);

        // The metadata of a frame wait() returned, among the last 8 that had some. Fails with Errc::not_available for a
        // frame that came without, and from then on with the error that stopped the metadata node, if one did.
        virtual result<Metadata> metadata(uint64_t block_id) const = 0;
    };
}

#endif
