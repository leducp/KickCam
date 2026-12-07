#include "Bayer.h"

#include <algorithm>
#include <format>

#include "kickcam/processing/Format.h"
#if defined(KICKCAM_VULKAN)
#include "kickcam/processing/VulkanDemosaic.h"
#endif

namespace kickcam::viewer
{
    result<std::unique_ptr<Bayer>, std::string> Bayer::create(Backend backend)
    {
        std::unique_ptr<Bayer> bayer{new Bayer};
        if (backend == Backend::cpu)
        {
            return bayer;
        }
        // Resized to the first frame.
        auto opened = bayer->open_vulkan(4, 4);
        if (opened)
        {
            bayer->vulkan_ = true;
        }
        else if (backend == Backend::vulkan)
        {
            return std::unexpected(opened.error());
        }
        return bayer;
    }

#if defined(KICKCAM_VULKAN)
    result<void, std::string> Bayer::open_vulkan(uint32_t width, uint32_t height)
    {
        gpu_.reset();
        auto created = processing::VulkanDemosaic::create(width, height);
        if (not created)
        {
            return std::unexpected(created.error().message());
        }
        image_.assign(std::size_t{width} * height * 3, 0);
        backend_ = std::format("Vulkan, {}", created->device());
        if (created->pin(image_))
        {
            backend_ += ", zero-copy output";
        }
        gpu_ = std::make_unique<processing::VulkanDemosaic>(std::move(*created));
        max_width_ = width;
        max_height_ = height;
        return {};
    }
#else
    result<void, std::string> Bayer::open_vulkan(uint32_t, uint32_t)
    {
        return std::unexpected(std::string{"the viewer is built without Vulkan"});
    }
#endif

    std::string const& Bayer::backend() const
    {
        return backend_;
    }

    result<std::span<uint8_t const>, std::string> Bayer::convert(Frame const& frame, processing::Settings const& settings)
    {
        std::size_t const size = std::size_t{frame.width} * frame.height * 3;
        result<void> converted;
        if (vulkan_)
        {
            if (gpu_ == nullptr or frame.width > max_width_ or frame.height > max_height_)
            {
                auto opened = open_vulkan(std::max(frame.width, max_width_), std::max(frame.height, max_height_));
                if (not opened)
                {
                    return std::unexpected(opened.error());
                }
            }
            converted = gpu_->convert(frame, settings, std::span{image_}.first(size));
        }
        else
        {
            auto format = processing::image_format(frame);
            if (not format)
            {
                return std::unexpected(format.error().message());
            }
            if (frame.width > max_width_)
            {
                cpu_ = processing::Demosaic{frame.width};
                max_width_ = frame.width;
            }
            if (not plan_ or plan_->depth() != format->depth or plan_->settings() != settings)
            {
                plan_.emplace(settings, format->depth);
            }
            image_.resize(size);
            converted = cpu_.convert(frame, *plan_, image_, 0, frame.height);
        }
        if (not converted)
        {
            return std::unexpected(converted.error().message());
        }
        return std::span<uint8_t const>{image_}.first(size);
    }
}
