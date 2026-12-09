#include "helpers.h"

#include "kickcam/PixelFormat.h"

namespace kickcam::uvc
{
    namespace
    {
        Control integer(std::string name, int64_t minimum, int64_t maximum, int64_t step, Meaning meaning = Meaning::none)
        {
            return Control{std::move(name), meaning, ControlType::integer, minimum, maximum, step, {}, false, false};
        }

        Control boolean(std::string name, Meaning meaning = Meaning::none)
        {
            return Control{std::move(name), meaning, ControlType::boolean, 0, 1, 1, {}, false, false};
        }

        std::vector<FrameSize> sizes(std::initializer_list<std::pair<uint32_t, uint32_t>> list, std::vector<Interval> intervals)
        {
            std::vector<FrameSize> result;
            for (auto [width, height] : list)
            {
                result.push_back({width, height, intervals});
            }
            return result;
        }

        Control d455_gain()
        {
            return integer("Gain", 16, 248, 1, Meaning::gain);
        }
    }

    Model webcam()
    {
        Model model;
        model.info = {"Chicony Electronics Co.,Ltd.", "Integrated Camera", "0001", "", ""};
        model.controls.push_back(integer("Brightness", -64, 64, 1));
        model.controls.push_back(integer("Contrast", 0, 100, 1));
        model.controls.push_back(integer("Saturation", 0, 100, 1));
        model.controls.push_back(integer("Hue", -40, 40, 1));
        model.controls.push_back(integer("Gamma", 100, 500, 1, Meaning::gamma_x100));
        model.controls.push_back(integer("Sharpness", 0, 7, 1));
        model.controls.push_back(integer("Backlight Compensation", 0, 2, 1));
        model.controls.push_back(boolean("White Balance, Automatic", Meaning::white_balance_auto));
        model.controls.push_back(boolean("Exposure, Dynamic Framerate"));
        Control privacy = boolean("Privacy");
        privacy.read_only = true;
        model.controls.push_back(privacy);
        model.controls.push_back(Control{"Power Line Frequency", Meaning::none, ControlType::menu, 0, 2, 1,
                                         {{0, "Disabled", 0}, {1, "50 Hz", 0}, {2, "60 Hz", 0}}, false, false});
        model.controls.push_back(Control{"Auto Exposure", Meaning::exposure_auto, ControlType::menu, 0, 3, 1,
                                         {{1, "Manual Mode", 0}, {3, "Aperture Priority Mode", 0}}, false, false});
        model.controls.push_back(integer("White Balance Temperature", 2800, 6500, 10));
        model.controls.push_back(integer("Exposure Time, Absolute", 1, 10000, 1, Meaning::exposure_time_100us));

        std::vector<Interval> const fps30{{1, 30}};
        model.formats.push_back({pfnc::JPEG, MJPG, sizes({{640, 360}, {640, 480}, {1280, 720}, {1920, 1080}, {2592, 1944}}, fps30)});
        model.formats.push_back({pfnc::YCbCr601_422_8, YUYV, sizes({{640, 480}, {640, 360}}, fps30)});
        return model;
    }

    Model d455_depth()
    {
        Model model;
        model.info = {"Intel(R) RealSense(TM)", "Intel(R) RealSense(TM) Depth Camera 455", "243323062081", "", ""};
        model.controls.push_back(d455_gain());
        std::vector<Interval> const up_to_90{{1, 5}, {1, 15}, {1, 30}, {1, 60}, {1, 90}};
        std::vector<FrameSize> depth = sizes({{256, 144}, {424, 240}, {480, 270}, {640, 360}, {640, 480}, {848, 480}}, up_to_90);
        depth.push_back({848, 100, {{1, 100}}});
        depth.push_back({1280, 720, {{1, 6}, {1, 15}, {1, 30}}});
        model.formats.push_back({pfnc::Coord3D_C16, Z16, depth});
        return model;
    }

    Model d455_colour()
    {
        Model model;
        model.info = d455_depth().info;
        model.controls.push_back(integer("Gain", 0, 128, 1, Meaning::gain));
        model.controls.push_back(Control{"Auto Exposure", Meaning::exposure_auto, ControlType::menu, 0, 3, 1,
                                         {{1, "Manual Mode", 0}, {3, "Aperture Priority Mode", 0}}, false, false});
        model.controls.push_back(integer("Exposure Time, Absolute", 1, 10000, 1, Meaning::exposure_time_100us));
        std::vector<Interval> const rates{{1, 5}, {1, 15}, {1, 30}, {1, 60}};
        model.formats.push_back({pfnc::YCbCr601_422_8, YUYV, sizes({{640, 480}, {848, 480}, {1280, 720}}, rates)});
        return model;
    }

    Model d455_infrared()
    {
        Model model = d455_depth();
        model.formats.clear();
        std::vector<Interval> const rates{{1, 5}, {1, 15}, {1, 30}};
        model.formats.push_back({pfnc::Mono8, GREY, sizes({{640, 480}, {848, 480}, {1280, 800}}, rates)});
        model.formats.push_back({pfnc::Mono8, GREY, sizes({{256, 144}}, rates)});
        model.formats.push_back({pfnc::YCbCr601_422_8_CbYCrY, UYVY, sizes({{640, 480}, {1280, 800}}, rates)});
        model.formats.push_back({0, Y8I, sizes({{640, 480}, {1280, 800}, {320, 200}}, rates)});
        model.formats.push_back({0, Y12I, sizes({{1280, 800}}, rates)});
        return model;
    }

    Model tegra_head()
    {
        Model model;
        model.info = {"tegra-video", "vi-output, synthetic 9-0028", "", "", ""};
        model.controls.push_back(Control{"Gain", Meaning::gain, ControlType::integer64, 16, 249, 1, {}, false, false});
        model.controls.push_back(Control{"Exposure", Meaning::exposure_time_us, ControlType::integer64, 15, 16666, 1, {}, false, false});
        model.controls.push_back(Control{"Frame Rate", Meaning::none, ControlType::integer64, 2000000, 60330000, 1, {}, false, false});
        model.formats.push_back({pfnc::BayerBG16, BG12, sizes({{1632, 1264}}, {{1, 60}})});
        return model;
    }

    testing::AssertionResult UvcTest::open(Model model, Mode mode)
    {
        backend.current = mode;
        registers.emplace(std::move(model), backend);
        registers->attach(&backend);
        auto parsed = genapi::NodeMap::parse(registers->xml(), *registers);
        if (not parsed)
        {
            return testing::AssertionFailure() << parsed.error().message();
        }
        map.emplace(std::move(*parsed));
        return testing::AssertionSuccess();
    }
}
