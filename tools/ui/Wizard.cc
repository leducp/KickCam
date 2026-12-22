#include "Wizard.h"

#include <algorithm>
#include <cassert>
#include <format>

#include "kickcam/processing/ColorChecker.h"

namespace kickcam::ui
{
    namespace
    {
        constexpr std::array<TargetInfo, 4> INFO{{
            {"ColorChecker Classic", "Calibrite", "28 x 21 cm, 24 patches", "The reference target. Matte, accurate, easy to find."},
            {"ColorChecker Classic Mini", "Calibrite", "9 x 6 cm, 24 patches",
             "Pocket size: the camera must be close, so watch focus and glare."},
            {"ColorChecker Passport", "Calibrite", "12 x 9 cm, 24 patches + grey card",
             "Folding case. Its separate grey card can set white balance."},
            {"KickCam printed chart", "Print it yourself", "A4 or Letter, 24 patches",
             "Free, but a printer is not a reference: expect larger errors."},
        }};
    }

    TargetInfo const& info(Target target)
    {
        return INFO[static_cast<std::size_t>(target)];
    }

    std::vector<Step> steps(Target target)
    {
        std::vector<Step> all{Step::target};
        if (target == Target::printed)
        {
            all.push_back(Step::print);
        }
        all.insert(all.end(), {Step::camera, Step::frame, Step::exposure, Step::measure, Step::results, Step::save});
        return all;
    }

    char const* short_name(Step step)
    {
        switch (step)
        {
            case Step::target:   { return "Target"; }
            case Step::print:    { return "Print"; }
            case Step::camera:   { return "Camera"; }
            case Step::frame:    { return "Frame and light"; }
            case Step::exposure: { return "Exposure"; }
            case Step::measure:  { return "Measure"; }
            case Step::results:  { return "Results"; }
            case Step::save:     { return "Save"; }
        }
        return "";
    }

    char const* title(Step step)
    {
        switch (step)
        {
            case Step::target:   { return "Choose the target"; }
            case Step::print:    { return "Print the chart"; }
            case Step::camera:   { return "Prepare the camera"; }
            case Step::frame:    { return "Frame and light"; }
            case Step::exposure: { return "Exposure and white balance"; }
            case Step::measure:  { return "Measure"; }
            case Step::results:  { return "Results"; }
            case Step::save:     { return "Save"; }
        }
        return "";
    }

    Target Wizard::target() const
    {
        return target_;
    }

    void Wizard::set_target(Target target)
    {
        target_ = target;
        if (target != Target::passport)
        {
            source_ = BalanceSource::chart;
        }
    }

    Step Wizard::step() const
    {
        return step_;
    }

    std::size_t Wizard::index() const
    {
        std::vector<Step> const all = steps(target_);
        return static_cast<std::size_t>(std::ranges::find(all, step_) - all.begin());
    }

    bool Wizard::passed(Step step) const
    {
        std::vector<Step> const all = steps(target_);
        auto const at = std::ranges::find(all, step);
        return at != all.end() and static_cast<std::size_t>(at - all.begin()) < index();
    }

    bool Wizard::reachable(Step step) const
    {
        std::vector<Step> const all = steps(target_);
        if (std::ranges::find(all, step) == all.end())
        {
            return false;
        }
        return step == step_ or passed(step) or fitted_;
    }

    void Wizard::go(Step step)
    {
        assert(reachable(step));
        step_ = step;
    }

    void Wizard::next()
    {
        std::vector<Step> const all = steps(target_);
        std::size_t const at = index();
        if (at + 1 < all.size())
        {
            step_ = all[at + 1];
        }
    }

    void Wizard::back()
    {
        std::vector<Step> const all = steps(target_);
        std::size_t const at = index();
        if (at > 0)
        {
            step_ = all[at - 1];
        }
    }

    BalanceSource Wizard::source() const
    {
        return source_;
    }

    void Wizard::set_source(BalanceSource source)
    {
        if (target_ == Target::passport)
        {
            source_ = source;
        }
    }

    bool Wizard::fitted() const
    {
        return fitted_;
    }

    void Wizard::set_fitted(bool fitted)
    {
        fitted_ = fitted;
    }

    void Wizard::restart()
    {
        step_ = Step::target;
        fitted_ = false;
    }

    std::string chart_svg()
    {
        constexpr double PITCH = 44.0;
        constexpr double SIDE = 40.0;
        constexpr double BORDER = 8.0;
        constexpr double WIDTH = 6 * PITCH - (PITCH - SIDE) + 2 * BORDER;
        constexpr double HEIGHT = 4 * PITCH - (PITCH - SIDE) + 2 * BORDER;
        constexpr double LEFT = (297.0 - WIDTH) / 2.0;
        constexpr double TOP = (210.0 - HEIGHT) / 2.0;
        std::string svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"297mm\" height=\"210mm\" viewBox=\"0 0 297 210\">\n";
        svg += std::format("<rect x=\"{}\" y=\"{}\" width=\"{}\" height=\"{}\" fill=\"rgb(20,20,20)\"/>\n", LEFT, TOP, WIDTH, HEIGHT);
        for (std::size_t patch = 0; patch < processing::PATCHES; ++patch)
        {
            auto const& colour = processing::CHECKER_SRGB[patch];
            double const x = LEFT + BORDER + static_cast<double>(patch % 6) * PITCH;
            double const y = TOP + BORDER + static_cast<double>(patch / 6) * PITCH;
            svg += std::format("<rect x=\"{}\" y=\"{}\" width=\"{}\" height=\"{}\" fill=\"rgb({},{},{})\"/>\n", x, y, SIDE, SIDE,
                               colour[0], colour[1], colour[2]);
        }
        svg += std::format("<text x=\"148.5\" y=\"{}\" font-family=\"sans-serif\" font-size=\"4\" text-anchor=\"middle\" "
                           "fill=\"rgb(90,90,90)\">KickCam chart: print at 100%, matte paper, colour management off. "
                           "Dark skin at the top left.</text>\n",
                           TOP + HEIGHT + 8.0);
        svg += "</svg>\n";
        return svg;
    }
}
