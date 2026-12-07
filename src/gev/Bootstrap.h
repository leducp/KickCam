#ifndef KICKCAM_GEV_BOOTSTRAP_H
#define KICKCAM_GEV_BOOTSTRAP_H

#include <cstdint>

// Bootstrap registers. The discovery answer carries the first DISCOVERY_SIZE bytes, laid out the same way.
namespace kickcam::gev::bootstrap
{
    constexpr uint32_t VERSION = 0x0000;
    constexpr uint32_t DEVICE_MODE = 0x0004;
    constexpr uint32_t MAC_HIGH = 0x0008;
    constexpr uint32_t MAC_LOW = 0x000C;
    constexpr uint32_t INTERFACE_CAPABILITY = 0x0010;
    constexpr uint32_t INTERFACE_CONFIGURATION = 0x0014;
    constexpr uint32_t CURRENT_IP = 0x0024;
    constexpr uint32_t CURRENT_NETMASK = 0x0034;
    constexpr uint32_t CURRENT_GATEWAY = 0x0044;
    constexpr uint32_t MANUFACTURER_NAME = 0x0048;
    constexpr uint32_t MODEL_NAME = 0x0068;
    constexpr uint32_t DEVICE_VERSION = 0x0088;
    constexpr uint32_t SERIAL_NUMBER = 0x00D8;
    constexpr uint32_t USER_DEFINED_NAME = 0x00E8;
    constexpr uint32_t DISCOVERY_SIZE = 0x00F8;
    constexpr uint32_t FIRST_URL = 0x0200;
    constexpr uint32_t SECOND_URL = 0x0400;
    constexpr uint32_t NUMBER_OF_INTERFACES = 0x0600;
    constexpr uint32_t PERSISTENT_IP = 0x064C;
    constexpr uint32_t PERSISTENT_NETMASK = 0x065C;
    constexpr uint32_t PERSISTENT_GATEWAY = 0x066C;
    constexpr uint32_t NUMBER_OF_MESSAGE_CHANNELS = 0x0900;
    constexpr uint32_t NUMBER_OF_STREAM_CHANNELS = 0x0904;
    constexpr uint32_t NUMBER_OF_ACTIVE_LINKS = 0x0910;
    constexpr uint32_t STREAMING_CAPABILITY = 0x092C;
    constexpr uint32_t GVCP_CAPABILITY = 0x0934;
    constexpr uint32_t HEARTBEAT_TIMEOUT = 0x0938;
    constexpr uint32_t TIMESTAMP_TICK_FREQUENCY_HIGH = 0x093C;
    constexpr uint32_t TIMESTAMP_TICK_FREQUENCY_LOW = 0x0940;
    constexpr uint32_t TIMESTAMP_CONTROL = 0x0944;
    constexpr uint32_t TIMESTAMP_VALUE_HIGH = 0x0948;
    constexpr uint32_t TIMESTAMP_VALUE_LOW = 0x094C;
    constexpr uint32_t GVCP_CONFIGURATION = 0x0954;
    constexpr uint32_t PENDING_TIMEOUT = 0x0958;
    constexpr uint32_t STREAMING_CONFIGURATION = 0x0960;
    constexpr uint32_t CCP = 0x0A00;
    constexpr uint32_t SCP = 0x0D00;  // stream channel 0
    constexpr uint32_t SCPS = 0x0D04;
    constexpr uint32_t SCPD = 0x0D08;
    constexpr uint32_t SCDA = 0x0D18;
    constexpr uint32_t SCSP = 0x0D1C;
    constexpr uint32_t SCC = 0x0D20;
    constexpr uint32_t SCCFG = 0x0D24;
    constexpr uint32_t MANUFACTURER_SPACE = 0xA000;

    constexpr uint32_t NAME_SIZE = 32;
    constexpr uint32_t DEVICE_VERSION_SIZE = 32;
    constexpr uint32_t SERIAL_NUMBER_SIZE = 16;
    constexpr uint32_t USER_DEFINED_NAME_SIZE = 16;
    constexpr uint32_t URL_SIZE = 512;

    constexpr uint32_t DEVICE_MODE_BIG_ENDIAN = 1u << 31;
    constexpr uint32_t DEVICE_MODE_UTF8 = 1u << 0;
    constexpr uint32_t INTERFACE_DHCP = 1u << 1;
    constexpr uint32_t INTERFACE_LLA = 1u << 2;
    constexpr uint32_t INTERFACE_PERSISTENT_IP = 1u << 0;
    constexpr uint32_t CAPABILITY_USER_DEFINED_NAME = 1u << 31;
    constexpr uint32_t CAPABILITY_SERIAL_NUMBER = 1u << 30;
    constexpr uint32_t CAPABILITY_HEARTBEAT_DISABLE = 1u << 29;
    constexpr uint32_t CAPABILITY_ALWAYS_SET = 0x00440022; // deprecated bits that read 1 since GigE Vision 2.0
    constexpr uint32_t CAPABILITY_WRITEMEM = 1u << 1;
    constexpr uint32_t CAPABILITY_PACKETRESEND = 1u << 2;
    constexpr uint32_t CAPABILITY_CONCATENATION = 1u << 0;
    constexpr uint32_t CONFIGURATION_HEARTBEAT_DISABLE = 1u << 0;
    constexpr uint32_t TIMESTAMP_LATCH = 1u << 1;
    constexpr uint32_t CCP_EXCLUSIVE = 1u << 0;
    constexpr uint32_t CCP_CONTROL = 1u << 1;
    constexpr uint32_t STREAMING_SCSP = 1u << 31;
    constexpr uint32_t STREAMING_LEGACY_IDS = 1u << 30; // GigE Vision 2.x: 16-bit block ids supported
    constexpr uint32_t STREAMING_EXTENDED_IDS = 1u << 30; // GigE Vision 2.x: 64-bit block ids enabled
    constexpr uint32_t SCP_HOST_PORT = 0xFFFF;
    constexpr uint32_t SCPS_FIRE_TEST_PACKET = 1u << 31;
    constexpr uint32_t SCPS_DO_NOT_FRAGMENT = 1u << 30;
    constexpr uint32_t SCPS_SIZE = 0xFFFF;
}

#endif
