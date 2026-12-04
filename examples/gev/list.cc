// Lists the GigE Vision cameras on every network interface.

#include <format>
#include <iostream>

#include "kickcam/duration.h"
#include "kickcam/gev/Discovery.h"

using namespace kickcam;

int main()
{
    // Cameras answer within a second (GigE Vision lets them wait up to 1 s before answering).
    auto devices = gev::discover(1s);
    if (not devices)
    {
        std::cerr << std::format("discovery: {}\n", devices.error().message());
        return 1;
    }
    for (auto const& device : *devices)
    {
        std::cout << std::format("{} {} serial {} at {}\n", device.info.vendor, device.info.model, device.info.serial,
                                 gev::to_string(device.control.address));
    }
    return 0;
}
