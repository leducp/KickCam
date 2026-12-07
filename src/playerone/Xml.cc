#include <format>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "XmlWriter.h"
#include "kickcam/PixelFormat.h"
#include "playerone/Registers.h"
#include "playerone/Settings.h"
#include "playerone/Xml.h"

namespace kickcam::playerone
{
    namespace
    {
        using Elements = std::initializer_list<std::pair<std::string_view, std::string>>;

        // A node whose elements each hold a value, in order.
        void node(std::string& xml, std::string_view kind, std::string_view name, Elements elements)
        {
            xml += std::format("    <{} Name=\"{}\">\n", kind, name);
            for (auto const& [tag, value] : elements)
            {
                xml += std::format("        <{0}>{1}</{0}>\n", tag, value);
            }
            xml += std::format("    </{}>\n", kind);
        }

        void string_reg(std::string& xml, std::string_view name, uint64_t address)
        {
            xml += std::format(R"(    <StringReg Name="{}">
        <Address>0x{:04X}</Address>
        <Length>{}</Length>
        <AccessMode>RO</AccessMode>
        <pPort>Device</pPort>
        <Cachable>NoCache</Cachable>
    </StringReg>
)", name, address, address::STRING_SIZE);
        }

        void rw(std::string& xml, std::string_view name, uint64_t address)
        {
            int_reg(xml, name, address, 4, "RW", false);
        }

        void ro(std::string& xml, std::string_view name, uint64_t address)
        {
            int_reg(xml, name, address, 4, "RO", false);
        }

        std::string number(double value)
        {
            return std::format("{}", value);
        }
    }

