#include <gtest/gtest.h>

#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

#include "kickcam/Acquisition.h"
#include "kickcam/FrameBuffer.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/VirtualDevice.h"
#include "kickcam/duration.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Selector.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::processing;

namespace
{
    // More than 65535 workgroups along y, the limit of RADV and lavapipe.
    constexpr uint32_t TALL = 16 * 65535 + 1;

    void expect_as_the_cpu(Selector& selector)
    {
        for (auto [width, height] : {std::pair{8u, 6u}, std::pair{40u, 22u}, std::pair{8u, 6u}})
        {
            std::vector<uint8_t> payload = pattern(std::size_t{width} * height);
            Frame const frame = frame_of(payload, pfnc::BayerGB8, width, height);
            std::vector<uint8_t> expected(std::size_t{width} * height * 3);
            ASSERT_TRUE(Demosaic{width}.convert(frame, Settings{}, expected));

            auto image = selector.convert(frame, Settings{});
            ASSERT_TRUE(image);
            EXPECT_TRUE(std::ranges::equal(*image, expected));
            std::vector<uint8_t> out(expected.size());
            ASSERT_TRUE(selector.convert(frame, Settings{}, out));
            EXPECT_EQ(out, expected);
        }
    }

    // A MAP_SHARED memfd mapping, as a shared memory pool of output slots.
    class SharedPool
    {
    public:
        SharedPool(std::size_t size)
            : size_{size}
        {
            int const fd = ::memfd_create("kickcam_selector_test", 0);
            if (fd < 0)
            {
                return;
            }
            if (::ftruncate(fd, static_cast<off_t>(size)) == 0)
            {
                void* const mapped = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
                if (mapped != MAP_FAILED)
                {
                    data_ = static_cast<uint8_t*>(mapped);
                }
            }
            ::close(fd);
        }

        SharedPool(SharedPool const&) = delete;
        SharedPool& operator=(SharedPool const&) = delete;

        ~SharedPool()
        {
            if (data_ != nullptr)
            {
                ::munmap(data_, size_);
            }
        }

        std::span<uint8_t> span()
        {
            if (data_ == nullptr)
            {
                return {};
            }
            return {data_, size_};
        }

    private:
        std::size_t size_;
        uint8_t* data_{nullptr};
    };

    // Writes the image at each slot's offset, 32 bytes into page-aligned blocks, and at an even offset off the blocks.
    void expect_written_in_place(Selector& selector, std::span<uint8_t> pool, std::size_t block)
    {
        std::vector<uint8_t> payload = pattern(std::size_t{40} * 22);
        Frame const frame = frame_of(payload, pfnc::BayerGB8, 40, 22);
        std::vector<uint8_t> expected(std::size_t{40} * 22 * 3);
        ASSERT_TRUE(Demosaic{40}.convert(frame, Settings{}, expected));
        for (std::size_t offset : {std::size_t{32}, block + 32, 2 * block + 2, 3 * block + 32})
        {
            SCOPED_TRACE(offset);
            std::span<uint8_t> const out = pool.subspan(offset, expected.size());
            ASSERT_TRUE(selector.submit(frame, Settings{}, out));
            auto completion = selector.wait(nanoseconds::max());
            ASSERT_TRUE(completion);
            EXPECT_FALSE(completion->source_pinned);
            EXPECT_TRUE(completion->target_pinned) << selector.name();
            EXPECT_EQ(completion->readback, 0ns);
            EXPECT_TRUE(std::ranges::equal(out, expected));
        }
    }
}

TEST(Selector, vulkan_converts_as_the_cpu_runs_bilinear_as_malvar_and_refuses_jpeg)
{
    auto selector = Selector::create(Backend::vulkan, 40, 22);
    if (not selector)
    {
        EXPECT_EQ(selector.error(), Errc::not_available);
        GTEST_SKIP() << "no Vulkan device";
    }
    EXPECT_TRUE(selector->name().starts_with("Vulkan, ")) << selector->name();
    expect_as_the_cpu(*selector);

    std::vector<uint8_t> jpeg = pattern(64);
    EXPECT_EQ(error_of(selector->convert(frame_of(jpeg, pfnc::JPEG, 8, 6), Settings{})), Errc::not_implemented);
    std::vector<uint8_t> payload = pattern(8 * 6);
    Frame const bayer = frame_of(payload, pfnc::BayerGB8, 8, 6);
    Settings bilinear;
    bilinear.detail.interpolation = Interpolation::bilinear;
    std::vector<uint8_t> malvar(8 * 6 * 3);
    ASSERT_TRUE(Demosaic{8}.convert(bayer, Settings{}, malvar));
    auto image = selector->convert(bayer, bilinear);
    ASSERT_TRUE(image);
    EXPECT_TRUE(std::ranges::equal(*image, malvar));
}

