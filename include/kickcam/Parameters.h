#ifndef KICKCAM_PARAMETERS_H
#define KICKCAM_PARAMETERS_H

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/genapi/NodeMap.h"

namespace kickcam
{
    struct Setting
    {
        std::string feature; // an integer, float, boolean, enumeration, string or command feature
        std::string value;   // as genapi::set_from_text takes it; commands ignore it

        bool operator==(Setting const&) const = default;
    };

    // FEATURE=VALUE. Errc::invalid_value without a feature name before the '='.
    result<Setting> setting_of(std::string_view text);

    // The camera's image and acquisition parameters: every feature under Root that is readable and writable now, in
    // category order, as genapi::to_text writes it. Leaves out commands, registers, strings holding a line break, and
    // the device and link features, named Device*, Gev*, TL* or UserSet*: loaded into another camera of the model, the
    // parameters keep its identity, address and startup set. A selected feature is read for the selector's current
    // entry only. Locked features are not writable: read a stopped camera.
    std::vector<Setting> read_parameters(genapi::NodeMap& features);

    // Writes the settings with genapi::set_from_text in passes, since a feature's bounds can depend on another's value:
    // a setting that fails waits for the next pass, as long as a pass writes one. Returns the errors of the settings
    // never written, each naming its feature, empty when all were.
    std::vector<Error> write_parameters(genapi::NodeMap& features, std::span<Setting const> settings);

    // One FEATURE=VALUE line each.
    std::string format_settings(std::span<Setting const> settings);

    // FEATURE=VALUE lines, as format_settings writes them. Skips empty lines and lines starting with '#', and a '\r'
    // ending a line. Errc::invalid_value names the first line that is not a setting.
    result<std::vector<Setting>> parse_settings(std::string_view text);
}

#endif
