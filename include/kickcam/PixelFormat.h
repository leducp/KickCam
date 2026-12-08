#ifndef KICKCAM_PIXEL_FORMAT_H
#define KICKCAM_PIXEL_FORMAT_H

#include <cstdint>

// GenICam Pixel Format Naming Convention (PFNC) values.
namespace kickcam::pfnc
{
    constexpr uint32_t Mono8 = 0x01080001;
    constexpr uint32_t Mono10 = 0x01100003;
    constexpr uint32_t Mono12 = 0x01100005;
    constexpr uint32_t Mono16 = 0x01100007;
    constexpr uint32_t Mono10p = 0x010A0046;
    constexpr uint32_t Mono12p = 0x010C0047;
    constexpr uint32_t Mono14p = 0x010E0104;

    constexpr uint32_t BayerGR8 = 0x01080008;
    constexpr uint32_t BayerRG8 = 0x01080009;
    constexpr uint32_t BayerGB8 = 0x0108000A;
    constexpr uint32_t BayerBG8 = 0x0108000B;
    constexpr uint32_t BayerGR10 = 0x0110000C;
    constexpr uint32_t BayerRG10 = 0x0110000D;
    constexpr uint32_t BayerGB10 = 0x0110000E;
    constexpr uint32_t BayerBG10 = 0x0110000F;
    constexpr uint32_t BayerGR12 = 0x01100010;
    constexpr uint32_t BayerRG12 = 0x01100011;
    constexpr uint32_t BayerGB12 = 0x01100012;
    constexpr uint32_t BayerBG12 = 0x01100013;
    constexpr uint32_t BayerGR16 = 0x0110002E;
    constexpr uint32_t BayerRG16 = 0x0110002F;
    constexpr uint32_t BayerGB16 = 0x01100030;
    constexpr uint32_t BayerBG16 = 0x01100031;
    constexpr uint32_t BayerGR10p = 0x010A0056;
    constexpr uint32_t BayerRG10p = 0x010A0058;
    constexpr uint32_t BayerGB10p = 0x010A0054;
    constexpr uint32_t BayerBG10p = 0x010A0052;
    constexpr uint32_t BayerGR12p = 0x010C0057;
    constexpr uint32_t BayerRG12p = 0x010C0059;
    constexpr uint32_t BayerGB12p = 0x010C0055;
    constexpr uint32_t BayerBG12p = 0x010C0053;

    // GigE Vision 1.x values, outside PFNC.
    constexpr uint32_t BayerGR12Packed = 0x010C002A;
    constexpr uint32_t BayerRG12Packed = 0x010C002B;
    constexpr uint32_t BayerGB12Packed = 0x010C002C;
    constexpr uint32_t BayerBG12Packed = 0x010C002D;

    constexpr uint32_t RGB8 = 0x02180014;
    constexpr uint32_t BGR8 = 0x02180015;

    constexpr uint32_t YUV422_8 = 0x02100032;              // Y0 U Y1 V, full range
    constexpr uint32_t YUV422_8_UYVY = 0x0210001F;         // U Y0 V Y1, full range
    constexpr uint32_t YCbCr422_8 = 0x0210003B;            // Y0 Cb Y1 Cr, full range
    constexpr uint32_t YCbCr601_422_8 = 0x0210003E;        // Y0 Cb Y1 Cr, BT.601 (V4L2 YUYV)
    constexpr uint32_t YCbCr601_422_8_CbYCrY = 0x02100044; // Cb Y0 Cr Y1, BT.601 (V4L2 UYVY)
    constexpr uint32_t YCbCr709_422_8 = 0x02100041;        // Y0 Cb Y1 Cr, BT.709
    constexpr uint32_t YCbCr420_8_YY_CbCr_Semiplanar = 0x020C0112; // V4L2 NV12, full range

    constexpr uint32_t Coord3D_C16 = 0x011000B8;

    // PFNC reserves bit 31 for custom formats. It defines no JPEG or BT.601/BT.709 semi-planar 4:2:0 values.
    constexpr uint32_t JPEG = 0x80000001;
    constexpr uint32_t YCbCr601_420_8_YY_CbCr_Semiplanar = 0x80000002;
    constexpr uint32_t YCbCr709_420_8_YY_CbCr_Semiplanar = 0x80000003;
}

#endif
