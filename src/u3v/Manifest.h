#ifndef KICKCAM_U3V_MANIFEST_H
#define KICKCAM_U3V_MANIFEST_H

#include <cstdint>
#include <string>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"

namespace kickcam::u3v
{
    // Entries past it are not read.
    constexpr uint64_t MAX_MANIFEST_ENTRIES = 64;

    // The Device XML the GenCP manifest table at that address lists, plain or zipped, with schema major 1: the
    // highest schema minor, then the highest file version. Fails with Errc::invalid_xml when no entry qualifies.
    result<std::string> read_xml(genapi::Port& port, uint64_t table);
}

#endif
