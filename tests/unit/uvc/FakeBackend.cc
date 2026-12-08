#include "FakeBackend.h"

namespace kickcam::uvc
{
    result<int64_t> FakeBackend::get_control(std::size_t index)
    {
        if (failure)
        {
            return std::unexpected(failure);
        }
        if (unreadable.at(index))
        {
            return std::unexpected(std::make_error_code(std::errc::io_error));
        }
        return values.at(index);
    }

    result<void> FakeBackend::set_control(std::size_t index, int64_t value)
    {
        if (failure)
        {
            return std::unexpected(failure);
        }
        if (write_failure)
        {
            return std::unexpected(write_failure);
        }
        values.at(index) = value;
        return {};
    }

    result<bool> FakeBackend::control_locked(std::size_t index)
    {
        if (failure)
        {
            return std::unexpected(failure);
        }
        return locked.at(index);
    }

    result<Mode> FakeBackend::mode()
    {
        if (failure)
        {
            return std::unexpected(failure);
        }
        return current;
    }

    result<void> FakeBackend::set_mode(Mode const& mode)
    {
        if (failure)
        {
            return std::unexpected(failure);
        }
        current = mode;
        ++set_modes;
        if (write_failure)
        {
            return std::unexpected(write_failure);
        }
        return {};
    }

    result<uint32_t> FakeBackend::payload_size()
    {
        if (failure)
        {
            return std::unexpected(failure);
        }
        return payload;
    }

    result<void> FakeBackend::start()
    {
        if (failure)
        {
            return std::unexpected(failure);
        }
        streaming = true;
        return {};
    }

    result<void> FakeBackend::stop()
    {
        if (failure)
        {
            return std::unexpected(failure);
        }
        streaming = false;
        return {};
    }

    bool FakeBackend::acquiring() const
    {
        return streaming;
    }
}
