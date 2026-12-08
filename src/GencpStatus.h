#ifndef KICKCAM_GENCP_STATUS_H
#define KICKCAM_GENCP_STATUS_H

#include <cstdint>
#include <system_error>

namespace kickcam::gencp
{
    // Status codes 0x8001..0x8007 have the same meaning in GenCP 1.3.1 section 4.3.2.1 and GigE Vision 2.2 table 19-1.
    // Other errors map to device_error.
    std::error_code status_error(uint16_t status);
}

#endif
