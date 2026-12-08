#include <fcntl.h>
#include <linux/usbdevice_fs.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cerrno>
#include <format>
#include <tuple>
#include <vector>

#include "SysfsAttribute.h"
#include "System.h"
#include "usb/Usbfs.h"

namespace kickcam::usb
{
    namespace
    {
        int io(int fd, unsigned long request, void* argument)
        {
            int done;
            do
            {
                done = ::ioctl(fd, request, argument);
            } while (done < 0 and errno == EINTR);
            return done;
        }

        class Usbfs final : public Usb
        {
        public:
            Usbfs(int fd, unsigned int configuration, std::span<uint8_t const> interfaces)
                : fd_{fd}
                , configuration_{configuration}
                , interfaces_(interfaces.begin(), interfaces.end())
            {
            }

            ~Usbfs() override
            {
                // Releasing an interface kills its transfers. usbfs copies at reap, so the buffers are safe after
                // release.
                release();
                ::close(fd_);
            }

            result<void> claim(bool configure)
            {
                if (configure and io(fd_, USBDEVFS_SETCONFIGURATION, &configuration_) < 0)
                {
                    return std::unexpected(usb_error(errno));
                }
                for (unsigned int& interface : interfaces_)
                {
                    if (io(fd_, USBDEVFS_CLAIMINTERFACE, &interface) < 0)
                    {
                        return std::unexpected(usb_error(errno));
                    }
                }
                return {};
            }

            result<std::size_t> control(Setup setup, std::span<uint8_t> data, milliseconds timeout) override
            {
                usbdevfs_ctrltransfer transfer{};
                transfer.bRequestType = setup.request_type;
                transfer.bRequest = setup.request;
                transfer.wValue = setup.value;
                transfer.wIndex = setup.index;
                transfer.wLength = static_cast<uint16_t>(data.size());
                transfer.timeout = static_cast<uint32_t>(timeout.count());
                transfer.data = data.data();
                int const done = io(fd_, USBDEVFS_CONTROL, &transfer);
                if (done < 0)
                {
                    return std::unexpected(usb_error(errno));
                }
                return static_cast<std::size_t>(done);
            }

            result<std::size_t> bulk(uint8_t endpoint, std::span<uint8_t> data, milliseconds timeout) override
            {
                usbdevfs_bulktransfer transfer{};
                transfer.ep = endpoint;
                transfer.len = static_cast<unsigned int>(data.size());
                transfer.timeout = static_cast<unsigned int>(timeout.count());
                transfer.data = data.data();
                int const done = io(fd_, USBDEVFS_BULK, &transfer);
                if (done < 0)
                {
                    if (errno == EPIPE)
                    {
                        return std::unexpected(std::make_error_code(std::errc::broken_pipe));
                    }
                    return std::unexpected(usb_error(errno));
                }
                return static_cast<std::size_t>(done);
            }

            result<void> clear_halt(uint8_t endpoint) override
            {
                unsigned int value = endpoint;
                if (io(fd_, USBDEVFS_CLEAR_HALT, &value) < 0)
                {
                    return std::unexpected(usb_error(errno));
                }
                return {};
            }

            result<void> submit(std::size_t slot, uint8_t endpoint, std::span<uint8_t> buffer) override
            {
                assert(slot < SLOTS);
                usbdevfs_urb& urb = urbs_[slot];
                urb = {};
                urb.type = USBDEVFS_URB_TYPE_BULK;
                urb.endpoint = endpoint;
                urb.buffer = buffer.data();
                urb.buffer_length = static_cast<int>(buffer.size());
                if (io(fd_, USBDEVFS_SUBMITURB, &urb) < 0)
                {
                    return std::unexpected(usb_error(errno));
                }
                return {};
            }

