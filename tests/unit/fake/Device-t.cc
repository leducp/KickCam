#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "common/CameraHelpers.h"
#include "common/allocations.h"
#include "finish.h"
#include "kickcam/Discovery.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/camera.h"
#include "kickcam/fake/Scene.h"
#include "kickcam/processing/ColorChecker.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Format.h"

using namespace kickcam;
using namespace kickcam::genapi;
using kickcam::fake::Pattern;
using kickcam::fake::render;

namespace fs = std::filesystem;

namespace
{
    std::unique_ptr<AnyCamera> open(std::string_view spec)
    {
        auto camera = tools::finish(AnyCamera::open(spec));
        EXPECT_TRUE(camera) << camera.error().message();
        if (not camera)
        {
            return nullptr;
        }
        return std::move(*camera);
    }

    template<typename N, typename V>
    result<void> set(AnyCamera& camera, std::string_view name, V value)
    {
        return camera.features().get<N>(name)->set(value);
    }

    // The scene's channel behind each Bayer sample, red at (red_x, red_y).
    std::size_t channel_at(processing::Format format, uint32_t x, uint32_t y)
    {
        bool const red_row = static_cast<int>(y % 2) == format.red_y;
        bool const red_column = static_cast<int>(x % 2) == format.red_x;
        if (red_row and red_column)
        {
            return 0;
        }
        if (not red_row and not red_column)
        {
            return 2;
        }
        return 1;
    }

    std::vector<uint16_t> samples_of(Frame const& frame)
    {
        processing::Format const format = *processing::format_of(frame.pixel_format);
        std::size_t const line = processing::line_bytes(format, frame.width);
        std::size_t count = frame.width;
        if (format.layout == processing::Layout::rgb)
        {
            count *= 3;
        }
        std::vector<uint16_t> samples(count * frame.height);
        for (uint32_t y = 0; y < frame.height; ++y)
        {
            processing::unpack(format.depth, frame.buffer.data() + y * line, count, samples.data() + y * count);
        }
        return samples;
    }

    uint16_t expected(float level, uint32_t full)
    {
        return static_cast<uint16_t>(std::clamp(level, 0.0f, 1.0f) * static_cast<float>(full) + 0.5f);
    }

    class FakeCamera : public testing::Test
    {
    protected:
        void SetUp() override
        {
            camera = open("fake:");
            ASSERT_NE(camera, nullptr);
            ASSERT_TRUE(set<Integer>(*camera, "Width", int64_t{WIDTH}));
            ASSERT_TRUE(set<Integer>(*camera, "Height", int64_t{HEIGHT}));
        }

        void TearDown() override
        {
            if (camera != nullptr)
            {
                EXPECT_TRUE(stop_camera(*camera));
            }
        }

        void start(std::size_t count = 4, std::size_t size = 0)
        {
            if (size == 0)
            {
                size = payload_size(*camera);
            }
            buffers = std::make_unique<Buffers>(count, size);
            ASSERT_TRUE(start_camera(*camera, buffers->spans));
        }

        Frame frame()
        {
            auto got = next_frame(*camera, 2s);
            EXPECT_TRUE(got) << got.error().message();
            if (not got)
            {
                return {};
            }
            camera->stream()->queue(got->buffer);
            return *got;
        }

        // The mosaic of the scene at the current pixel format, without noise and at the default exposure.
        std::vector<uint16_t> mosaic(Pattern pattern, uint32_t pixel_format) const
        {
            std::vector<float> scene(std::size_t{WIDTH} * HEIGHT * 3);
            render(pattern, WIDTH, HEIGHT, scene);
            processing::Format const format = *processing::format_of(pixel_format);
            uint32_t const full = processing::full_scale(format.depth);
            std::vector<uint16_t> samples(std::size_t{WIDTH} * HEIGHT);
            for (uint32_t y = 0; y < HEIGHT; ++y)
            {
                for (uint32_t x = 0; x < WIDTH; ++x)
                {
                    samples[y * WIDTH + x] = expected(scene[(y * WIDTH + x) * 3 + channel_at(format, x, y)], full);
                }
            }
            return samples;
        }