TEST(Selector, automatic_takes_vulkan_and_sends_jpeg_to_the_cpu)
{
    auto selector = Selector::create(Backend::automatic, 40, 22);
    ASSERT_TRUE(selector);
    EXPECT_FALSE(selector->name().contains("llvmpipe")) << selector->name();
    if (selector->name() == "CPU")
    {
        GTEST_SKIP() << "no Vulkan GPU";
    }
    expect_as_the_cpu(*selector);

    std::vector<uint8_t> jpeg = pattern(64);
    Frame const frame = frame_of(jpeg, pfnc::JPEG, 8, 6);
    std::vector<uint8_t> out(8 * 6 * 3);
    EXPECT_EQ(error_of(selector->convert(frame, Settings{}, out)), error_of(Demosaic{8}.convert(frame, Settings{}, out)));
}

TEST(Selector, admits_what_vulkan_and_automatic_convert)
{
    for (Backend backend : {Backend::vulkan, Backend::automatic})
    {
        auto selector = Selector::create(backend, CONVERSION_WIDTH, CONVERSION_HEIGHT);
        if (not selector or selector->name() == "CPU")
        {
            continue;
        }
        for (Conversion const& c : conversions())
        {
            std::vector<uint8_t> payload;
            Frame const frame = frame_of(payload, c);
            std::vector<uint8_t> out(std::size_t{3} * c.width * c.height);
            EXPECT_EQ(error_of(selector->admits(c.pixel_format, c.width, c.height, c.settings)),
                      error_of(selector->convert(frame, c.settings, out)))
                << selector->name() << " " << std::hex << c.pixel_format << std::dec << " " << c.width << "x" << c.height;
        }
    }
}

TEST(Selector, vulkan_refuses_a_frame_past_its_maximum_and_keeps_converting)
{
    auto selector = Selector::create(Backend::vulkan, 40, 22);
    if (not selector)
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    std::vector<uint8_t> tall = pattern(std::size_t{4} * 23);
    EXPECT_EQ(error_of(selector->convert(frame_of(tall, pfnc::BayerGB8, 4, 23), Settings{})), Errc::out_of_range);
    EXPECT_TRUE(selector->name().starts_with("Vulkan, ")) << selector->name();
    expect_as_the_cpu(*selector);
}

TEST(Selector, automatic_takes_the_cpu_for_a_maximum_beyond_the_device)
{
    if (Selector::create(Backend::automatic, 8, 6)->name() == "CPU")
    {
        GTEST_SKIP() << "no Vulkan GPU";
    }
    EXPECT_EQ(error_of(Selector::create(Backend::vulkan, 4, TALL)), Errc::out_of_range);
    auto selector = Selector::create(Backend::automatic, 40, TALL);
    ASSERT_TRUE(selector);
    EXPECT_EQ(selector->name(), "CPU");
    std::vector<uint8_t> tall = pattern(std::size_t{4} * TALL);
    Frame const frame = frame_of(tall, pfnc::BayerGB8, 4, TALL);
    std::vector<uint8_t> expected(std::size_t{4} * TALL * 3);
    ASSERT_TRUE(Demosaic{4}.convert(frame, Settings{}, expected));
    auto image = selector->convert(frame, Settings{});
    ASSERT_TRUE(image);
    EXPECT_TRUE(std::ranges::equal(*image, expected));
    expect_as_the_cpu(*selector);
}

TEST(Selector, vulkan_reads_a_pinned_frame_in_place)
{
    auto selector = Selector::create(Backend::vulkan, 40, 22);
    if (not selector)
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    // Padded rows past the 3 * 40 * 22 staging bytes: only a frame read in place converts.
    constexpr uint16_t PADDING = 100;
    std::vector<uint8_t> payload = pattern(std::size_t{40 + PADDING} * 22);
    Frame const frame = frame_of(payload, pfnc::BayerGB8, 40, 22, PADDING);
    EXPECT_EQ(error_of(selector->convert(frame, Settings{})), Errc::out_of_range);
    if (auto pinned = selector->pin(payload); not pinned)
    {
        EXPECT_EQ(pinned.error(), Errc::not_implemented);
        GTEST_SKIP() << "the device does not import host memory";
    }
    std::vector<uint8_t> expected(std::size_t{40} * 22 * 3);
    ASSERT_TRUE(Demosaic{40}.convert(frame, Settings{}, expected));
    auto image = selector->convert(frame, Settings{});
    ASSERT_TRUE(image);
    EXPECT_TRUE(std::ranges::equal(*image, expected));

    selector->unpin(payload);
    EXPECT_EQ(error_of(selector->convert(frame, Settings{})), Errc::out_of_range);
    expect_as_the_cpu(*selector);
}

