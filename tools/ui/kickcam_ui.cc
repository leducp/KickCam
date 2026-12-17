#include <argparse/argparse.hpp>

#include <algorithm>
#include <csignal>
#include <print>

#include "kickcam/Discovery.h"
#include "kickcam/camera.h"
#include "kickcam/version.h"

#include "App.h"
#include "Display.h"
#include "GuiApp.h"

using namespace kickcam;

namespace
{
    volatile std::sig_atomic_t interrupted = 0;
}

int main(int argc, char* argv[])
{
    argparse::ArgumentParser program{"kickcam_ui", KICKCAM_GIT_DESCRIBE};
    program.add_description("Configure and stream a GigE Vision, USB3 Vision, UVC, RealSense, Player One or Touptek camera, and "
                            "calibrate its colours.");
    program.add_argument("device")
    .help("a spec, or a bare identifier: node, port or bus, bus/source, serial number, user-defined name, IP or MAC address, USB3 Vision GUID; "
          "without it, the window lists the cameras found")
    .nargs(argparse::nargs_pattern::optional);
    program.add_argument("--timeout").help("discovery timeout in ms").metavar("MS").default_value(1000).scan<'i', int>();
    program.add_argument("--packet-size").help("largest stream packet size to try, the interface MTU by default").metavar("BYTES").default_value(0).scan<'i', int>();
    program.add_argument("--backend").help("initial Bayer conversion, Auto on the Display page by default: Vulkan when a device takes it, else the CPU").choices("cpu", "vulkan").metavar("cpu|vulkan");
    try
    {
        program.parse_args(argc, argv);
    }
    catch (std::exception const& error)
    {
        std::print(stderr, "{}\n{}", error.what(), program.help().str());
        return 2;
    }

    processing::Backend backend = processing::Backend::automatic;
    if (program.present("--backend") == "cpu")
    {
        backend = processing::Backend::cpu;
    }
    else if (program.present("--backend") == "vulkan")
    {
        backend = processing::Backend::vulkan;
    }
    milliseconds const timeout{program.get<int>("--timeout")};
    CameraOptions options;
    if (int const packet_size = program.get<int>("--packet-size"); packet_size != 0)
    {
        options.gev_stream.packet_size = static_cast<uint16_t>(std::clamp(packet_size, 576, 65535));
    }
    // At one poll per GUI frame, full rate needs about 8 MiB queued. Linux defaults usbfs_memory_mb to 16.
    options.playerone_stream.in_flight = 8 << 20;

    std::optional<Discovered> wanted;
    if (program.present("device"))
    {
        auto found = find(program.get<std::string>("device"), timeout);
        if (not found)
        {
            std::println(stderr, "{}", found.error().message());
            return 1;
        }
        wanted = *found;
    }

    ui::GuiApp gui{"KickCam UI", 1440, 900, true};
    if (not gui.valid())
    {
        std::println(stderr, "cannot open a window");
        return 1;
    }
    auto display = ui::Display::create(gui.glsl_version(), backend);
    auto plain = ui::Display::create(gui.glsl_version(), backend);
    if (not display or not plain)
    {
        std::string error = "display";
        if (not display)
        {
            error = display.error();
        }
        else if (not plain)
        {
            error = plain.error();
        }
        std::println(stderr, "display: {}", error);
        return 1;
    }
    ui::App app{gui, **display, **plain, options, timeout};
    if (wanted)
    {
        app.open({*wanted, options, true});
    }
    else
    {
        app.show_picker();
    }
    std::signal(SIGINT, [](int) { interrupted = 1; });
    std::signal(SIGTERM, [](int) { interrupted = 1; });
    bool running = true;
    while (running and not interrupted)
    {
        if (not gui.begin_frame())
        {
            gui.cancel_close();
            app.quit();
            continue;
        }
        running = app.frame();
        gui.end_frame();
    }
    return 0;
}
