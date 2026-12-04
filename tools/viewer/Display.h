#ifndef KICKCAM_TOOLS_VIEWER_DISPLAY_H
#define KICKCAM_TOOLS_VIEWER_DISPLAY_H

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"

namespace kickcam::viewer
{
    // Renders camera frames into an RGBA texture on the GPU, and demosaics Bayer frames with Malvar, He and Cutler's
    // gradient-corrected interpolation (2004). Needs the window's OpenGL context current, from creation to destruction.
    class Display
    {
    public:
        // glsl_version is the context's #version line, which the shaders start with.
        static result<std::unique_ptr<Display>, std::string> create(char const* glsl_version);
        ~Display();

        Display(Display const&) = delete;
        Display& operator=(Display const&) = delete;

        // False for a frame image_format refuses, or whose line padding is not a whole number of pixels.
        bool show(Frame const& frame);

        // Applied from the next frame shown. The black level is a fraction of full scale, subtracted before the sRGB
        // curve.
        void set_black_level(float level);
        void set_srgb(bool srgb);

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
        float black_level_{0.0f};
        bool srgb_{true};

        int raw_format_{0};
        uint32_t width_{0};
        uint32_t height_{0};
        std::vector<uint16_t> unpacked_;
    };
}

#endif
