#ifndef KICKCAM_TOOLS_UI_RESULTS_H
#define KICKCAM_TOOLS_UI_RESULTS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "kickcam/processing/ColorChecker.h"

namespace kickcam::ui
{
    // CIE76 colour error: under 2 excellent (invisible), 2 to 5 good, 5 to 10 visible, over 10 poor.
    enum class Grade
    {
        excellent,
        good,
        visible,
        poor,
    };

    Grade grade_of(double error);
    char const* name(Grade grade);

    // The quality scale runs from 0 to SCALE_END, each grade a quarter of it; an error past it sits at the end.
    constexpr double SCALE_END = 15.0;
    float scale_position(double error);

    using Rgb8 = std::array<uint8_t, 3>;

    struct Swatch
    {
        Rgb8 before;
        Rgb8 reference;
        Rgb8 after;
        double error_before;
        double error_after;
        Grade grade;
        bool used;
    };

    struct Summary
    {
        Grade verdict;
        std::array<Swatch, processing::PATCHES> swatches;
        std::size_t worst; // the used patch with the largest error after
        int used;
        std::vector<std::string> hints;
    };

    Summary summarise(processing::ColorFit const& fit);

    // Name, reference, before and after with their errors: the swatch's tooltip.
    std::string describe(Swatch const& swatch, std::size_t patch);

    struct Span
    {
        float begin;
        float end;
    };

    // The line of each label under an axis: the first where it overlaps no earlier one.
    std::vector<std::size_t> stack(std::span<Span const> labels);

    // Linear to an sRGB code, clamped.
    uint8_t encode(double linear);
}

#endif
