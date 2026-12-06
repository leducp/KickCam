#include <fcntl.h>
#include <linux/usbdevice_fs.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <array>
#include <cassert>
#include <cerrno>
#include <tuple>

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
            Usbfs(int fd, unsigned int configuration, unsigned int interface)
                : fd_{fd}
                , configuration_{configuration}
                , interface_{interface}
            {
            }

            ~Usbfs() override
            {
                // Releasing the interface kills its transfers; usbfs copies data only at reap, so no buffer is
                // written afterwards.
                std::ignore = io(fd_, USBDEVFS_RELEASEINTERFACE, &interface_);
                ::close(fd_);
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
                    timespec limit{};
                    limit.tv_sec = static_cast<time_t>(left.count() / 1'000'000'000);
                    limit.tv_nsec = static_cast<long>(left.count() % 1'000'000'000);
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

            result<void> reset() override
            {
                std::ignore = io(fd_, USBDEVFS_RELEASEINTERFACE, &interface_);
                if (io(fd_, USBDEVFS_SETCONFIGURATION, &configuration_) < 0 or io(fd_, USBDEVFS_CLAIMINTERFACE, &interface_) < 0)
                {
                    return std::unexpected(usb_error(errno));
                }
                return {};
            }

        private:
            int fd_;
            unsigned int configuration_;
            unsigned int interface_;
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

    result<std::unique_ptr<Usb>> open_usbfs(std::string const& path, uint8_t configuration, uint8_t interface, bool configure)
    {
        int const fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0)
        {
            if (errno == ENOENT)
            {
                return make_unexpected(Errc::device_lost);
            }
            return std::unexpected(usb_error(errno));
        }
        unsigned int value = configuration;
        if (configure and io(fd, USBDEVFS_SETCONFIGURATION, &value) < 0)
        {
            std::error_code const error = usb_error(errno);
            ::close(fd);
            return std::unexpected(error);
        }
        unsigned int number = interface;
        if (io(fd, USBDEVFS_CLAIMINTERFACE, &number) < 0)
        {
            std::error_code const error = usb_error(errno);
            ::close(fd);
            return std::unexpected(error);
        }
        return std::make_unique<Usbfs>(fd, value, number);
    }
}
