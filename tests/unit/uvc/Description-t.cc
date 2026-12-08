#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <limits>

#include "kickcam/PixelFormat.h"
#include "helpers.h"

using namespace kickcam;
using namespace kickcam::genapi;
using namespace kickcam::uvc;
using testing::ElementsAre;

namespace
{
    std::vector<std::string> entries_of(Enumeration const* enumeration)
    {
        std::vector<std::string> names;
        for (EnumEntry const* entry : enumeration->entries())
        {
            names.push_back(entry->name());
        }
        return names;
    }

    std::vector<std::string> features_of(Category const* category)
    {
        std::vector<std::string> names;
        for (Node const* feature : category->features())
        {
            names.push_back(feature->name());
        }
        return names;
    }

    Control control(std::string name, ControlType type, int64_t minimum, int64_t maximum)
    {
        return Control{std::move(name), Meaning::none, type, minimum, maximum, 1, {}, false, false};
    }

    Model synthetic(std::vector<Control> controls)
    {
        Model model;
        model.info = {"KickCam", "Synthetic", "1", "1.0", ""};
        model.controls = std::move(controls);
        model.formats.push_back({pfnc::Mono8, GREY, {{640, 480, {{1, 30}}}}});
        return model;
    }

    constexpr Mode SYNTHETIC_MODE{GREY, 640, 480, {1, 30}};
}

class Description : public UvcTest
{
};

TEST_F(Description, WebcamHasItsFormatsSizesAndRate)
{
    ASSERT_TRUE(open(webcam(), {MJPG, 1280, 720, {1, 30}}));
    EXPECT_EQ(map->schema_version(), (SchemaVersion{1, 1, 0}));
    EXPECT_EQ(map->get<String>("DeviceVendorName")->get(), "Chicony Electronics Co.,Ltd.");
    EXPECT_EQ(map->get<String>("DeviceModelName")->get(), "Integrated Camera");
    EXPECT_EQ(map->get<String>("DeviceSerialNumber")->get(), "0001");
    EXPECT_EQ(error_of(map->get<String>("DeviceSerialNumber")->set("2")), Errc::not_writable);

    auto pixel_format = map->get<Enumeration>("PixelFormat");
    EXPECT_THAT(entries_of(pixel_format), ElementsAre("JPEG", "YCbCr601_422_8"));
    EXPECT_EQ(pixel_format->get(), "JPEG");
    EXPECT_EQ(pixel_format->get_int(), pfnc::JPEG);

    auto frame_size = map->get<Enumeration>("FrameSize");
    EXPECT_THAT(entries_of(frame_size), ElementsAre("Size640x360", "Size640x480", "Size1280x720", "Size1920x1080", "Size2592x1944"));
    EXPECT_EQ(frame_size->get(), "Size1280x720");

    auto width = map->get<Integer>("Width");
    EXPECT_EQ(width->get(), 1280);
    EXPECT_EQ(width->min(), 640);
    EXPECT_EQ(width->max(), 2592);
    EXPECT_EQ(map->get<Integer>("Height")->min(), 360);
    EXPECT_EQ(map->get<Integer>("HeightMax")->get(), 1944);

    auto rate = map->get<Float>("AcquisitionFrameRate");
    EXPECT_EQ(rate->get(), 30.0);
    EXPECT_EQ(rate->min(), 30.0);
    EXPECT_EQ(rate->max(), 30.0);

    EXPECT_THAT(entries_of(map->get<Enumeration>("AcquisitionMode")), ElementsAre("Continuous"));
    EXPECT_NE(map->get<Command>("AcquisitionStart"), nullptr);
    EXPECT_NE(map->get<Command>("AcquisitionStop"), nullptr);
    backend.payload = 1843200;
    EXPECT_EQ(map->get<Integer>("PayloadSize")->get(), 1843200);
    EXPECT_EQ(map->get<Integer>("TLParamsLocked")->get(), 0);
}

