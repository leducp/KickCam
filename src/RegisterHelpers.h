#ifndef KICKCAM_REGISTER_HELPERS_H
#define KICKCAM_REGISTER_HELPERS_H

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include "kickcam/Error.h"
#include "kickcam/VirtualRegisters.h"

namespace kickcam
{
    uint32_t round_down(uint32_t value, uint32_t step);

    // A register node of the Device port, uncached: the common elements, then tail, which ends in a newline.
    std::string register_xml(std::string_view tag, std::string_view name, std::string_view space, uint64_t address, int length,
                             std::string_view access, std::string_view tail);

    // Errc::out_of_range below minimum, off the step, or when value plus other passes limit.
    result<void> place(uint32_t& field, int64_t value, int64_t minimum, int64_t step, int64_t other, int64_t limit);

    // A setter of two choices: Errc::invalid_value outside 0 and 1.
    std::function<result<void>(int64_t)> choice(std::function<void(bool)> apply);

    void add_identity(VirtualRegisters& registers, std::string const& vendor, std::string const& model, std::string const& serial,
                      std::string const& firmware);

    // BinningHorizontal and BinningVertical share one factor. changed runs after each write.
    void add_binning(VirtualRegisters& registers, uint32_t& binning, uint32_t maximum, std::function<void()> changed);

    void add_acquisition_mode(VirtualRegisters& registers, bool& single_frame);

    // Programs the camera first while acquiring. A failed program keeps the settings.
    template<typename Settings>
    result<void> commit(bool acquiring, Settings& settings, Settings const& candidate, std::function<result<void>()> const& program)
    {
        if (acquiring)
        {
            auto done = program();
            if (not done)
            {
                return done;
            }
        }
        settings = candidate;
        return {};
    }
}

#endif
