#ifndef KICKCAM_U3V_DESCRIPTORS_H
#define KICKCAM_U3V_DESCRIPTORS_H

#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "kickcam/Error.h"
#include "kickcam/u3v/Discovery.h"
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

    // The first USB3 Vision function of a configuration.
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

    // descriptors: the device descriptor then those of every configuration, as sysfs gives them. Fails with
    // Errc::not_available when that configuration has no USB3 Vision function, Errc::protocol_error when a descriptor
    // is malformed.
    result<Function> parse_descriptors(std::span<uint8_t const> descriptors, uint8_t configuration);

    // A string descriptor's text, '?' for a character outside ASCII. Fails with Errc::protocol_error when malformed.
    result<std::string> decode_string(std::span<uint8_t const> descriptor);

    // The identity strings, read on endpoint 0 in the first language of string descriptor 0.
    result<Discovered> identify(usb::Usb& usb, Strings const& strings);
}

#endif