TEST_F(Description, WebcamControlsGetSfncOrPascalCaseNames)
{
    ASSERT_TRUE(open(webcam(), {MJPG, 1280, 720, {1, 30}}));
    EXPECT_EQ(map->get("Gain"), nullptr);
    EXPECT_EQ(map->get("GainAuto"), nullptr);

    auto exposure = map->get<Float>("ExposureTime");
    ASSERT_NE(exposure, nullptr);
    EXPECT_EQ(exposure->min(), 100.0);
    EXPECT_EQ(exposure->max(), 1000000.0);

    auto exposure_auto = map->get<Enumeration>("ExposureAuto");
    EXPECT_THAT(entries_of(exposure_auto), ElementsAre("Off", "Continuous"));
    EXPECT_EQ(exposure_auto->entries()[0]->value(), exposure_mode::MANUAL);
    EXPECT_EQ(exposure_auto->entries()[1]->value(), exposure_mode::APERTURE_PRIORITY);

    auto gamma = map->get<Float>("Gamma");
    ASSERT_NE(gamma, nullptr);
    EXPECT_EQ(gamma->min(), 1.0);
    EXPECT_EQ(gamma->max(), 5.0);
    EXPECT_THAT(entries_of(map->get<Enumeration>("BalanceWhiteAuto")), ElementsAre("Off", "Continuous"));

    auto brightness = map->get<Integer>("Brightness");
    EXPECT_EQ(brightness->min(), -64);
    EXPECT_EQ(brightness->max(), 64);
    EXPECT_EQ(map->get<Integer>("WhiteBalanceTemperature")->inc(), 10);
    EXPECT_NE(map->get<Boolean>("ExposureDynamicFramerate"), nullptr);
    EXPECT_EQ(map->get<Boolean>("Privacy")->access(), Access::RO);

    auto power_line = map->get<Enumeration>("PowerLineFrequency");
    EXPECT_THAT(entries_of(power_line), ElementsAre("Disabled", "Value50Hz", "Value60Hz"));

    EXPECT_THAT(features_of(map->get<Category>("Root")), ElementsAre("DeviceControl", "ImageFormatControl", "AcquisitionControl",
                                                                     "AnalogControl", "TransportLayerControl", "UvcControl"));
    EXPECT_THAT(features_of(map->get<Category>("AcquisitionControl")),
                ElementsAre("AcquisitionMode", "AcquisitionStart", "AcquisitionStop", "AcquisitionFrameRate", "ExposureAuto", "ExposureTime"));
    EXPECT_THAT(features_of(map->get<Category>("AnalogControl")), ElementsAre("Gamma", "BalanceWhiteAuto"));
    EXPECT_THAT(features_of(map->get<Category>("UvcControl")),
                ElementsAre("Brightness", "Contrast", "Saturation", "Hue", "Sharpness", "BacklightCompensation", "ExposureDynamicFramerate",
                            "Privacy", "PowerLineFrequency", "WhiteBalanceTemperature"));
}

TEST_F(Description, OtherExposureModesKeepTheirLabels)
{
    Model model = webcam();
    std::vector<MenuEntry> const modes{{0, "Auto Mode", 0}, {1, "Manual Mode", 0}, {2, "Shutter Priority Mode", 0}, {3, "Aperture Priority Mode", 0}};
    model.controls[webcam_control::AUTO_EXPOSURE].entries = modes;
    ASSERT_TRUE(open(model, {MJPG, 1280, 720, {1, 30}}));
    auto exposure_auto = map->get<Enumeration>("ExposureAuto");
    EXPECT_THAT(entries_of(exposure_auto), ElementsAre("Off", "Continuous", "AutoMode", "ShutterPriorityMode"));
    EXPECT_EQ(exposure_auto->entries()[1]->value(), exposure_mode::APERTURE_PRIORITY);
    EXPECT_EQ(exposure_auto->entries()[2]->value(), exposure_mode::AUTO);
    EXPECT_EQ(exposure_auto->entries()[3]->value(), exposure_mode::SHUTTER_PRIORITY);

    backend.values[webcam_control::AUTO_EXPOSURE] = exposure_mode::AUTO;
    EXPECT_EQ(exposure_auto->get(), "AutoMode");
}

TEST_F(Description, InactiveControlsAreLocked)
{
    backend.locked[webcam_control::EXPOSURE_TIME] = true;
    backend.locked[webcam_control::WHITE_BALANCE_TEMPERATURE] = true;
    ASSERT_TRUE(open(webcam(), {MJPG, 1280, 720, {1, 30}}));
    EXPECT_EQ(map->get<Float>("ExposureTime")->access(), Access::RO);
    EXPECT_EQ(error_of(map->get<Float>("ExposureTime")->set(15600.0)), Errc::locked);
    EXPECT_EQ(error_of(map->get<Integer>("WhiteBalanceTemperature")->set(4000)), Errc::locked);
    EXPECT_EQ(map->get<Integer>("Brightness")->access(), Access::RW);

    backend.locked[webcam_control::EXPOSURE_TIME] = false;
    EXPECT_TRUE(map->get<Float>("ExposureTime")->set(15600.0));
}

