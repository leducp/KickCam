#ifndef KICKCAM_GEV_SERVED_XML_H
#define KICKCAM_GEV_SERVED_XML_H

#include <cstdint>
#include <string>
#include <string_view>

#include "kickcam/Error.h"

namespace kickcam::gev
{
    struct ServedXml
    {
        std::string xml;
        std::string url; // Local:kickcam_<model>_<hash>.xml;<address hex>;<exact size hex>
    };

    // Adds GigE Vision bootstrap features to XML served at address, for VirtualRegisters registers starting at
    // 0x1000'0000. A name conflict reports the source node.
    result<ServedXml, std::string> serve_xml(std::string_view source, uint64_t address, uint16_t max_packet_size, bool extended_ids_only);
}

#endif
