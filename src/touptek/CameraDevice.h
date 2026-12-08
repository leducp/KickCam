#ifndef KICKCAM_TOUPTEK_CAMERA_DEVICE_H
#define KICKCAM_TOUPTEK_CAMERA_DEVICE_H

#include <memory>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Opening.h"
#include "kickcam/touptek/Device.h"
#include "kickcam/touptek/Stream.h"
#include "touptek/Model.h"
#include "touptek/Registers.h"
#include "touptek/VendorRequests.h"
#include "usb/Usb.h"

namespace kickcam::touptek
{
    constexpr uint8_t ENDPOINT = 0x81;

    class CameraDevice final : public Device
    {
    public:
        // The Altair 178C3 must have received the key over this USB connection.
        CameraDevice(std::unique_ptr<usb::Usb> usb, VendorRequests const& requests, Model const& model, Identity const& identity);

        usb::Usb& usb();
        VendorRequests& requests();
        Model const& model() const;
        Registers& registers();

        // Uncancelled transfers may still write to buffers. Keep them until device close and refuse new streams.
        void keep(std::vector<uint8_t> storage);
        bool stranded() const;

        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;
        result<std::string> xml() override;

    private:
        std::vector<std::vector<uint8_t>> kept_; // destroyed after usb_, whose closing kills the transfers
        std::unique_ptr<usb::Usb> usb_;
        VendorRequests requests_;
        Model const& model_;
        Registers registers_;
    };

    result<std::unique_ptr<Opening<Device>>> open_device(std::unique_ptr<usb::Usb> usb, Model const& model, std::string vendor,
                                                         std::string product);

    // limit: the usbfs budget in bytes, 0 for none.
    result<std::unique_ptr<Stream>> open_stream(Device& device, StreamOptions options, std::size_t limit);
}

#endif