TEST_F(Description, ControlRefusedByTheDeviceIsLocked)
{
    // The D455 reports gain writable and active even when auto exposure blocks writes.
    ASSERT_TRUE(open(d455_colour(), {YUYV, 640, 480, {1, 30}}));
    auto gain = map->get<Float>("Gain");
    EXPECT_EQ(gain->access(), Access::RW);
    backend.write_failure = std::make_error_code(std::errc::permission_denied);
    EXPECT_EQ(error_of(gain->set(70.0)), Errc::locked);
}

TEST_F(Description, RealSenseColourGainIsLockedUnderAutoExposure)
{
    Model model = d455_colour();
    model.gain_locked_by_auto_exposure = true;
    backend.values[d455_colour_control::GAIN] = 64;
    backend.values[d455_colour_control::AUTO_EXPOSURE] = exposure_mode::APERTURE_PRIORITY;
    ASSERT_TRUE(open(std::move(model), {YUYV, 640, 480, {1, 30}}));
    auto gain = map->get<Float>("Gain");
    EXPECT_EQ(gain->access(), Access::RO);
    EXPECT_EQ(error_of(gain->set(70.0)), Errc::locked);
    EXPECT_EQ(backend.values[d455_colour_control::GAIN], 64);

    ASSERT_TRUE(map->get<Enumeration>("ExposureAuto")->set("Off"));
    EXPECT_EQ(gain->access(), Access::RW);
    EXPECT_TRUE(gain->set(70.0));
    EXPECT_EQ(backend.values[d455_colour_control::GAIN], 70);
}

TEST_F(Description, MicrosecondExposureAndBooleanAutoExposure)
{
    Control exposure = control("Exposure", ControlType::integer, 1, 200000);
    exposure.meaning = Meaning::exposure_time_us;
    Control automatic = control("Auto Exposure", ControlType::boolean, 0, 1);
    automatic.meaning = Meaning::exposure_auto_bool;
    ASSERT_TRUE(open(synthetic({exposure, automatic}), SYNTHETIC_MODE));

    auto exposure_time = map->get<Float>("ExposureTime");
    ASSERT_NE(exposure_time, nullptr);
    EXPECT_EQ(exposure_time->min(), 1.0);
    EXPECT_EQ(exposure_time->max(), 200000.0);
    EXPECT_TRUE(exposure_time->set(33000.0));
    EXPECT_EQ(backend.values[0], 33000);

    auto exposure_auto = map->get<Enumeration>("ExposureAuto");
    EXPECT_THAT(entries_of(exposure_auto), ElementsAre("Off", "Continuous"));
    EXPECT_TRUE(exposure_auto->set("Continuous"));
    EXPECT_EQ(backend.values[1], 1);
    EXPECT_THAT(features_of(map->get<Category>("AcquisitionControl")),
                ElementsAre("AcquisitionMode", "AcquisitionStart", "AcquisitionStop", "AcquisitionFrameRate", "ExposureTime", "ExposureAuto"));
}

TEST_F(Description, FocusAndIrisGoInOpticControl)
{
    Control focus = control("Focus, Automatic Continuous", ControlType::boolean, 0, 1);
    focus.meaning = Meaning::focus_auto;
    Control iris = control("Iris, Absolute", ControlType::integer, 100, 1600);
    iris.meaning = Meaning::iris_x100;
    ASSERT_TRUE(open(synthetic({focus, iris}), SYNTHETIC_MODE));

    EXPECT_THAT(features_of(map->get<Category>("OpticControl")), ElementsAre("FocusAuto", "Aperture"));
    auto focus_auto = map->get<Enumeration>("FocusAuto");
    EXPECT_THAT(entries_of(focus_auto), ElementsAre("Off", "Continuous"));
    EXPECT_TRUE(focus_auto->set("Continuous"));
    EXPECT_EQ(backend.values[0], 1);
    auto aperture = map->get<Float>("Aperture");
    EXPECT_EQ(aperture->min(), 1.0);
    EXPECT_EQ(aperture->max(), 16.0);
    EXPECT_TRUE(aperture->set(2.8));
    EXPECT_EQ(backend.values[1], 280);
}

