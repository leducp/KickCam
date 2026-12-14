#include "Calibration.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <locale>
#include <sstream>
#include <utility>

#include "kickcam/PixelFormat.h"
#include "kickcam/processing/Format.h"

namespace kickcam::ui
{
    namespace
    {
        constexpr std::string_view PREFIX = "KickCam.";

        template<std::size_t N>
        std::string joined(std::array<float, N> const& values)
        {
            std::string text;
            for (float value : values)
            {
                if (not text.empty())
                {
                    text += ' ';
                }
                text += std::format("{}", value);
            }
            return text;
        }

        // N numbers separated by spaces, each within bound in magnitude.
        template<std::size_t N>
        result<std::array<float, N>> numbers(Setting const& setting, float bound)
        {
            std::array<float, N> values{};
            // Apple's libc++ has no std::from_chars for floating point.
            std::istringstream stream{setting.value};
            stream.imbue(std::locale::classic());
            for (float& value : values)
            {
                stream >> value;
                if (stream.fail() or not (std::abs(value) <= bound))
                {
                    return make_unexpected(Errc::invalid_value, std::format("{}={}: {} numbers within {} expected", setting.feature,
                                                                            setting.value, N, bound));
                }
            }
            stream >> std::ws;
            if (not stream.eof())
            {
                return make_unexpected(Errc::invalid_value, std::format("{}={}: {} numbers expected", setting.feature, setting.value, N));
            }
            return values;
        }
    }

    std::vector<Setting> colour_settings(processing::Settings const& settings)
    {
        return {{std::format("{}Gains", PREFIX), joined(settings.gains)},
            {std::format("{}Matrix", PREFIX), joined(settings.matrix)},
            {std::format("{}BlackOffsets", PREFIX), joined(settings.black_offsets)}};
    }

    result<void> take_colour(std::vector<Setting>& settings, processing::Settings& colour)
    {
        processing::Settings taken = colour;
        std::vector<Setting> others;
        for (Setting const& setting : settings)
        {
            if (not setting.feature.starts_with(PREFIX))
            {
                others.push_back(setting);
                continue;
            }
            std::string_view const name = std::string_view{setting.feature}.substr(PREFIX.size());
            if (name == "Gains")
            {
                auto gains = numbers<3>(setting, processing::MAX_GAIN);
                if (not gains or (*gains)[0] < 0.0f or (*gains)[1] < 0.0f or (*gains)[2] < 0.0f)
                {
                    return make_unexpected(Errc::invalid_value, std::format("{}={}: 3 gains from 0 to {} expected", setting.feature,
                                                                            setting.value, processing::MAX_GAIN));
                }
                taken.gains = *gains;
            }
            else if (name == "BlackOffsets")
            {
                auto offsets = numbers<3>(setting, 1.0f);
                bool const within = offsets and std::ranges::all_of(*offsets, [](float offset)
                {
                    return offset >= 0.0f and offset < MAX_BLACK_OFFSET;
                });
                if (not within)
                {
                    return make_unexpected(Errc::invalid_value, std::format("{}={}: 3 offsets from 0 to below {} expected", setting.feature,
                                                                            setting.value, MAX_BLACK_OFFSET));
                }
                taken.black_offsets = *offsets;
            }
            else if (name == "Matrix")
            {
                auto matrix = numbers<9>(setting, std::nextafter(processing::MAX_COEFFICIENT, 0.0f));
                if (not matrix)
                {
                    return std::unexpected(matrix.error());
                }
                taken.matrix = *matrix;
            }
            else
            {
                return make_unexpected(Errc::invalid_value, std::format("{}: not a KickCam setting", setting.feature));
            }
        }
        settings = std::move(others);
        colour = taken;
        return {};
    }

    processing::Settings Calibration::measuring(processing::Settings const& settings)
    {
        processing::Settings measured{};
        measured.gains = settings.gains;
        measured.detail = settings.detail;
        measured.curve = processing::Curve::srgb;
        return measured;
    }

