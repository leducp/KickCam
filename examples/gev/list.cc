// Lists the GigE Vision cameras on every network interface.

#include <print>

#include "kickcam/duration.h"
#include "kickcam/gev/Discovery.h"

using namespace kickcam;

int main()
{
    // Cameras answer within a second (GigE Vision lets them wait up to 1 s before answering).
    auto devices = gev::discover(1s);
    if (not devices)
    {
        std::println(stderr, "discovery: {}", devices.error().message());
        return 1;
    }
    for (auto const& device : *devices)
    {
        std::println("{} {} serial {} at {}", device.info.vendor, device.info.model, device.info.serial,
                                 gev::to_string(device.control.address));
    }
    return 0;
}
