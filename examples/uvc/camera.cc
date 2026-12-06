// Opens a UVC source by its video node, sets its pixel format, and grabs ten frames into buffers the application
// owns.
//
// Usage: uvc_camera <video node> [pixel format], for example: uvc_camera /dev/video0 YUV422_8

#include <cstdint>
#include <format>
#include <iostream>
#include <string_view>
#include <vector>

#include "kickcam/duration.h"
#include "kickcam/uvc/Camera.h"
#include "kickcam/uvc/Stream.h"

using namespace kickcam;

namespace
{
    char const* status_name(FrameStatus status)
    {
        switch (status)
        {
            case FrameStatus::complete:        { return "complete"; }
            case FrameStatus::missing_packets: { return "missing packets"; }
            case FrameStatus::too_large:       { return "too large"; }
            case FrameStatus::aborted:         { return "aborted"; }
        }
        return "?";
    }

    bool execute(genapi::NodeMap& features, std::string_view name)
    {
        auto done = features.get<genapi::Command>(name)->execute();
        if (not done)
        {
            std::cerr << std::format("{}: {}\n", name, done.error().message());
            return false;
        }
        return true;
    }
}

int main(int argc, char* argv[])
{
    if (argc != 2 and argc != 3)
    {
        std::cerr << "usage: uvc_camera <video node> [pixel format]\n";
        return 2;
    }

    // Opens the source and generates its GenICam XML from its controls and formats: the features are ready to use.
    auto camera = uvc::Camera::open(argv[1]);
    if (not camera)
    {
        std::cerr << std::format("open: {}\n", camera.error().code.message());
        if (not camera.error().detail.empty())
        {
            std::cerr << camera.error().detail << '\n';
        }
        return 1;
    }
    // The XML of a UVC source always has the features used below.
    auto& features = camera->features();
    auto* pixel_format = features.get<genapi::Enumeration>("PixelFormat");
    if (argc == 3)
    {
        auto set = pixel_format->set(argv[2]);
        if (not set)
        {
            std::cerr << std::format("PixelFormat {}: {}\n", argv[2], set.error().message());
            return 1;
        }
    }
    auto entry = pixel_format->get();
    auto width = features.get<genapi::Integer>("Width")->get();
    auto height = features.get<genapi::Integer>("Height")->get();
    auto payload = features.get<genapi::Integer>("PayloadSize")->get();
    if (not entry or not width or not height or not payload)
    {
        std::cerr << "cannot read the format\n";
        return 1;
    }
    std::cout << std::format("{} {}x{}, PayloadSize {}\n", *entry, *width, *height, *payload);

    // KickCam starts no thread: the stream fills the buffers the application queues, and the application takes the
    // frames from its own loop, then gives each buffer back.
    auto stream = uvc::Stream::open(camera->device());
    if (not stream)
    {
        std::cerr << std::format("stream: {}\n", stream.error().message());
        return 1;
    }
    std::vector<std::vector<uint8_t>> buffers(4, std::vector<uint8_t>(static_cast<std::size_t>(*payload)));
    for (auto& buffer : buffers)
    {
        (*stream)->queue(buffer);
    }
    if (not execute(features, "AcquisitionStart"))
    {
        return 1;
    }
    for (int i = 0; i < 10; ++i)
    {
        auto frame = (*stream)->wait(1s);
        if (not frame)
        {
            std::cerr << std::format("wait: {}\n", frame.error().message());
            return 1;
        }
        std::cout << std::format("frame {}: {}x{}, {} bytes, {}\n", frame->block_id, frame->width, frame->height, frame->size,
                                 status_name(frame->status));
        (*stream)->queue(frame->buffer);
    }
    if (not execute(features, "AcquisitionStop"))
    {
        return 1;
    }
    return 0;
}
