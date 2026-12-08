#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <thread>
#include <tuple>

#include "common/FakePlayerOne.h"
#include "common/helpers.h"
#include "kickcam/bytes.h"

namespace kickcam
{
    namespace
    {
        constexpr uint8_t OUT = 0x40;
        constexpr std::size_t PACKET = 1024;
    }

    FakePlayerOne::FakePlayerOne()
        : completions_{::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)}
    {
        pending_.reserve(usb::Usb::SLOTS);
        completed_.reserve(usb::Usb::SLOTS);
    }

    FakePlayerOne::~FakePlayerOne()
    {
        ::close(completions_);
    }

    uint8_t FakePlayerOne::pixel(uint32_t frame, std::size_t i)
    {
        return static_cast<uint8_t>(i * 7 + i / 251 + frame * 13);
    }

    result<std::size_t> FakePlayerOne::control(usb::Setup setup, std::span<uint8_t> data, milliseconds)
    {
        requests.push_back({setup.request_type, setup.request, setup.value, setup.index, {data.begin(), data.end()}, steady_clock::now()});
        if (fails and fails(requests.back()))
        {
            return make_unexpected(Errc::device_error);
        }
        if (setup.request_type != OUT)
        {
            std::ranges::fill(data, 0);
            switch (setup.request)
            {
                case 0xA2: { data[0] = BRIDGE; break; }
                case 0xA3: { std::copy_n(serial.begin(), std::min(serial.size(), data.size()), data.begin()); break; }
                case 0xA8:
                {
                    store<std::endian::little>(data.data(), static_cast<uint16_t>(temperature));
                    for (std::size_t word = 1; word < 4; ++word)
                    {
                        store<std::endian::little>(data.data() + 2 * word, static_cast<uint16_t>(-3000));
                    }
                    break;
                }
                case 0xC2:
                {
                    if (setup.index == 0x2B)
                    {
                        constexpr std::array<uint8_t, 5> version{0x0c, 0x01, 0x15, 0x02, 0x00};
                        std::copy_n(version.begin(), std::min(version.size(), data.size()), data.begin());
                    }
                    break;
                }
                default: { break; }
            }
            return data.size();
        }

        if (setup.request == 0xC1 and setup.index == 0x0C)
        {
            payload_ = load<std::endian::little, uint32_t>(data.data() + 4) * 4;
        }
        if (setup.request != 0xC0)
        {
            return data.size();
        }
        uint8_t const value = static_cast<uint8_t>(setup.value);
        switch (setup.index)
        {
            case 0x00:
            {
                if (value == 0x10)
                {
                    streaming_ = true;
                    started = steady_clock::now();
                    ++starts;
                    frame_ = 0;
                    credits_ = 0;
                    bytes_.clear();
                    position_ = 0;
                }
                else if (value == 0x00 and streaming_)
                {
                    streaming_ = false;
                    if (not pending_.empty() and pending_.front().filled > 0)
                    {
                        complete(0);
                    }
                    bytes_.clear();
                    position_ = 0;
                }
                break;
            }
            case 0x03: { long_mode_ = value == 1; break; }
            case 0x06:
            {
                phases.emplace_back(value, steady_clock::now());
                if (value == 0x00 and long_mode_ and streaming_)
                {
                    ++credits_;
                }
                break;
            }
            default: { break; }
        }
        return data.size();
    }

    result<std::size_t> FakePlayerOne::bulk(uint8_t, std::span<uint8_t>, milliseconds)
    {
        require(false, "FakePlayerOne: Player One makes no synchronous bulk transfer");
        return make_unexpected(Errc::not_implemented);
    }

    result<void> FakePlayerOne::clear_halt(uint8_t)
    {
        require(false, "FakePlayerOne: Player One clears no halt");
        return make_unexpected(Errc::not_implemented);
    }

    result<void> FakePlayerOne::submit(std::size_t slot, uint8_t, std::span<uint8_t> buffer)
    {
        pending_.push_back({slot, buffer, 0});
        std::size_t bytes = 0;
        for (Pending const& transfer : pending_)
        {
            bytes += transfer.buffer.size();
        }
        peak_bytes = std::max(peak_bytes, bytes);
        return {};
    }

    result<usb::Completion> FakePlayerOne::reap(steady_clock::time_point deadline)
    {
        if (reap_error)
        {
            return std::unexpected(reap_error);
        }
        while (completed_.empty() and steady_clock::now() < deadline and progress())
        {
        }
        if (completed_.empty())
        {
            std::this_thread::sleep_until(deadline);
            return make_unexpected(Errc::timeout);
        }
        usb::Completion const completion = completed_.front();
        completed_.erase(completed_.begin());
        signal();
        return completion;
    }

    void FakePlayerOne::discard(std::size_t slot)
    {
        auto const found = std::ranges::find(pending_, slot, &Pending::slot);
        if (stuck or found == pending_.end())
        {
            return;
        }
        completed_.push_back({found->slot, found->filled, ENOENT});
        pending_.erase(found);
        signal();
    }

    pollfd FakePlayerOne::descriptor() const
    {
        return {completions_, POLLIN, 0};
    }

    result<void> FakePlayerOne::reset()
    {
        ++resets;
        return {};
    }

    std::size_t FakePlayerOne::in_flight() const
    {
        return pending_.size();
    }

    void FakePlayerOne::arrive(std::size_t packets)
    {
        for (std::size_t i = 0; i < packets and progress(); ++i)
        {
        }
    }

    void FakePlayerOne::next_frame()
    {
        while (skipped.contains(frame_))
        {
            ++frame_;
        }
        uint8_t const counter = static_cast<uint8_t>(frame_);
        bytes_.assign(payload_ + 16, 0);
        bytes_[0] = 0x77;
        bytes_[1] = 0xee;
        bytes_[2] = counter;
        bytes_[3] = 0x0c;
        for (std::size_t i = 0; i < payload_; ++i)
        {
            bytes_[12 + i] = pixel(frame_, i);
        }
        uint8_t* trailer = bytes_.data() + 12 + payload_;
        trailer[0] = 0x04;
        trailer[1] = counter;
        trailer[2] = 0x55;
        trailer[3] = 0xaa;
        if (bad_headers.contains(frame_))
        {
            bytes_[0] = 0;
        }
        if (bad_trailers.contains(frame_))
        {
            trailer[3] = 0;
        }
        if (truncated.contains(frame_))
        {
            bytes_.resize(bytes_.size() / 2 / PACKET * PACKET + 100);
        }
        ++frame_;
        position_ = 0;
    }

    bool FakePlayerOne::progress()
    {
        if (pending_.empty() or not streaming_)
        {
            return false;
        }
        if (position_ == bytes_.size())
        {
            if (long_mode_)
            {
                if (credits_ == 0)
                {
                    return false;
                }
                --credits_;
            }
            next_frame();
        }

        Pending& transfer = pending_.front();
        std::size_t const packet = std::min(PACKET, bytes_.size() - position_);
        std::size_t const space = transfer.buffer.size() - transfer.filled;
        std::size_t const taken = std::min(packet, space);
        std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(position_), taken, transfer.buffer.begin() + static_cast<std::ptrdiff_t>(transfer.filled));
        position_ += packet;
        transfer.filled += taken;
        if (position_ == bytes_.size())
        {
            ++frames_sent;
        }
        if (packet > space)
        {
            complete(EOVERFLOW);
        }
        else if (packet < PACKET or transfer.filled == transfer.buffer.size())
        {
            complete(0);
        }
        return true;
    }

    void FakePlayerOne::complete(int error)
    {
        Pending const transfer = pending_.front();
        pending_.erase(pending_.begin());
        completed_.push_back({transfer.slot, transfer.filled, error});
        signal();
    }

    void FakePlayerOne::signal()
    {
        uint64_t count = 0;
        std::ignore = ::read(completions_, &count, sizeof(count));
        if (not completed_.empty())
        {
            count = 1;
            std::ignore = ::write(completions_, &count, sizeof(count));
        }
    }
}
