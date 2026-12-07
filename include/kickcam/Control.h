#ifndef KICKCAM_CONTROL_H
#define KICKCAM_CONTROL_H

#include <array>
#include <cstddef>
#include <string_view>

#include "kickcam/Error.h"
#include "kickcam/genapi/NodeMap.h"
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

    // The colour's index in a red, green, blue array, as processing::Settings::gains and grey_world's gains.
    constexpr std::size_t channel(Colour colour)
    {
        return static_cast<std::size_t>(colour);
    }

    // A Float or Integer feature as a control reads it.
    struct Setting
    {
        double value{0.0};
        double min{0.0};
        double max{0.0};
        bool writable{false};
    };

    // One processing::step of the named Float or Integer feature, as ExposureTime by target / mean level: reads it,
    // then writes the new value, rounded for an Integer, when it differs. True when it wrote. A correction within the
    // tolerance reads nothing. Fails with not_available without the feature, and as the node does.
    result<bool> step_feature(genapi::NodeMap& features, std::string_view name, double correction,
                              processing::Step const& policy);

    // The white balance gain of a colour: SFNC BalanceRatio once BalanceRatioSelector
    // selects the colour or, on a camera without BalanceRatioSelector, the vendor RGain, GGain or BGain. Fails with
    // not_available without the feature, and as the nodes do.
    result<Setting> read_balance(genapi::NodeMap& features, Colour colour);
    result<void> write_balance(genapi::NodeMap& features, Colour colour, double value);

    // One step_feature of each colour's gain by its correction, in red, green, blue order, as grey_world's on a frame
    // the camera balanced. True when it wrote.
    result<bool> step_white_balance(genapi::NodeMap& features, std::array<float, 3> const& correction,
                                    processing::Step const& policy);
}

#endif