    std::string description(Model const& model)
    {
        using namespace address;
        std::string const locked = "TLParamsLocked";

        std::string xml = register_description(model.name, "PlayerOne");
        category(xml, "Root", {"DeviceControl", "ImageFormatControl", "AcquisitionControl", "AnalogControl", "TransportLayerControl",
                               "PlayerOneControl"});
        category(xml, "DeviceControl", {"DeviceVendorName", "DeviceModelName", "DeviceSerialNumber", "DeviceFirmwareVersion",
                                        "DeviceTemperature", "DeviceLinkThroughputLimit"});
        category(xml, "ImageFormatControl", {"SensorWidth", "SensorHeight", "WidthMax", "HeightMax", "Width", "Height", "OffsetX",
                                             "OffsetY", "PixelFormat", "BinningHorizontal", "BinningVertical", "BinningHorizontalMode",
                                             "BinningVerticalMode"});
        category(xml, "AcquisitionControl", {"AcquisitionMode", "AcquisitionStart", "AcquisitionStop", "ExposureTime",
                                             "AcquisitionFrameRateEnable", "AcquisitionFrameRate"});
        category(xml, "AnalogControl", {"Gain", "BlackLevel", "BalanceRatioSelector", "BalanceRatio"});
        category(xml, "TransportLayerControl", {"PayloadSize", "TLParamsLocked"});
        category(xml, "PlayerOneControl", {"SensorMode"});
        xml += "    <Port Name=\"Device\"/>\n";

        string_reg(xml, "DeviceVendorName", VENDOR);
        string_reg(xml, "DeviceModelName", MODEL);
        string_reg(xml, "DeviceSerialNumber", SERIAL);
        string_reg(xml, "DeviceFirmwareVersion", FIRMWARE);
        node(xml, "Converter", "DeviceTemperature",
             {{"FormulaTo", "ROUND(FROM * 10)"}, {"FormulaFrom", "TO / 10"}, {"pValue", "PlayerOne_TemperatureReg"}, {"Unit", "C"}});
        int_reg(xml, "PlayerOne_TemperatureReg", TEMPERATURE, 4, "RO", true);
        std::string const step = std::to_string(THROUGHPUT_STEP);
        std::string const slowest = std::to_string(THROUGHPUT_MIN * THROUGHPUT_STEP);
        std::string const fastest = std::to_string(100 * THROUGHPUT_STEP);
        node(xml, "Integer", "DeviceLinkThroughputLimit",
             {{"pIsLocked", locked}, {"pValue", "PlayerOne_ThroughputReg"}, {"Min", slowest}, {"Max", fastest}, {"Inc", step}, {"Unit", "Bps"}});
        rw(xml, "PlayerOne_ThroughputReg", THROUGHPUT);

        ro(xml, "SensorWidth", SENSOR_WIDTH);
        ro(xml, "SensorHeight", SENSOR_HEIGHT);
        ro(xml, "WidthMax", WIDTH_MAX);
        ro(xml, "HeightMax", HEIGHT_MAX);
        std::string const size_min = std::to_string(SIZE_MIN);
        node(xml, "Integer", "Width",
             {{"pIsLocked", locked}, {"pValue", "PlayerOne_WidthReg"}, {"Min", size_min}, {"pMax", "PlayerOne_WidthLimit"}, {"Inc", "4"}});
        node(xml, "Integer", "Height",
             {{"pIsLocked", locked}, {"pValue", "PlayerOne_HeightReg"}, {"Min", size_min}, {"pMax", "PlayerOne_HeightLimit"}, {"Inc", "2"}});
        node(xml, "Integer", "OffsetX",
             {{"pIsLocked", locked}, {"pValue", "PlayerOne_OffsetXReg"}, {"Min", "0"}, {"pMax", "PlayerOne_OffsetXLimit"}, {"pInc", "PlayerOne_OffsetXInc"}});
        node(xml, "Integer", "OffsetY",
             {{"pIsLocked", locked}, {"pValue", "PlayerOne_OffsetYReg"}, {"Min", "0"}, {"pMax", "PlayerOne_OffsetYLimit"}, {"Inc", "2"}});
        rw(xml, "PlayerOne_WidthReg", WIDTH);
        rw(xml, "PlayerOne_HeightReg", HEIGHT);
        rw(xml, "PlayerOne_OffsetXReg", OFFSET_X);
        rw(xml, "PlayerOne_OffsetYReg", OFFSET_Y);
        ro(xml, "PlayerOne_WidthLimit", WIDTH_LIMIT);
        ro(xml, "PlayerOne_HeightLimit", HEIGHT_LIMIT);
        ro(xml, "PlayerOne_OffsetXLimit", OFFSET_X_LIMIT);
        ro(xml, "PlayerOne_OffsetYLimit", OFFSET_Y_LIMIT);
        ro(xml, "PlayerOne_OffsetXInc", OFFSET_X_INC);

        std::string const head = "        <pIsLocked>TLParamsLocked</pIsLocked>\n";
        enumeration(xml, "PixelFormat", head, {{"BayerRG8", "", pfnc::BayerRG8}, {"BayerRG16", "", pfnc::BayerRG16}},
                    "PlayerOne_PixelFormatReg");
        rw(xml, "PlayerOne_PixelFormatReg", PIXEL_FORMAT);
        for (std::string_view axis : {"BinningHorizontal", "BinningVertical"})
        {
            node(xml, "Integer", axis,
                 {{"pIsLocked", locked}, {"pValue", "PlayerOne_BinningReg"}, {"Min", "1"}, {"Max", std::to_string(BINNING_MAX)}, {"Inc", "1"}});
        }
        rw(xml, "PlayerOne_BinningReg", BINNING);
        for (std::string_view mode : {"BinningHorizontalMode", "BinningVerticalMode"})
        {
            enumeration(xml, mode, head, {{"Average", "", 0}, {"Sum", "", 1}}, "PlayerOne_BinningModeReg");
        }
        rw(xml, "PlayerOne_BinningModeReg", BINNING_MODE);
        enumeration(xml, "SensorMode", head, {{"Normal", "", 0}, {"LowNoise", "", 1}}, "PlayerOne_SensorModeReg");
        rw(xml, "PlayerOne_SensorModeReg", SENSOR_MODE);
        enumeration(xml, "AcquisitionMode", head, {{"Continuous", "", 0}, {"SingleFrame", "", 1}}, "PlayerOne_AcquisitionModeReg");
        rw(xml, "PlayerOne_AcquisitionModeReg", ACQUISITION_MODE);
        node(xml, "Command", "AcquisitionStart", {{"pValue", "PlayerOne_AcquisitionStartReg"}, {"CommandValue", "1"}});
        node(xml, "Command", "AcquisitionStop", {{"pValue", "PlayerOne_AcquisitionStopReg"}, {"CommandValue", "1"}});
        int_reg(xml, "PlayerOne_AcquisitionStartReg", ACQUISITION_START, 4, "WO", false);
        int_reg(xml, "PlayerOne_AcquisitionStopReg", ACQUISITION_STOP, 4, "WO", false);

        node(xml, "Float", "ExposureTime",
             {{"pIsLocked", locked}, {"pValue", "PlayerOne_ExposureTimeReg"}, {"Min", number(EXPOSURE_MIN)}, {"Max", number(EXPOSURE_MAX)}, {"Unit", "us"}});
        float_reg(xml, "PlayerOne_ExposureTimeReg", EXPOSURE_TIME, "RW");
        node(xml, "Boolean", "AcquisitionFrameRateEnable", {{"pIsLocked", locked}, {"pValue", "PlayerOne_FrameRateEnableReg"}});
        rw(xml, "PlayerOne_FrameRateEnableReg", FRAME_RATE_ENABLE);
        node(xml, "Float", "AcquisitionFrameRate",
             {{"pIsLocked", locked}, {"pValue", "PlayerOne_FrameRateReg"}, {"Min", number(RATE_MIN)}, {"Max", number(RATE_MAX)}, {"Unit", "Hz"}});
        float_reg(xml, "PlayerOne_FrameRateReg", FRAME_RATE, "RW");

        node(xml, "Converter", "Gain", {{"FormulaTo", "ROUND(FROM * 10)"}, {"FormulaFrom", "TO / 10"}, {"pValue", "PlayerOne_Gain"}, {"Unit", "dB"}});
        node(xml, "Integer", "PlayerOne_Gain", {{"pValue", "PlayerOne_GainReg"}, {"Min", "0"}, {"Max", std::to_string(model.gain_max)}, {"Inc", "1"}});
        rw(xml, "PlayerOne_GainReg", GAIN);
        node(xml, "Converter", "BlackLevel", {{"FormulaTo", "ROUND(FROM)"}, {"FormulaFrom", "TO"}, {"pValue", "PlayerOne_BlackLevel"}});
        node(xml, "Integer", "PlayerOne_BlackLevel",
             {{"pValue", "PlayerOne_BlackLevelReg"}, {"Min", "0"}, {"Max", std::to_string(BLACK_LEVEL_MAX)}, {"Inc", "1"}});
        rw(xml, "PlayerOne_BlackLevelReg", BLACK_LEVEL);
        enumeration(xml, "BalanceRatioSelector", "", {{"Red", "", 0}, {"Green", "", 1}, {"Blue", "", 2}},
                    "PlayerOne_BalanceRatioSelectorValue");
        node(xml, "Integer", "PlayerOne_BalanceRatioSelectorValue", {{"Value", "0"}, {"Min", "0"}, {"Max", "2"}});
        std::string const unity = std::to_string(BALANCE_UNITY);
        node(xml, "Converter", "BalanceRatio",
             {{"FormulaTo", "ROUND(FROM * " + unity + ")"}, {"FormulaFrom", "TO / " + unity}, {"pValue", "PlayerOne_BalanceRatio"}});
        node(xml, "Integer", "PlayerOne_BalanceRatio",
             {{"pValue", "PlayerOne_BalanceRatioReg"}, {"Min", std::to_string(BALANCE_MIN)}, {"Max", std::to_string(BALANCE_MAX)}, {"Inc", "1"}});
        xml += std::format(R"(    <IntReg Name="PlayerOne_BalanceRatioReg">
        <pIndex Offset="4">BalanceRatioSelector</pIndex>
        <Address>0x{:04X}</Address>
        <Length>4</Length>
        <AccessMode>RW</AccessMode>
        <pPort>Device</pPort>
        <Cachable>NoCache</Cachable>
        <Sign>Unsigned</Sign>
        <Endianess>LittleEndian</Endianess>
    </IntReg>
)", BALANCE);

        ro(xml, "PayloadSize", PAYLOAD_SIZE);
        ro(xml, "TLParamsLocked", TL_PARAMS_LOCKED);
        xml += "</RegisterDescription>\n";
        return xml;
    }
}