TEST(Selector, vulkan_wait_times_out_while_the_conversion_runs)
{
    constexpr uint32_t WIDTH = 2048;
    constexpr uint32_t HEIGHT = 1536;
    auto selector = Selector::create(Backend::vulkan, WIDTH, HEIGHT);
    if (not selector)
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    std::vector<uint8_t> payload = pattern(std::size_t{WIDTH} * HEIGHT);
    Settings settings;
    settings.detail = {.interpolation = Interpolation::mlri, .false_colour = FalseColour::guided};
    auto image = selector->submit(frame_of(payload, pfnc::BayerGB8, WIDTH, HEIGHT), settings);
    ASSERT_TRUE(image);
    EXPECT_EQ(image->size(), std::size_t{WIDTH} * HEIGHT * 3);
    EXPECT_EQ(error_of(selector->wait(0ns)), Errc::timeout);
    ASSERT_TRUE(selector->wait(nanoseconds::max()));
    expect_as_the_cpu(*selector);
}

TEST(Selector, vulkan_writes_anywhere_in_one_pinned_pool_in_place)
{
    auto selector = Selector::create(Backend::vulkan, 40, 22);
    if (not selector)
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    FrameBuffer pool(4 * PAGE_ALIGNMENT);
    if (auto pinned = selector->pin(pool); not pinned)
    {
        EXPECT_EQ(pinned.error(), Errc::not_implemented);
        GTEST_SKIP() << "the device does not import host memory";
    }
    expect_written_in_place(*selector, pool, PAGE_ALIGNMENT);
    selector->unpin(pool);
}

TEST(Selector, vulkan_writes_into_a_pinned_shared_memory_pool_if_the_driver_imports_it)
{
    auto selector = Selector::create(Backend::vulkan, 40, 22);
    if (not selector)
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    SharedPool shared{4 * PAGE_ALIGNMENT};
    std::span<uint8_t> const pool = shared.span();
    ASSERT_FALSE(pool.empty());
    if (auto pinned = selector->pin(pool); not pinned)
    {
        GTEST_SKIP() << selector->name() << " refuses a MAP_SHARED memfd mapping: " << pinned.error().message();
    }
    expect_written_in_place(*selector, pool, PAGE_ALIGNMENT);
    selector->unpin(pool);
}

TEST(Selector, vulkan_reads_acquisition_buffers_in_place)
{
    VirtualDevice device{"Bayer sensor"};
    device.add({.name = "PayloadSize", .kind = FeatureKind::integer, .category = "TransportLayerControl",
                .access = genapi::Access::RO, .get = []() -> result<int64_t> { return 40 * 22; }});
    auto acquisition = Acquisition::open(AnyCamera::open(device), {}, {.buffers = 2});
    ASSERT_TRUE(acquisition);
    for (int i = 0; i < 16 and acquisition->state() != Acquisition::State::streaming; ++i)
    {
        static_cast<void>(acquisition->step());
    }
    ASSERT_EQ(acquisition->state(), Acquisition::State::streaming);
    auto selector = Selector::create(Backend::vulkan, 40, 22);
    if (not selector)
    {
        GTEST_SKIP() << "no Vulkan device";
    }
    ASSERT_EQ(acquisition->buffers().size(), 2u);
    for (std::span<uint8_t> buffer : acquisition->buffers())
    {
        if (auto pinned = selector->pin(buffer); not pinned)
        {
            EXPECT_EQ(pinned.error(), Errc::not_implemented);
            GTEST_SKIP() << "the device does not import host memory";
        }
    }

    std::vector<uint8_t> payload = pattern(std::size_t{40} * 22);
    std::vector<uint8_t> expected(std::size_t{40} * 22 * 3);
    ASSERT_TRUE(Demosaic{40}.convert(frame_of(payload, pfnc::BayerGB8, 40, 22), Settings{}, expected));
    Frame header{};
    header.status = FrameStatus::complete;
    header.pixel_format = pfnc::BayerGB8;
    header.width = 40;
    header.height = 22;
    for (uint64_t block = 1; block <= 3; ++block)
    {
        header.block_id = block;
        ASSERT_TRUE(device.push(payload, header));
        auto frame = acquisition->stream()->wait(0ns);
        ASSERT_TRUE(frame);
        auto image = selector->submit(*frame, Settings{});
        ASSERT_TRUE(image);
        auto completion = selector->wait(nanoseconds::max());
        ASSERT_TRUE(completion);
        EXPECT_TRUE(completion->source_pinned);
        EXPECT_EQ(completion->upload, 0ns);
        EXPECT_TRUE(completion->target_pinned) << "selector storage";
        EXPECT_EQ(completion->readback, 0ns);
        EXPECT_TRUE(std::ranges::equal(*image, expected));
        acquisition->stream()->queue(frame->buffer);
    }

    for (std::span<uint8_t> buffer : acquisition->buffers())
    {
        selector->unpin(buffer);
    }
}
