#ifndef KICKCAM_ERROR_H
#define KICKCAM_ERROR_H

#include <expected>
#include <string>
#include <system_error>

namespace kickcam
{
    enum class Errc
    {
        not_implemented = 1,
        not_available,
        locked,
        not_readable,
        not_writable,
        out_of_range,     // outside the bounds, off the increment grid, or too long for the register
        invalid_value,    // no matching enumeration entry or boolean state
        division_by_zero, // in a formula, with the values the device holds
        timeout,          // device did not reply
        invalid_parameter,
        invalid_address,
        write_protect,
        bad_alignment,
        access_denied,    // another application controls the device
        busy,
        device_error,     // device status without a more specific error
        protocol_error,   // malformed device reply
        invalid_url,      // malformed GenICam XML URL
        invalid_archive,  // malformed XML archive or unsupported ZIP method
        invalid_xml,      // malformed GenICam XML
        device_lost,      // the device was unplugged
        again,            // not finished: call again when the object's readiness is due
    };

    std::error_category const& error_category();
    std::error_code make_error_code(Errc e);

    struct Error
    {
        Error() = default;
        Error(std::error_code code, std::string detail = {});
        Error(Errc code, std::string detail = {});

        // code.message(), then the detail in parentheses when there is one.
        std::string message() const;

        friend bool operator==(Error const& error, std::error_code const& code)
        {
            return error.code == code;
        }

        friend bool operator==(Error const& error, std::error_condition const& condition)
        {
            return error.code == condition;
        }

        std::error_code code{};
        std::string detail{}; // which feature, bound or node, for a person to read; empty on the frame path
    };

    template<typename T, typename E = Error>
    using result = std::expected<T, E>;

    std::unexpected<Error> make_unexpected(Errc e, std::string detail = {});
}

template<>
struct std::is_error_code_enum<kickcam::Errc> : std::true_type
{
};

#endif
