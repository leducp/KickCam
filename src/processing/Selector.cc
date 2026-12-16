#include "kickcam/processing/Selector.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <format>
#include <tuple>

#include "processing/Scaling.h"

namespace kickcam::processing
{
    namespace
    {
        bool passes(uint32_t width, Format format, Settings const& settings)
        {
            auto output = format_of(settings.pixel_format);
            if (not output or *output != format or format.layout == Layout::jpeg or settings.reverse_x or settings.reverse_y)
            {
                return false;
            }
            if (format.layout == Layout::yuyv or format.layout == Layout::uyvy)
            {
                return width % 2 == 0;
            }
            Settings neutral;
            neutral.detail = settings.detail;
            neutral.pixel_format = settings.pixel_format;
            return settings == neutral;
        }

        void copy_lines(Frame const& frame, Format format, std::span<uint8_t> out)
        {
            std::size_t const line = line_bytes(format, frame.width);
            std::size_t const stride = line + frame.padding_x;
            for (std::size_t y = 0; y < frame.height; ++y)
            {
                std::memcpy(out.data() + y * line, frame.buffer.data() + y * stride, line);
            }
        }

        bool falls_back(Error const& error, Backend requested)
        {
            return error == Errc::not_implemented and requested == Backend::automatic;
        }
    }

    Selector::Selector(Backend backend, uint32_t max_width, uint32_t max_height)
        : requested_{backend}
        , max_width_{max_width}
        , max_height_{max_height}
        , cpu_{max_width}
    {
    }

    result<Selector> Selector::create(Backend backend, uint32_t max_width, uint32_t max_height)
    {
        assert(max_width > 0 and max_height > 0);
        Selector selector{backend, max_width, max_height};
        if (backend == Backend::cpu)
        {
            return selector;
        }
        selector.backend_ = Backend::vulkan;
        if (auto opened = selector.open(); not opened)
        {
            if (backend == Backend::vulkan)
            {
                return std::unexpected(opened.error());
            }
            selector.backend_ = Backend::cpu;
        }
        return selector;
    }

    result<void> Selector::open()
    {
        Devices kind = Devices::any;
        if (requested_ == Backend::automatic)
        {
            kind = Devices::gpu;
        }
        auto created = VulkanDemosaic::create(max_width_, max_height_, std::nullopt, kind);
        if (not created)
        {
            return std::unexpected(created.error());
        }
        image_.assign(std::size_t{max_width_} * max_height_ * 3, 0);
        name_ = std::format("Vulkan, {}", created->device());
        std::ignore = created->pin(image_);
        for (Pin& pin : pinned_)
        {
            pin.imported = created->pin(pin.buffer).has_value();
        }
        gpu_ = std::make_unique<VulkanDemosaic>(std::move(*created));
        return {};
    }

    std::string const& Selector::name() const
    {
        return name_;
    }

    result<void> Selector::pin(std::span<uint8_t> buffer)
    {
        if (backend_ != Backend::vulkan)
        {
            return {};
        }
        if (gpu_ != nullptr)
        {
            if (auto pinned = gpu_->pin(buffer); not pinned)
            {
                return pinned;
            }
        }
        pinned_.push_back({buffer, gpu_ != nullptr});
        return {};
    }

    void Selector::unpin(std::span<uint8_t> buffer)
    {
        auto const entry = std::ranges::find_if(pinned_, [&](Pin const& pin)
        {
            return pin.buffer.data() == buffer.data() and pin.buffer.size() == buffer.size();
        });
        if (entry == pinned_.end())
        {
            return;
        }
        if (gpu_ != nullptr and entry->imported)
        {
            gpu_->unpin(buffer);
        }
        pinned_.erase(entry);
    }

    result<Selector::Job> Selector::job_of(Format format, uint32_t width, uint32_t height, Settings const& settings) const
    {
        if (format.layout == Layout::jpeg and requested_ == Backend::vulkan)
        {
            return make_unexpected(Errc::not_implemented);
        }
        if (auto checked = check_scale(settings.scale, format.layout); not checked)
        {
            return std::unexpected(checked.error());
        }
        uint32_t const scaled_width = scaled(width, settings.scale);
        uint32_t const scaled_height = scaled(height, settings.scale);
        if (scaled_width > max_width_ or scaled_height > max_height_)
        {
            return make_unexpected(Errc::out_of_range);
        }
        if (passes(width, format, settings))
        {
            return Job{format, line_bytes(format, width) * height, true};
        }
        return image_bytes(settings.pixel_format, scaled_width, scaled_height).transform([&](std::size_t bytes)
        {
            return Job{format, bytes, false};
        });
    }