TEST_F(Description, BackendControlsGoInTheBackendCategory)
{
    Control const power = control("Laser Power", ControlType::integer, 0, 360);
    backend.current = {MJPG, 1280, 720, {1, 30}};
    registers.emplace(webcam(), backend);
    registers->add_controls({power}, "VendorControl", backend);
    auto parsed = NodeMap::parse(registers->xml({"VendorControl"}), *registers);
    ASSERT_TRUE(parsed) << parsed.error().message();
    EXPECT_THAT(features_of(parsed->get<Category>("VendorControl")), ElementsAre("LaserPower"));
    EXPECT_EQ(features_of(parsed->get<Category>("UvcControl")).size(), 10u);
    EXPECT_THAT(features_of(parsed->get<Category>("Root")), ElementsAre("DeviceControl", "ImageFormatControl", "AcquisitionControl",
                                                                        "AnalogControl", "TransportLayerControl", "UvcControl",
                                                                        "VendorControl"));
}

TEST_F(Description, DepthNodeHasOnlyGain)
{
    ASSERT_TRUE(open(d455_depth(), {Z16, 848, 480, {1, 30}}));
    EXPECT_THAT(entries_of(map->get<Enumeration>("PixelFormat")), ElementsAre("Coord3D_C16"));
    EXPECT_EQ(map->get<Enumeration>("PixelFormat")->get_int(), pfnc::Coord3D_C16);
    EXPECT_THAT(entries_of(map->get<Enumeration>("FrameSize")),
                ElementsAre("Size256x144", "Size424x240", "Size480x270", "Size640x360", "Size640x480", "Size848x100", "Size848x480", "Size1280x720"));

    auto gain = map->get<Float>("Gain");
    ASSERT_NE(gain, nullptr);
    EXPECT_EQ(gain->min(), 16.0);
    EXPECT_EQ(gain->max(), 248.0);
    EXPECT_EQ(map->get("ExposureTime"), nullptr);
    EXPECT_EQ(map->get("Gamma"), nullptr);
    EXPECT_EQ(map->get("UvcControl"), nullptr);
    EXPECT_THAT(features_of(map->get<Category>("AnalogControl")), ElementsAre("Gain"));

    auto rate = map->get<Float>("AcquisitionFrameRate");
    EXPECT_EQ(rate->min(), 5.0);
    EXPECT_EQ(rate->max(), 90.0);
}

TEST_F(Description, TegraHeadHasMicrosecondExposureAndRawGain)
{
    backend.values[tegra_control::GAIN] = 16;
    backend.values[tegra_control::EXPOSURE] = 4000;
    ASSERT_TRUE(open(tegra_head(), {BG12, 1632, 1264, {1, 60}}));
    EXPECT_THAT(entries_of(map->get<Enumeration>("PixelFormat")), ElementsAre("BayerBG16"));
    EXPECT_EQ(map->get<Enumeration>("PixelFormat")->get_int(), pfnc::BayerBG16);

    auto exposure = map->get<Float>("ExposureTime");
    ASSERT_NE(exposure, nullptr);
    EXPECT_EQ(exposure->min(), 15.0);
    EXPECT_EQ(exposure->max(), 16666.0);
    EXPECT_EQ(exposure->get(), 4000.0);
    EXPECT_TRUE(exposure->set(8000.0));
    EXPECT_EQ(backend.values[tegra_control::EXPOSURE], 8000);

    auto gain = map->get<Float>("Gain");
    ASSERT_NE(gain, nullptr);
    EXPECT_EQ(gain->min(), 16.0);
    EXPECT_EQ(gain->max(), 249.0);
    EXPECT_TRUE(gain->set(32.0));
    EXPECT_EQ(backend.values[tegra_control::GAIN], 32);

    EXPECT_THAT(features_of(map->get<Category>("AcquisitionControl")),
                ElementsAre("AcquisitionMode", "AcquisitionStart", "AcquisitionStop", "AcquisitionFrameRate", "ExposureTime"));
    EXPECT_THAT(features_of(map->get<Category>("AnalogControl")), ElementsAre("Gain"));
    EXPECT_THAT(features_of(map->get<Category>("UvcControl")), ElementsAre("FrameRate"));
    EXPECT_EQ(map->get<Integer>("FrameRate")->max(), 60330000);
}

