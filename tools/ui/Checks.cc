#include "Checks.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

#include "Labels.h"

namespace kickcam::ui
{
    namespace
    {
        constexpr double SMALL = 0.3; // of the frame width, the chart's best range
        constexpr double LARGE = 0.7;
        constexpr double UNEVEN = 0.1; // spread of the grey row's response
        constexpr double GLARE = 1.6;  // a patch this much brighter than the grey row's response
        constexpr double GLARE_EXCESS = 0.03;
        constexpr double CHART_PITCHES = 6.6; // the chart's width, border included, in patch pitches

        // Where the neutral value is unknown: on an Integer (a vendor scale), or on any node.
        enum class Hand
        {
            never,
            integer,
            always,
        };

        struct Wanted
        {
            std::string_view feature;
            char const* label;
            char const* problem; // {} is the current value
            char const* fix;
            char const* fix_label;
            Hand hand;
        };

        constexpr std::array<Wanted, PREPARED.size()> WANTED{{
            {"Gamma", "Camera gamma", "Gamma is {}. The fit needs linear images.", "1", "Set to 1.0", Hand::integer},
            {"Contrast", "Camera contrast", "Contrast is {}: it lifts blacks toward grey.", "0", "Set to 0", Hand::always},
            {"ExposureAuto", "Camera auto exposure", "ExposureAuto is {}: the camera changes exposure between frames.", "Off", "Turn off", Hand::never},
            {"GainAuto", "Camera auto gain", "GainAuto is {}: the camera changes its gain between frames.", "Off", "Turn off", Hand::never},
            {"BalanceWhiteAuto", "Camera auto white balance",
             "BalanceWhiteAuto is {}: the camera changes its gains between frames. KickCam balances on the chart instead.", "Off", "Turn off", Hand::never},
            {"Sharpness", "Camera sharpening", "Sharpness is {}: it changes the patches near their edges.", "0", "Set to 0", Hand::always},
        }};

        bool by_hand(Wanted const& wanted, FeatureText const& found)
        {
            return wanted.hand == Hand::always or (wanted.hand == Hand::integer and found.integer);
        }

        bool ready(std::string_view wanted, std::string_view text)
        {
            auto want = real_of(wanted);
            auto have = real_of(text);
            if (want and have)
            {
                return std::abs(*have - *want) < 0.01;
            }
            return wanted == text;
        }

        double linear(double code)
        {
            double const unit = code / 255.0;
            if (unit <= 0.04045)
            {
                return unit / 12.92;
            }
            return std::pow((unit + 0.055) / 1.055, 2.4);
        }

        std::array<double, 3> mean(processing::Patches const& patches, std::size_t patch)
        {
            std::array<double, 3> codes{};
            if (patches.pixels[patch] == 0)
            {
                return codes;
            }
            for (std::size_t c = 0; c < 3; ++c)
            {
                codes[c] = static_cast<double>(patches.sums[patch][c]) / static_cast<double>(patches.pixels[patch]);
            }
            return codes;
        }

        double luminance(std::array<double, 3> const& linear_rgb)
        {
            return 0.2126 * linear_rgb[0] + 0.7152 * linear_rgb[1] + 0.0722 * linear_rgb[2];
        }

        double reference_luminance(std::size_t patch)
        {
            std::array<double, 3> rgb{};
            for (std::size_t c = 0; c < 3; ++c)
            {
                rgb[c] = linear(processing::CHECKER_SRGB[patch][c]);
            }
            return luminance(rgb);
        }

        double measured_luminance(processing::Patches const& patches, std::size_t patch)
        {
            std::array<double, 3> rgb = mean(patches, patch);
            for (double& value : rgb)
            {
                value = linear(value);
            }
            return luminance(rgb);
        }

        int percent(double share)
        {
            return static_cast<int>(std::lround(share * 100.0));
        }

        Check upright(processing::Corners const& corners)
        {
            double const ux = corners[1].x - corners[0].x;
            double const uy = corners[1].y - corners[0].y;
            double const vx = corners[3].x - corners[0].x;
            double const vy = corners[3].y - corners[0].y;
            double const turn = std::abs(std::atan2(uy, ux));
            if (turn <= std::numbers::pi / 4.0 and ux * vy - uy * vx > 0.0)
            {
                return {"Upright", State::ok, "Dark skin at the top left."};
            }
            if (turn >= 3.0 * std::numbers::pi / 4.0)
            {
                return {"Upright", State::bad, "Upside down: dark skin must be at the top left. Rotate the chart."};
            }
            return {"Upright", State::bad, "On its side or mirrored: turn the chart so that dark skin is at the top left."};
        }

