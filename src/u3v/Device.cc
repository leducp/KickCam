#include <array>
#include <limits>

#include "kickcam/bytes.h"
#include "u3v/Bootstrap.h"
#include "u3v/Manifest.h"
#include "u3v/UsbDevice.h"

namespace kickcam::u3v
{
    namespace
    {
        bool wraps(uint64_t base, uint64_t span)
        {
            return base > std::numeric_limits<uint64_t>::max() - span;
        }
    }

    UsbDevice::UsbDevice(std::unique_ptr<usb::Usb> usb, Function const& function)
        : usb_{std::move(usb)}
        , control_{*usb_, function.command, function.ack, function.ack_packet_size}
    {
    }

    result<void> UsbDevice::read(uint64_t address, std::span<uint8_t> data)
    {
        return control_.read(address, data);
    }

    result<void> UsbDevice::write(uint64_t address, std::span<uint8_t const> data)
    {
        return control_.write(address, data);
    }

    result<std::string> UsbDevice::xml()
    {
        if (not xml_reads_)
        {
            xml_reads_.emplace(*this, control_.max_read());
        }
        xml_reads_->rerun();
        auto xml = read_xml(*xml_reads_, manifest_);
        if (xml or xml.error() != Errc::again)
        {
            xml_reads_->clear();
        }
        return xml;
    }

    result<void> UsbDevice::open(Function const& function)
    {
        auto version = control_.resync();
        if (not version)
        {
            return std::unexpected(version.error());
        }
        uint64_t capability = 0;
        uint64_t response_time = 0;
        auto done = fetch(bootstrap::DEVICE_CAPABILITY, 8, capability);
        if (done)
        {
            done = fetch(bootstrap::RESPONSE_TIME, 4, response_time);
        }
        if (done)
        {
            done = fetch(bootstrap::MANIFEST, 8, manifest_);
        }
        if (not done)
        {
            return done;
        }
        control_.set_response_time(milliseconds{response_time});
        bool const strict = (*version & 0xFFFF) >= 3;
        if ((*version >> 16) != 1 or (capability & bootstrap::CAPABILITY_SBRM) == 0
            or (strict and (capability & bootstrap::CAPABILITY_MASK) != bootstrap::CAPABILITY_REQUIRED))
        {
            return make_unexpected(Errc::not_implemented);
        }

        uint64_t sbrm = 0;
        uint64_t u3v_version = 0;
        uint64_t u3vcp = 0;
        uint64_t max_command = 0;
        uint64_t max_ack = 0;
        uint64_t streams = 0;
        done = fetch(bootstrap::SBRM, 8, sbrm);
        if (done and wraps(sbrm, bootstrap::SBRM_SPAN))
        {
            return make_unexpected(Errc::protocol_error);
        }
        if (done)
        {
            done = fetch(sbrm + bootstrap::U3V_VERSION, 4, u3v_version);
        }
        if (done)
        {
            done = fetch(sbrm + bootstrap::U3VCP_CAPABILITY, 8, u3vcp);
        }
        if (done)
        {
            done = fetch(sbrm + bootstrap::MAX_COMMAND, 4, max_command);
        }
        if (done)
        {
            done = fetch(sbrm + bootstrap::MAX_ACK, 4, max_ack);
        }
        if (done)
        {
            done = fetch(sbrm + bootstrap::STREAM_CHANNELS, 4, streams);
        }
        if (not done)
        {
            return done;
        }
        if ((u3v_version >> 16) != 1)
        {
            return make_unexpected(Errc::not_implemented);
        }
        if (max_command < READ_SIZE or max_ack <= HEADER_SIZE)
        {
            return make_unexpected(Errc::protocol_error);
        }
        control_.set_limits(static_cast<uint32_t>(max_command), static_cast<uint32_t>(max_ack));

        // A previous owner may have left the stream or the events enabled.
        if ((u3vcp & bootstrap::SIRM_AVAILABLE) != 0 and streams >= 1 and function.stream)
        {
            uint64_t sirm = 0;
            done = fetch(sbrm + bootstrap::SIRM, 8, sirm);
            if (done and wraps(sirm, bootstrap::SIRM_SPAN))
            {
                return make_unexpected(Errc::protocol_error);
            }
            if (done)
            {
                done = put(sirm + bootstrap::SI_CONTROL, 0);
            }
            if (done)
            {
                done = reset(function.stream->address);
            }
            if (done)
            {
                channel_ = Channel{sirm, *function.stream};
            }
        }
        if (done and (u3vcp & bootstrap::EIRM_AVAILABLE) != 0 and function.event)
        {
            uint64_t eirm = 0;
            done = fetch(sbrm + bootstrap::EIRM, 8, eirm);
            if (done and wraps(eirm, bootstrap::EIRM_SPAN))
            {
                return make_unexpected(Errc::protocol_error);
            }
            if (done)
            {
                done = put(eirm + bootstrap::EI_CONTROL, 0);
            }
            if (done)
            {
                done = reset(function.event->address);
            }
        }
        return done;
    }

    result<void> UsbDevice::fetch(uint64_t address, std::size_t size, uint64_t& value)
    {
        std::array<uint8_t, 8> bytes{};
        auto done = control_.read(address, std::span{bytes}.first(size));
        value = load<std::endian::little>(std::span{bytes}.first(size));
        return done;
    }

    result<void> UsbDevice::put(uint64_t address, uint32_t value)
    {
        std::array<uint8_t, 4> bytes{};
        store<std::endian::little, uint32_t>(bytes.data(), value);
        return control_.write(address, bytes);
    }

    usb::Usb& UsbDevice::usb()
    {
        return *usb_;
    }

    std::optional<Channel> const& UsbDevice::channel() const
    {
        return channel_;
    }

    bool UsbDevice::attached() const
    {
        return attached_;
    }

    void UsbDevice::attach(bool attached)
    {
        attached_ = attached;
    }

    void UsbDevice::keep(std::vector<uint8_t> storage)
    {
        kept_.push_back(std::move(storage));
    }

    bool UsbDevice::stranded() const
    {
        return not kept_.empty();
    }

    result<void> UsbDevice::reset(uint8_t endpoint)
    {
        auto done = halt(*usb_, endpoint);
        if (done)
        {
            done = usb_->clear_halt(endpoint);
        }
        return done;
    }

    result<std::unique_ptr<Device>> open_device(std::unique_ptr<usb::Usb> usb, Function const& function)
    {
        auto device = std::make_unique<UsbDevice>(std::move(usb), function);
        auto opened = device->open(function);
        if (not opened)
        {
            return std::unexpected(opened.error());
        }
        return device;
    }
}
