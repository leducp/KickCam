#include <print>
#include <string_view>
#include <thread>
#include <utility>

#include "kickcam/duration.h"
#include "kickcam/gev/Camera.h"
#include "kickcam/gev/Discovery.h"

using namespace kickcam;

int main(int argc, char* argv[])
{
    if (argc != 2)
    {
        std::println(stderr, "usage: gev_camera <camera IP address>");
        return 2;
    }
    std::string_view const wanted = argv[1];

    auto devices = gev::discover(1s);
    if (not devices)
    {
        std::println(stderr, "discovery: {}", devices.error().message());
        return 1;
    }
    gev::Discovered const* found = nullptr;
    for (auto const& device : *devices)
    {
        if (gev::to_string(device.control.address) == wanted)
        {
            found = &device;
        }
    }
    if (found == nullptr)
    {
        std::println(stderr, "no camera at {}", wanted);
        return 1;
    }

    auto opened = gev::Device::open(found->control);
    if (not opened)
    {
        std::println(stderr, "open: {}", opened.error().message());
        return 1;
    }
    // One device transaction per step: a real-time loop interleaves them with its other work.
    auto opening = gev::Camera::opening(std::move(*opened));
    auto camera = opening->step();
    while (not camera and camera.error().code == Errc::again)
    {
        camera = opening->step();
    }
    if (not camera)
    {
        std::println(stderr, "open: {}", camera.error().code.message());
        if (not camera.error().detail.empty())
        {
            std::println(stderr, "{}", camera.error().detail);
        }
        return 1;
    }

    auto& features = (*camera)->features();
    for (std::string_view name : {"Width", "Height", "PayloadSize"})
    {
        auto const* integer = features.get<genapi::Integer>(name);
        if (integer == nullptr)
        {
            std::println("{}: no such integer", name);
            continue;
        }
        auto value = integer->get();
        if (value)
        {
            std::println("{} = {}", name, *value);
        }
        else
        {
            std::println("{}: {}", name, value.error().message());
        }
    }
    auto const* pixel_format = features.get<genapi::Enumeration>("PixelFormat");
    if (pixel_format == nullptr)
    {
        std::println("PixelFormat: no such enumeration");
    }
    else
    {
        auto entry = pixel_format->get();
        if (entry)
        {
            std::println("PixelFormat = {}", *entry);
        }
        else
        {
            std::println("PixelFormat: {}", entry.error().message());
        }
    }

    // Feature writes require control. Call heartbeat() from the application loop at least every third of the heartbeat
    // timeout.
    auto& device = (*camera)->device();
    auto taken = device.take_control(false);
    if (not taken)
    {
        std::println(stderr, "take control: {}", taken.error().message());
        return 1;
    }
    auto const end = steady_clock::now() + 10s;
    while (steady_clock::now() < end)
    {
        auto alive = device.heartbeat();
        if (not alive)
        {
            // Treat a timeout as a disconnect so destruction skips the release command.
            if (alive.error() == Errc::timeout)
            {
                device.abandon();
            }
            std::println(stderr, "control lost: {}", alive.error().message());
            return 1;
        }
        std::this_thread::sleep_for(100ms);
    }
    auto released = device.release_control();
    if (not released)
    {
        std::println(stderr, "release control: {}", released.error().message());
        return 1;
    }
    return 0;
}
