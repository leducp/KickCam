#ifndef KICKCAM_ERROR_H
#define KICKCAM_ERROR_H

#include <expected>
#include <string>
#include <system_error>

namespace kickcam
{
    template<typename T, typename E = std::error_code>
    using result = std::expected<T, E>;

    enum class Errc
    {
        not_implemented = 1,
        not_available,
        locked,
        not_readable,
        not_writable,
        out_of_range,     // outside min/max, off the increment grid, or too long for the register
        invalid_value,    // a name or a device value that matches no enumeration entry or boolean state
        division_by_zero, // in a formula, with the values the device holds
        timeout,          // no answer from the device
        invalid_parameter,
        invalid_address,
        write_protect,
        bad_alignment,
        access_denied,    // another application controls the device
        busy,
        device_error,     // a device status with no closer match
        protocol_error,   // a malformed answer from the device
        invalid_url,      // a GenICam XML URL that does not parse
        invalid_archive,  // a zipped XML that is malformed or uses an unsupported method
        invalid_xml,      // a GenICam XML that does not parse
        device_lost,      // the device was unplugged
    };

    std::error_category const& error_category();
    std::error_code make_error_code(Errc e);
    std::unexpected<std::error_code> make_unexpected(Errc e);

    // errno in the system category, right after the system call that failed.
    std::unexpected<std::error_code> last_error();

    struct Error
    {
        std::error_code code;
        std::string detail{};
    };
}

template<>
struct std::is_error_code_enum<kickcam::Errc> : std::true_type
{
};

#endif
