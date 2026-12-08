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
    // Keep the window's OpenGL context current from creation through destruction. The GPU handles YUV and depth. Bayer
    // uses a converter of the given backend. JPEG and packed samples use the CPU.
    class Display
    {
    public:
        static result<std::unique_ptr<Display>, std::string> create(char const* glsl_version, processing::Backend backend);
        ~Display();

        Display(Display const&) = delete;
        Display& operator=(Display const&) = delete;

        // Creates the Bayer converter for frames up to width x height on the first call, then does nothing: larger
        // frames grow it. Call before the first show(). Fails only when the requested backend is unavailable.
        result<void, std::string> reserve(uint32_t width, uint32_t height);

        // Fails on image_format errors, a frame larger than the largest texture, padding that splits a pixel, or JPEG or
        // Bayer conversion errors.
        result<void, std::string> show(Frame const& frame);

        // Applies to the next frame. Black is a fraction of full scale, subtracted before sRGB on linear samples.
        // Quality controls Bayer interpolation. Near and far use camera depth units and select the first and last
        // colours.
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

        // Width and height are 0 before the first frame.
        unsigned int texture() const;
        uint32_t width() const;
        uint32_t height() const;

    private:
        Display() = default;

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
        uint32_t max_texture_size_{0};
        processing::Settings settings_{.curve = processing::Curve::srgb};
        float depth_near_{0.0f};
        float depth_far_{5000.0f};

        int raw_format_{0};
        uint32_t width_{0};
        uint32_t height_{0};
        processing::Backend backend_{processing::Backend::automatic};
        std::unique_ptr<processing::Selector> converter_;
        processing::Demosaic jpeg_{0};
        std::vector<uint8_t> decoded_;
        std::vector<uint16_t> widened_;
    };
}

#endif
