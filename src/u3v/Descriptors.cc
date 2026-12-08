#include <array>
#include <utility>

#include "kickcam/bytes.h"
#include "u3v/Descriptors.h"

namespace kickcam::u3v
{
    namespace
    {
        constexpr uint8_t CONFIGURATION = 0x02;
        constexpr uint8_t STRING = 0x03;
        constexpr uint8_t INTERFACE = 0x04;
        constexpr uint8_t ENDPOINT = 0x05;
        constexpr uint8_t ASSOCIATION = 0x0B;
        constexpr uint8_t DEVICE_INFO = 0x24;
        constexpr uint8_t BULK = 0x02;
        constexpr uint8_t IN = 0x80;

        constexpr uint8_t U3V_CLASS = 0xEF;
        constexpr uint8_t U3V_SUBCLASS = 0x05;

        enum class Role
        {
            none,
            control,
            event,
            stream,
        };

        constexpr milliseconds TIMEOUT = 1000ms;
    }

    result<Function> parse_descriptors(std::span<uint8_t const> descriptors, uint8_t configuration)
    {
        Function function{};
        bool selected = false;
        bool associated = false;
        bool described = false;
        uint8_t first = 0;
        uint8_t count = 0;
        uint8_t interface = 0;
        Role role = Role::none;
        std::size_t end = descriptors.size();
        for (std::size_t at = 0; at < end; at += descriptors[at])
        {
            if (end - at < 2 or descriptors[at] < 2 or descriptors[at] > end - at)
            {
                return make_unexpected(Errc::protocol_error);
            }
            std::span<uint8_t const> const d = descriptors.subspan(at, descriptors[at]);
            if (d[1] == CONFIGURATION)
            {
                if (selected)
                {
                    break;
                }
                if (d.size() >= 9 and d[5] == configuration)
                {
                    std::size_t const total = load<std::endian::little, uint16_t>(d.data() + 2);
                    if (total < d.size() or total > descriptors.size() - at)
                    {
                        return make_unexpected(Errc::protocol_error);
                    }
                    selected = true;
                    end = at + total;
                }
                continue;
            }
            if (not selected)
            {
                continue;
            }
            if (d[1] == ASSOCIATION and d.size() >= 8 and not associated and d[4] == U3V_CLASS and d[5] == U3V_SUBCLASS
                and d[6] == 0)
            {
                associated = true;
                first = d[2];
                count = d[3];
            }
            else if (d[1] == INTERFACE and d.size() >= 9)
            {
                interface = d[2];
                role = Role::none;
                // Alternate settings and foreign interfaces, even within the association, are ignored.
                if (associated and interface >= first and interface - first < count and d[3] == 0 and d[5] == U3V_CLASS
                    and d[6] == U3V_SUBCLASS)
                {
                    if (d[7] == 0)
                    {
                        role = Role::control;
                        function.control = interface;
                    }
                    else if (d[7] == 1)
                    {
                        role = Role::event;
                    }
                    else if (d[7] == 2 and not function.stream)
                    {
                        role = Role::stream;
                    }
                }
            }
            else if (d[1] == ENDPOINT and d.size() >= 7 and (d[3] & 0x03) == BULK)
            {
                Endpoint const endpoint{interface, d[2], static_cast<uint16_t>(load<std::endian::little, uint16_t>(d.data() + 4) & 0x7FF)};
                bool const in = (endpoint.address & IN) != 0;
                if (role == Role::control and in)
                {
                    function.ack = endpoint.address;
                    function.ack_packet_size = endpoint.packet_size;
                }
                else if (role == Role::control)
                {
                    function.command = endpoint.address;
                }
                else if (role == Role::event and in)
                {
                    function.event = endpoint;
                }
                else if (role == Role::stream and in)
                {
                    function.stream = endpoint;
                }
            }
            else if (d[1] == DEVICE_INFO and d.size() >= 3 and d[2] == 0x01 and role == Role::control)
            {
                if (d.size() < 20)
                {
                    return make_unexpected(Errc::protocol_error);
                }
                function.strings = Strings{d[11], d[12], d[13], d[15], d[17], d[18]};
                described = true;
            }
        }
        if (not associated)
        {
            return make_unexpected(Errc::not_available);
        }
        if (not described or function.command == 0 or function.ack == 0 or function.ack_packet_size == 0)
        {
            return make_unexpected(Errc::protocol_error);
        }
        return function;
    }

    result<std::string> decode_string(std::span<uint8_t const> descriptor)
    {
        if (descriptor.size() < 2 or descriptor[1] != STRING or descriptor[0] > descriptor.size())
        {
            return make_unexpected(Errc::protocol_error);
        }
        std::string text;
        for (std::size_t at = 2; at + 1 < descriptor[0]; at += 2)
        {
            uint16_t const unit = load<std::endian::little, uint16_t>(descriptor.data() + at);
            if (unit == 0)
            {
                break;
            }
            if (unit < 0x80)
            {
                text += static_cast<char>(unit);
            }
            else
            {
                text += '?';
            }
        }
        return text;
    }

    result<Discovered> identify(usb::Usb& usb, Strings const& strings)
    {
        std::array<uint8_t, 255> descriptor{};
        auto read = usb.control({IN, 0x06, STRING << 8, 0}, descriptor, TIMEOUT);
        if (not read)
        {
            return std::unexpected(read.error());
        }
        if (*read < 4 or descriptor[1] != STRING)
        {
            return make_unexpected(Errc::protocol_error);
        }
        uint16_t const language = load<std::endian::little, uint16_t>(descriptor.data() + 2);

        Discovered found;
        std::string guid;
        std::array<std::pair<uint8_t, std::string*>, 6> const fields{{
            {strings.guid, &guid},
            {strings.vendor, &found.info.vendor},
            {strings.model, &found.info.model},
            {strings.version, &found.info.version},
            {strings.serial, &found.info.serial},
            {strings.user_name, &found.info.user_name},
        }};
        for (auto [index, text] : fields)
        {
            if (index == 0)
            {
                continue;
            }
            read = usb.control({IN, 0x06, static_cast<uint16_t>(STRING << 8 | index), language}, descriptor, TIMEOUT);
            if (not read)
            {
                return std::unexpected(read.error());
            }
            auto decoded = decode_string(std::span{descriptor}.first(*read));
            if (not decoded)
            {
                return std::unexpected(decoded.error());
            }
            *text = std::move(*decoded);
        }
        if (not guid.empty())
        {
            found.aliases.push_back(std::move(guid));
        }
        return found;
    }
}
