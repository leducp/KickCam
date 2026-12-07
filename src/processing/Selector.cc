#include "kickcam/processing/Selector.h"

#include <algorithm>
#include <format>

#include "kickcam/processing/Format.h"
#if defined(KICKCAM_VULKAN)
#include "kickcam/processing/VulkanDemosaic.h"
#endif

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

#if defined(KICKCAM_VULKAN)
    result<void> Selector::open()
    {
        gpu_.reset();
        auto created = VulkanDemosaic::create(max_width_, max_height_);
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
        gpu_ = std::make_unique<VulkanDemosaic>(std::move(*created));
        return {};
    }
#else
    result<void> Selector::open()
    {
        return make_unexpected(Errc::not_implemented);
    }
#endif

    std::string const& Selector::name() const
    {
        return name_;
    }

    result<void> Selector::fit(uint32_t width, uint32_t height)
    {
        if (width > max_width_ or height > max_height_)
        {
            max_width_ = std::max(width, max_width_);
            max_height_ = std::max(height, max_height_);
            cpu_ = Demosaic{max_width_};
            gpu_.reset();
        }
        if (backend_ == Backend::vulkan and gpu_ == nullptr)
        {
            return open();
        }
        return {};
    }

    result<void> Selector::convert(Frame const& frame, Settings const& settings, std::span<uint8_t> out)
    {
        auto format = image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        if (auto fitted = fit(frame.width, frame.height); not fitted)
        {
            return fitted;
        }
        if (backend_ == Backend::vulkan and not (requested_ == Backend::automatic and format->layout == Layout::jpeg))
        {
            return gpu_->convert(frame, settings, out);
        }
        if (plan_.depth() != format->depth or plan_.settings() != settings)
        {
            plan_ = Plan{settings, format->depth};
        }
        return cpu_.convert(frame, plan_, out, 0, frame.height);
    }

    result<std::span<uint8_t const>> Selector::convert(Frame const& frame, Settings const& settings)
    {
        auto bytes = image_bytes(settings.pixel_format, frame.width, frame.height);
        if (not bytes)
        {
            return std::unexpected(bytes.error());
        }
        if (auto fitted = fit(frame.width, frame.height); not fitted)
        {
            return std::unexpected(fitted.error());
        }
        if (image_.size() < *bytes)
        {
            image_.resize(*bytes);
        }
        std::span<uint8_t> const image = std::span{image_}.first(*bytes);
        if (auto converted = convert(frame, settings, image); not converted)
        {
            return std::unexpected(converted.error());
        }
        return image;
    }
}
