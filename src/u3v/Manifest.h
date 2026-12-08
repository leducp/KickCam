#ifndef KICKCAM_U3V_MANIFEST_H
#define KICKCAM_U3V_MANIFEST_H

#include <cstdint>
#include <string>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"

namespace kickcam::u3v
{
    constexpr uint64_t MAX_MANIFEST_ENTRIES = 64;

    // Selects plain or zipped Device XML with schema major 1, preferring the highest minor and then file version.
    // Returns Errc::invalid_xml if no entry qualifies.
    result<std::string> read_xml(genapi::Port& port, uint64_t table);
}

#endif
