#include "GencpStatus.h"
#include "kickcam/Error.h"

namespace kickcam::gencp
{
    std::error_code status_error(uint16_t status)
    {
        switch (status)
        {
            case 0x8001: { return Errc::not_implemented; }
            case 0x8002: { return Errc::invalid_parameter; }
            case 0x8003: { return Errc::invalid_address; }
            case 0x8004: { return Errc::write_protect; }
            case 0x8005: { return Errc::bad_alignment; }
            case 0x8006: { return Errc::access_denied; }
            case 0x8007: { return Errc::busy; }
            default:     { return Errc::device_error; }
        }
    }
}
