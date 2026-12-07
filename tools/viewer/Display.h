#ifndef KICKCAM_TOOLS_VIEWER_DISPLAY_H
#define KICKCAM_TOOLS_VIEWER_DISPLAY_H

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Selector.h"
#include "kickcam/processing/Settings.h"

namespace kickcam::viewer
{
    // Renders camera frames into an RGBA texture: converts YUV and colours depth on the GPU, Bayer frames with
    // `converter`, decodes JPEG frames and widens packed samples on the CPU. Needs the window's OpenGL context current,
    // from creation to destruction.
    class Display
    {
    public:
        // glsl_version is the context's #version line, which the shaders start with.
        static result<std::unique_ptr<Display>, std::string> create(char const* glsl_version,
                                                                    std::unique_ptr<processing::Selector> converter);
        ~Display();

        Display(Display const&) = delete;
        Display& operator=(Display const&) = delete;

        // Fails for a frame processing::image_format refuses, whose line padding is not a whole number of pixels, or whose
        // JPEG or Bayer conversion fails.
        result<void, std::string> show(Frame const& frame);

        // Applied from the next frame shown. The black level is a fraction of full scale, subtracted before the sRGB
        // curve, which applies only to linear samples. The quality is the Bayer demosaic's. The depth range is in the
        // camera's units: nearer is the first colour, farther the last.
        void set_black_level(float level);
        void set_srgb(bool srgb);
        void set_quality(processing::Quality quality);
        void set_depth_range(float near, float far);
        float black_level() const;
        bool srgb() const;
        processing::Quality quality() const;
        std::string const& backend() const;
        float depth_near() const;
        float depth_far() const;

        // The last frame shown, in colour. Width and height are 0 until a frame is shown.
        unsigned int texture() const;
        uint32_t width() const;
        uint32_t height() const;

    private:
        Display() = default;

        // Resizes the colour texture to the frame, and has the next upload re-specify the raw one.
        void fit(Frame const& frame);

        unsigned int program_{0};
        unsigned int vertex_array_{0};
        unsigned int framebuffer_{0};
        unsigned int raw_{0};
        unsigned int rgba_{0};
        int mode_location_{-1};
        int scale_location_{-1};
        int black_location_{-1};
        int srgb_location_{-1};
        int luma_location_{-1};
        int full_range_location_{-1};
        int range_location_{-1};
        unsigned int colours_{0};
        processing::Settings settings_{.curve = processing::Curve::srgb};
        float depth_near_{0.0f};
        float depth_far_{5000.0f};

        int raw_format_{0};
        uint32_t width_{0};
        uint32_t height_{0};
        std::unique_ptr<processing::Selector> converter_;
        processing::Demosaic jpeg_{0};
        std::vector<uint8_t> decoded_;
        std::vector<uint16_t> widened_;
    };
}

#endif
