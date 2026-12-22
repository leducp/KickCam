#include "Results.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>

#include "Checks.h"

namespace kickcam::ui
{
    namespace
    {
        constexpr std::size_t CYAN_PATCH = 17;

        Rgb8 encoded(std::array<double, 3> const& linear)
        {
            return {encode(linear[0]), encode(linear[1]), encode(linear[2])};
        }
    }

    Grade grade_of(double error)
    {
        if (error < 2.0)
        {
            return Grade::excellent;
        }
        if (error < 5.0)
        {
            return Grade::good;
        }
        if (error < 10.0)
        {
            return Grade::visible;
        }
        return Grade::poor;
    }

    char const* name(Grade grade)
    {
        switch (grade)
        {
            case Grade::excellent: { return "Excellent"; }
            case Grade::good:      { return "Good"; }
            case Grade::visible:   { return "Visible"; }
            case Grade::poor:      { return "Poor"; }
        }
        return "";
    }

    float scale_position(double error)
    {
        constexpr std::array ENDS{0.0, 2.0, 5.0, 10.0, SCALE_END};
        constexpr std::size_t GRADES = ENDS.size() - 1;
        double const clamped = std::clamp(error, 0.0, SCALE_END);
        std::size_t grade = 0;
        while (grade + 1 < GRADES and clamped > ENDS[grade + 1])
        {
            ++grade;
        }
        double const within = (clamped - ENDS[grade]) / (ENDS[grade + 1] - ENDS[grade]);
        return static_cast<float>((static_cast<double>(grade) + within) / GRADES);
    }

    std::vector<std::size_t> stack(std::span<Span const> labels)
    {
        std::vector<std::size_t> lines;
        for (Span const& label : labels)
        {
            std::size_t line = 0;
            auto taken = [&]
            {
                for (std::size_t i = 0; i < lines.size(); ++i)
                {
                    if (lines[i] == line and label.begin < labels[i].end and labels[i].begin < label.end)
                    {
                        return true;
                    }
                }
                return false;
            };
            while (taken())
            {
                ++line;
            }
            lines.push_back(line);
        }
        return lines;
    }

    uint8_t encode(double linear)
    {
        double const clamped = std::clamp(linear, 0.0, 1.0);
        double unit = 1.055 * std::pow(clamped, 1.0 / 2.4) - 0.055;
        if (clamped <= 0.0031308)
        {
            unit = clamped * 12.92;
        }
        return static_cast<uint8_t>(std::lround(unit * 255.0));
    }

    Summary summarise(processing::ColorFit const& fit)
    {
        Summary summary{};
        summary.verdict = grade_of(fit.after.mean);
        std::string left_out;
        for (std::size_t patch = 0; patch < processing::PATCHES; ++patch)
        {
            processing::PatchFit const& measured = fit.patches[patch];
            Swatch& swatch = summary.swatches[patch];
            swatch.reference = processing::CHECKER_SRGB[patch];
            swatch.used = fit.used[patch];
            if (not swatch.used)
            {
                swatch.before = swatch.reference;
                swatch.after = swatch.reference;
                if (not left_out.empty())
                {
                    left_out += ", ";
                }
                left_out += PATCH_NAMES[patch];
                continue;
            }
            swatch.before = encoded(measured.before);
            swatch.after = encoded(measured.after);
            swatch.error_before = measured.error_before;
            swatch.error_after = measured.error_after;
            swatch.grade = grade_of(measured.error_after);
            ++summary.used;
            if (not summary.swatches[summary.worst].used or measured.error_after > summary.swatches[summary.worst].error_after)
            {
                summary.worst = patch;
            }
        }

        if (not fit.used[WHITE_PATCH])
        {
            summary.hints.emplace_back("White was left out: it clipped. Lower the exposure a little to include it.");
        }
        if (not left_out.empty() and left_out != PATCH_NAMES[WHITE_PATCH])
        {
            summary.hints.push_back(std::format("Not used: {}. A channel clipped or was crushed to black in a frame.", left_out));
        }
        if (summary.worst == CYAN_PATCH)
        {
            summary.hints.emplace_back("Cyan is hard for most sensors' colour filters: a larger error there is normal.");
        }
        if (fit.after.mean >= 5.0)
        {
            summary.hints.emplace_back("An average over 5: check for glare and uneven light, then measure again.");
        }
        return summary;
    }

    std::string describe(Swatch const& swatch, std::size_t patch)
    {
        Rgb8 const& r = swatch.reference;
        if (not swatch.used)
        {
            return std::format("{}\nReference {}, {}, {}\nNot used: a channel clipped or was crushed to black.", PATCH_NAMES[patch], r[0],
                               r[1], r[2]);
        }
        Rgb8 const& b = swatch.before;
        Rgb8 const& a = swatch.after;
        std::string grade = name(swatch.grade);
        std::ranges::transform(grade, grade.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
        return std::format("{}\nReference {}, {}, {}\nBefore {}, {}, {}   error {:.1f}\nAfter {}, {}, {}   error {:.1f} ({})", PATCH_NAMES[patch],
                           r[0], r[1], r[2], b[0], b[1], b[2], swatch.error_before, a[0], a[1], a[2], swatch.error_after, grade);
    }
}
