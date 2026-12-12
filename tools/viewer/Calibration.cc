#include "Calibration.h"

#include <charconv>
#include <cmath>
#include <format>
#include <utility>

#include "kickcam/PixelFormat.h"
#include "kickcam/processing/Format.h"

namespace kickcam::viewer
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
            std::string_view text = setting.value;
            for (float& value : values)
            {
                while (text.starts_with(' '))
                {
                    text.remove_prefix(1);
                }
                auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
                if (error != std::errc{} or not (std::abs(value) <= bound))
                {
                    return make_unexpected(Errc::invalid_value, std::format("{}={}: {} numbers within {} expected", setting.feature,
                                                                            setting.value, N, bound));
                }
                text.remove_prefix(static_cast<std::size_t>(end - text.data()));
            }
            if (text.find_first_not_of(' ') != std::string_view::npos)
            {
                return make_unexpected(Errc::invalid_value, std::format("{}={}: {} numbers expected", setting.feature, setting.value, N));
            }
            return values;
        }
    }

    std::vector<Setting> colour_settings(processing::Settings const& settings)
    {
        if (settings.gains == std::array{1.0f, 1.0f, 1.0f} and settings.matrix == processing::IDENTITY
            and settings.black_offsets == std::array{0.0f, 0.0f, 0.0f})
        {
            return {};
        }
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
                if (not offsets or (*offsets)[0] < 0.0f or (*offsets)[1] < 0.0f or (*offsets)[2] < 0.0f)
                {
                    return make_unexpected(Errc::invalid_value, std::format("{}={}: 3 offsets from 0 to 1 expected", setting.feature,
                                                                            setting.value));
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
    void Calibration::start(processing::Settings const& settings)
    {
        settings_ = processing::Settings{};
        settings_.gains = settings.gains;
        settings_.detail = settings.detail;
        settings_.curve = processing::Curve::srgb;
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
        if (demosaic_ == nullptr or width_ < frame.width)
        {
            demosaic_ = std::make_unique<processing::Demosaic>(frame.width);
            width_ = frame.width;
        }
        auto bytes = processing::image_bytes(pfnc::RGB8, frame.width, frame.height);
        if (not bytes)
        {
            stop(std::format("cannot develop the frame: {}", bytes.error().message()));
            return false;
        }
        image_.resize(*bytes);
        if (auto developed = demosaic_->convert(frame, settings_, image_); not developed)
        {
            stop(std::format("cannot develop the frame: {}", developed.error().message()));
            return false;
        }
        Frame image{};
        image.buffer = image_;
        image.size = image_.size();
        image.width = frame.width;
        image.height = frame.height;
        image.pixel_format = pfnc::RGB8;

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
