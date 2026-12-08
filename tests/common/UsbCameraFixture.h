#ifndef KICKCAM_TESTS_COMMON_USB_CAMERA_FIXTURE_H
#define KICKCAM_TESTS_COMMON_USB_CAMERA_FIXTURE_H

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "kickcam/Control.h"
#include "kickcam/Frame.h"
#include "kickcam/Readiness.h"
#include "kickcam/genapi/NodeMap.h"
#include "finish.h"

namespace kickcam
{
    // A Player One or Touptek device opened on its fake, with its node map.
    template<typename Fake, typename Device>
    class UsbCameraFixture : public testing::Test
    {
    protected:
        template<typename Model>
        void open_camera(Model const& model, std::string vendor, std::string name)
        {
            auto owned = std::make_unique<Fake>();
            camera = owned.get();
            auto opened = tools::finish(open_device(std::move(owned), model, std::move(vendor), std::move(name)));
            ASSERT_TRUE(opened);
            device.reset(static_cast<Device*>(opened->release()));
            auto xml = device->xml();
            ASSERT_TRUE(xml);
            auto parsed = genapi::NodeMap::parse(*xml, *device);
            ASSERT_TRUE(parsed) << parsed.error().message();
            map = std::make_unique<genapi::NodeMap>(std::move(*parsed));
        }

        template<typename T>
        T& node(std::string_view name)
        {
            T* found = map->template get<T>(name);
            EXPECT_NE(found, nullptr) << name;
            return *found;
        }

        Fake* camera{nullptr};
        std::unique_ptr<Device> device;
        std::unique_ptr<genapi::NodeMap> map;
    };

    template<typename Fake, typename Device, typename Stream>
    class UsbStreamFixture : public UsbCameraFixture<Fake, Device>
    {
    protected:
        void open(std::size_t in_flight)
        {
            stream.reset();
            auto opened = open_stream(*this->device, {in_flight}, 0);
            ASSERT_TRUE(opened);
            stream = std::move(*opened);
        }

        std::size_t payload()
        {
            return payload_size(*this->map).value();
        }

        std::span<uint8_t> buffer(std::size_t size)
        {
            buffers.emplace_back(size, 0xEE);
            return buffers.back();
        }

        // One AcquisitionStart: Errc::busy while the start sequence pauses.
        result<void> start_step()
        {
            return execute(*this->map, "AcquisitionStart");
        }

        result<void> start()
        {
            auto done = start_step();
            while (not done and done.error() == Errc::busy)
            {
                std::this_thread::sleep_until(retry_at(*this->device, steady_clock::now()));
                done = start_step();
            }
            return done;
        }

        result<void> stop()
        {
            return execute(*this->map, "AcquisitionStop");
        }

        // stream->wait() drives the fake.
        result<Frame> take(nanoseconds timeout)
        {
            std::array<bool, 1> ready{};
            auto const deadline = steady_clock::now() + timeout;
            while (true)
            {
                auto frame = stream->wait(std::max(0ns, deadline - steady_clock::now()));
                if (frame or frame.error() != Errc::timeout or steady_clock::now() >= deadline)
                {
                    return frame;
                }
                std::array const set{readiness(*stream)};
                auto waited = wait_any(set, ready, deadline);
                if (not waited)
                {
                    return std::unexpected(waited.error());
                }
            }
        }

        result<Frame> wait_arriving(nanoseconds timeout)
        {
            std::array<bool, 1> ready{};
            auto const deadline = steady_clock::now() + timeout;
            while (steady_clock::now() < deadline)
            {
                this->camera->arrive(64);
                std::array const set{readiness(*stream)};
                auto waited = wait_any(set, ready, deadline);
                if (not waited)
                {
                    return std::unexpected(waited.error());
                }
                if (not ready[0])
                {
                    continue;
                }
                auto frame = stream->wait(0ns);
                if (frame or frame.error() != Errc::timeout)
                {
                    return frame;
                }
            }
            return make_unexpected(Errc::timeout);
        }

        static bool holds(Frame const& frame, uint32_t number)
        {
            for (std::size_t i = 0; i < frame.size; ++i)
            {
                if (frame.buffer[i] != Fake::pixel(number, i))
                {
                    ADD_FAILURE() << "byte " << i << " of frame " << number;
                    return false;
                }
            }
            return true;
        }

        std::vector<std::vector<uint8_t>> buffers;
        std::unique_ptr<Stream> stream; // after buffers: destroyed first, it holds spans of them
    };
}

#endif
