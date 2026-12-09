#ifndef KICKCAM_XML_H
#define KICKCAM_XML_H

#include <string>
#include <string_view>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"

namespace kickcam
{
    // Reads Local:<file>;<address>;<length> through port (hex address and length), or File:<path> on the host. Unzips
    // *.zip files. Returns Errc::invalid_url for malformed URLs, Errc::invalid_xml for a host file above 64 MiB and
    // Errc::not_implemented for http: URLs.
    result<std::string> read_xml(genapi::Port& port, std::string_view url);
}

#endif
