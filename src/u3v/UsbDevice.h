#ifndef KICKCAM_U3V_USB_DEVICE_H
#define KICKCAM_U3V_USB_DEVICE_H

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/u3v/Device.h"
#include "kickcam/u3v/Stream.h"
#include "u3v/Control.h"
#include "u3v/Descriptors.h"
#include "usb/Usb.h"

namespace kickcam::u3v
{
    // Stream channel 0.
    struct Channel
    {
        uint64_t sirm;
        Endpoint endpoint;
    };

    class UsbDevice final : public Device
    {
    public:
        UsbDevice(std::unique_ptr<usb::Usb> usb, Function const& function);

        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;
        result<std::string> xml() override;

        // The open sequence.
        result<void> open(Function const& function);

        // A little-endian register of up to 8 bytes.
        result<void> fetch(uint64_t address, std::size_t size, uint64_t& value);
        result<void> put(uint64_t address, uint32_t value);

        usb::Usb& usb();
        std::optional<Channel> const& channel() const; // none on a device without streaming

        // Whether a stream uses the channel.
        bool attached() const;
        void attach(bool attached);

        // Memory that transfers a stream could not cancel may still be written into, kept until the device closes.
        // The channel takes no other stream meanwhile.
        void keep(std::vector<uint8_t> storage);
        bool stranded() const;

    private:
        // The device drops what it held for the endpoint and returns to idle.
        result<void> reset(uint8_t endpoint);

        std::vector<std::vector<uint8_t>> kept_; // destroyed after usb_, whose closing kills the transfers
        std::unique_ptr<usb::Usb> usb_;
        Control control_;
        uint64_t manifest_{0};
        std::optional<Channel> channel_;
        bool attached_{false};
    };

    // The open sequence on a function whose interfaces usb claimed. Also fails with Errc::protocol_error when the
    // device's maximum command size cannot hold a READMEM or its maximum acknowledge size any data.
    result<std::unique_ptr<Device>> open_device(std::unique_ptr<usb::Usb> usb, Function const& function);

    // limit: the usbfs budget in bytes, 0 for none.
    result<std::unique_ptr<Stream>> open_stream(Device& device, StreamOptions options, std::size_t limit);
}

#endif
