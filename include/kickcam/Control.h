#ifndef KICKCAM_CONTROL_H
#define KICKCAM_CONTROL_H

#include <array>
#include <cstddef>
#include <string_view>

#include "kickcam/Error.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/processing/Auto.h"
#include "kickcam/processing/Step.h"

namespace kickcam
{
    enum class Colour
    {
        red,
        green,
        blue,
    };

    constexpr std::array<Colour, 3> COLOURS{Colour::red, Colour::green, Colour::blue};

    constexpr std::size_t channel(Colour colour)
    {
        return static_cast<std::size_t>(colour);
    }

    struct Reading
    {
        double value{0.0};
        double min{0.0};
        double max{0.0};
        bool writable{false};
    };

    // Applies one processing::step to a Float or Integer. Within tolerance, skips the read. Snaps the result to the
    // nearest increment from min and writes only changes; a rise from zero or below that snaps back takes one increment.
    // Returns true on a write, not_available for a missing feature, out_of_range for min above max, or the node's error.
    result<bool> step_feature(genapi::NodeMap& features, std::string_view name, double correction,
                              processing::Step const& policy);

    // Within tolerance, skips all reads. Otherwise bounds ExposureTime and Gain by their limits and by the greatest
    // increment at or below their ceiling, and damps automatic.step with automatic.damping. A Gain whose unit is dB
    // steps as the linear factor 10^(dB / 20). Read-only values and a missing Gain stay fixed. Each write is read back:
    // a value the camera kept counts as at its limit, and the other control moves instead. Only a change starts the
    // settling. Returns true when a value changed, not_available without ExposureTime, out_of_range for reversed
    // bounds, or the feature error.
    result<bool> step_exposure(genapi::NodeMap& features, processing::AutoExposure& automatic, double level,
                               processing::Exposure const& ceiling);

    // Selects the colour with SFNC BalanceRatioSelector and accesses BalanceRatio. Without a selector, uses RGain,
    // GGain or BGain. Returns not_available for a missing feature, out_of_range for min above max, or the node's error.
    result<Reading> read_balance(genapi::NodeMap& features, Colour colour);
    result<void> write_balance(genapi::NodeMap& features, Colour colour, double value);

    // Applies step_feature to the red, green and blue gains in order, with automatic.step damped by the colour's
    // automatic.damping. Only a write starts the settling. Returns true if any gain changed.
    result<bool> step_white_balance(genapi::NodeMap& features, processing::AutoWhiteBalance& automatic,
                                    std::array<float, 3> const& factors);

    // PayloadSize as a buffer size. Returns not_available without the feature, out_of_range unless positive, or the
    // node's error.
    result<std::size_t> payload_size(genapi::NodeMap& features);

    // Returns not_available for a missing command, or the node's error.
    result<void> execute(genapi::NodeMap& features, std::string_view name);

    // Sets TLParamsLocked when present and writable, else does nothing.
    result<void> lock_parameters(genapi::NodeMap& features, bool locked);
}

#endif
