#include <algorithm>
#include <cassert>
#include <tuple>

#include "kickcam/VirtualDevice.h"

namespace kickcam
{
    VirtualDevice::VirtualDevice(std::string model)
        : model_{std::move(model)}
        , categories_{"DeviceControl"}
    {
        add({.name = "AcquisitionStart", .kind = Kind::command, .category = "AcquisitionControl", .access = genapi::Access::WO,
             .set = [this](int64_t) -> result<void>
             {
                 if (stream_ == nullptr)
                 {
                     return make_unexpected(Errc::not_available);
                 }
                 acquiring_ = true;
                 return {};
             }});
        add({.name = "AcquisitionStop", .kind = Kind::command, .category = "AcquisitionControl", .access = genapi::Access::WO,
             .set = [this](int64_t) -> result<void>
             {
                 acquiring_ = false;
                 return {};
             }});
        registers_.add_params_lock([this] { return acquiring_; });
        categories_.push_back("TransportLayerControl");
    }

    VirtualDevice::~VirtualDevice()
    {
        assert(stream_ == nullptr);
    }

    void VirtualDevice::add(Feature feature)
    {
        if (not feature.category.empty() and not std::ranges::contains(categories_, feature.category))
        {
            categories_.push_back(feature.category);
        }
        registers_.add(std::move(feature));
    }

    bool VirtualDevice::acquiring() const
    {
        return acquiring_;
    }

    bool VirtualDevice::push(std::span<uint8_t const> payload, Frame const& header)
    {
        if (lost_ or not acquiring_)
        {
            return false;
        }
        if (filled_ == count_)
        {
            ++stream_->frames_dropped_;
            return false;
        }
        Frame& frame = slots_[(head_ + filled_) % VIRTUAL_QUEUE_MAX];
        std::span<uint8_t> const buffer = frame.buffer;
        frame = header;
        frame.buffer = buffer;
        frame.size = std::min(payload.size(), buffer.size());
        if (frame.size < payload.size())
        {
            frame.status = FrameStatus::too_large;
        }
        std::ranges::copy(payload.first(frame.size), buffer.begin());
        frame.host_timestamp = steady_clock::now();
        ++filled_;
        return true;
    }

    void VirtualDevice::busy_until(steady_clock::time_point until)
    {
        busy_until_ = until;
    }

    void VirtualDevice::lose()
    {
        lost_ = true;
        acquiring_ = false;
    }

    bool VirtualDevice::lost() const
    {
        return lost_;
    }

    result<void> VirtualDevice::fault() const
    {
        if (lost_)
        {
            return make_unexpected(Errc::device_lost);
        }
        if (steady_clock::now() < busy_until_)
        {
            return make_unexpected(Errc::busy);
        }
        return {};
    }

    result<std::string> VirtualDevice::xml()
    {
        return fault().transform([this] { return registers_.xml(model_, "KickCam", categories_); });
    }

    steady_clock::time_point VirtualDevice::ready_at() const
    {
        return busy_until_;
    }

    result<void> VirtualDevice::read(uint64_t address, std::span<uint8_t> data)
    {
        return fault().and_then([&] { return registers_.read(address, data); });
    }

    result<void> VirtualDevice::write(uint64_t address, std::span<uint8_t const> data)
    {
        return fault().and_then([&] { return registers_.write(address, data); });
    }

    VirtualStream::VirtualStream(VirtualDevice& device)
        : device_{&device}
    {
        device.stream_ = this;
    }

    result<std::unique_ptr<VirtualStream>> VirtualStream::open(VirtualDevice& device)
    {
        assert(device.stream_ == nullptr);
        auto healthy = device.fault();
        if (not healthy)
        {
            return std::unexpected(healthy.error());
        }
        return std::unique_ptr<VirtualStream>{new VirtualStream{device}};
    }

    VirtualStream::~VirtualStream()
    {
        std::ignore = close();
    }

    void VirtualStream::queue(std::span<uint8_t> buffer)
    {
        assert(device_ != nullptr);
        VirtualDevice& device = *device_;
        assert(device.count_ < VIRTUAL_QUEUE_MAX);
        device.slots_[(device.head_ + device.count_) % VIRTUAL_QUEUE_MAX].buffer = buffer;
        ++device.count_;
    }

    result<Frame> VirtualStream::next_frame(nanoseconds)
    {
        if (device_ == nullptr)
        {
            return make_unexpected(Errc::timeout);
        }
        VirtualDevice& device = *device_;
        if (device.lost_)
        {
            return make_unexpected(Errc::device_lost);
        }
        if (device.filled_ == 0)
        {
            return make_unexpected(Errc::timeout);
        }
        Frame const frame = device.slots_[device.head_];
        device.head_ = (device.head_ + 1) % VIRTUAL_QUEUE_MAX;
        --device.filled_;
        --device.count_;
        return frame;
    }

    result<void> VirtualStream::close()
    {
        if (device_ != nullptr)
        {
            device_->acquiring_ = false;
            device_->filled_ = 0;
            device_->count_ = 0;
            device_->stream_ = nullptr;
            device_ = nullptr;
        }
        return {};
    }

    StreamStatus VirtualStream::current_status() const
    {
        return {.capture_mode = CaptureMode::copy, .frames_dropped = frames_dropped_};
    }

    Readiness VirtualStream::current_readiness() const
    {
        if (device_ != nullptr and (device_->filled_ > 0 or device_->lost_))
        {
            return {{}, steady_clock::time_point::min()};
        }
        return {};
    }
}
