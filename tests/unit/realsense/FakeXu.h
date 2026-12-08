#ifndef KICKCAM_TESTS_UNIT_REALSENSE_FAKE_XU_H
#define KICKCAM_TESTS_UNIT_REALSENSE_FAKE_XU_H

#include <cstdint>
#include <map>
#include <span>
#include <vector>

#include "realsense/Xu.h"

namespace kickcam::realsense
{
    // Models only the depth unit. Wrong-sized requests fail as they do in uvcvideo.
    struct FakeXu
    {
        struct Control
        {
            uint8_t info;
            std::vector<uint8_t> current; // its size is the control's
            std::vector<uint8_t> minimum;
            std::vector<uint8_t> maximum;
            std::vector<uint8_t> resolution;
            bool frozen{false}; // SET_CUR succeeds and changes nothing
        };

        struct Request
        {
            uint8_t selector;
            uint8_t request;
            std::vector<uint8_t> data; // SET_CUR only

            bool operator==(Request const&) const = default;
        };

        Query query();
        result<void> answer(uint8_t unit, uint8_t selector, uint8_t request, std::span<uint8_t> data);

        std::map<uint8_t, Control> controls;
        std::vector<Request> requests;
        int busy_after_set{0}; // GET_CUR answers EBUSY so many times after a SET_CUR, as the D455 while it applies it
        int busy{0};
        std::error_code failure;
    };

    FakeXu d455();
}

#endif
