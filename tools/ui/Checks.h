#ifndef KICKCAM_TOOLS_UI_CHECKS_H
#define KICKCAM_TOOLS_UI_CHECKS_H

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/processing/ColorChecker.h"
#include "kickcam/processing/Format.h"

#include "Calibration.h"

namespace kickcam::ui
{
    enum class State
    {
        ok,
        warn,
        bad,
        wait,
        absent, // nothing to check on this camera
        manual, // the value has no known neutral on this camera: the user checks it
    };

    constexpr std::array<char const*, processing::PATCHES> PATCH_NAMES{
        "Dark skin", "Light skin", "Blue sky", "Foliage", "Blue flower", "Bluish green",
        "Orange", "Purplish blue", "Moderate red", "Purple", "Yellow green", "Orange yellow",
        "Blue", "Green", "Red", "Yellow", "Magenta", "Cyan",
        "White", "Neutral 8", "Neutral 6.5", "Neutral 5", "Neutral 3.5", "Black",
    };
    constexpr std::size_t WHITE_PATCH = 18;
    constexpr std::size_t GREY_PATCH = 21; // Neutral 5
    constexpr std::size_t BLACK_PATCH = 23;

    // Camera features that bend colours before KickCam sees them, in the order the wizard lists them.
    constexpr std::array<std::string_view, 6> PREPARED{"Gamma", "Contrast", "ExposureAuto", "GainAuto", "BalanceWhiteAuto", "Sharpness"};

    struct FeatureText
    {
        std::string feature;
        std::optional<std::string> text; // absent when the camera has no readable feature of that name
        bool writable{false};
        bool integer{false}; // an Integer node: a vendor scale, not the SFNC one
    };

    struct CameraCheck
    {
        std::string feature;
        char const* label;
        State state;          // ok, warn, manual, or absent
        std::string detail;
        std::string fix;      // the value that makes it ready, empty for manual
        char const* fix_label;
        bool writable;
        std::string hand;     // for manual: why there is no fix
    };

    // One check per PREPARED feature found in features, in PREPARED order; a missing one is absent.
    std::vector<CameraCheck> camera_checks(std::span<FeatureText const> features);

    struct Check
    {
        char const* label;
        State state;
        std::string detail;
    };

    // Chart found, upright, size, even light and glare, from one look at the chart: not_available when it was not
    // found. Before any look, every check waits.
    std::array<Check, 5> framing_checks(result<Sighting> const& seen);
    std::array<Check, 5> waiting_checks();

    // A missing or turned chart blocks the next step; a warning only lowers accuracy.
    bool blocks(std::span<Check const> checks);
    bool warns(std::span<Check const> checks);

    // The mean code of a patch's brightest channel, 0 for an empty patch.
    double brightest_code(processing::Patches const& patches, std::size_t patch);

    // A clipped white patch is bad, one below TOO_DARK warns. A state held from the previous call
    // is left only HOLD codes past its threshold, so a noisy reading does not flip it.
    constexpr double TOO_DARK = 170.0;
    constexpr double WHITE_TARGET = 230.0;
    constexpr double HOLD = 8.0;
    State exposure_state(double white_code, bool clipped, State previous = State::wait);

    // The exposure time that brings the white patch to WHITE_TARGET on sRGB codes, halved while it clips.
    double exposure_for_white(double time, double white_code, bool clipped);

    // The box measure() averages for a patch, clamped to the frame.
    processing::Region patch_box(processing::Corners const& corners, std::size_t patch, uint32_t width, uint32_t height);

    // The chart's width, border included, as a share of the frame width.
    double chart_share(processing::Corners const& corners, uint32_t width);
}

#endif
