// Opens a GigE Vision camera, reads a few standard features, and keeps control of it for ten seconds.
//
// Usage: gev_camera <camera IP address>

#include <format>
#include <iostream>
#include <string_view>
#include <thread>

#include "kickcam/duration.h"
#include "kickcam/gev/Camera.h"
#include "kickcam/gev/Discovery.h"

using namespace kickcam;

int main(int argc, char* argv[])
{
    if (argc != 2)
    {
        std::cerr << "usage: gev_camera <camera IP address>\n";
        return 2;
    }
    std::string_view const wanted = argv[1];

    auto devices = gev::discover(1s);
    if (not devices)
    {
        std::cerr << std::format("discovery: {}\n", devices.error().message());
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
        std::cerr << std::format("no camera at {}\n", wanted);
        return 1;
    }

    // Opens the device, reads and parses its GenICam XML: the camera's features are ready to use.
    auto camera = gev::Camera::open(found->control);
    if (not camera)
    {
        std::cerr << std::format("open: {}\n", camera.error().message());
        return 1;
    }

    auto& features = camera->features();
    for (std::string_view name : {"Width", "Height", "PayloadSize"})
    {
        auto value = features.get<genapi::Integer>(name)->get();
        if (value)
        {
            std::cout << std::format("{} = {}\n", name, *value);
        }
        else
        {
            std::cout << std::format("{}: {}\n", name, value.error().message());
        }
    }
    auto pixel_format = features.get<genapi::Enumeration>("PixelFormat")->get();
    if (pixel_format)
    {
        std::cout << std::format("PixelFormat = {}\n", *pixel_format);
    }

    // Writing features needs control of the camera. KickCam starts no thread: the application keeps control by
    // calling heartbeat() from its own loop, at least every third of the camera's heartbeat timeout.
    auto& device = camera->device();
    auto taken = device.take_control(false);
    if (not taken)
    {
        std::cerr << std::format("take control: {}\n", taken.error().message());
        return 1;
    }
    auto const end = steady_clock::now() + 10s;
    while (steady_clock::now() < end)
    {
        auto alive = device.heartbeat();
        if (not alive)
        {
            std::cerr << std::format("control lost: {}\n", alive.error().message());
            return 1;
        }
        std::this_thread::sleep_for(100ms); // the application's own work goes here
    }
    auto released = device.release_control();
    if (not released)
    {
        std::cerr << std::format("release control: {}\n", released.error().message());
        return 1;
    }
    return 0;
}
