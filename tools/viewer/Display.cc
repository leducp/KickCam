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

#include <format>

#include "Pixels.h"

namespace kickcam::viewer
{
    namespace
    {
        constexpr int MODE_MONO = 0;
        constexpr int MODE_BAYER = 1;
        constexpr int MODE_RGB = 2;

        // A triangle that covers the viewport, from gl_VertexID alone.
        constexpr char const* VERTEX_SHADER = R"(
void main()
{
    gl_Position = vec4(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0, 0.0, 1.0);
}
)";

        // Malvar, He and Cutler, "High-quality linear interpolation for demosaicing of Bayer-patterned color images",
        // ICASSP 2004: bilinear interpolation corrected by the Laplacian of the sampled channel, weights in eighths.
        constexpr char const* FRAGMENT_SHADER = R"(
uniform sampler2D raw;
uniform int mode;
uniform ivec2 red;
uniform float scale;
uniform float black;
uniform int srgb;
out vec4 colour;

// Subtracts the black level, then encodes for the screen with the sRGB curve when asked.
vec4 shown(vec3 linear)
{
    vec3 v = clamp((linear - black) / (1.0 - black), 0.0, 1.0);
    if (srgb == 1)
    {
        v = mix(12.92 * v, 1.055 * pow(v, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, v));
    }
    return vec4(v, 1.0);
}

float at(ivec2 p)
{
    return texelFetch(raw, clamp(p, ivec2(0), textureSize(raw, 0) - 1), 0).r;
}

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    if (mode == 2)
    {
        colour = shown(texelFetch(raw, p, 0).rgb);
        return;
    }
    float c = at(p);
    if (mode == 0)
    {
        colour = shown(vec3(c * scale));
        return;
    }

    float w = at(p + ivec2(-1, 0));
    float e = at(p + ivec2(1, 0));
    float n = at(p + ivec2(0, -1));
    float s = at(p + ivec2(0, 1));
    float w2 = at(p + ivec2(-2, 0));
    float e2 = at(p + ivec2(2, 0));
    float n2 = at(p + ivec2(0, -2));
    float s2 = at(p + ivec2(0, 2));
    float diagonals = at(p + ivec2(-1, -1)) + at(p + ivec2(1, -1)) + at(p + ivec2(-1, 1)) + at(p + ivec2(1, 1));

    float green = (4.0 * c + 2.0 * (n + s + e + w) - (n2 + s2 + e2 + w2)) / 8.0;
    float across = (6.0 * c + 2.0 * diagonals - 1.5 * (n2 + s2 + e2 + w2)) / 8.0;
    float sideways = (5.0 * c + 4.0 * (w + e) - (w2 + e2) - diagonals + 0.5 * (n2 + s2)) / 8.0;
    float upright = (5.0 * c + 4.0 * (n + s) - (n2 + s2) - diagonals + 0.5 * (w2 + e2)) / 8.0;

    // (0, 0) on red, (1, 1) on blue, (1, 0) on green between reds, (0, 1) on green between blues.
    ivec2 phase = (p & 1) ^ red;
    vec3 rgb;
    if (phase == ivec2(0, 0))
    {
        rgb = vec3(c, green, across);
    }
    else if (phase == ivec2(1, 1))
    {
        rgb = vec3(across, green, c);
    }
    else if (phase.y == 0)
    {
        rgb = vec3(sideways, c, upright);
    }
    else
    {
        rgb = vec3(upright, c, sideways);
    }
    colour = shown(rgb * scale);
}
)";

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
            return std::unexpected(std::format("shader: {}", log));
        }
    }

    result<std::unique_ptr<Display>, std::string> Display::create(char const* glsl_version)
    {
        std::unique_ptr<Display> display{new Display};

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
            return std::unexpected(std::format("shader program: {}", log));
        }
        display->mode_location_ = glGetUniformLocation(display->program_, "mode");
        display->red_location_ = glGetUniformLocation(display->program_, "red");
        display->scale_location_ = glGetUniformLocation(display->program_, "scale");
        display->black_location_ = glGetUniformLocation(display->program_, "black");
        display->srgb_location_ = glGetUniformLocation(display->program_, "srgb");

        // A core profile draws nothing without a vertex array bound, even with no attribute to read.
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

        glGenFramebuffers(1, &display->framebuffer_);
        return display;
    }

    Display::~Display()
    {
        glDeleteFramebuffers(1, &framebuffer_);
        glDeleteTextures(1, &rgba_);
        glDeleteTextures(1, &raw_);
        glDeleteVertexArrays(1, &vertex_array_);
        glDeleteProgram(program_);
    }

    bool Display::show(Frame const& frame)
    {
        auto format = image_format(frame);
        if (not format)
        {
            return false;
        }

        int mode = MODE_MONO;
        GLint internal_format = GL_R8;
        GLenum layout = GL_RED;
        if (format->layout == Layout::bayer)
        {
            mode = MODE_BAYER;
        }
        else if (format->layout == Layout::rgb or format->layout == Layout::bgr)
        {
            mode = MODE_RGB;
            internal_format = GL_RGB8;
            layout = GL_RGB;
            if (format->layout == Layout::bgr)
            {
                layout = GL_BGR;
            }
        }

        GLenum type = GL_UNSIGNED_BYTE;
        float scale = 1.0f;
        void const* pixels = frame.buffer.data();
        std::size_t pixel_bytes = line_bytes(*format, 1);
        std::size_t padding = frame.padding_x;
        if (format->depth != Depth::bits8)
        {
            internal_format = GL_R16;
            type = GL_UNSIGNED_SHORT;
            scale = static_cast<float>(65535.0 / full_scale(format->depth));
            pixel_bytes = 2;
        }
        if (format->depth == Depth::packed12)
        {
            unpack12(frame, unpacked_);
            pixels = unpacked_.data();
            padding = 0;
        }
        if (padding % pixel_bytes != 0)
        {
            return false;
        }

        GLsizei const width = static_cast<GLsizei>(frame.width);
        GLsizei const height = static_cast<GLsizei>(frame.height);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, raw_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(frame.width + padding / pixel_bytes));
        if (frame.width == width_ and frame.height == height_ and internal_format == raw_format_)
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
        if (frame.width != width_ or frame.height != height_)
        {
            glBindTexture(GL_TEXTURE_2D, rgba_);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, rgba_, 0);
            glBindTexture(GL_TEXTURE_2D, raw_);
            width_ = frame.width;
            height_ = frame.height;
        }
        glViewport(0, 0, width, height);
        glUseProgram(program_);
        glUniform1i(mode_location_, mode);
        glUniform2i(red_location_, format->red_x, format->red_y);
        glUniform1f(scale_location_, scale);
        glUniform1f(black_location_, black_level_);
        glUniform1i(srgb_location_, static_cast<int>(srgb_));
        glBindVertexArray(vertex_array_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return true;
    }

    void Display::set_black_level(float level)
    {
        black_level_ = level;
    }

    void Display::set_srgb(bool srgb)
    {
        srgb_ = srgb;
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