        static constexpr uint32_t WIDTH = 64;
        static constexpr uint32_t HEIGHT = 48;
        std::unique_ptr<AnyCamera> camera;
        std::unique_ptr<Buffers> buffers;
    };

    class Directory
    {
    public:
        Directory()
            : path{fs::path{testing::TempDir()} / ("kickcam-fake-" + std::string{testing::UnitTest::GetInstance()->current_test_info()->name()})}
        {
            fs::remove_all(path);
            fs::create_directories(path);
        }

        ~Directory()
        {
            fs::remove_all(path);
        }

        void write(std::string const& name, std::string_view magic, uint32_t width, uint32_t height, uint32_t maxval,
                   std::vector<std::string> const& comments, std::vector<uint16_t> const& samples) const
        {
            std::ofstream file{path / name, std::ios::binary};
            file << magic << "\n";
            for (std::string const& comment : comments)
            {
                file << "# " << comment << "\n";
            }
            file << width << " " << height << "\n" << maxval << "\n";
            for (uint16_t sample : samples)
            {
                if (maxval > 255)
                {
                    file.put(static_cast<char>(sample >> 8));
                }
                file.put(static_cast<char>(sample & 0xFF));
            }
        }

        std::string spec() const
        {
            return "fake:" + path.string();
        }

        fs::path path;
    };

    std::vector<uint16_t> ramp(std::size_t count, uint32_t maxval, uint32_t step)
    {
        std::vector<uint16_t> samples(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            samples[i] = static_cast<uint16_t>(i * step % (maxval + 1));
        }
        return samples;
    }
}

TEST_F(FakeCamera, lists_as_a_camera_with_sfnc_features)
{
    auto fresh = open("fake:");
    ASSERT_NE(fresh, nullptr);
    EXPECT_EQ(fresh->features().get<String>("DeviceModelName")->get().value(), "Fake camera");
    EXPECT_EQ(fresh->features().get<Integer>("Width")->get().value(), 1632);
    EXPECT_EQ(fresh->features().get<Integer>("Height")->get().value(), 1264);
    EXPECT_EQ(fresh->features().get<Enumeration>("PixelFormat")->get().value(), "BayerRG8");
    EXPECT_EQ(fresh->features().get<Enumeration>("TestPattern")->get().value(), "Off");
    EXPECT_EQ(payload_size(*fresh), 1632u * 1264u);
    EXPECT_EQ(fresh->features().get<Enumeration>("PixelFormat")->entries().size(), 37u);
}

TEST_F(FakeCamera, bayer_16_frames_are_the_mosaic_of_the_scene)
{
    for (uint32_t pixel_format : {pfnc::BayerRG16, pfnc::BayerGR16, pfnc::BayerGB16, pfnc::BayerBG16})
    {
        ASSERT_TRUE(camera->features().get<Enumeration>("PixelFormat")->set_int(pixel_format));
        start();
        Frame const got = frame();
        EXPECT_EQ(got.status, FrameStatus::complete);
        EXPECT_EQ(got.pixel_format, pixel_format);
        EXPECT_EQ(got.width, WIDTH);
        EXPECT_EQ(got.height, HEIGHT);
        EXPECT_EQ(got.size, std::size_t{WIDTH} * HEIGHT * 2);
        EXPECT_EQ(samples_of(got), mosaic(Pattern::color_checker, pixel_format)) << std::format("{:#x}", pixel_format);
        ASSERT_TRUE(stop_camera(*camera));
    }
}

