#ifndef KICKCAM_TOOLS_VIEWER_DISPLAY_H
#define KICKCAM_TOOLS_VIEWER_DISPLAY_H

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"

#include "Jpeg.h"

namespace kickcam::viewer
{
    // Renders camera frames into an RGBA texture on the GPU: demosaics Bayer frames with Malvar, He and Cutler's
    // gradient-corrected interpolation (2004), converts YUV, colours depth. JPEG frames are decoded on the CPU. Needs
    // the window's OpenGL context current, from creation to destruction.
    class Display
    {
    public:
        // glsl_version is the context's #version line, which the shaders start with.
        static result<std::unique_ptr<Display>, std::string> create(char const* glsl_version);
        ~Display();

        Display(Display const&) = delete;
        Display& operator=(Display const&) = delete;

        // Fails for a frame processing::image_format refuses, whose line padding is not a whole number of pixels, or whose JPEG
        // does not decode.
        result<void, std::string> show(Frame const& frame);

        // Applied from the next frame shown. The black level is a fraction of full scale, subtracted before the sRGB
        // curve, which applies only to linear samples. The depth range is in the camera's units: nearer is the first
        // colour, farther the last.
        void set_black_level(float level);
        void set_srgb(bool srgb);
        void set_depth_range(float near, float far);
        float black_level() const;
        bool srgb() const;
        float depth_near() const;
        float depth_far() const;

        // The last frame shown, in colour. Width and height are 0 until a frame is shown.
        unsigned int texture() const;
        uint32_t width() const;
        uint32_t height() const;

    private:
        Display() = default;

        unsigned int program_{0};
        unsigned int vertex_array_{0};
        unsigned int framebuffer_{0};
        unsigned int raw_{0};
        unsigned int rgba_{0};
        int mode_location_{-1};
        int red_location_{-1};
        int scale_location_{-1};
        int black_location_{-1};
        int srgb_location_{-1};
        int luma_location_{-1};
        int range_location_{-1};
        unsigned int colours_{0};
        float black_level_{0.0f};
        bool srgb_{true};
        float depth_near_{0.0f};
        float depth_far_{5000.0f};

        int raw_format_{0};
        uint32_t width_{0};
        uint32_t height_{0};
        std::vector<uint16_t> unpacked_;
        JpegDecoder jpeg_;
        std::vector<uint8_t> decoded_;
    };
}

#endif
