#ifndef KICKCAM_FAKE_DEVICE_H
#define KICKCAM_FAKE_DEVICE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/Stream.h"
#include "kickcam/VirtualRegisters.h"
#include "kickcam/duration.h"

namespace kickcam::fake
{
    class Stream;

    // The TestPattern feature's values.
    enum class TestPattern : int64_t
    {
        off, // the dataset, or color_checker without one
        color_bar,
        grey_horizontal_ramp,
        color_checker,
        siemens_star,
        zone_plate,
    };

    struct Image
    {
        std::string path;
        std::vector<uint16_t> samples{}; // PPM: RGB scaled to 65535; PGM: the recorded samples
        bool linear{false};            // PPM only: else sRGB-encoded
    };

    // PPM or PGM images of one size, PGM images of one pixel format.
    struct Dataset
    {
        uint32_t channels{0}; // 0 without images, 1 for PGM, 3 for PPM
        uint32_t width{0};
        uint32_t height{0};
        uint32_t pixel_format{0}; // PGM only
        std::vector<Image> images;
    };

    // The directory's .ppm or .pgm files in name order. Errc::device_lost when it is not a directory, otherwise
    // Errc::invalid_parameter with the file and problem in the detail.
    result<Dataset> load_dataset(std::string_view directory);

    // Use one thread. Renders frames for the open Stream. See docs/guide/fake.md for the features.
    class Device final : public kickcam::Device
    {
    public:
        // Test patterns for an empty directory, else the dataset in it, with load_dataset errors.
        static result<std::unique_ptr<Device>> open(std::string_view directory);

        Device(Dataset dataset);
        Device(Device const&) = delete; // the features capture this
        Device& operator=(Device const&) = delete;
        ~Device() override;

        result<std::string> xml() override;
        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;

    private:
        friend class Stream;

        void add(VirtualFeature feature);
        void add_features();
        nanoseconds period() const;
        // Sizes the scene and row storage for the next frames, and seeds the noise.
        void prepare();
        void update_scene(uint64_t frame);
        // Writes the whole lines that fit and returns their bytes.
        std::size_t expose(std::span<uint8_t> buffer, uint64_t frame);
        float normal();

        Dataset dataset_;
        VirtualRegisters registers_{"Fake"};
        std::vector<std::string> categories_;
        bool acquiring_{false};
        Stream* stream_{nullptr};

        uint32_t width_;
        uint32_t height_;
        uint32_t pixel_format_;
        TestPattern pattern_{TestPattern::off};
        double frame_rate_{30.0};
        double exposure_{10000.0};
        double gain_{0.0};
        double black_{0.0};
        std::array<double, 3> cast_{1.0, 1.0, 1.0};
        bool noise_{false};
        int64_t seed_{1};

        std::vector<float> scene_; // linear RGB, width_ x height_
        std::optional<TestPattern> scene_pattern_; // what scene_ holds
        std::size_t scene_image_{0};
        std::vector<uint16_t> row_;
        std::vector<float> decode_;      // a scaled sRGB PPM sample to linear
        std::vector<float> normals_;     // standard normal deviates
        std::array<uint8_t, 4096> encode_{}; // linear in 1/4095 steps to sRGB codes
        uint64_t random_{0};
    };

    // Queue at most MAX_QUEUED_BUFFERS buffers. While acquiring with a free buffer, a frame is due every period of
    // AcquisitionFrameRate. wait() renders it into the oldest buffer once due, and sleeps for it when it falls within the
    // timeout. A late caller gets the frames due since, up to one per free buffer: the older ones count as dropped.
    class Stream final : public kickcam::Stream, private VirtualRegisters::Acquisition
    {
    public:
        // One stream per device: a second open asserts.
        static result<std::unique_ptr<Stream>> open(Device& device);
        Stream(Stream const&) = delete; // the device links the stream by address
        Stream& operator=(Stream const&) = delete;
        ~Stream() override;

        void queue(std::span<uint8_t> buffer) override;
        result<void> close() override;

    private:
        Stream(Device& device);

        result<void> start() override;
        result<void> stop() override;
        bool acquiring() const override;
        result<Frame> next_frame(nanoseconds timeout) override;
        StreamStatus current_status() const override;
        Readiness current_readiness() const override;

        Device* device_; // nullptr once closed
        std::array<std::span<uint8_t>, MAX_QUEUED_BUFFERS> buffers_{};
        std::size_t head_{0};
        std::size_t count_{0};
        steady_clock::time_point started_{};
        steady_clock::time_point last_{}; // when the last frame was due, a period before the start at first
        uint64_t block_id_{0};
        uint64_t frames_dropped_{0};
    };
}

#endif
