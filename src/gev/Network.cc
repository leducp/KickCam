#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>

#include "kickcam/gev/Network.h"

namespace kickcam::gev
{
    namespace
    {
        std::unexpected<std::error_code> last_error()
        {
            return std::unexpected(std::error_code{errno, std::system_category()});
        }

        // Runs the interface ioctl on a throwaway socket, the handle these requests need.
        std::expected<ifreq, std::error_code> interface_request(uint32_t interface_index, unsigned long request, ifreq data)
        {
            if (::if_indextoname(interface_index, data.ifr_name) == nullptr)
            {
                return last_error();
            }
            int const fd = ::socket(AF_INET, SOCK_DGRAM, 0);
            if (fd < 0)
            {
                return last_error();
            }
            int const result = ::ioctl(fd, request, &data);
            int const error = errno;
            ::close(fd);
            if (result < 0)
            {
                return std::unexpected(std::error_code{error, std::system_category()});
            }
            return data;
        }
    }

    std::expected<uint32_t, std::error_code> interface_mtu(uint32_t interface_index)
    {
        auto answer = interface_request(interface_index, SIOCGIFMTU, ifreq{});
        if (not answer)
        {
            return std::unexpected(answer.error());
        }
        return static_cast<uint32_t>(answer->ifr_mtu);
    }

    std::expected<void, std::error_code> set_interface_mtu(uint32_t interface_index, uint32_t mtu)
    {
        ifreq data{};
        data.ifr_mtu = static_cast<int>(mtu);
        return interface_request(interface_index, SIOCSIFMTU, data).transform([](auto) {});
    }
}
