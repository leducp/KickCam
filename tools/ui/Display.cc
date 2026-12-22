#include "kickcam/Error.h"
#include "Display.h"

#if defined(__APPLE__)
#define GL_SILENCE_DEPRECATION
#define GLFW_INCLUDE_GLCOREARB
#else
#define GL_GLEXT_PROTOTYPES
#define GLFW_INCLUDE_GLEXT
#endif
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <format>
#include <string_view>

#include "kickcam/processing/Format.h"

#include "Pixels.h"

namespace kickcam::ui
{
    using processing::Depth;
    using processing::Layout;

    namespace
    {
        constexpr int MODE_MONO = 0;
        constexpr int MODE_RGB = 2;
        constexpr int MODE_YUV = 3;
        constexpr int MODE_DEPTH = 4;
        constexpr int COLOURS = 256;

        constexpr char const* VERTEX_SHADER = R"(
void main()
{
    gl_Position = vec4(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0, 0.0, 1.0);
}
)";

        constexpr char const* FRAGMENT_SHADER = R"(
uniform sampler2D raw;
uniform sampler2D colours;
uniform int mode;
uniform float scale;
uniform float black;
uniform float white;
uniform float gamma;
uniform int srgb;
uniform int luma;
uniform int full_range;
uniform vec2 range;
uniform ivec2 mirror;
out vec4 colour;

// Maps black and white to the ends, lifts the mid-tones by the gamma, then encodes with the sRGB curve when asked.
vec4 shown(vec3 linear)
{
    vec3 v = pow(clamp((linear - black) / (white - black), 0.0, 1.0), vec3(1.0 / gamma));
    if (srgb == 1)
    {
        v = mix(12.92 * v, 1.055 * pow(v, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, v));
    }
    return vec4(v, 1.0);
}

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    ivec2 last = textureSize(raw, 0) - 1;
    if (mirror.x == 1)
    {
        p.x = last.x - p.x;
    }
    if (mirror.y == 1)
    {
        p.y = last.y - p.y;
    }
    if (mode == 2)
    {
        colour = shown(texelFetch(raw, p, 0).rgb);
        return;
    }
    if (mode == 3)
    {
        // Two texels of two bytes hold a pixel pair: luma in the byte luma picks, U then V in the other.
        vec2 here = texelFetch(raw, p, 0).rg;
        vec2 first = texelFetch(raw, ivec2(p.x & ~1, p.y), 0).rg;
        vec2 second = texelFetch(raw, ivec2(p.x | 1, p.y), 0).rg;
        float y = here.r;
        float u = first.g;
        float v = second.g;
        if (luma == 1)
        {
            y = here.g;
            u = first.r;
            v = second.r;
        }
        // BT.601 weights. Limited range is what UVC cameras send unless they describe otherwise.
        u -= 128.0 / 255.0;
        v -= 128.0 / 255.0;
        if (full_range == 0)
        {
            y = (y - 16.0 / 255.0) * 255.0 / 219.0;
            u *= 255.0 / 224.0;
            v *= 255.0 / 224.0;
        }
        colour = shown(vec3(y + 1.402 * v, y - 0.344136 * u - 0.714136 * v, y + 1.772 * u));
        return;
    }
    if (mode == 4)
    {
        float d = texelFetch(raw, p, 0).r * 65535.0;
        if (d < 0.5)
        {
            colour = vec4(0.0, 0.0, 0.0, 1.0);
            return;
        }
        float t = clamp((d - range.x) / max(range.y - range.x, 1.0), 0.0, 1.0);
        colour = vec4(texelFetch(colours, ivec2(int(t * 255.0 + 0.5), 0), 0).rgb, 1.0);
        return;
    }
    colour = shown(vec3(texelFetch(raw, p, 0).r * scale));
}
)";

        char const* backend_name(processing::Backend backend)
        {
            switch (backend)
            {
                case processing::Backend::automatic: { return "Auto"; }
                case processing::Backend::cpu:       { return "CPU"; }
                case processing::Backend::vulkan:    { return "Vulkan"; }
            }
            return "?";
        }

        result<GLuint, std::string> compile(GLenum type, char const* glsl_version, char const* source)
        {
            GLuint const shader = glCreateShader(type);
            char const* sources[] = {glsl_version, "\n", source};
            glShaderSource(shader, 3, sources, nullptr);
            glCompileShader(shader);
            GLint compiled = GL_FALSE;
            glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
            if (compiled == GL_TRUE)
            {
                return shader;
            }
            char log[1024] = {};
            glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
            glDeleteShader(shader);
            return std::unexpected(std::format("shader: {}", std::string_view{log}));
        }
    }

    result<std::unique_ptr<Display>, std::string> Display::create(char const* glsl_version, processing::Backend backend)
    {
        std::unique_ptr<Display> display{new Display};
        display->backend_ = backend;

        auto vertex = compile(GL_VERTEX_SHADER, glsl_version, VERTEX_SHADER);
        if (not vertex)
        {
            return std::unexpected(vertex.error());
        }
        auto fragment = compile(GL_FRAGMENT_SHADER, glsl_version, FRAGMENT_SHADER);
        if (not fragment)
        {
            glDeleteShader(*vertex);
            return std::unexpected(fragment.error());
        }
        display->program_ = glCreateProgram();
        glAttachShader(display->program_, *vertex);
        glAttachShader(display->program_, *fragment);
        glBindFragDataLocation(display->program_, 0, "colour");
        glLinkProgram(display->program_);
        glDeleteShader(*vertex);
        glDeleteShader(*fragment);
        GLint linked = GL_FALSE;
        glGetProgramiv(display->program_, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE)
        {
            char log[1024] = {};
            glGetProgramInfoLog(display->program_, sizeof(log), nullptr, log);
            return std::unexpected(std::format("shader program: {}", std::string_view{log}));
        }
        display->mode_location_ = glGetUniformLocation(display->program_, "mode");
        display->scale_location_ = glGetUniformLocation(display->program_, "scale");
        display->black_location_ = glGetUniformLocation(display->program_, "black");
        display->white_location_ = glGetUniformLocation(display->program_, "white");
        display->gamma_location_ = glGetUniformLocation(display->program_, "gamma");
        display->srgb_location_ = glGetUniformLocation(display->program_, "srgb");
        display->luma_location_ = glGetUniformLocation(display->program_, "luma");
        display->full_range_location_ = glGetUniformLocation(display->program_, "full_range");
        display->range_location_ = glGetUniformLocation(display->program_, "range");
        display->mirror_location_ = glGetUniformLocation(display->program_, "mirror");
        glUseProgram(display->program_);
        glUniform1i(glGetUniformLocation(display->program_, "colours"), 1);
        glUseProgram(0);

        // An OpenGL core profile requires a bound vertex array even with no attributes.
        glGenVertexArrays(1, &display->vertex_array_);

        glGenTextures(1, &display->raw_);
        glBindTexture(GL_TEXTURE_2D, display->raw_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

        glGenTextures(1, &display->rgba_);
        glBindTexture(GL_TEXTURE_2D, display->rgba_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        std::array<uint8_t, COLOURS * 3> colours{};
        for (std::size_t i = 0; i < COLOURS; ++i)
        {
            auto const rgb = depth_colour(static_cast<double>(i) / (COLOURS - 1));
            std::copy(rgb.begin(), rgb.end(), colours.begin() + static_cast<std::ptrdiff_t>(i * 3));
        }
        glGenTextures(1, &display->colours_);
        glBindTexture(GL_TEXTURE_2D, display->colours_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, COLOURS, 1, 0, GL_RGB, GL_UNSIGNED_BYTE, colours.data());

        glGenFramebuffers(1, &display->framebuffer_);
        glGenTextures(1, &display->sample_texture_);
        glGenFramebuffers(1, &display->sample_framebuffer_);
        glGenBuffers(1, &display->sample_buffer_);

        GLint max_texture_size = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture_size);
        display->max_texture_size_ = static_cast<uint32_t>(max_texture_size);
        return display;
    }

    Display::~Display()
    {
        glDeleteBuffers(1, &sample_buffer_);
        glDeleteFramebuffers(1, &sample_framebuffer_);
        glDeleteTextures(1, &sample_texture_);
        glDeleteFramebuffers(1, &framebuffer_);
        glDeleteTextures(1, &colours_);
        glDeleteTextures(1, &rgba_);
        glDeleteTextures(1, &raw_);
        glDeleteVertexArrays(1, &vertex_array_);
        glDeleteProgram(program_);
    }

    // directional and malvar_quad write limited-range BT.601 4:2:2 through the sRGB curve at gamma 1, without mirror:
    // the OpenGL shader decodes and mirrors it. Only directional takes a false colour filter, the median.
    processing::Settings Display::bayer_settings(processing::Settings settings)
    {
        processing::Interpolation const interpolation = settings.detail.interpolation;
        if (interpolation == processing::Interpolation::directional or interpolation == processing::Interpolation::malvar_quad)
        {
            settings.pixel_format = pfnc::YCbCr601_422_8;
            settings.curve = processing::Curve::srgb;
            settings.gamma = 1.0f;
            settings.reverse_x = false;
            settings.reverse_y = false;
            if (interpolation == processing::Interpolation::malvar_quad
                or settings.detail.false_colour != processing::FalseColour::median)
            {
                settings.detail.false_colour = processing::FalseColour::none;
            }
        }
        return settings;
    }

    result<void> Display::admits(uint32_t pixel_format, uint32_t width, uint32_t height, processing::Interpolation interpolation) const
    {
        if (converter_ == nullptr)
        {
            return {};
        }
        processing::Settings settings = settings_;
        settings.detail.interpolation = interpolation;
        return converter_->admits(pixel_format, width, height, bayer_settings(settings));
    }

    result<void, std::string> Display::reserve(uint32_t width, uint32_t height)
    {
        converter_.reset();
        conversion_.reset();
        path_ = Path::none;
        width_ = 0;
        height_ = 0;
        raw_format_ = 0;
        timing_ = {};
        sum_ = {};
        reserved_width_ = std::min(width, max_texture_size_);
        reserved_height_ = std::min(height, max_texture_size_);
        auto converter = processing::Selector::create(backend_, reserved_width_, reserved_height_);
        if (not converter)
        {
            return std::unexpected(std::format("{} Bayer conversion: {}", backend_name(backend_), converter.error().message()));
        }
        converter_ = std::make_unique<processing::Selector>(std::move(*converter));
        return {};
    }

    result<void, std::string> Display::set_backend(processing::Backend backend)
    {
        assert(not conversion_);
        if (converter_ == nullptr)
        {
            backend_ = backend;
            return {};
        }
        auto converter = processing::Selector::create(backend, reserved_width_, reserved_height_);
        if (not converter)
        {
            return std::unexpected(std::format("{} Bayer conversion: {}", backend_name(backend), converter.error().message()));
        }
        converter_ = std::make_unique<processing::Selector>(std::move(*converter));
        backend_ = backend;
        timing_ = {};
        sum_ = {};
        timing_since_ = steady_clock::now();
        return {};
    }

    processing::Backend Display::chosen_backend() const
    {
        return backend_;
    }

    result<void> Display::pin(std::span<uint8_t> buffer)
    {
        return converter_->pin(buffer);
    }

    void Display::unpin(std::span<uint8_t> buffer)
    {
        converter_->unpin(buffer);
    }

    void Display::measure(processing::Completion const& completion, steady_clock::time_point begun)
    {
        auto const now = steady_clock::now();
        completion_ = completion;
        auto add = [](Spread& spread, nanoseconds time)
        {
            spread.mean += time;
            spread.min = std::min(spread.min, time);
            spread.max = std::max(spread.max, time);
        };
        add(sum_.upload, completion.upload);
        add(sum_.dispatch, completion.dispatch);
        add(sum_.greens, completion.greens);
        add(sum_.filter, completion.filter);
        add(sum_.readback, completion.readback);
        add(sum_.host, now - begun);
        ++sum_.frames;
        if (now - timing_since_ < 1s)
        {
            return;
        }
        timing_ = sum_;
        for (Spread* spread : {&timing_.upload, &timing_.dispatch, &timing_.greens, &timing_.filter, &timing_.readback, &timing_.host})
        {
            spread->mean /= timing_.frames;
        }
        sum_ = {};
        timing_since_ = now;
    }

    void Display::fit(Frame const& frame)
    {
        if (frame.width == width_ and frame.height == height_)
        {
            return;
        }
        glBindTexture(GL_TEXTURE_2D, rgba_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(frame.width), static_cast<GLsizei>(frame.height), 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, nullptr);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, rgba_, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        width_ = frame.width;
        height_ = frame.height;
        raw_format_ = 0;
    }

    result<void, std::string> Display::show(Frame const& frame)
    {
        auto format = processing::image_format(frame);
        if (not format)
        {
            return std::unexpected(std::format("pixel format 0x{:08X}, {}x{}: {}", frame.pixel_format, frame.width, frame.height,
                                               format.error().message()));
        }
        // A JPEG frame's dimensions come from its header alone: check them before sizing the decoded image.
        if (frame.width > max_texture_size_ or frame.height > max_texture_size_)
        {
            return std::unexpected(std::format("{}x{}: larger than the largest texture, {}", frame.width, frame.height,
                                               max_texture_size_));
        }

        if (format->layout == Layout::bayer)
        {
            assert(converter_ != nullptr);
            assert(not conversion_);
            processing::Settings const settings = bayer_settings(settings_);
            bool const ycbcr = settings.pixel_format == pfnc::YCbCr601_422_8;
            path_ = Path::selector;
            auto const begun = steady_clock::now();
            auto image = converter_->submit(frame, settings);
            if (not image and ycbcr)
            {
                return std::unexpected(std::format("4:2:2 demosaic: {}; it needs Vulkan, BayerRG12p or BayerBG12p and a width "
                                                   "multiple of 8", image.error().message()));
            }
            if (not image)
            {
                return std::unexpected(image.error().message());
            }
            conversion_ = Conversion{frame, ycbcr, *image, begun};
            return finish(SHOW_WAIT);
        }

        path_ = Path::shader;
        return draw(frame, *format, frame.buffer.data(), frame.padding_x, false);
    }

    bool Display::converting() const
    {
        return conversion_.has_value();
    }

    result<void, std::string> Display::finish(nanoseconds timeout)
    {
        if (not conversion_)
        {
            return {};
        }
        auto done = converter_->wait(timeout);
        if (not done and done.error() == Errc::timeout)
        {
            return {};
        }
        Conversion const conversion = *conversion_;
        conversion_.reset();
        if (not done)
        {
            return std::unexpected(done.error().message());
        }
        measure(*done, conversion.begun);
        if (conversion.ycbcr)
        {
            return draw(conversion.frame, *processing::format_of(pfnc::YCbCr601_422_8), conversion.image.data(), 0, true);
        }
        fit(conversion.frame);
        glBindTexture(GL_TEXTURE_2D, rgba_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(conversion.frame.width),
                        static_cast<GLsizei>(conversion.frame.height), GL_RGB, GL_UNSIGNED_BYTE, conversion.image.data());
        return {};
    }

    result<void, std::string> Display::draw(Frame const& frame, processing::Format const& format, void const* pixels,
                                            std::size_t padding, bool converted)
    {
        GLsizei const width = static_cast<GLsizei>(frame.width);
        GLsizei const height = static_cast<GLsizei>(frame.height);
        int mode = MODE_MONO;
        GLint internal_format = GL_R8;
        GLenum layout = GL_RED;
        switch (format.layout)
        {
            case Layout::rgb:
            case Layout::bgr:
            case Layout::jpeg:
            {
                mode = MODE_RGB;
                internal_format = GL_RGB8;
                layout = GL_RGB;
                if (format.layout == Layout::bgr)
                {
                    layout = GL_BGR;
                }
                break;
            }
            case Layout::yuyv:
            case Layout::uyvy:
            {
                mode = MODE_YUV;
                internal_format = GL_RG8;
                layout = GL_RG;
                break;
            }
            case Layout::depth:
            {
                mode = MODE_DEPTH;
                break;
            }
            case Layout::mono:
            case Layout::bayer:
            {
                break;
            }
        }
        if (format.layout == Layout::jpeg)
        {
            decoded_.resize(std::size_t{frame.width} * frame.height * 3);
            if (auto decoded = jpeg_.convert(frame, processing::Settings{}, decoded_); not decoded)
            {
                return std::unexpected(std::format("JPEG: {}", decoded.error().message()));
            }
            pixels = decoded_.data();
            padding = 0;
            path_ = Path::jpeg;
        }

        GLenum type = GL_UNSIGNED_BYTE;
        float scale = 1.0f;
        std::size_t pixel_bytes = processing::line_bytes(format, 1);
        if (format.layout == Layout::jpeg)
        {
            pixel_bytes = 3;
        }
        if (format.depth != Depth::bits8)
        {
            internal_format = GL_R16;
            type = GL_UNSIGNED_SHORT;
            scale = static_cast<float>(65535.0 / processing::full_scale(format.depth));
            pixel_bytes = 2;
            if (format.depth != Depth::bits10 and format.depth != Depth::bits12 and format.depth != Depth::bits16)
            {
                widen(frame, format, widened_);
                pixels = widened_.data();
                padding = 0;
                path_ = Path::widened;
            }
        }
        if (padding % pixel_bytes != 0)
        {
            return std::unexpected(std::format("line padding of {} bytes: not whole pixels", padding));
        }

        fit(frame);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, raw_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(frame.width + padding / pixel_bytes));
        if (internal_format == raw_format_)
        {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, layout, type, pixels);
        }
        else
        {
            glTexImage2D(GL_TEXTURE_2D, 0, internal_format, width, height, 0, layout, type, pixels);
            raw_format_ = internal_format;
        }
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);

        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
        glViewport(0, 0, width, height);
        glUseProgram(program_);
        glUniform1i(mode_location_, mode);
        glUniform1f(scale_location_, scale);
        float black = settings_.black;
        float white = settings_.white;
        float gamma = settings_.gamma;
        // The converter applied them.
        if (converted)
        {
            black = 0.0f;
            white = 1.0f;
            gamma = 1.0f;
        }
        glUniform1f(black_location_, black);
        glUniform1f(white_location_, white);
        glUniform1f(gamma_location_, gamma);
        bool const srgb = settings_.curve == processing::Curve::srgb and not gamma_encoded(format.layout);
        glUniform1i(srgb_location_, static_cast<int>(srgb));
        glUniform1i(luma_location_, static_cast<int>(format.layout == Layout::uyvy));
        glUniform1i(full_range_location_, static_cast<int>(format.full_range));
        glUniform2f(range_location_, depth_near_, depth_far_);
        glUniform2i(mirror_location_, static_cast<int>(settings_.reverse_x), static_cast<int>(settings_.reverse_y));
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, colours_);
        glActiveTexture(GL_TEXTURE0);
        glBindVertexArray(vertex_array_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return {};
    }

    processing::Region Display::drawn(processing::Region area) const
    {
        uint32_t const x = std::min(area.x, width_);
        uint32_t const y = std::min(area.y, height_);
        processing::Region texture{x, y, std::min(area.width, width_ - x), std::min(area.height, height_ - y)};
        if (settings_.reverse_x)
        {
            texture.x = width_ - texture.x - texture.width;
        }
        if (settings_.reverse_y)
        {
            texture.y = height_ - texture.y - texture.height;
        }
        return texture;
    }

    processing::Region Display::read(processing::Region area, std::vector<uint8_t>& rgb) const
    {
        processing::Region const clipped = drawn(area);
        if (clipped.width == 0 or clipped.height == 0)
        {
            return {0, 0, 0, 0};
        }
        rgb.resize(std::size_t{clipped.width} * clipped.height * 3);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(static_cast<GLint>(clipped.x), static_cast<GLint>(clipped.y), static_cast<GLsizei>(clipped.width),
                     static_cast<GLsizei>(clipped.height), GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return clipped;
    }

    void Display::request_sample(processing::Region area)
    {
        processing::Region const texture = drawn(area);
        if (texture.width == 0 or texture.height == 0)
        {
            return;
        }
        uint64_t const pixels = uint64_t{texture.width} * texture.height;
        uint32_t step = 1;
        while (pixels / (uint64_t{step} * step) > SAMPLE_PIXELS)
        {
            ++step;
        }
        uint32_t const width = std::max(texture.width / step, 1u);
        uint32_t const height = std::max(texture.height / step, 1u);
        if (width != sample_width_ or height != sample_height_)
        {
            glBindTexture(GL_TEXTURE_2D, sample_texture_);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_RGBA,
                         GL_UNSIGNED_BYTE, nullptr);
            glBindFramebuffer(GL_FRAMEBUFFER, sample_framebuffer_);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sample_texture_, 0);
            sample_width_ = width;
            sample_height_ = height;
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer_);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sample_framebuffer_);
        glBlitFramebuffer(static_cast<GLint>(texture.x), static_cast<GLint>(texture.y), static_cast<GLint>(texture.x + texture.width),
                          static_cast<GLint>(texture.y + texture.height), 0, 0, static_cast<GLint>(width), static_cast<GLint>(height),
                          GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, sample_framebuffer_);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, sample_buffer_);
        glBufferData(GL_PIXEL_PACK_BUFFER, static_cast<GLsizeiptr>(std::size_t{width} * height * 3), nullptr, GL_STREAM_READ);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGB, GL_UNSIGNED_BYTE, nullptr);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        sampling_ = true;
    }

    processing::Region Display::take_sample(std::vector<uint8_t>& rgb)
    {
        if (not sampling_)
        {
            return {0, 0, 0, 0};
        }
        sampling_ = false;
        std::size_t const bytes = std::size_t{sample_width_} * sample_height_ * 3;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, sample_buffer_);
        void const* mapped = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, static_cast<GLsizeiptr>(bytes), GL_MAP_READ_BIT);
        processing::Region sampled{0, 0, 0, 0};
        if (mapped != nullptr)
        {
            rgb.resize(bytes);
            std::memcpy(rgb.data(), mapped, bytes);
            glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
            sampled = {0, 0, sample_width_, sample_height_};
        }
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        return sampled;
    }

    void Display::set_black_level(float level)
    {
        settings_.black = level;
    }

    void Display::set_white_level(float level)
    {
        settings_.white = level;
    }

    void Display::set_gamma(float gamma)
    {
        settings_.gamma = gamma;
    }

    void Display::set_srgb(bool srgb)
    {
        settings_.curve = processing::Curve::linear;
        if (srgb)
        {
            settings_.curve = processing::Curve::srgb;
        }
    }

    void Display::set_detail(processing::Detail detail)
    {
        settings_.detail = detail;
    }

    void Display::set_colour(std::array<float, 3> const& gains, std::array<float, 9> const& matrix,
                             std::array<float, 3> const& black_offsets)
    {
        settings_.gains = gains;
        settings_.matrix = matrix;
        settings_.black_offsets = black_offsets;
    }

    processing::Settings const& Display::settings() const
    {
        return settings_;
    }

    void Display::set_mirror(bool x, bool y)
    {
        settings_.reverse_x = x;
        settings_.reverse_y = y;
    }

    bool Display::mirror_x() const
    {
        return settings_.reverse_x;
    }

    bool Display::mirror_y() const
    {
        return settings_.reverse_y;
    }

    void Display::set_depth_range(float near, float far)
    {
        depth_near_ = near;
        depth_far_ = far;
    }

    float Display::black_level() const
    {
        return settings_.black;
    }

    float Display::white_level() const
    {
        return settings_.white;
    }

    float Display::gamma() const
    {
        return settings_.gamma;
    }

    bool Display::srgb() const
    {
        return settings_.curve == processing::Curve::srgb;
    }

    processing::Detail Display::detail() const
    {
        return settings_.detail;
    }

    std::string Display::backend() const
    {
        if (converter_ == nullptr)
        {
            return backend_name(backend_);
        }
        return converter_->name();
    }

    float Display::depth_near() const
    {
        return depth_near_;
    }

    float Display::depth_far() const
    {
        return depth_far_;
    }

    Display::Path Display::path() const
    {
        return path_;
    }

    processing::Completion const& Display::completion() const
    {
        return completion_;
    }

    Display::Timing const& Display::timing() const
    {
        return timing_;
    }

    unsigned int Display::texture() const
    {
        return rgba_;
    }

    uint32_t Display::width() const
    {
        return width_;
    }

    uint32_t Display::height() const
    {
        return height_;
    }
}
