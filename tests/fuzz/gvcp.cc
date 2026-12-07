#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>

#include "gev/Gvcp.h"

using namespace kickcam::gev;

extern "C" int LLVMFuzzerTestOneInput(uint8_t const* data, std::size_t size)
{
    std::span const datagram{data, size};
    auto ack = gvcp::decode(datagram);
    if (ack)
    {
        std::ignore = gvcp::decode_discovery(*ack, {});
    }
    auto command = gvcp::decode_command(datagram);
    if (command)
    {
        std::ignore = gvcp::decode_resend(*command);
    }
    return 0;
}
