#ifndef KICKCAM_TOOLS_UI_DISPLAY_H
#define KICKCAM_TOOLS_UI_DISPLAY_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/duration.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/Selector.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::ui
{
    // The range of the display's black and white levels, auto levels included.
    constexpr float BLACK_LEVEL_MAX = 0.25f;
    constexpr float WHITE_LEVEL_MIN = 0.5f;
    // The longest show() holds the GUI thread for a Bayer conversion.
    constexpr nanoseconds SHOW_WAIT = std::chrono::milliseconds{30};
    constexpr uint64_t SAMPLE_PIXELS = 1 << 20;

    // Keep the window's OpenGL context current from creation through destruction. The GPU handles YUV and depth. Bayer
    // uses a converter of the given backend. JPEG and packed samples use the CPU.
    class Display
    {
    public:
        enum class Path
        {
            none,     // no frame shown yet
            shader,   // uploaded as it is, converted by the OpenGL shader
            selector, // Bayer: the converter
            jpeg,     // decoded on the CPU, then uploaded
            widened,  // packed samples widened on the CPU, then uploaded
        };

        struct Spread
        {
            nanoseconds mean{};
            nanoseconds min{nanoseconds::max()};
            nanoseconds max{};
        };

        // Over one second of converted frames.
        struct Timing
        {
            Spread upload;
            Spread dispatch;
            Spread greens;
            Spread filter;
            Spread readback;
            Spread host; // submit and wait
            int frames{0};
        };

        static result<std::unique_ptr<Display>, std::string> create(char const* glsl_version, processing::Backend backend);
        ~Display();

        Display(Display const&) = delete;
        Display& operator=(Display const&) = delete;

        // Replaces the Bayer converter with one for frames up to width x height and forgets the image shown. Call before
        // show() for each camera. Fails only when the requested backend is unavailable.
        result<void, std::string> reserve(uint32_t width, uint32_t height);

        // Replaces the Bayer converter with one of that backend, for the size reserved. On failure keeps the converter in
        // use. Drops every pin. No conversion may run.
        result<void, std::string> set_backend(processing::Backend backend);
        processing::Backend chosen_backend() const;

        // Lets the converter read frames in place. Unpin before the buffer is freed; reserve drops every pin.
        result<void> pin(std::span<uint8_t> buffer);
        void unpin(std::span<uint8_t> buffer);

        // Returns format and conversion errors. Frames must fit the largest texture, with whole pixels of padding. A Bayer
        // conversion that outlasts SHOW_WAIT keeps the previous image: converting() is then true until finish() shows it,
        // and the frame's buffer must stay untouched until then.
        result<void, std::string> show(Frame const& frame);
        bool converting() const;
        // Waits for the conversion at most timeout, then shows it once it ends.
        result<void, std::string> finish(nanoseconds timeout);

        // Applies to the next frame. Black and white are fractions of full scale, black below white: they map to the
        // ends of the output on linear samples, then gamma lifts the mid-tones before sRGB. Bayer conversion rounds
        // gamma to the processing grid. Detail controls Bayer interpolation. Near and far use camera depth units and
        // select the first and last colours.
        void set_black_level(float level);
        void set_white_level(float level);
        void set_gamma(float gamma);
        void set_srgb(bool srgb);
        void set_detail(processing::Detail detail);
        void set_depth_range(float near, float far);
        // Gains, colour matrix and black offsets of Bayer conversion, as processing::Settings takes them.
        void set_colour(std::array<float, 3> const& gains, std::array<float, 9> const& matrix,
                        std::array<float, 3> const& black_offsets);
        processing::Settings const& settings() const;
        // Mirrors the displayed image, for a camera without a working ReverseX or ReverseY.
        void set_mirror(bool x, bool y);
        bool mirror_x() const;
        bool mirror_y() const;
        float black_level() const;
        float white_level() const;
        float gamma() const;
        bool srgb() const;
        processing::Detail detail() const;

        // Whether the converter takes a Bayer frame of that format and size with this interpolation, or why not.
        result<void> admits(uint32_t pixel_format, uint32_t width, uint32_t height, processing::Interpolation interpolation) const;
        // The converter's name, or the backend chosen before the first reserve().
        std::string backend() const;
        float depth_near() const;
        float depth_far() const;

        // Of the last frame shown. Completion and Timing come from the converter's frames only.
        Path path() const;
        processing::Completion const& completion() const;
        Timing const& timing() const;

        // Copies the area of the image last shown, in frame coordinates before the mirror, to tightly packed RGB8 rows as
        // drawn. Clips the area to the image and returns the area of the texture read, 0x0 when it is empty. The OpenGL
        // context must be current.
        processing::Region read(processing::Region area, std::vector<uint8_t>& rgb) const;

        // Starts copying the area, as read() takes it, subsampled to at most SAMPLE_PIXELS, for take_sample() on a later
        // GUI frame. Replaces a sample not taken yet.
        void request_sample(processing::Region area);
        // The sample as tightly packed RGB8 rows and its size, 0x0 without one requested since the last take.
        processing::Region take_sample(std::vector<uint8_t>& rgb);

        // Width and height are 0 before the first frame.
        unsigned int texture() const;
        uint32_t width() const;
        uint32_t height() const;

    private:
        static processing::Settings bayer_settings(processing::Settings settings);
        // The area of the texture that shows this area of the frame, clipped.
        processing::Region drawn(processing::Region area) const;

        struct Conversion
        {
            Frame frame;
            bool ycbcr;
            std::span<uint8_t const> image;
            steady_clock::time_point begun;
        };

        Display() = default;

        void fit(Frame const& frame);
        // Uploads the pixels of a frame of that format and converts them in the OpenGL shader, which leaves black,
        // white and gamma to a converter that already applied them.
        result<void, std::string> draw(Frame const& frame, processing::Format const& format, void const* pixels, std::size_t padding,
                                       bool converted);
        void measure(processing::Completion const& completion, steady_clock::time_point begun);

        unsigned int program_{0};
        unsigned int vertex_array_{0};
        unsigned int framebuffer_{0};
        unsigned int raw_{0};
        unsigned int rgba_{0};
        int mode_location_{-1};
        int scale_location_{-1};
        int black_location_{-1};
        int white_location_{-1};
        int gamma_location_{-1};
        int srgb_location_{-1};
        int luma_location_{-1};
        int full_range_location_{-1};
        int range_location_{-1};
        int mirror_location_{-1};
        unsigned int colours_{0};
        unsigned int sample_framebuffer_{0};
        unsigned int sample_texture_{0};
        unsigned int sample_buffer_{0};
        uint32_t sample_width_{0};
        uint32_t sample_height_{0};
        bool sampling_{false};
        uint32_t max_texture_size_{0};
        processing::Settings settings_{.curve = processing::Curve::srgb};
        float depth_near_{0.0f};
        float depth_far_{5000.0f};

        int raw_format_{0};
        uint32_t width_{0};
        uint32_t height_{0};
        processing::Backend backend_{processing::Backend::automatic};
        uint32_t reserved_width_{0};
        uint32_t reserved_height_{0};
        std::unique_ptr<processing::Selector> converter_;
        std::optional<Conversion> conversion_;
        Path path_{Path::none};
        processing::Completion completion_{};
        Timing timing_;
        Timing sum_; // mean holds the total until the second ends
        steady_clock::time_point timing_since_{steady_clock::now()};
        processing::Demosaic jpeg_{0};
        std::vector<uint8_t> decoded_;
        std::vector<uint16_t> widened_;
    };
}

#endif
