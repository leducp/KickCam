#include <net/if.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

#include "kickcam/bytes.h"
#include "kickcam/gev/Server.h"
#include "gev/Gvcp.h"
#include "MemoryPort.h"

using namespace kickcam;
using namespace kickcam::gev;

// Datagrams, each a sender byte (one of two applications), a big-endian length and the bytes. The stream channel
// sends through the loopback interface only: the test packets and resends a fuzzed SCDA asks for leave no host.
extern "C" int LLVMFuzzerTestOneInput(uint8_t const* data, std::size_t size)
{
    if (size > 16 * 1024)
    {
        return -1;
    }
    uint32_t const loopback = ::if_nametoindex("lo");
    if (loopback == 0)
    {
        std::abort();
    }
    ServerOptions options;
    options.identity.control = {{{127, 0, 0, 1}}, 0, loopback};
    options.identity.netmask = {{255, 0, 0, 0}};
    options.first_url = "Local:device.xml;10000;100";
    genapi::MemoryPort device_space;
    device_space.memory.resize(0x11000);
    auto server = Server::open(options, device_space);
    if (not server)
    {
        std::abort();
    }

    std::span input{data, size};
    while (input.size() >= 3)
    {
        Endpoint const from{{{127, 0, 0, static_cast<uint8_t>(1 + (input[0] & 1))}}, 50000, loopback};
        std::size_t const length = std::min<std::size_t>({load<std::endian::big, uint16_t>(&input[1]), input.size() - 3, gvcp::MAX_PACKET});
        auto const datagram = input.subspan(3, length);
        input = input.subspan(3 + length);
        // What receive() passes on.
        if (gvcp::decode_command(datagram))
        {
            (*server)->answer({datagram, from});
        }
    }
    return 0;
}
