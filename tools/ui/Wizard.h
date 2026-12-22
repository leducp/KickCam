#ifndef KICKCAM_TOOLS_UI_WIZARD_H
#define KICKCAM_TOOLS_UI_WIZARD_H

#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace kickcam::ui
{
    enum class Target
    {
        classic,
        mini,
        passport,
        printed,
    };

    constexpr std::array<Target, 4> TARGETS{Target::classic, Target::mini, Target::passport, Target::printed};

    struct TargetInfo
    {
        char const* name;
        char const* maker;
        char const* size;
        char const* note;
    };

    TargetInfo const& info(Target target);

    enum class Step
    {
        target,
        print,
        camera,
        frame,
        exposure,
        measure,
        results,
        save,
    };

    // In order: the printed chart adds the print step.
    std::vector<Step> steps(Target target);

    char const* short_name(Step step);
    char const* title(Step step);

    enum class BalanceSource
    {
        chart, // the chart's Neutral 5 patch
        card,  // the Passport's grey card
    };

    // The steps of one calibration. A step is reachable once passed, and every step is once a fit exists.
    class Wizard
    {
    public:
        Target target() const;
        // Keeps the step: the target step is the only one that offers the choice.
        void set_target(Target target);

        Step step() const;
        std::size_t index() const;
        bool passed(Step step) const;
        bool reachable(Step step) const;
        void go(Step step);
        void next();
        void back();

        BalanceSource source() const;
        // Only the Passport has a grey card: other targets keep the chart.
        void set_source(BalanceSource source);

        // A fit to show: Results and Save stay reachable.
        bool fitted() const;
        void set_fitted(bool fitted);

        // Back to the target step, without a fit.
        void restart();

    private:
        Target target_{Target::classic};
        Step step_{Step::target};
        BalanceSource source_{BalanceSource::chart};
        bool fitted_{false};
    };

    // An A4 landscape page of the 24 patches in their sRGB colours on a black ground, to print at 100%.
    std::string chart_svg();
}

#endif
