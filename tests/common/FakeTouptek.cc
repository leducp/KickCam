#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <print>
#include <thread>
#include <tuple>

#include "common/FakeTouptek.h"
#include "kickcam/bytes.h"
#include "touptek/VendorRequests.h"

namespace kickcam
{
    namespace
    {
        constexpr uint8_t OUT = 0x40;
        constexpr std::size_t PACKET = 1024;
        constexpr uint16_t FRAME_COUNT = 0x0A00;
        constexpr uint16_t CONTINUOUS = 0xffff;

        // The fake is the tests' oracle: a broken protocol rule stops the test in every build, not only with asserts.
        void require(bool holds, char const* rule)
        {
            if (not holds)
            {
                std::println(stderr, "FakeTouptek: {}", rule);
                std::abort();
            }
        }
    }

    FakeTouptek::FakeTouptek()
        : completions_{::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)}
    {
        pending_.reserve(usb::Usb::SLOTS);
        completed_.reserve(usb::Usb::SLOTS);
        small_.reserve(64);
    }

    FakeTouptek::~FakeTouptek()
    {
        ::close(completions_);
    }

    uint8_t FakeTouptek::pixel(uint32_t frame, std::size_t i)
    {
        return static_cast<uint8_t>(i * 7 + i / 251 + frame * 13);
    }

    uint16_t FakeTouptek::controller(uint16_t reg) const
    {
        return controllers_[reg];
    }

    uint8_t FakeTouptek::sensor(uint16_t reg) const
    {
        return sensors_[reg];
    }

    result<std::size_t> FakeTouptek::control(usb::Setup setup, std::span<uint8_t> data, milliseconds)
    {
        requests.push_back({setup.request_type, setup.request, setup.value, setup.index, {data.begin(), data.end()}, steady_clock::now()});
        if (unplugged)
        {
            return make_unexpected(Errc::device_lost);
        }
        if (fails and fails(requests.back()))
        {
            return make_unexpected(Errc::device_error);
        }
        if (setup.request_type == OUT)
        {
            if (static_cast<touptek::VendorRequest>(setup.request) == touptek::VendorRequest::run_state)
            {
                run_state_ = setup.value;
                woken_ = woken_ or setup.value == 1;
                if (setup.value == 3)
                {
                    frame_ = 0;
                    small_.insert(small_.begin(), stale.begin(), stale.end());
                    stale.clear();
                }
            }
            return 0;
        }

        std::ranges::fill(data, 0);
        uint16_t const reg = setup.index ^ key_;
        uint16_t const value = setup.value ^ key_;
        switch (static_cast<touptek::VendorRequest>(setup.request))
        {
            case touptek::VendorRequest::key:
            {
                key_ = static_cast<uint16_t>(setup.value >> 4 | setup.value << 12);
                keyed_ = true;
                data[0] = touptek::WRITTEN;
                return 1;
            }
            case touptek::VendorRequest::sensor:
            {
                require(keyed_, "register request before the key");
                sensors_[reg] = static_cast<uint8_t>(value);
                data[0] = written;
                return 1;
            }
            case touptek::VendorRequest::controller:
            {
                require(keyed_, "register request before the key");
                controllers_[reg] = value;
                if (reg == FRAME_COUNT)
                {
                    frames_left_ = value;
                    if (value != 0)
                    {
                        small_.push_back(4);
                    }
                }
                data[0] = written;
                return 1;
            }
            case touptek::VendorRequest::read:
            {
                require(keyed_, "register request before the key");
                uint16_t answer = 0x0501;
                if (reg == 0xffff)
                {
                    answer = 0x9999;
                    if (woken_)
                    {
                        answer = 0x0b23;
                    }
                }
                store<std::endian::little>(data.data(), answer);
                return 2;
            }
            case touptek::VendorRequest::eeprom:
            {
                std::vector<uint8_t> eeprom(8192, 0x5A);
                store<std::endian::little>(eeprom.data(), serial_offset);
                std::ranges::fill_n(eeprom.begin() + serial_offset, 32, 0);
                std::ranges::copy(serial, eeprom.begin() + serial_offset);
                std::copy_n(eeprom.begin() + setup.value, data.size(), data.begin());
                return data.size();
            }
            case touptek::VendorRequest::firmware:
            case touptek::VendorRequest::hardware:
            {
                std::string const* text = &hardware;
                if (static_cast<touptek::VendorRequest>(setup.request) == touptek::VendorRequest::firmware)
                {
                    text = &firmware;
                }
                std::ranges::copy(*text, data.begin());
                return std::min(data.size(), text->size() + 1);
            }
            case touptek::VendorRequest::temperature:
            {
                store<std::endian::big>(data.data(), temperature);
                return 2;
            }
            default:
            {
                return data.size();
            }
        }
    }

    result<std::size_t> FakeTouptek::bulk(uint8_t, std::span<uint8_t>, milliseconds)
    {
        require(false, "Touptek makes no synchronous bulk transfer");
        return make_unexpected(Errc::not_implemented);
    }

    result<void> FakeTouptek::clear_halt(uint8_t)
    {
        require(false, "Touptek clears no halt");
        return make_unexpected(Errc::not_implemented);
    }

    result<void> FakeTouptek::submit(std::size_t slot, uint8_t, std::span<uint8_t> buffer)
    {
        if (unplugged)
        {
            return make_unexpected(Errc::device_lost);
        }
        pending_.push_back({slot, buffer, 0});
        std::size_t bytes = 0;
        for (Pending const& transfer : pending_)
        {
            bytes += transfer.buffer.size();
        }
        peak_bytes = std::max(peak_bytes, bytes);
        return {};
    }

    result<usb::Completion> FakeTouptek::reap(steady_clock::time_point deadline)
    {
        if (reap_error)
        {
            return std::unexpected(reap_error);
        }
        if (unplugged and completed_.empty())
        {
            return make_unexpected(Errc::device_lost);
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

    void FakeTouptek::discard(std::size_t slot)
    {
        auto const found = std::ranges::find(pending_, slot, &Pending::slot);
        if (stuck or found == pending_.end())
        {
            return;
        }
        ++discards;
        completed_.push_back({found->slot, found->filled, ENOENT});
        pending_.erase(found);
        signal();
    }

    pollfd FakeTouptek::descriptor() const
    {
        return {completions_, POLLIN, 0};
    }

    result<void> FakeTouptek::reset()
    {
        ++resets;
        return {};
    }

    std::size_t FakeTouptek::in_flight() const
    {
        return pending_.size();
    }

    void FakeTouptek::arrive(std::size_t packets)
    {
        for (std::size_t i = 0; i < packets and progress(); ++i)
        {
        }
    }

    bool FakeTouptek::next_run()
    {
        if (not small_.empty())
        {
            bytes_.assign(small_.front(), 0xAB);
            small_.erase(small_.begin());
            position_ = 0;
            return true;
        }
        if (frames_left_ == 0)
        {
            return false;
        }
        auto const before = extra.find(frame_);
        if (before != extra.end())
        {
            bytes_.assign(before->second, 0xCD);
            extra.erase(before);
            position_ = 0;
            return true;
        }

        std::size_t bytes_per_pixel = 1;
        if (controllers_[0x0200] == 1)
        {
            bytes_per_pixel = 2;
        }
        std::size_t const payload = std::size_t{controllers_[0xA200]} * 10 * controllers_[0xA400] * bytes_per_pixel;
        bytes_.resize(payload + 4);
        for (std::size_t i = 0; i < payload; ++i)
        {
            bytes_[i] = pixel(frame_, i);
        }
        std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(payload) - 4, 4, bytes_.begin() + static_cast<std::ptrdiff_t>(payload));
        if (truncated.contains(frame_))
        {
            bytes_.resize(payload / 2 / PACKET * PACKET + 100);
        }
        stalling_ = stalled.contains(frame_);
        ++frame_;
        ++frames_sent;
        if (frames_left_ != CONTINUOUS)
        {
            --frames_left_;
        }
        position_ = 0;
        return true;
    }

    bool FakeTouptek::progress()
    {
        if (pending_.empty() or run_state_ != 3 or unplugged)
        {
            return false;
        }
        if (position_ == bytes_.size() and not next_run())
        {
            return false;
        }
        if (stalling_)
        {
            stalling_ = false;
            complete(EPIPE);
            return true;
        }

        Pending& transfer = pending_.front();
        std::size_t const packet = std::min(PACKET, bytes_.size() - position_);
        std::size_t const space = transfer.buffer.size() - transfer.filled;
        std::size_t const taken = std::min(packet, space);
        std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(position_), taken, transfer.buffer.begin() + static_cast<std::ptrdiff_t>(transfer.filled));
        position_ += packet;
        transfer.filled += taken;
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

    void FakeTouptek::complete(int error)
    {
        Pending const transfer = pending_.front();
        pending_.erase(pending_.begin());
        completed_.push_back({transfer.slot, transfer.filled, error});
        signal();
    }

    void FakeTouptek::signal()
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