    result<Selector::Job> Selector::admit(Frame const& frame, Settings const& settings)
    {
        assert(pending_ == Pending::none);
        auto format = image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        auto job = job_of(*format, frame.width, frame.height, settings);
        if (job and backend_ == Backend::vulkan and gpu_ == nullptr)
        {
            if (auto opened = open(); not opened)
            {
                if (requested_ == Backend::vulkan)
                {
                    return std::unexpected(opened.error());
                }
                backend_ = Backend::cpu;
                name_ = "CPU";
            }
        }
        return job;
    }

    result<void> Selector::admits(uint32_t pixel_format, uint32_t width, uint32_t height, Settings const& settings) const
    {
        auto format = image_format(pixel_format, width, height);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        auto job = job_of(*format, width, height, settings);
        if (not job)
        {
            return std::unexpected(job.error());
        }
        if (backend_ == Backend::vulkan and gpu_ == nullptr and requested_ == Backend::vulkan)
        {
            return make_unexpected(Errc::device_lost);
        }
        if (job->passthrough)
        {
            return {};
        }
        if (gpu_ != nullptr and format->layout != Layout::jpeg)
        {
            auto admitted = gpu_->admits(pixel_format, width, height, settings);
            if (admitted or not falls_back(admitted.error(), requested_))
            {
                return admitted;
            }
        }
        return cpu_.admits(pixel_format, width, height, settings);
    }

    result<void> Selector::start(Frame const& frame, Job const& job, Settings const& settings, std::span<uint8_t> out)
    {
        if (job.passthrough)
        {
            copy_lines(frame, job.format, out);
            pending_ = Pending::done;
            return {};
        }
        if (backend_ == Backend::vulkan and job.format.layout != Layout::jpeg)
        {
            auto submitted = gpu_->submit(frame, settings, out);
            if (submitted)
            {
                pending_ = Pending::gpu;
                return {};
            }
            if (submitted.error() == Errc::device_lost)
            {
                gpu_.reset();
            }
            if (not falls_back(submitted.error(), requested_))
            {
                return submitted;
            }
        }
        auto converted = cpu_.convert(frame, settings, out);
        if (converted)
        {
            pending_ = Pending::done;
        }
        return converted;
    }

    result<void> Selector::submit(Frame const& frame, Settings const& settings, std::span<uint8_t> out)
    {
        auto job = admit(frame, settings);
        if (not job)
        {
            return std::unexpected(job.error());
        }
        if (job->passthrough and out.size() < job->bytes)
        {
            return make_unexpected(Errc::out_of_range);
        }
        return start(frame, *job, settings, out);
    }

    result<std::span<uint8_t const>> Selector::submit(Frame const& frame, Settings const& settings)
    {
        auto job = admit(frame, settings);
        if (not job)
        {
            return std::unexpected(job.error());
        }
        if (job->passthrough and frame.padding_x == 0)
        {
            pending_ = Pending::done;
            return frame.buffer.first(job->bytes);
        }
        if (image_.size() < job->bytes)
        {
            image_.resize(job->bytes);
        }
        std::span<uint8_t> const image = std::span{image_}.first(job->bytes);
        return start(frame, *job, settings, image).transform([&] { return std::span<uint8_t const>{image}; });
    }

    result<Completion> Selector::wait(nanoseconds timeout)
    {
        assert(pending_ != Pending::none);
        if (pending_ == Pending::done)
        {
            pending_ = Pending::none;
            return Completion{};
        }
        auto completion = gpu_->wait(timeout);
        if (not completion and completion.error() == Errc::timeout)
        {
            return completion;
        }
        pending_ = Pending::none;
        if (not completion)
        {
            // The GPU may still read the frame: destruction waits for the device to idle before the caller gets it back.
            gpu_.reset();
        }
        return completion;
    }

    result<void> Selector::convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out)
    {
        if (auto submitted = submit(frame, settings, out); not submitted)
        {
            return submitted;
        }
        return wait(nanoseconds::max()).transform([](Completion const&) {});
    }

    result<std::span<uint8_t const>> Selector::convert(Frame const& frame, Settings const& settings)
    {
        auto image = submit(frame, settings);
        if (not image)
        {
            return image;
        }
        return wait(nanoseconds::max()).transform([&](Completion const&) { return *image; });
    }
}