TEST_F(FakeCamera, packed_formats_unpack_to_the_unpacked_samples)
{
    ASSERT_TRUE(set<Enumeration>(*camera, "TestPattern", "ZonePlate"));
    struct Case
    {
        uint32_t packed;
        uint32_t unpacked;
    };
    for (Case const c : {Case{pfnc::BayerGB10p, pfnc::BayerGB10}, Case{pfnc::BayerBG12p, pfnc::BayerBG12},
                         Case{pfnc::BayerRG12Packed, pfnc::BayerRG12}, Case{pfnc::Mono10p, pfnc::Mono10}, Case{pfnc::Mono14p, pfnc::Mono16}})
    {
        std::vector<std::vector<uint16_t>> samples;
        for (uint32_t pixel_format : {c.packed, c.unpacked})
        {
            ASSERT_TRUE(camera->features().get<Enumeration>("PixelFormat")->set_int(pixel_format));
            start();
            Frame const got = frame();
            EXPECT_EQ(got.size, processing::line_bytes(*processing::format_of(pixel_format), WIDTH) * HEIGHT);
            samples.push_back(samples_of(got));
            ASSERT_TRUE(stop_camera(*camera));
        }
        if (c.packed == pfnc::Mono14p)
        {
            for (uint16_t& sample : samples[1])
            {
                sample = static_cast<uint16_t>(std::lround(sample * 16383.0 / 65535.0));
            }
            for (std::size_t i = 0; i < samples[0].size(); ++i)
            {
                ASSERT_NEAR(samples[0][i], samples[1][i], 1);
            }
            continue;
        }
        EXPECT_EQ(samples[0], samples[1]) << std::format("{:#x}", c.packed);
    }
}

TEST_F(FakeCamera, exposure_gain_cast_and_black_scale_like_a_sensor)
{
    ASSERT_TRUE(camera->features().get<Enumeration>("PixelFormat")->set_int(pfnc::BayerRG16));
    ASSERT_TRUE(set<Float>(*camera, "ExposureTime", 5000.0));
    ASSERT_TRUE(set<Float>(*camera, "FakeCastRed", 0.5));
    ASSERT_TRUE(set<Float>(*camera, "BlackLevel", 10.0));
    start();
    std::vector<float> scene(std::size_t{WIDTH} * HEIGHT * 3);
    render(Pattern::color_checker, WIDTH, HEIGHT, scene);
    processing::Format const format = *processing::format_of(pfnc::BayerRG16);
    std::vector<uint16_t> const samples = samples_of(frame());
    float const black = static_cast<float>(10.0 / 100.0);
    for (uint32_t y = 0; y < HEIGHT; ++y)
    {
        for (uint32_t x = 0; x < WIDTH; ++x)
        {
            std::size_t const c = channel_at(format, x, y);
            float scale = 0.5f;
            if (c == 0)
            {
                scale = 0.25f;
            }
            ASSERT_EQ(samples[y * WIDTH + x], expected(black + scene[(y * WIDTH + x) * 3 + c] * scale, 65535)) << x << ", " << y;
        }
    }

    ASSERT_TRUE(set<Float>(*camera, "Gain", 20.0 * std::log10(2.0)));
    std::vector<uint16_t> const doubled = samples_of(frame());
    for (uint32_t y = 0; y < HEIGHT; ++y)
    {
        for (uint32_t x = 0; x < WIDTH; ++x)
        {
            std::size_t const c = channel_at(format, x, y);
            float scale = 1.0f;
            if (c == 0)
            {
                scale = 0.5f;
            }
            ASSERT_NEAR(doubled[y * WIDTH + x], expected(black + scene[(y * WIDTH + x) * 3 + c] * scale, 65535), 1);
        }
    }
}

