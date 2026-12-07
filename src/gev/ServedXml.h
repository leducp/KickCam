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
        std::string url; // Local:kickcam_<model>_<hash>.xml;10000;<exact size hex>
    };

    // The XML a bridge serves for a source KickCam describes (VirtualDevice, registers from 0x1000_0000): the source's
    // features plus the GigE Vision transport features on the bootstrap registers. Fails naming the node when the
    // source already defines a name it adds.
    result<ServedXml, std::string> serve_xml(std::string_view source, uint16_t max_packet_size, bool extended_ids_only);
}

#endif
