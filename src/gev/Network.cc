#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#if defined(__linux__)
#include <netpacket/packet.h>
#else
#include <net/if_dl.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cstring>

#include "System.h"
#include "kickcam/Error.h"
#include "kickcam/gev/Network.h"

namespace kickcam::gev
{
    namespace
    {
        result<ifreq> interface_request(uint32_t interface_index, unsigned long request, ifreq data)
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
            int const status = ::ioctl(fd, request, &data);
            int const error = errno;
            ::close(fd);
            if (status < 0)
            {
                return std::unexpected(std::error_code{error, std::system_category()});
            }
            return data;
        }
    }

    result<uint32_t> interface_mtu(uint32_t interface_index)
    {
        auto answer = interface_request(interface_index, SIOCGIFMTU, ifreq{});
        if (not answer)
        {
            return std::unexpected(answer.error());
        }
        return static_cast<uint32_t>(answer->ifr_mtu);
    }

    result<void> set_interface_mtu(uint32_t interface_index, uint32_t mtu)
    {
        ifreq data{};
        data.ifr_mtu = static_cast<int>(mtu);
        return interface_request(interface_index, SIOCSIFMTU, data).transform([](auto) {});
    }

    result<std::vector<Interface>> interfaces()
    {
        ifaddrs* list = nullptr;
        if (::getifaddrs(&list) < 0)
        {
            return last_error();
        }
        std::vector<Interface> found;
        for (ifaddrs* entry = list; entry != nullptr; entry = entry->ifa_next)
        {
            // Linux lists an address with a label, such as eth0:1, under that label.
            std::string const name{entry->ifa_name, std::strcspn(entry->ifa_name, ":")};
            uint32_t const index = ::if_nametoindex(name.c_str());
            if (index == 0 or entry->ifa_addr == nullptr)
            {
                continue;
            }
            auto interface = std::ranges::find(found, index, &Interface::index);
            if (interface == found.end())
            {
                interface = found.insert(found.end(), {name, index, {}, 0, {}, false, false});
            }

            int const family = entry->ifa_addr->sa_family;
            if ((entry->ifa_flags & IFF_UP) != 0)
            {
                interface->up = true;
            }
            unsigned int const broadcast = IFF_UP | IFF_RUNNING | IFF_BROADCAST;
            if (family == AF_INET and (entry->ifa_flags & (broadcast | IFF_LOOPBACK)) == broadcast)
            {
                interface->broadcast = true;
            }
            if (family == AF_INET and entry->ifa_netmask != nullptr)
            {
                InterfaceAddress assigned;
                std::memcpy(assigned.address.bytes.data(), &reinterpret_cast<sockaddr_in const*>(entry->ifa_addr)->sin_addr, 4);
                std::memcpy(assigned.netmask.bytes.data(), &reinterpret_cast<sockaddr_in const*>(entry->ifa_netmask)->sin_addr, 4);
                interface->addresses.push_back(assigned);
            }
#if defined(__linux__)
            auto const* link = reinterpret_cast<sockaddr_ll const*>(entry->ifa_addr);
            if (family == AF_PACKET and link->sll_halen == interface->mac.bytes.size())
            {
                std::memcpy(interface->mac.bytes.data(), link->sll_addr, interface->mac.bytes.size());
            }
#else
            auto const* link = reinterpret_cast<sockaddr_dl const*>(entry->ifa_addr);
            if (family == AF_LINK and link->sdl_alen == interface->mac.bytes.size())
            {
                std::memcpy(interface->mac.bytes.data(), LLADDR(link), interface->mac.bytes.size());
            }
#endif
        }
        ::freeifaddrs(list);

        for (Interface& interface : found)
        {
            auto mtu = interface_mtu(interface.index);
            if (not mtu)
            {
                return std::unexpected(mtu.error());
            }
            interface.mtu = *mtu;
        }
        return found;
    }

    result<Interface> interface_of(Ipv4 address)
    {
        auto all = interfaces();
        if (not all)
        {
            return std::unexpected(all.error());
        }
        for (Interface& interface : *all)
        {
            if (std::ranges::contains(interface.addresses, address, &InterfaceAddress::address))
            {
                return std::move(interface);
            }
        }
        return make_unexpected(Errc::not_available);
    }
}