TEST_F(FakeCamera, other_layouts_follow_the_gradient)
{
    ASSERT_TRUE(set<Enumeration>(*camera, "TestPattern", "GreyHorizontalRamp"));
    ASSERT_TRUE(set<Enumeration>(*camera, "PixelFormat", "RGB8"));
    start();
    std::vector<uint16_t> const rgb = samples_of(frame());
    for (uint32_t x = 0; x < WIDTH; ++x)
    {
        uint16_t const level = expected((x + 0.5f) / WIDTH, 255);
        for (std::size_t c = 0; c < 3; ++c)
        {
            EXPECT_EQ(rgb[(5 * WIDTH + x) * 3 + c], level);
        }
    }
    ASSERT_TRUE(stop_camera(*camera));

    ASSERT_TRUE(set<Enumeration>(*camera, "PixelFormat", "Mono16"));
    start();
    std::vector<uint16_t> const mono = samples_of(frame());
    for (uint32_t x = 0; x < WIDTH; ++x)
    {
        EXPECT_NEAR(mono[5 * WIDTH + x], expected((x + 0.5f) / WIDTH, 65535), 2);
    }
    ASSERT_TRUE(stop_camera(*camera));

    ASSERT_TRUE(set<Enumeration>(*camera, "PixelFormat", "YCbCr601_422_8"));
    start();
    Frame const yuv = frame();
    ASSERT_EQ(yuv.size, std::size_t{WIDTH} * HEIGHT * 2);
    uint8_t const* line = yuv.buffer.data() + 5 * WIDTH * 2;
    EXPECT_NEAR(line[0], 16 + 219 * (fake::linear_to_srgb(0.5f / WIDTH)), 2);
    EXPECT_NEAR(line[2 * WIDTH - 2], 16 + 219 * (fake::linear_to_srgb((WIDTH - 0.5f) / WIDTH)), 2);
    for (uint32_t x = 0; x < WIDTH; x += 2)
    {
        EXPECT_NEAR(line[2 * x + 1], 128, 1);
        EXPECT_NEAR(line[2 * x + 3], 128, 1);
    }
}

TEST_F(FakeCamera, noise_follows_its_seed)
{
    ASSERT_TRUE(camera->features().get<Enumeration>("PixelFormat")->set_int(pfnc::BayerRG12));
    ASSERT_TRUE(set<Boolean>(*camera, "FakeNoise", true));
    ASSERT_TRUE(set<Integer>(*camera, "FakeNoiseSeed", int64_t{7}));
    std::vector<std::vector<uint16_t>> runs;
    for (int64_t seed : {7, 7, 8})
    {
        ASSERT_TRUE(set<Integer>(*camera, "FakeNoiseSeed", seed));
        start();
        runs.push_back(samples_of(frame()));
        ASSERT_TRUE(stop_camera(*camera));
    }
    EXPECT_EQ(runs[0], runs[1]);
    EXPECT_NE(runs[0], runs[2]);

    std::vector<uint16_t> const clean = mosaic(Pattern::color_checker, pfnc::BayerRG12);
    double bias = 0.0;
    double spread = 0.0;
    for (std::size_t i = 0; i < clean.size(); ++i)
    {
        double const error = static_cast<double>(runs[0][i]) - clean[i];
        bias += error;
        spread += error * error;
    }
    bias /= static_cast<double>(clean.size());
    spread = std::sqrt(spread / static_cast<double>(clean.size()));
    EXPECT_LT(std::abs(bias), 2.0);
    EXPECT_GT(spread, 5.0);  // shot noise of a mid-grey: about 0.01 of 4095
    EXPECT_LT(spread, 60.0);
}

TEST_F(FakeCamera, acquisition_locks_the_geometry_and_format_only)
{
    start();
    EXPECT_EQ(set<Integer>(*camera, "Width", int64_t{128}).error(), Errc::locked);
    EXPECT_EQ(set<Enumeration>(*camera, "PixelFormat", "Mono8").error(), Errc::locked);
    EXPECT_TRUE(set<Enumeration>(*camera, "TestPattern", "SiemensStar"));
    EXPECT_TRUE(set<Float>(*camera, "ExposureTime", 2000.0));
    EXPECT_TRUE(set<Float>(*camera, "AcquisitionFrameRate", 100.0));
    ASSERT_TRUE(stop_camera(*camera));
    EXPECT_TRUE(set<Integer>(*camera, "Width", int64_t{128}));
    EXPECT_EQ(set<Integer>(*camera, "Width", int64_t{130}).error(), Errc::out_of_range);
}

