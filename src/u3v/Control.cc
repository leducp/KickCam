#include <algorithm>
#include <cassert>
#include <limits>

#include "GencpStatus.h"
#include "kickcam/bytes.h"
#include "u3v/Control.h"
#include "u3v/Plan.h"

namespace kickcam::u3v
{
    namespace
    {
        // Covers any compliant device until its Maximum Device Response Time is read.
        constexpr milliseconds MAX_RESPONSE_TIME = 300ms;
        constexpr milliseconds MARGIN = 200ms;
        constexpr milliseconds MAX_EXTENSION{0xFFFF};
        constexpr std::size_t PENDING_SIZE = HEADER_SIZE + 4;
        constexpr std::size_t BOOTSTRAP_SIZE = 8;

        std::size_t reply_size(std::size_t expected, std::size_t packet_size)
        {
            return round_up(std::max(HEADER_SIZE + expected, PENDING_SIZE), packet_size);
        }
    }

    result<void> halt(usb::Usb& usb, uint8_t endpoint)
    {
        auto done = usb.control({0x02, 0x03, 0, endpoint}, {}, MAX_RESPONSE_TIME + MARGIN);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        return {};
    }

    Control::Control(usb::Usb& usb, uint8_t command, uint8_t ack, uint16_t packet_size)
        : usb_{usb}
        , command_endpoint_{command}
        , ack_endpoint_{ack}
        , packet_size_{packet_size}
        , timeout_{MAX_RESPONSE_TIME + MARGIN}
        , max_read_{BOOTSTRAP_SIZE}
        , max_write_{BOOTSTRAP_SIZE}
        , command_(WRITE_HEADER_SIZE + BOOTSTRAP_SIZE)
        , reply_(reply_size(BOOTSTRAP_SIZE, packet_size))
    {
    }

    void Control::set_response_time(milliseconds time)
    {
        timeout_ = std::min(time, MAX_RESPONSE_TIME) + MARGIN;
    }

    void Control::set_limits(uint32_t max_command, uint32_t max_ack)
    {
        assert(max_command >= READ_SIZE and max_ack > HEADER_SIZE);
        max_read_ = std::min<std::size_t>(max_ack - HEADER_SIZE, 0xFFFF);
        max_write_ = std::min<std::size_t>(max_command - WRITE_HEADER_SIZE, MAX_WRITE);
        command_.resize(WRITE_HEADER_SIZE + max_write_);
        reply_.resize(reply_size(max_read_, packet_size_));
    }

    uint16_t Control::next_id()
    {
        if (id_ == 0xFFFF)
        {
            id_ = 1;
        }
        else
        {
            ++id_;
        }
        return id_;
    }

    result<uint32_t> Control::resync()
    {
        auto done = halt(usb_, command_endpoint_);
        if (done)
        {
            done = halt(usb_, ack_endpoint_);
        }
        if (done)
        {
            done = usb_.clear_halt(command_endpoint_);
        }
        if (done)
        {
            done = usb_.clear_halt(ack_endpoint_);
        }
        if (not done)
        {
            return std::unexpected(done.error());
        }

        id_ = 0;
        encode_read(command_, 0, 0, 4);
        auto ack = exchange(READ_SIZE, READMEM, 0, 4);
        if (not ack)
        {
            if (ack.error() == std::errc::broken_pipe)
            {
                return make_unexpected(Errc::protocol_error);
            }
            return std::unexpected(ack.error());
        }
        if ((ack->status & STATUS_ERROR) != 0)
        {
            return std::unexpected(gencp::status_error(ack->status));
        }
        if (ack->data.size() != 4)
        {
            return make_unexpected(Errc::protocol_error);
        }
        return load<std::endian::little, uint32_t>(ack->data.data());
    }