    result<Frame> Calibration::develop(Frame const& frame, processing::Settings const& settings)
    {
        if (demosaic_ == nullptr or width_ < frame.width)
        {
            demosaic_ = std::make_unique<processing::Demosaic>(frame.width);
            width_ = frame.width;
        }
        auto bytes = processing::image_bytes(pfnc::RGB8, frame.width, frame.height);
        if (not bytes)
        {
            return std::unexpected(bytes.error());
        }
        image_.resize(*bytes);
        if (auto developed = demosaic_->convert(frame, settings, image_); not developed)
        {
            return std::unexpected(developed.error());
        }
        Frame image{};
        image.buffer = image_;
        image.size = image_.size();
        image.width = frame.width;
        image.height = frame.height;
        image.pixel_format = pfnc::RGB8;
        return image;
    }

    void Calibration::start(processing::Settings const& settings)
    {
        settings_ = measuring(settings);
        patches_ = {};
        measured_ = 0;
        missed_ = 0;
        running_ = true;
        corners_.reset();
        status_ = std::format("looking for the chart: 0 of {} frames", FRAMES);
    }

    bool Calibration::add(Frame const& frame)
    {
        if (not running_)
        {
            return false;
        }
        auto developed = develop(frame, settings_);
        if (not developed)
        {
            stop(std::format("cannot develop the frame: {}", developed.error().message()));
            return false;
        }
        Frame const& image = *developed;

        auto corners = processing::find_corners(image);
        if (not corners)
        {
            ++missed_;
            if (missed_ == FRAMES)
            {
                stop("no chart found: frame it whole and upright, with white as its brightest patch");
            }
            return false;
        }
        corners_ = *corners;
        if (auto done = processing::measure(image, *corners, patches_); not done)
        {
            stop(std::format("cannot measure the chart: {}", done.error().message()));
            return false;
        }
        ++measured_;
        status_ = std::format("measuring: {} of {} frames", measured_, FRAMES);
        if (measured_ < FRAMES)
        {
            return false;
        }

        auto fitted = processing::fit(patches_, settings_);
        if (not fitted)
        {
            if (fitted.error() == Errc::not_available)
            {
                stop("too few usable patches: light the chart evenly and lower the exposure if white clips");
            }
            else
            {
                stop(std::format("cannot fit: {}", fitted.error().message()));
            }
            return false;
        }
        int used = 0;
        for (bool patch : fitted->used)
        {
            used += static_cast<int>(patch);
        }
        stop(std::format("colour error {:.1f} -> {:.1f} on average, {:.1f} -> {:.1f} at worst, {} of 24 patches",
                         fitted->before.mean, fitted->after.mean, fitted->before.max, fitted->after.max, used));
        fitted_ = *fitted;
        return true;
    }

    bool Calibration::running() const
    {
        return running_;
    }

    void Calibration::cancel()
    {
        if (running_)
        {
            stop("measurement cancelled");
        }
    }

    int Calibration::measured() const
    {
        return measured_;
    }

    result<Sighting> Calibration::look(Frame const& frame, processing::Settings const& settings)
    {
        auto developed = develop(frame, measuring(settings));
        if (not developed)
        {
            return std::unexpected(developed.error());
        }
        auto corners = processing::find_corners(*developed);
        if (not corners)
        {
            return std::unexpected(corners.error());
        }
        Sighting seen{*corners, {}, frame.width, frame.height};
        if (auto done = processing::measure(*developed, *corners, seen.patches); not done)
        {
            return std::unexpected(done.error());
        }
        return seen;
    }

    std::string const& Calibration::status() const
    {
        return status_;
    }

    std::optional<processing::ColorFit> const& Calibration::fitted() const
    {
        return fitted_;
    }

    std::optional<processing::Corners> const& Calibration::corners() const
    {
        return corners_;
    }

    void Calibration::stop(std::string status)
    {
        running_ = false;
        status_ = std::move(status);
    }
}
