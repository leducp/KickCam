#include "kickcam/processing/VulkanDemosaic.h"

namespace kickcam::processing
{
    struct VulkanDemosaic::Context
    {
    };

    result<std::vector<std::string>> VulkanDemosaic::devices()
    {
        return make_unexpected(Errc::not_implemented);
    }

    result<VulkanDemosaic> VulkanDemosaic::create(uint32_t, uint32_t, std::optional<std::size_t>, Devices)
    {
        return make_unexpected(Errc::not_implemented);
    }

    VulkanDemosaic::VulkanDemosaic(std::unique_ptr<Context> context)
        : context_{std::move(context)}
    {
    }

    VulkanDemosaic::VulkanDemosaic(VulkanDemosaic&& other) noexcept = default;
    VulkanDemosaic& VulkanDemosaic::operator=(VulkanDemosaic&& other) noexcept = default;
    VulkanDemosaic::~VulkanDemosaic() = default;

    std::string_view VulkanDemosaic::device() const
    {
        return {};
    }

    result<void> VulkanDemosaic::pin(std::span<uint8_t>)
    {
        return make_unexpected(Errc::not_implemented);
    }

    void VulkanDemosaic::unpin(std::span<uint8_t>)
    {
    }

    result<void> VulkanDemosaic::pin(int)
    {
        return make_unexpected(Errc::not_implemented);
    }

    void VulkanDemosaic::unpin(int)
    {
    }

    result<void> VulkanDemosaic::submit(Frame const&, Settings const&, std::span<uint8_t>)
    {
        return make_unexpected(Errc::not_implemented);
    }

    result<void> VulkanDemosaic::submit(Frame const&, Settings const&, DmaBufImage const&)
    {
        return make_unexpected(Errc::not_implemented);
    }

    result<void> VulkanDemosaic::admits(uint32_t, uint32_t, uint32_t, Settings const&) const
    {
        return make_unexpected(Errc::not_implemented);
    }

    result<Completion> VulkanDemosaic::wait(nanoseconds)
    {
        return make_unexpected(Errc::not_implemented);
    }

    result<void> VulkanDemosaic::convert(Frame const&, Settings const&, std::span<uint8_t>)
    {
        return make_unexpected(Errc::not_implemented);
    }

    result<void> VulkanDemosaic::enable_probes()
    {
        return make_unexpected(Errc::not_implemented);
    }

    std::span<uint32_t const> VulkanDemosaic::probes() const
    {
        return {};
    }

    result<std::vector<PipelineStatistics>> VulkanDemosaic::statistics() const
    {
        return make_unexpected(Errc::not_implemented);
    }

    void VulkanDemosaic::copy_only(bool)
    {
    }
}
