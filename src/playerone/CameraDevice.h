#ifndef KICKCAM_PLAYERONE_CAMERA_DEVICE_H
#define KICKCAM_PLAYERONE_CAMERA_DEVICE_H

#include <memory>
#include <string>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/playerone/Device.h"
#include "kickcam/playerone/Stream.h"
#include "playerone/Model.h"
#include "playerone/Registers.h"
#include "playerone/Requests.h"
#include "usb/Usb.h"

namespace kickcam::playerone
{
    constexpr uint8_t ENDPOINT = 0x81;

    class CameraDevice final : public Device
    {
    public:
        CameraDevice(std::unique_ptr<usb::Usb> usb, Model const& model, Identity const& identity);
        ~CameraDevice() override;

        usb::Usb& usb();
        Requests& requests();
        Model const& model() const;
        Registers& registers();

        // Memory that transfers a stream could not cancel may still be written into, kept until the device closes.
        // The device takes no other stream meanwhile.
        void keep(std::vector<uint8_t> storage);
        bool stranded() const;

        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;
        result<std::string> xml() override;

    private:
        std::vector<std::vector<uint8_t>> kept_; // destroyed after usb_, whose closing kills the transfers
        std::unique_ptr<usb::Usb> usb_;
        Requests requests_;
        Model const& model_;
        Registers registers_;
    };

    // The serial number, without its padding.
    result<std::string> read_serial(Requests& requests);

    // Reads the serial number and versions, then runs the open sequence.
    result<std::unique_ptr<Device>> open_device(std::unique_ptr<usb::Usb> usb, Model const& model, std::string vendor,
                                                std::string product);

    // limit: the usbfs budget in bytes, 0 for none.
    result<std::unique_ptr<Stream>> open_stream(Device& device, StreamOptions options, std::size_t limit);
}

#endif