TEST_F(FakeCamera, frames_come_at_the_frame_rate)
{
    ASSERT_TRUE(set<Float>(*camera, "AcquisitionFrameRate", 50.0));
    start();
    Frame const first = frame();
    Readiness const ready = readiness(*camera);
    EXPECT_EQ(ready.due, first.capture_timestamp + 20ms);
    if (steady_clock::now() < ready.due - 1ms)
    {
        EXPECT_EQ(camera->stream()->wait(0ns).error(), Errc::timeout);
    }
    Frame const second = frame();
    Frame const third = frame();
    EXPECT_EQ(second.capture_timestamp - first.capture_timestamp, 20ms);
    EXPECT_EQ(third.capture_timestamp - second.capture_timestamp, 20ms);
    EXPECT_EQ(second.block_id, first.block_id + 1);
    EXPECT_EQ(third.device_timestamp - first.device_timestamp, 40ms);
    EXPECT_GE(third.host_timestamp, third.capture_timestamp);
    EXPECT_EQ(camera->stream()->wait(1s).value().capture_timestamp - third.capture_timestamp, 20ms);
}

TEST_F(FakeCamera, a_late_caller_gets_one_frame_per_free_buffer)
{
    ASSERT_TRUE(set<Float>(*camera, "AcquisitionFrameRate", 1000.0));
    start(2);
    Frame const first = frame();
    uint64_t const dropped = camera->stream()->status().frames_dropped;
    std::this_thread::sleep_for(60ms);
    auto late = camera->stream()->wait(0ns);
    ASSERT_TRUE(late);
    EXPECT_GE(late->block_id, first.block_id + 50);
    EXPECT_EQ(late->block_id - first.block_id - 1, camera->stream()->status().frames_dropped - dropped);
}

TEST_F(FakeCamera, frames_do_not_allocate)
{
    ASSERT_TRUE(camera->features().get<Enumeration>("PixelFormat")->set_int(pfnc::BayerRG12p));
    ASSERT_TRUE(set<Boolean>(*camera, "FakeNoise", true));
    ASSERT_TRUE(set<Float>(*camera, "AcquisitionFrameRate", 1000.0));
    start();
    frame();
    Stream& stream = *camera->stream();
    std::size_t const before = allocations();
    for (int i = 0; i < 5; ++i)
    {
        auto got = stream.wait(1s);
        ASSERT_TRUE(got);
        stream.queue(got->buffer);
    }
    EXPECT_EQ(allocations() - before, 0u);
}

TEST_F(FakeCamera, a_short_buffer_gets_the_lines_that_fit)
{
    start(1, std::size_t{WIDTH} * 10 + 7);
    Frame const got = frame();
    EXPECT_EQ(got.status, FrameStatus::too_large);
    EXPECT_EQ(got.size, std::size_t{WIDTH} * 10);
}

TEST_F(FakeCamera, demosaic_restores_the_color_checker)
{
    ASSERT_TRUE(stop_camera(*camera));
    uint32_t const width = 480;
    uint32_t const height = 320;
    ASSERT_TRUE(set<Integer>(*camera, "Width", int64_t{width}));
    ASSERT_TRUE(set<Integer>(*camera, "Height", int64_t{height}));
    ASSERT_TRUE(set<Enumeration>(*camera, "PixelFormat", "BayerGB12"));
    start();
    Frame const raw = frame();

    processing::Demosaic demosaic{width};
    processing::Settings settings{};
    settings.curve = processing::Curve::srgb;
    std::vector<uint8_t> rgb(std::size_t{width} * height * 3);
    ASSERT_TRUE(demosaic.convert(raw, settings, rgb));
    auto const centres = processing::patch_centres(fake::checker_corners(width, height));
    for (std::size_t patch = 0; patch < processing::PATCHES; ++patch)
    {
        std::size_t const pixel = static_cast<std::size_t>(std::lround(centres[patch].y)) * width
                                  + static_cast<std::size_t>(std::lround(centres[patch].x));
        for (std::size_t c = 0; c < 3; ++c)
        {
            EXPECT_NEAR(rgb[pixel * 3 + c], processing::CHECKER_SRGB[patch][c], 2) << patch;
        }
    }
}

