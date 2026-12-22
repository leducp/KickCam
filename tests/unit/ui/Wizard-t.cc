#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "Wizard.h"

using namespace kickcam::ui;

TEST(Wizard, a_printed_chart_adds_the_print_step)
{
    std::vector<Step> const classic{Step::target, Step::camera, Step::frame, Step::exposure, Step::measure, Step::results, Step::save};
    EXPECT_EQ(steps(Target::classic), classic);
    EXPECT_EQ(steps(Target::mini), classic);
    EXPECT_EQ(steps(Target::passport), classic);
    std::vector<Step> const printed = steps(Target::printed);
    ASSERT_EQ(printed.size(), classic.size() + 1);
    EXPECT_EQ(printed[1], Step::print);
}

TEST(Wizard, steps_open_as_they_pass_and_all_once_fitted)
{
    Wizard wizard;
    EXPECT_EQ(wizard.step(), Step::target);
    EXPECT_FALSE(wizard.reachable(Step::camera));
    wizard.next();
    wizard.next();
    EXPECT_EQ(wizard.step(), Step::frame);
    EXPECT_EQ(wizard.index(), 2u);
    EXPECT_TRUE(wizard.passed(Step::camera));
    EXPECT_TRUE(wizard.reachable(Step::target));
    EXPECT_FALSE(wizard.reachable(Step::results));
    EXPECT_FALSE(wizard.reachable(Step::print));

    wizard.set_fitted(true);
    EXPECT_TRUE(wizard.reachable(Step::save));
    wizard.go(Step::results);
    wizard.back();
    EXPECT_EQ(wizard.step(), Step::measure);

    wizard.restart();
    EXPECT_EQ(wizard.step(), Step::target);
    EXPECT_FALSE(wizard.fitted());
    wizard.back();
    EXPECT_EQ(wizard.step(), Step::target);
}

TEST(Wizard, next_stops_at_save)
{
    Wizard wizard;
    for (int i = 0; i < 20; ++i)
    {
        wizard.next();
    }
    EXPECT_EQ(wizard.step(), Step::save);
}

TEST(Wizard, only_the_passport_balances_on_a_grey_card)
{
    Wizard wizard;
    wizard.set_source(BalanceSource::card);
    EXPECT_EQ(wizard.source(), BalanceSource::chart);
    wizard.set_target(Target::passport);
    wizard.set_source(BalanceSource::card);
    EXPECT_EQ(wizard.source(), BalanceSource::card);
    wizard.set_target(Target::mini);
    EXPECT_EQ(wizard.source(), BalanceSource::chart);
}

TEST(Wizard, every_step_and_target_has_a_name)
{
    for (Target target : TARGETS)
    {
        EXPECT_NE(std::string{info(target).name}, "");
        for (Step step : steps(target))
        {
            EXPECT_NE(std::string{short_name(step)}, "");
            EXPECT_NE(std::string{title(step)}, "");
        }
    }
}

TEST(Wizard, the_printed_chart_holds_the_24_reference_colours)
{
    std::string const svg = chart_svg();
    EXPECT_TRUE(svg.starts_with("<svg "));
    EXPECT_NE(svg.find("width=\"297mm\""), std::string::npos);
    EXPECT_NE(svg.find("fill=\"rgb(115,82,68)\""), std::string::npos);
    EXPECT_NE(svg.find("fill=\"rgb(52,52,52)\""), std::string::npos);
    std::size_t patches = 0;
    for (std::size_t at = svg.find("<rect"); at != std::string::npos; at = svg.find("<rect", at + 1))
    {
        ++patches;
    }
    EXPECT_EQ(patches, 25u); // the ground and the patches
}
