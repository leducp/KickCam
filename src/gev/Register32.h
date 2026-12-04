#ifndef KICKCAM_GEV_REGISTER32_H
#define KICKCAM_GEV_REGISTER32_H

#include <cstdint>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"

namespace kickcam::gev
{
    // A 32-bit register, big-endian as GigE Vision bootstrap registers are.
    result<uint32_t> read32(genapi::Port& port, uint64_t address);
    result<void> write32(genapi::Port& port, uint64_t address, uint32_t value);
}

#endif