TEST(FakeDataset, plays_back_ppm_images_in_name_order)
{
    Directory directory;
    uint32_t const width = 32;
    uint32_t const height = 20;
    std::vector<uint16_t> const second = ramp(std::size_t{width} * height * 3, 255, 7);
    std::vector<uint16_t> const first = ramp(std::size_t{width} * height * 3, 255, 3);
    directory.write("b.ppm", "P6", width, height, 255, {}, second);
    directory.write("a.ppm", "P6", width, height, 255, {}, first);
    directory.write("notes.txt", "", 0, 0, 0, {}, {});

    auto camera = open(directory.spec());
    ASSERT_NE(camera, nullptr);
    EXPECT_EQ(camera->features().get<Integer>("Width")->get().value(), int64_t{width});
    EXPECT_EQ(set<Integer>(*camera, "Width", int64_t{16}).error(), Errc::not_writable);
    ASSERT_TRUE(set<Enumeration>(*camera, "PixelFormat", "BayerBG16"));
    Buffers buffers{2, payload_size(*camera)};
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    processing::Format const format = *processing::format_of(pfnc::BayerBG16);
    for (std::vector<uint16_t> const* image : {&first, &second, &first})
    {
        auto got = next_frame(*camera, 2s);
        ASSERT_TRUE(got);
        std::vector<uint16_t> const samples = samples_of(*got);
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                uint16_t const code = (*image)[(y * width + x) * 3 + channel_at(format, x, y)];
                ASSERT_EQ(samples[y * width + x], expected(fake::srgb_to_linear(code / 255.0f), 65535)) << x << ", " << y;
            }
        }
        camera->stream()->queue(got->buffer);
    }
    EXPECT_TRUE(stop_camera(*camera));
}

TEST(FakeDataset, takes_linear_16_bit_ppm_cropped_to_whole_groups)
{
    Directory directory;
    std::vector<uint16_t> const image = ramp(35 * 21 * 3, 65535, 997);
    directory.write("linear.ppm", "P6", 35, 21, 65535, {"linear"}, image);
    auto camera = open(directory.spec());
    ASSERT_NE(camera, nullptr);
    EXPECT_EQ(camera->features().get<Integer>("Width")->get().value(), 32);
    EXPECT_EQ(camera->features().get<Integer>("Height")->get().value(), 20);
    ASSERT_TRUE(set<Enumeration>(*camera, "PixelFormat", "BayerRG16"));
    Buffers buffers{1, payload_size(*camera)};
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    auto got = next_frame(*camera, 2s);
    ASSERT_TRUE(got);
    std::vector<uint16_t> const samples = samples_of(*got);
    processing::Format const format = *processing::format_of(pfnc::BayerRG16);
    for (uint32_t y = 0; y < 20; ++y)
    {
        for (uint32_t x = 0; x < 32; ++x)
        {
            ASSERT_EQ(samples[y * 32 + x], image[(y * 35 + x) * 3 + channel_at(format, x, y)]);
        }
    }
    EXPECT_TRUE(stop_camera(*camera));
}

