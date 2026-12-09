#ifndef KICKCAM_GEV_REGISTER32_H
#define KICKCAM_GEV_REGISTER32_H

#include <cstdint>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"

namespace kickcam::gev
{
    // A 32-bit register, big-endian as GigE Vision bootstrap registers are.
    result<uint32_t> read32(genapi::Port& port, uint64_t address);

    // For registers a device may lack: Errc::invalid_address or Errc::not_implemented reads as 0.
    result<uint32_t> read_optional32(genapi::Port& port, uint64_t address);
    result<void> write32(genapi::Port& port, uint64_t address, uint32_t value);
}

#endif