        Check size(processing::Corners const& corners, uint32_t width)
        {
            double const share = chart_share(corners, width);
            if (share < SMALL)
            {
                return {"Size", State::warn,
                        std::format("{}% of the image width. Move closer: 30 to 70% is best.", percent(share))};
            }
            if (share > LARGE)
            {
                return {"Size", State::warn,
                        std::format("{}% of the image width. Move back a little: 30 to 70% is best.", percent(share))};
            }
            return {"Size", State::ok, std::format("{}% of the image width.", percent(share))};
        }

        // The grey row's response: measured over reference luminance, for each lighter grey that did not clip.
        std::vector<double> grey_response(processing::Patches const& patches)
        {
            std::vector<double> response;
            for (std::size_t patch = WHITE_PATCH; patch <= GREY_PATCH; ++patch)
            {
                if (patches.pixels[patch] > 0 and not patches.clipped[patch])
                {
                    response.push_back(measured_luminance(patches, patch) / reference_luminance(patch));
                }
            }
            return response;
        }

        Check evenness(std::vector<double> const& response)
        {
            if (response.size() < 2)
            {
                return {"Even light", State::warn, "Too few greys below clipping to judge: lower the exposure."};
            }
            auto const [low, high] = std::ranges::minmax(response);
            double const spread = 1.0 - low / high;
            if (spread <= UNEVEN)
            {
                return {"Even light", State::ok, std::format("Within {}% across the grey row.", percent(spread))};
            }
            char const* side = "left";
            if (response.back() < response.front())
            {
                side = "right";
            }
            return {"Even light", State::warn,
                    std::format("The {} side of the grey row is {}% darker. Turn the chart toward the light or move the light.",
                                side, percent(spread))};
        }

        // A colour patch clips before the white one only under glare: each of its channels reflects less.
        Check glare(processing::Patches const& patches, std::vector<double> const& response)
        {
            if (patches.clipped[WHITE_PATCH] and brightest_code(patches, WHITE_PATCH) > 128.0)
            {
                return {"No glare", State::wait, "White clips: lower the exposure to judge glare."};
            }
            std::vector<double> sorted = response;
            std::ranges::sort(sorted);
            double expected = 0.0;
            if (not sorted.empty())
            {
                expected = sorted[sorted.size() / 2];
            }
            std::string shiny;
            for (std::size_t patch = 0; patch < WHITE_PATCH; ++patch)
            {
                bool const clipped = patches.clipped[patch] and brightest_code(patches, patch) > 128.0;
                double const measured = measured_luminance(patches, patch);
                double const reference = reference_luminance(patch) * expected;
                bool const brighter = expected > 0.0 and measured > GLARE * reference and measured - reference > GLARE_EXCESS;
                if (clipped or brighter)
                {
                    if (not shiny.empty())
                    {
                        shiny += ", ";
                    }
                    shiny += PATCH_NAMES[patch];
                }
            }
            if (shiny.empty())
            {
                return {"No glare", State::ok, "No shiny patches."};
            }
            return {"No glare", State::warn,
                    std::format("Glare on {}. Tilt the chart or move the light to about 45 degrees.", shiny)};
        }
    }

    std::vector<CameraCheck> camera_checks(std::span<FeatureText const> features)
    {
        std::vector<CameraCheck> checks;
        for (Wanted const& wanted : WANTED)
        {
            CameraCheck check{std::string{wanted.feature}, wanted.label, State::absent, "Not on this camera: nothing to do.",
                              wanted.fix, wanted.fix_label, false, {}};
            auto const found = std::ranges::find(features, wanted.feature, &FeatureText::feature);
            if (found != features.end() and found->text)
            {
                check.writable = found->writable;
                if (by_hand(wanted, *found))
                {
                    check.state = State::manual;
                    check.fix.clear();
                    check.detail = std::format("{} is {}. Check it by hand.", wanted.feature, *found->text);
                    check.hand = std::format("{} is a vendor setting on this camera: set it to its neutral value by hand.", wanted.feature);
                    if (wanted.hand == Hand::integer)
                    {
                        check.hand = std::format("{} is a vendor integer on this camera: set it to its linear value (often 100) by hand.",
                                                 wanted.feature);
                    }
                }
                else if (ready(wanted.fix, *found->text))
                {
                    check.state = State::ok;
                    check.detail = "Ready.";
                }
                else
                {
                    check.state = State::warn;
                    check.detail = std::vformat(wanted.problem, std::make_format_args(*found->text));
                    if (not found->writable)
                    {
                        check.detail += " The camera does not let KickCam change it now.";
                    }
                }
            }
            checks.push_back(std::move(check));
        }
        return checks;
    }