TEST(FakeDataset, plays_back_raw_pgm_frames_as_recorded)
{
    Directory directory;
    std::vector<uint16_t> const recorded = ramp(16 * 6, 4095, 151);
    directory.write("frame.pgm", "P5", 16, 6, 4095, {"pfnc 0x010C0059"}, recorded); // BayerRG12p
    auto camera = open(directory.spec());
    ASSERT_NE(camera, nullptr);
    auto* pixel_format = camera->features().get<Enumeration>("PixelFormat");
    EXPECT_EQ(pixel_format->get().value(), "BayerRG12p");
    EXPECT_EQ(pixel_format->entries().size(), 1u);
    EXPECT_FALSE(pixel_format->set("BayerRG8"));
    Buffers buffers{1, payload_size(*camera)};
    EXPECT_EQ(buffers.storage.front().size(), 16u * 6u * 3u / 2u);
    ASSERT_TRUE(start_camera(*camera, buffers.spans));
    auto got = next_frame(*camera, 2s);
    ASSERT_TRUE(got);
    EXPECT_EQ(got->pixel_format, pfnc::BayerRG12p);
    EXPECT_EQ(samples_of(*got), recorded);
    EXPECT_TRUE(stop_camera(*camera));
}

TEST(FakeDataset, open_errors_name_the_file_and_problem)
{
    auto const failure = [](std::string const& spec)
    {
        auto opened = AnyCamera::open(spec);
        EXPECT_FALSE(opened);
        if (opened)
        {
            return Error{};
        }
        return opened.error();
    };

    Error missing = failure("fake:/nonexistent/kickcam-fake");
    EXPECT_EQ(missing, Errc::device_lost);
    EXPECT_EQ(missing.detail, "/nonexistent/kickcam-fake: not a directory");

    Directory directory;
    std::string const path = directory.path.string();
    EXPECT_EQ(failure(directory.spec()).detail, path + ": no .ppm or .pgm image");

    directory.write("a.pgm", "P5", 16, 2, 255, {}, ramp(32, 255, 1));
    Error error = failure(directory.spec());
    EXPECT_EQ(error, Errc::invalid_parameter);
    EXPECT_EQ(error.detail, path + "/a.pgm: no '# pfnc 0x...' comment");

    directory.write("a.pgm", "P5", 16, 2, 255, {"pfnc 0x02180014"}, ramp(32, 255, 1));
    EXPECT_EQ(failure(directory.spec()).detail, path + "/a.pgm: pfnc 0x02180014 is not a mono or Bayer format");

    directory.write("a.pgm", "P5", 16, 2, 65535, {"pfnc 0x01100011"}, ramp(32, 4095, 1));
    EXPECT_EQ(failure(directory.spec()).detail, path + "/a.pgm: maxval 65535 above 4095, the format's largest sample");

    directory.write("a.pgm", "P5", 6, 2, 1023, {"pfnc 0x010A0058"}, ramp(12, 1023, 1));
    EXPECT_EQ(failure(directory.spec()).detail, path + "/a.pgm: width 6 is not a multiple of 4, the packing group");

    directory.write("a.pgm", "P5", 16, 2, 255, {"pfnc 0x01080009"}, ramp(32, 255, 1));
    directory.write("b.pgm", "P5", 16, 4, 255, {"pfnc 0x01080009"}, ramp(64, 255, 1));
    EXPECT_EQ(failure(directory.spec()).detail, path + "/b.pgm: 16 x 4, " + path + "/a.pgm is 16 x 2");

    directory.write("b.ppm", "P6", 16, 2, 255, {}, ramp(96, 255, 1));
    fs::remove(directory.path / "b.pgm");
    EXPECT_EQ(failure(directory.spec()).detail, path + "/b.ppm: a PPM among the images of " + path + "/a.pgm");

    fs::remove(directory.path / "a.pgm");
    EXPECT_EQ(failure(directory.spec()).detail, path + "/b.ppm: 16 x 2, smaller than 16 x 16");

    directory.write("b.ppm", "P6", 16, 16, 255, {}, ramp(10, 255, 1));
    EXPECT_EQ(failure(directory.spec()).detail, path + "/b.ppm: 10 bytes of raster, 16 x 16 needs 768");
}
