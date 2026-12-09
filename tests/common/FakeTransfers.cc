#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <thread>
#include <tuple>

#include "common/FakeTransfers.h"
#include "common/helpers.h"

namespace kickcam
{
    FakeTransfers::FakeTransfers()
    {
        require(::pipe(pipe_.data()) == 0, "FakeTransfers: pipe failed");
        for (int fd : pipe_)
        {
            ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
            ::fcntl(fd, F_SETFD, FD_CLOEXEC);
        }
        pending_.reserve(usb::Usb::SLOTS);
        completed_.reserve(usb::Usb::SLOTS);
    }

    FakeTransfers::~FakeTransfers()
    {
        ::close(pipe_[0]);
        ::close(pipe_[1]);
    }

    result<void> FakeTransfers::accept(uint8_t, std::span<uint8_t const>)
    {
        return {};
    }

    result<void> FakeTransfers::submit(std::size_t slot, uint8_t endpoint, std::span<uint8_t> buffer)
    {
        if (unplugged)
        {
            return make_unexpected(Errc::device_lost);
        }
        if (submit_error)
        {
            return std::unexpected(Error{submit_error});
        }
        if (auto accepted = accept(endpoint, buffer); not accepted)
        {
            return accepted;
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

    result<usb::Completion> FakeTransfers::reap(steady_clock::time_point deadline)
    {
        if (reap_error)
        {
            if (reaps_ok == 0)
            {
                return std::unexpected(reap_error);
            }
            --reaps_ok;
        }
        while (completed_.empty() and steady_clock::now() < deadline and advance())
        {
        }
        if (completed_.empty())
        {
            if (unplugged)
            {
                return make_unexpected(Errc::device_lost);
            }
            std::this_thread::sleep_until(deadline);
            return make_unexpected(Errc::timeout);
        }
        usb::Completion const completion = completed_.front();
        completed_.erase(completed_.begin());
        signal();
        return completion;
    }

    void FakeTransfers::discard(std::size_t slot)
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

    pollfd FakeTransfers::descriptor() const
    {
        return {pipe_[0], POLLIN, 0};
    }

    void FakeTransfers::arrive(std::size_t packets)
    {
        for (std::size_t i = 0; i < packets and advance(); ++i)
        {
        }
    }

    std::size_t FakeTransfers::in_flight() const
    {
        return pending_.size();
    }

    void FakeTransfers::deliver(std::span<uint8_t const> packet)
    {
        Pending& transfer = pending_.front();
        std::size_t const space = transfer.buffer.size() - transfer.filled;
        std::size_t const taken = std::min(packet.size(), space);
        std::ranges::copy(packet.first(taken), transfer.buffer.subspan(transfer.filled).begin());
        transfer.filled += taken;
        if (packet.size() > space)
        {
            complete(EOVERFLOW);
        }
        else if (packet.size() < PACKET or transfer.filled == transfer.buffer.size())
        {
            complete(0);
        }
    }

    void FakeTransfers::complete(int error)
    {
        Pending const transfer = pending_.front();
        pending_.erase(pending_.begin());
        completed_.push_back({transfer.slot, transfer.filled, error});
        signal();
    }

    bool FakeTransfers::advance()
    {
        return not unplugged and not pending_.empty() and progress();
    }

    void FakeTransfers::signal()
    {
        std::array<uint8_t, 16> drained{};
        while (::read(pipe_[0], drained.data(), drained.size()) > 0)
        {
        }
        if (not completed_.empty())
        {
            uint8_t const one = 1;
            std::ignore = ::write(pipe_[1], &one, 1);
        }
    }
}
