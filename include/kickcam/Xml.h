#ifndef KICKCAM_XML_H
#define KICKCAM_XML_H

#include <expected>
#include <string>
#include <string_view>
#include <system_error>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"

namespace kickcam
{
    // Reads the GenICam XML a URL points to: Local:<file>;<address>;<length> (hexadecimal) through port, or
    // File:<path> on the host. A file named *.zip is unzipped. Fails with Errc::invalid_url when the URL does not
    // parse, and with Errc::not_implemented for http: URLs.
    result<std::string> read_xml(genapi::Port& port, std::string_view url);
}

#endif
