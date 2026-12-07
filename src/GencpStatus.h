#ifndef KICKCAM_GENCP_STATUS_H
#define KICKCAM_GENCP_STATUS_H

#include <cstdint>
#include <system_error>

namespace kickcam::gencp
{
    // Maps a GenCP or GVCP error status to the KickCam error category. Only 0x8001..0x8007 mean the same in both
    // protocols; any other status gives device_error.
    std::error_code status_error(uint16_t status);
}

#endif