    result<Ack> Control::exchange(std::size_t size, uint16_t command, uint16_t id, std::size_t expected)
    {
        auto sent = usb_.bulk(command_endpoint_, std::span{command_}.first(size), timeout_);
        if (not sent)
        {
            return std::unexpected(sent.error());
        }
        if (*sent != size)
        {
            return make_unexpected(Errc::protocol_error);
        }

        std::size_t const length = reply_size(expected, packet_size_);
        assert(length <= reply_.size());
        milliseconds wait = timeout_;
        milliseconds extended{0};
        while (true)
        {
            auto received = usb_.bulk(ack_endpoint_, std::span{reply_}.first(length), wait);
            if (not received)
            {
                return std::unexpected(received.error());
            }
            auto ack = decode_ack(std::span{reply_}.first(*received));
            if (not ack)
            {
                return ack;
            }
            if (ack->id != id)
            {
                return make_unexpected(Errc::protocol_error);
            }
            if (ack->command != PENDING_ACK)
            {
                if (ack->command != (command | 1))
                {
                    return make_unexpected(Errc::protocol_error);
                }
                return ack;
            }
            if (ack->data.size() != 4)
            {
                return make_unexpected(Errc::protocol_error);
            }
            milliseconds const extension{load<std::endian::little, uint16_t>(ack->data.data() + 2)};
            // Each wait lasts at least MARGIN: zero extensions must use up the budget too.
            extended += std::max(extension, MARGIN);
            if (extended > MAX_EXTENSION)
            {
                return make_unexpected(Errc::timeout);
            }
            // The USB3 Vision device times the extension from sending PENDING_ACK. Receipt is the closest host
            // timestamp.
            wait = extension + MARGIN;
        }
    }

    result<std::span<uint8_t const>> Control::transact(std::size_t size, uint16_t command, uint16_t id, std::size_t expected)
    {
        auto ack = exchange(size, command, id, expected);
        if (not ack)
        {
            return fail(ack.error());
        }
        if ((ack->status & STATUS_ERROR) == 0)
        {
            return ack->data;
        }
        // Only one command is outstanding, so a busy reply means the channel is out of sync.
        if (ack->status == STATUS_BUSY)
        {
            return fail(Errc::protocol_error);
        }
        return std::unexpected(gencp::status_error(ack->status));
    }

    std::unexpected<Error> Control::fail(Error error)
    {
        if (error == Errc::device_lost)
        {
            return std::unexpected(error);
        }
        auto synced = resync();
        if (not synced)
        {
            return std::unexpected(synced.error());
        }
        if (error == std::errc::broken_pipe)
        {
            return make_unexpected(Errc::protocol_error);
        }
        return std::unexpected(error);
    }

    std::size_t Control::max_read() const
    {
        return max_read_;
    }

    result<void> Control::read(uint64_t address, std::span<uint8_t> data)
    {
        if (data.size() > std::numeric_limits<uint64_t>::max() - address)
        {
            return make_unexpected(Errc::invalid_address);
        }
        for (std::size_t offset = 0; offset < data.size(); offset += max_read_)
        {
            std::size_t const size = std::min(max_read_, data.size() - offset);
            uint16_t const id = next_id();
            encode_read(command_, id, address + offset, static_cast<uint16_t>(size));
            auto received = transact(READ_SIZE, READMEM, id, size);
            if (not received)
            {
                return std::unexpected(received.error());
            }
            if (received->size() != size)
            {
                return fail(Errc::protocol_error);
            }
            std::ranges::copy(*received, data.begin() + static_cast<std::ptrdiff_t>(offset));
        }
        return {};
    }

    result<void> Control::write(uint64_t address, std::span<uint8_t const> data)
    {
        if (data.size() > std::numeric_limits<uint64_t>::max() - address)
        {
            return make_unexpected(Errc::invalid_address);
        }
        for (std::size_t offset = 0; offset < data.size(); offset += max_write_)
        {
            std::size_t const size = std::min(max_write_, data.size() - offset);
            uint16_t const id = next_id();
            encode_write(command_, id, address + offset, data.subspan(offset, size));
            auto received = transact(WRITE_HEADER_SIZE + size, WRITEMEM, id, 4);
            if (not received)
            {
                return std::unexpected(received.error());
            }
            if (received->size() != 4 or load<std::endian::little, uint16_t>(received->data() + 2) != size)
            {
                return fail(Errc::protocol_error);
            }
        }
        return {};
    }
}
