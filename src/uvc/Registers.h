#ifndef KICKCAM_UVC_REGISTERS_H
#define KICKCAM_UVC_REGISTERS_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "VirtualDevice.h"
#include "kickcam/Error.h"
#include "uvc/Backend.h"
#include "uvc/Model.h"

namespace kickcam::uvc
{
    struct Size
    {
        uint32_t width;
        uint32_t height;

        auto operator<=>(Size const&) const = default;
    };

    // Indexes in Model::formats a PixelFormat value selects: the first format of each PFNC value.
    std::vector<std::size_t> selectable_formats(Model const& model);

    // The sizes of the selectable formats, sorted, each once: the FrameSize entries.
    std::vector<Size> frame_sizes(Model const& model);

    // False when the model has more controls or sizes than the features hold, or a size above 0xFFFF.
    bool fits(Model const& model);

    // A backend failure, errno values included, as a KickCam error; denied stands for EACCES.
    std::error_code map(std::error_code error, Errc denied);

    template<typename T>
    result<T> mapped(result<T> done, Errc denied)
    {
        if (not done)
        {
            return std::unexpected(map(done.error(), denied));
        }
        return done;
    }

    // The PFNC name, else PixelFormat and the value in hexadecimal.
    std::string pixel_format_name(uint32_t value);

    // The model as SFNC features over a backend.
    class Registers : public VirtualDevice
    {
    public:
        // Asserts that the model fits.
        Registers(Model model, Backend& backend);
        Registers(Registers const&) = delete; // the features capture this

        Model const& model() const;

        // Adds controls under their SFNC name by meaning, else the PascalCase of their name, unique among the features;
        // those without a meaning go to category. io serves them by their index in controls.
        void add_controls(std::vector<Control> const& controls, std::string const& category, Controls& io);

        // categories: those of the features added besides the model's, after uvc's.
        std::string xml(std::vector<std::string> const& categories = {}) const;

    private:
        struct Current
        {
            Mode mode;
            Format const* format; // nullptr when the backend's format is not selectable
        };

        result<Current> current();
        Format const* selectable(uint32_t native) const;
        // Over the sizes of the current format.
        result<int64_t> extent(bool width, bool largest);
        result<double> rate_bound(bool fastest);
        result<void> set_pixel_format(int64_t value);
        // Among the sizes of this width (height), the one whose height (width) is closest to the current one.
        result<void> set_axis(bool width, int64_t value);
        result<void> set_size(int64_t value);
        result<void> set_rate(double rate);
        // Takes the interval of the size closest to the rate.
        result<void> set_mode(Current const& now, Format const& format, FrameSize const& size, double rate);
        result<bool> control_locked(Controls& io, std::size_t index, Meaning meaning);

        Model model_;
        Backend& backend_;
        std::vector<std::size_t> formats_;
        std::vector<Size> sizes_;
    };
}

#endif