            result<Completion> reap(steady_clock::time_point deadline) override
            {
                while (true)
                {
                    usbdevfs_urb* urb = nullptr;
                    if (io(fd_, USBDEVFS_REAPURBNDELAY, &urb) == 0)
                    {
                        Completion completion{};
                        completion.slot = static_cast<std::size_t>(urb - urbs_.data());
                        completion.length = static_cast<std::size_t>(urb->actual_length);
                        completion.error = -urb->status;
                        return completion;
                    }
                    if (errno != EAGAIN)
                    {
                        return std::unexpected(usb_error(errno));
                    }

                    nanoseconds const left = deadline - steady_clock::now();
                    if (left <= 0ns)
                    {
                        return make_unexpected(Errc::timeout);
                    }
                    timespec const limit = timespec_of(left);
                    pollfd ready{fd_, POLLOUT, 0};
                    if (::ppoll(&ready, 1, &limit, nullptr) < 0 and errno != EINTR)
                    {
                        return last_error();
                    }
                    if ((ready.revents & (POLLERR | POLLHUP)) != 0 and (ready.revents & POLLOUT) == 0)
                    {
                        return make_unexpected(Errc::device_lost);
                    }
                }
            }

            void discard(std::size_t slot) override
            {
                assert(slot < SLOTS);
                // EINVAL when the transfer already finished: it is reaped anyway.
                std::ignore = io(fd_, USBDEVFS_DISCARDURB, &urbs_[slot]);
            }

            pollfd descriptor() const override
            {
                return {fd_, POLLOUT, 0};
            }

            result<void> reset() override
            {
                release();
                return claim(true);
            }

        private:
            // EINVAL for an interface a failed claim left unclaimed.
            void release()
            {
                for (unsigned int& interface : interfaces_)
                {
                    std::ignore = io(fd_, USBDEVFS_RELEASEINTERFACE, &interface);
                }
            }

            int fd_;
            unsigned int configuration_;
            std::vector<unsigned int> interfaces_;
            std::array<usbdevfs_urb, SLOTS> urbs_{};
        };
    }

    std::error_code usb_error(int error)
    {
        switch (error)
        {
            case ENODEV:
            case ESHUTDOWN: { return Errc::device_lost; }
            case ETIMEDOUT: { return Errc::timeout; }
            case EACCES:
            case EPERM:
            case EBUSY:     { return Errc::access_denied; }
            case EPIPE:
            case EPROTO:
            case EILSEQ:    { return Errc::device_error; }
            default:        { return std::error_code{error, std::system_category()}; }
        }
    }

    result<std::unique_ptr<Usb>> open_usbfs(std::string const& path, uint8_t configuration,
                                            std::span<uint8_t const> interfaces, bool configure)
    {
        auto opened = open_node(path, O_RDWR | O_CLOEXEC);
        if (not opened)
        {
            return std::unexpected(opened.error());
        }
        auto usb = std::make_unique<Usbfs>(*opened, configuration, interfaces);
        auto claimed = usb->claim(configure);
        if (not claimed)
        {
            return std::unexpected(claimed.error());
        }
        return usb;
    }

    std::size_t usbfs_limit()
    {
        int megabytes = decimal_attribute("/sys/module/usbcore/parameters/usbfs_memory_mb");
        if (megabytes < 0)
        {
            megabytes = 16;
        }
        return static_cast<std::size_t>(megabytes) << 20;
    }

    result<std::vector<Port>> ports()
    {
        namespace fs = std::filesystem;
        std::vector<Port> found;
        std::error_code error;
        fs::directory_iterator it{"/sys/bus/usb/devices", error};
        if (error == std::errc::no_such_file_or_directory)
        {
            return found;
        }
        for (; not error and it != fs::directory_iterator{}; it.increment(error))
        {
            fs::path const sysfs = it->path();
            std::string name = sysfs.filename().string();
            int const bus = decimal_attribute(sysfs / "busnum");
            int const address = decimal_attribute(sysfs / "devnum");
            if (name.find(':') == std::string::npos and bus >= 0 and address >= 0)
            {
                found.push_back({sysfs, std::format("/dev/bus/usb/{:03}/{:03}", bus, address), std::move(name)});
            }
        }
        if (error)
        {
            return std::unexpected(error);
        }
        std::ranges::sort(found, {}, &Port::name);
        return found;
    }
}