TEST_F(Description, GainSaysItIsInDeviceUnits)
{
    ASSERT_TRUE(open(d455_depth(), {Z16, 848, 480, {1, 30}}));
    std::string const xml = registers->xml();
    EXPECT_NE(xml.find("<Description>In device units, not dB.</Description>"), std::string::npos);
}

TEST_F(Description, InfraredNodeListsEachKnownFormatOnce)
{
    ASSERT_TRUE(open(d455_infrared(), {GREY, 848, 480, {1, 30}}));
    EXPECT_THAT(entries_of(map->get<Enumeration>("PixelFormat")), ElementsAre("Mono8", "YCbCr601_422_8_CbYCrY"));
    EXPECT_THAT(entries_of(map->get<Enumeration>("FrameSize")), ElementsAre("Size640x480", "Size848x480", "Size1280x800"));
}

TEST_F(Description, FrameSizeEntriesAreAvailableForTheCurrentFormat)
{
    ASSERT_TRUE(open(webcam(), {YUYV, 640, 480, {1, 30}}));
    auto frame_size = map->get<Enumeration>("FrameSize");
    std::vector<std::string> available;
    for (EnumEntry const* entry : frame_size->entries())
    {
        if (entry->access() != Access::NA)
        {
            available.push_back(entry->name());
        }
    }
    EXPECT_THAT(available, ElementsAre("Size640x360", "Size640x480"));
    EXPECT_EQ(error_of(frame_size->set("Size1280x720")), Errc::not_available);
    EXPECT_TRUE(frame_size->set("Size640x360"));
    EXPECT_EQ(backend.current.height, 360);
}

TEST_F(Description, Integer64AndBitmaskKeepTheirWidth)
{
    Control const wide = control("Wide", ControlType::integer64, -(int64_t{1} << 40), int64_t{1} << 40);
    Control const mask = control("Mask", ControlType::bitmask, 0, 0xFFFFFFFF);
    ASSERT_TRUE(open(synthetic({wide, mask}), SYNTHETIC_MODE));

    auto integer = map->get<Integer>("Wide");
    EXPECT_EQ(integer->min(), -(int64_t{1} << 40));
    EXPECT_TRUE(integer->set(-(int64_t{1} << 35)));
    EXPECT_EQ(backend.values[0], -(int64_t{1} << 35));
    EXPECT_EQ(integer->get(), -(int64_t{1} << 35));

    auto bits = map->get<Integer>("Mask");
    EXPECT_TRUE(bits->set(0xF0000001));
    EXPECT_EQ(backend.values[1], 0xF0000001);
    EXPECT_EQ(bits->get(), 0xF0000001);
}

TEST_F(Description, ButtonIsACommand)
{
    Control const button = control("Reset Pan/Tilt", ControlType::button, 0, 0);
    ASSERT_TRUE(open(synthetic({button}), SYNTHETIC_MODE));
    auto command = map->get<Command>("ResetPanTilt");
    ASSERT_NE(command, nullptr);
    EXPECT_EQ(command->access(), Access::WO);
    EXPECT_TRUE(command->execute());
    EXPECT_EQ(backend.values[0], 1);
    EXPECT_EQ(command->is_done(), true);
}

TEST_F(Description, ReadOnlyAndWriteOnlyControls)
{
    Control status = control("Status", ControlType::integer, 0, 10);
    status.read_only = true;
    Control relative = control("Pan, Relative", ControlType::integer, -10, 10);
    relative.write_only = true;
    ASSERT_TRUE(open(synthetic({status, relative}), SYNTHETIC_MODE));
    EXPECT_EQ(map->get<Integer>("Status")->access(), Access::RO);
    EXPECT_EQ(error_of(map->get<Integer>("Status")->set(1)), Errc::not_writable);
    EXPECT_EQ(map->get<Integer>("PanRelative")->access(), Access::WO);
    EXPECT_TRUE(map->get<Integer>("PanRelative")->set(-3));
    EXPECT_EQ(backend.values[1], -3);
}

