#include <cstdint>
#include <print>
#include <string_view>
#include <utility>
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
            std::println(stderr, "{}: {}", name, done.error().message());
            return false;
        }
        return true;
    }
}

int main(int argc, char* argv[])
{
    if (argc != 2 and argc != 3)
    {
        std::println(stderr, "usage: uvc_camera <video node> [pixel format]");
        return 2;
    }

    auto opened = uvc::Device::open(argv[1]);
    if (not opened)
    {
        std::println(stderr, "open: {}", opened.error().message());
        return 1;
    }
    // One device transaction per step: a real-time loop interleaves them with its other work.
    auto opening = uvc::Camera::opening(std::move(*opened));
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
    // UVC's generated XML guarantees these features.
    auto& features = (*camera)->features();
    auto* pixel_format = features.get<genapi::Enumeration>("PixelFormat");
    if (argc == 3)
    {
        auto set = pixel_format->set(argv[2]);
        if (not set)
        {
            std::println(stderr, "PixelFormat {}: {}", argv[2], set.error().message());
            return 1;
        }
    }
    auto entry = pixel_format->get();
    auto width = features.get<genapi::Integer>("Width")->get();
    auto height = features.get<genapi::Integer>("Height")->get();
    auto payload = features.get<genapi::Integer>("PayloadSize")->get();
    if (not entry or not width or not height or not payload)
    {
        std::println(stderr, "cannot read the format");
        return 1;
    }
    std::println("{} {}x{}, PayloadSize {}", *entry, *width, *height, *payload);

    // Keep the buffers alive until the stream closes.
    std::vector<std::vector<uint8_t>> buffers(4, std::vector<uint8_t>(static_cast<std::size_t>(*payload)));
    auto stream = uvc::Stream::open((*camera)->device());
    if (not stream)
    {
        std::println(stderr, "stream: {}", stream.error().message());
        return 1;
    }
    char const* mode = "zero-copy";
    if ((*stream)->status().capture_mode == CaptureMode::copy)
    {
        mode = "copy from driver buffers";
    }
    std::println("capture: {}", mode);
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
            std::println(stderr, "wait: {}", frame.error().message());
            return 1;
        }
        std::println("frame {}: {}x{}, {} bytes, {}", frame->block_id, frame->width, frame->height, frame->size,
                                 status_name(frame->status));
        (*stream)->queue(frame->buffer);
    }
    if (not execute(features, "AcquisitionStop"))
    {
        return 1;
    }
    return 0;
}
