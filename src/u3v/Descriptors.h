#ifndef KICKCAM_U3V_DESCRIPTORS_H
#define KICKCAM_U3V_DESCRIPTORS_H

#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "kickcam/Error.h"
#include "kickcam/Discovery.h"
#include "usb/Usb.h"

namespace kickcam::u3v
{
    struct Endpoint
    {
        uint8_t interface;
        uint8_t address;
        uint16_t packet_size;
    };

    // String descriptor indices of the Device Info descriptor, 0 for none.
    struct Strings
    {
        uint8_t guid;
        uint8_t vendor;
        uint8_t model;
        uint8_t version;
        uint8_t serial;
        uint8_t user_name;
    };

    struct Function
    {
        uint8_t control; // interface number
        uint8_t command; // bulk OUT
        uint8_t ack;     // bulk IN
        uint16_t ack_packet_size;
        Strings strings;
        std::optional<Endpoint> event;
        std::optional<Endpoint> stream; // channel 0: the first streaming interface
    };

    // Expects sysfs device and configuration descriptors in order. Returns Errc::not_available if the selected
    // configuration lacks USB3 Vision, or Errc::protocol_error for malformed descriptors.
    result<Function> parse_descriptors(std::span<uint8_t const> descriptors, uint8_t configuration);

    // Replaces non-ASCII characters with '?'. Malformed descriptors return Errc::protocol_error.
    result<std::string> decode_string(std::span<uint8_t const> descriptor);

    // The identity strings, read on endpoint 0 in the first language of string descriptor 0. The GUID becomes an alias.
    result<Discovered> identify(usb::Usb& usb, Strings const& strings);
}

#endif
