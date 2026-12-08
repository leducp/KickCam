#include "kickcam/Error.h"

#include <format>
#include <string>
#include <utility>

namespace kickcam
{
    namespace
    {
        class Category : public std::error_category
        {
        public:
            char const* name() const noexcept override
            {
                return "kickcam";
            }

            std::string message(int value) const override
            {
                switch (static_cast<Errc>(value))
                {
                    case Errc::not_implemented:   { return "feature not implemented"; }
                    case Errc::not_available:     { return "feature not available"; }
                    case Errc::locked:            { return "feature locked"; }
                    case Errc::not_readable:      { return "feature not readable"; }
                    case Errc::not_writable:      { return "feature not writable"; }
                    case Errc::out_of_range:      { return "value out of range"; }
                    case Errc::invalid_value:     { return "invalid value"; }
                    case Errc::division_by_zero:  { return "division by zero in a formula"; }
                    case Errc::timeout:           { return "no answer from the device"; }
                    case Errc::invalid_parameter: { return "invalid parameter"; }
                    case Errc::invalid_address:   { return "invalid address"; }
                    case Errc::write_protect:     { return "write protected"; }
                    case Errc::bad_alignment:     { return "address or size not aligned"; }
                    case Errc::access_denied:     { return "access denied"; }
                    case Errc::busy:              { return "device busy"; }
                    case Errc::device_error:      { return "device error"; }
                    case Errc::protocol_error:    { return "malformed answer from the device"; }
                    case Errc::invalid_url:       { return "invalid XML URL"; }
                    case Errc::invalid_archive:   { return "invalid or unsupported zip archive"; }
                    case Errc::invalid_xml:       { return "invalid or unsupported GenICam XML"; }
                    case Errc::device_lost:       { return "device lost"; }
                    case Errc::again:             { return "more steps to go"; }
                }
                return "unknown kickcam error";
            }
        };
    }

    std::error_category const& error_category()
    {
        static Category const category;
        return category;
    }

    std::error_code make_error_code(Errc e)
    {
        return {static_cast<int>(e), error_category()};
    }

    Error::Error(std::error_code code, std::string detail)
        : code{code}
        , detail{std::move(detail)}
    {
    }

    Error::Error(Errc code, std::string detail)
        : code{make_error_code(code)}
        , detail{std::move(detail)}
    {
    }

    std::string Error::message() const
    {
        if (detail.empty())
        {
            return code.message();
        }
        return std::format("{} ({})", code.message(), detail);
    }

    std::unexpected<Error> make_unexpected(Errc e, std::string detail)
    {
        return std::unexpected(Error{e, std::move(detail)});
    }
}
