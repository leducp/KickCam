#ifndef KICKCAM_DURATION_H
#define KICKCAM_DURATION_H

#include <chrono>

namespace kickcam
{
    // Brings every std::chrono name into kickcam::, including ones that shadow common spellings (abs, round,
    // floor, ceil, last, year).
    using namespace std::chrono;
    using namespace std::chrono_literals;
}

#endif
