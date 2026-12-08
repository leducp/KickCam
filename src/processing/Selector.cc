#include "kickcam/processing/Selector.h"

#include <algorithm>
#include <cassert>
#include <format>

namespace kickcam::processing
{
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
        if (created->pin(image_))
        {
            name_ += ", zero-copy output";
        }
        std::erase_if(pinned_, [&](std::span<uint8_t> buffer) { return not created->pin(buffer); });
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
        pinned_.push_back(buffer);
        return {};
    }

    void Selector::unpin(std::span<uint8_t> buffer)
    {
        auto const entry = std::ranges::find_if(pinned_, [&](std::span<uint8_t> pinned)
        {
            return pinned.data() == buffer.data() and pinned.size() == buffer.size();
        });
        if (entry == pinned_.end())
        {
            return;
        }
        pinned_.erase(entry);
        if (gpu_ != nullptr)
        {
            gpu_->unpin(buffer);
        }
    }

    result<Format> Selector::admit(Frame const& frame)
    {
        auto format = image_format(frame);
        if (not format)
        {
            return format;
        }
        if (format->layout == Layout::jpeg)
        {
            if (requested_ == Backend::vulkan)
            {
                return make_unexpected(Errc::not_implemented);
            }
            if (auto read = cpu_.jpeg_header(frame); not read)
            {
                return std::unexpected(read.error());
            }
        }
        if (frame.width > max_width_ or frame.height > max_height_)
        {
            return make_unexpected(Errc::out_of_range);
        }
        if (backend_ == Backend::vulkan and gpu_ == nullptr)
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
        return format;
    }

    result<void> Selector::run(Frame const& frame, Format format, Settings const& settings, std::span<uint8_t> out)
    {
        if (backend_ == Backend::vulkan and format.layout != Layout::jpeg)
        {
            auto converted = gpu_->convert(frame, settings, out);
            if (not converted and converted.error() == Errc::device_lost)
            {
                gpu_.reset();
            }
            return converted;
        }
        if (plan_.depth() != format.depth or plan_.settings() != settings)
        {
            plan_ = Plan{settings, format.depth};
        }
        return cpu_.convert(frame, plan_, out, 0, frame.height);
    }

    result<void> Selector::convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out)
    {
        auto format = admit(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        return run(frame, *format, settings, out);
    }

    result<std::span<uint8_t const>> Selector::convert(Frame const& frame, Settings const& settings)
    {
        auto bytes = image_bytes(settings.pixel_format, frame.width, frame.height);
        if (not bytes)
        {
            return std::unexpected(bytes.error());
        }
        auto format = admit(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        if (image_.size() < *bytes)
        {
            image_.resize(*bytes);
        }
        std::span<uint8_t> const image = std::span{image_}.first(*bytes);
        if (auto converted = run(frame, *format, settings, image); not converted)
        {
            return std::unexpected(converted.error());
        }
        return image;
    }
}
