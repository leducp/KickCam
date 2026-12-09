#ifndef KICKCAM_TESTS_UNIT_UVC_V4L2_FAKE_DRIVER_H
#define KICKCAM_TESTS_UNIT_UVC_V4L2_FAKE_DRIVER_H

#include <linux/videodev2.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <vector>

namespace kickcam::uvc::v4l2
{
    constexpr uint32_t FAKE_WIDTH = 64;
    constexpr uint32_t FAKE_HEIGHT = 8;
    constexpr uint32_t FAKE_SIZE = FAKE_WIDTH * FAKE_HEIGHT * 2;

    // The fake maps memfd pages as driver buffers. Only capture() produces a frame. Control reads succeed and leave
    // the values as given. The test binary's ioctl() sends the calls on fd to the fake set in fake_driver.
    class FakeDriver
    {
    public:
        FakeDriver(); // the Node given fd closes it

        int handle(unsigned long request, void* argument);
        void capture();
        std::size_t allocated() const; // driver buffers since the last REQBUFS

        int fd;
        uint32_t mmap_granted{4};
        uint32_t userptr_granted{32};
        int qbuf_error{0};
        int streamon_error{0};  // once
        int streamoff_error{0}; // once
        int release_error{0};   // once, for REQBUFS with no buffers
        uint32_t overrun{0};    // bytes capture() reports beyond the frame
        int control_error{0};   // for S_EXT_CTRLS
        uint32_t timestamp_flags{V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC}; // with the CLOCK_MONOTONIC time of capture()
        bool userptr{true};
        uintptr_t userptr_alignment{1}; // QBUF refuses other user pointers with EINVAL, as tegra-video does below 64
        bool streaming{false};
        bool other_owner{false}; // another application streams: S_FMT, S_PARM, REQBUFS and STREAMON answer EBUSY
        std::map<uint32_t, int64_t> controls; // values written by id

    private:
        uint32_t memory{0};
        std::vector<uint8_t*> pointers;
        std::deque<uint32_t> queued;
        std::deque<v4l2_buffer> done;
        uint32_t sequence{0};
    };

    extern FakeDriver* fake_driver;
}

#endif
