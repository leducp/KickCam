#ifndef KICKCAM_DEVICE_INFO_H
#define KICKCAM_DEVICE_INFO_H

#include <string>

namespace kickcam
{
    struct DeviceInfo
    {
        std::string vendor;
        std::string model;
        std::string serial;
        std::string version;
        std::string user_name;
    };
}

#endif
