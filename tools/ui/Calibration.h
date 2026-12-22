#ifndef KICKCAM_TOOLS_UI_CALIBRATION_H
#define KICKCAM_TOOLS_UI_CALIBRATION_H

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/Parameters.h"
#include "kickcam/processing/ColorChecker.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Settings.h"

#include "Display.h"

namespace kickcam::ui
{
    // The colour of settings as parameter file lines, KickCam.Gains, KickCam.Matrix and KickCam.BlackOffsets, neutral
    // included: loading the file restores it. A GenICam feature name holds no '.', so these never name a camera feature.
    std::vector<Setting> colour_settings(processing::Settings const& settings);

    // Below it, a black offset keeps black under white at every display level.
    constexpr float MAX_BLACK_OFFSET = WHITE_LEVEL_MIN - BLACK_LEVEL_MAX;

    // Moves the KickCam.* settings out of settings into the gains and matrix of colour. invalid_value names a line that
    // is not one of them, or out of the processing bounds or of MAX_BLACK_OFFSET; colour is then unchanged.
    result<void> take_colour(std::vector<Setting>& settings, processing::Settings& colour);

    // One developed frame's view of the chart.
    struct Sighting
    {
        processing::Corners corners;
        processing::Patches patches;
        uint32_t width;
        uint32_t height;
    };

    // Fits gains and a colour matrix to a 24-patch ColorChecker seen whole over FRAMES frames. Develops each frame on
    // the CPU, which costs a frame's conversion time per frame while measuring.
    class Calibration
    {
    public:
        static constexpr int FRAMES = 8;

        // The settings whose gains and matrix the fit corrects. Their matrix, gamma, levels and mirroring do not apply
        // to the measured frames, which fit() requires linear and unmirrored.
        void start(processing::Settings const& settings);

        // While running, develops the frame and adds its patches. True once the fit is ready, after the last frame.
        bool add(Frame const& frame);

        bool running() const;
        // Ends a measurement without a fit; the samples so far are dropped.
        void cancel();

        // Frames measured since start().
        int measured() const;

        // Develops the frame as start(settings) would, then finds and measures the chart apart from the fit. Returns
        // not_available when no chart shows, or the development error.
        result<Sighting> look(Frame const& frame, processing::Settings const& settings);

        // What to do next, the progress, or the last result.
        std::string const& status() const;

        // The last fit, empty before one succeeds.
        std::optional<processing::ColorFit> const& fitted() const;

        // Of the last frame where the chart was found, empty until then.
        std::optional<processing::Corners> const& corners() const;

    private:
        static processing::Settings measuring(processing::Settings const& settings);
        result<Frame> develop(Frame const& frame, processing::Settings const& settings);
        void stop(std::string status);

        processing::Settings settings_{};
        std::unique_ptr<processing::Demosaic> demosaic_;
        uint32_t width_{0};
        std::vector<uint8_t> image_;
        processing::Patches patches_{};
        int measured_{0};
        int missed_{0};
        bool running_{false};
        std::string status_{"Frame the chart whole and upright, dark skin at the top left, under one even light. "
                            "Set the exposure so that the white patch stays below code 250."};
        std::optional<processing::Corners> corners_;
        std::optional<processing::ColorFit> fitted_;
    };
}

#endif