TEST_F(Description, ControlWhoseReadFailsIsLeftOut)
{
    Control pan = control("Pan, Absolute", ControlType::integer, -36000, 36000);
    Control relative = control("Pan, Relative", ControlType::integer, -10, 10);
    relative.write_only = true;
    Control brightness = control("Brightness", ControlType::integer, -64, 64);
    backend.unreadable[0] = true;
    backend.unreadable[1] = true;
    ASSERT_TRUE(open(synthetic({pan, relative, brightness}), SYNTHETIC_MODE));
    EXPECT_EQ(map->get("PanAbsolute"), nullptr);
    EXPECT_THAT(features_of(map->get<Category>("UvcControl")), ElementsAre("PanRelative", "Brightness"));
    EXPECT_TRUE(map->get<Integer>("Brightness")->set(5));
    EXPECT_EQ(backend.values[2], 5);
}

TEST_F(Description, IntegerMenuEntriesAreNamedByTheirNumber)
{
    Control link = control("Link Frequency", ControlType::integer_menu, 0, 3);
    link.entries = {{0, "", 100}, {2, "", -5}, {3, "", 100}};
    ASSERT_TRUE(open(synthetic({link}), SYNTHETIC_MODE));
    auto enumeration = map->get<Enumeration>("LinkFrequency");
    EXPECT_THAT(entries_of(enumeration), ElementsAre("Value100", "ValueMinus5", "Value1002"));
    EXPECT_TRUE(enumeration->set("ValueMinus5"));
    EXPECT_EQ(backend.values[0], 2);
}

TEST_F(Description, NamesAreUniqueIdentifiers)
{
    Control fake_gain = control("Gain", ControlType::integer, 0, 10);
    Control gain = control("Analog Gain", ControlType::integer, 0, 10);
    gain.meaning = Meaning::gain;
    Control menu = control("3A Lock", ControlType::menu, 0, 2);
    menu.entries = {{0, "50 Hz", 0}, {1, "50Hz", 0}, {2, "", 0}};
    Control empty_menu = control("Nothing", ControlType::menu, 0, 0);
    ASSERT_TRUE(open(synthetic({fake_gain, control("Width", ControlType::integer, 0, 10), control("Focus", ControlType::integer, 0, 10),
                                control("focus", ControlType::integer, 0, 10), gain, menu, empty_menu, control("--", ControlType::boolean, 0, 1)}),
                     SYNTHETIC_MODE));
    EXPECT_NE(map->get<Float>("Gain"), nullptr);
    EXPECT_NE(map->get<Integer>("Gain2"), nullptr);
    EXPECT_NE(map->get<Integer>("Width2"), nullptr);
    EXPECT_NE(map->get<Integer>("Focus"), nullptr);
    EXPECT_NE(map->get<Integer>("Focus2"), nullptr);
    EXPECT_NE(map->get<Boolean>("Uvc"), nullptr);
    EXPECT_EQ(map->get("Nothing"), nullptr);
    EXPECT_THAT(entries_of(map->get<Enumeration>("Uvc3ALock")), ElementsAre("Value50Hz", "Value50Hz2", "Value"));
}

TEST_F(Description, StringsAreEscaped)
{
    Model model = synthetic({control("Tone & <Color>", ControlType::integer, 0, 1)});
    model.info.vendor = "A & B \"<Cams>\" 'R' Us";
    model.info.model = "X\x01Y";
    ASSERT_TRUE(open(model, SYNTHETIC_MODE));
    std::string const xml = registers->xml();
    EXPECT_NE(xml.find("A &amp; B &quot;&lt;Cams&gt;&quot; &apos;R&apos; Us"), std::string::npos);
    EXPECT_NE(xml.find("<DisplayName>Tone &amp; &lt;Color&gt;</DisplayName>"), std::string::npos);
    EXPECT_EQ(map->get<String>("DeviceVendorName")->get(), "A & B \"<Cams>\" 'R' Us");
    EXPECT_EQ(map->get<String>("DeviceModelName")->get(), "XY");
    EXPECT_NE(map->get<Integer>("ToneColor"), nullptr);
}

TEST_F(Description, UnknownPixelFormatGetsAName)
{
    Model model = synthetic({});
    model.formats.push_back({0x0108ABCD, fourcc('A', 'B', 'C', 'D'), {{320, 240, {{1, 30}}}}});
    ASSERT_TRUE(open(model, SYNTHETIC_MODE));
    EXPECT_THAT(entries_of(map->get<Enumeration>("PixelFormat")), ElementsAre("Mono8", "PixelFormat0108ABCD"));
    EXPECT_EQ(map->get("UvcControl"), nullptr);
    EXPECT_EQ(map->get("AnalogControl"), nullptr);
}
