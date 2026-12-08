#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/array.h>

#include <format>

#include "kickcam/PixelFormat.h"
#include "kickcam/processing/ColorChecker.h"
#include "kickcam/version.h"

namespace nb = nanobind;
using namespace kickcam;
using namespace kickcam::processing;

namespace
{
    using Image = nb::ndarray<uint8_t const, nb::shape<-1, -1, 3>, nb::c_contig, nb::device::cpu>;
    using Points = std::array<std::array<double, 2>, 4>;

    [[noreturn]] void raise(char const* what, std::error_code const& error)
    {
        throw nb::value_error(std::format("{}: {}", what, error.message()).c_str());
    }

    Frame frame_of(Image image)
    {
        Frame frame{};
        // The library only reads the buffer.
        frame.buffer = {const_cast<uint8_t*>(image.data()), image.size()};
        frame.size = image.size();
        frame.status = FrameStatus::complete;
        frame.pixel_format = pfnc::RGB8;
        frame.width = static_cast<uint32_t>(image.shape(1));
        frame.height = static_cast<uint32_t>(image.shape(0));
        return frame;
    }

    Points find_image_corners(Image image)
    {
        auto corners = find_corners(frame_of(image));
        if (not corners)
        {
            raise("find_corners", corners.error());
        }
        Points points;
        for (std::size_t i = 0; i < points.size(); ++i)
        {
            points[i] = {(*corners)[i].x, (*corners)[i].y};
        }
        return points;
    }

    void measure_image(Image image, Points const& points, Patches& patches)
    {
        Corners corners;
        for (std::size_t i = 0; i < corners.size(); ++i)
        {
            corners[i] = {points[i][0], points[i][1]};
        }
        auto done = measure(frame_of(image), corners, patches);
        if (not done)
        {
            raise("measure", done.error());
        }
    }

    ColorFit fit_patches(Patches const& patches, std::array<float, 3> const& gains, Curve curve)
    {
        Settings settings;
        settings.gains = gains;
        settings.curve = curve;
        auto fitted = fit(patches, settings);
        if (not fitted)
        {
            raise("fit", fitted.error());
        }
        return *fitted;
    }
}

NB_MODULE(_native, m)
{
    m.attr("__version__") = KICKCAM_VERSION_STRING;

    nb::enum_<Curve>(m, "Curve")
    .value("linear", Curve::linear)
    .value("srgb", Curve::srgb);

    nb::class_<Patches>(m, "Patches")
    .def(nb::init<>())
    .def_ro("sums", &Patches::sums)
    .def_ro("pixels", &Patches::pixels)
    .def_ro("clipped", &Patches::clipped);

    nb::class_<DeltaE>(m, "DeltaE")
    .def_ro("mean", &DeltaE::mean)
    .def_ro("max", &DeltaE::max);

    nb::class_<ColorFit>(m, "ColorFit")
    .def_ro("gains", &ColorFit::gains)
    .def_ro("matrix", &ColorFit::matrix)
    .def_ro("used", &ColorFit::used)
    .def_ro("before", &ColorFit::before)
    .def_ro("after", &ColorFit::after);

    m.def("find_corners", &find_image_corners, nb::arg("image"));
    m.def("measure", &measure_image, nb::arg("image"), nb::arg("corners"), nb::arg("patches"));
    m.def("fit", &fit_patches, nb::arg("patches"), nb::arg("gains") = std::array<float, 3>{1.0f, 1.0f, 1.0f},
          nb::arg("curve") = Curve::srgb);
}