    std::array<Check, 5> waiting_checks()
    {
        return {{
            {"Chart found", State::wait, "Waiting for a frame."},
            {"Upright", State::wait, "Waiting for the chart."},
            {"Size", State::wait, "Waiting for the chart."},
            {"Even light", State::wait, "Waiting for the chart."},
            {"No glare", State::wait, "Waiting for the chart."},
        }};
    }

    std::array<Check, 5> framing_checks(result<Sighting> const& seen)
    {
        std::array<Check, 5> checks = waiting_checks();
        if (not seen)
        {
            checks[0].state = State::bad;
            checks[0].detail = "Not found. Get the whole chart in the image, border included.";
            if (seen.error() != Errc::not_available)
            {
                checks[0].detail = std::format("Cannot look for the chart: {}", seen.error().message());
            }
            return checks;
        }
        checks[0] = {"Chart found", State::ok, "Found, 24 patches."};
        checks[1] = upright(seen->corners);
        checks[2] = size(seen->corners, seen->width);
        std::vector<double> const response = grey_response(seen->patches);
        checks[3] = evenness(response);
        checks[4] = glare(seen->patches, response);
        return checks;
    }

    bool blocks(std::span<Check const> checks)
    {
        return std::ranges::any_of(checks, [](Check const& check) { return check.state == State::bad; });
    }

    bool warns(std::span<Check const> checks)
    {
        return std::ranges::any_of(checks, [](Check const& check) { return check.state == State::warn; });
    }

    double brightest_code(processing::Patches const& patches, std::size_t patch)
    {
        return std::ranges::max(mean(patches, patch));
    }

    State exposure_state(double white_code, bool clipped, State previous)
    {
        double clip_at = processing::CLIPPED;
        double dark_at = TOO_DARK;
        if (previous == State::bad)
        {
            clip_at -= HOLD;
        }
        if (previous == State::ok)
        {
            dark_at -= HOLD;
        }
        else if (previous == State::warn)
        {
            dark_at += HOLD;
        }
        if (clipped or white_code >= clip_at)
        {
            return State::bad;
        }
        if (white_code < dark_at)
        {
            return State::warn;
        }
        return State::ok;
    }

    double exposure_for_white(double time, double white_code, bool clipped)
    {
        if (clipped or white_code >= processing::CLIPPED)
        {
            return time / 2.0;
        }
        double factor = 8.0;
        if (white_code > 0.0)
        {
            factor = std::min(factor, linear(WHITE_TARGET) / linear(white_code));
        }
        return time * factor;
    }

    processing::Region patch_box(processing::Corners const& corners, std::size_t patch, uint32_t width, uint32_t height)
    {
        double const pitch = std::hypot(corners[1].x - corners[0].x, corners[1].y - corners[0].y) / 5.0;
        int64_t const half = std::max(int64_t{1}, static_cast<int64_t>(0.25 * pitch));
        processing::Point const centre = processing::patch_centres(corners)[patch];
        int64_t const side = std::min<int64_t>({2 * half + 1, width, height});
        int64_t const x = std::clamp<int64_t>(std::llround(centre.x) - half, 0, int64_t{width} - side);
        int64_t const y = std::clamp<int64_t>(std::llround(centre.y) - half, 0, int64_t{height} - side);
        return {static_cast<uint32_t>(x), static_cast<uint32_t>(y), static_cast<uint32_t>(side), static_cast<uint32_t>(side)};
    }

    double chart_share(processing::Corners const& corners, uint32_t width)
    {
        double const pitch = std::hypot(corners[1].x - corners[0].x, corners[1].y - corners[0].y) / 5.0;
        return pitch * CHART_PITCHES / static_cast<double>(std::max<uint32_t>(width, 1));
    }
}
