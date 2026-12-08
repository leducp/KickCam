#include <unistd.h>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <functional>
#include <tuple>

#include "realsense/Source.h"
#include "realsense/Tables.h"
#include "uvc/Registers.h"

namespace kickcam::realsense
{
    namespace
    {
        using Fetch = std::function<result<std::vector<uint8_t>>(Command const&)>;

        result<Calibration> read_depth(Fetch const& monitor)
        {
            auto depth = monitor({opcode::GETINTCAL, COEFFICIENTS_TABLE, 0, 0, 0}).and_then([](std::vector<uint8_t> const& table)
            {
                return parse_depth(table);
            });
            auto advanced = depth.and_then([&](DepthTable const&) { return monitor({opcode::UAMG, 0, 0, 0, 0}); })
                            .and_then([](std::vector<uint8_t> const& uamg) { return advanced_mode(uamg); });
            if (not advanced)
            {
                return std::unexpected(advanced.error());
            }
            Calibration calibration{DEPTH_UNITS, std::abs(depth->baseline) / 1000.0f, std::move(depth->modes), {}, {}, {}};
            if (*advanced)
            {
                auto units = monitor({opcode::GET_ADV, DEPTH_TABLE, 0, 0, 0}).and_then([](std::vector<uint8_t> const& table)
                {
                    return depth_units(table);
                });
                if (not units)
                {
                    return std::unexpected(units.error());
                }
                calibration.depth_units = *units;
            }
            return calibration;
        }

        result<Calibration> read_all(Fetch const& monitor, std::vector<uvc::Size> const& color_sizes)
        {
            auto firmware = monitor({opcode::GVD, 0, 0, 0, 0}).and_then([](std::vector<uint8_t> const& gvd) { return firmware_of(gvd); });
            auto calibration = firmware.and_then([&](std::string const&) { return read_depth(monitor); });
            auto color = calibration.and_then([&](Calibration const&) { return monitor({opcode::GETINTCAL, COLOR_TABLE, 0, 0, 0}); })
                         .and_then([](std::vector<uint8_t> const& table) { return parse_color(table); });
            if (not color)
            {
                return std::unexpected(color.error());
            }
            calibration->firmware = std::move(*firmware);
            for (uvc::Size size : color_sizes)
            {
                calibration->color.push_back(color_intrinsics(*color, size.width, size.height));
            }
            calibration->depth_to_color = color->depth_to_color;
            return calibration;
        }
    }

    Source::Source(uvc::v4l2::Queried queried, Query xu, Query monitor, int monitor_fd, Role role)
        : monitor_fd_{monitor_fd}
        , monitor_{std::move(monitor), monitor_fd}
        , role_{role}
        , xu_{std::move(xu)}
        , controls_{xu_}
        , node_{queried.fd, model_of(std::move(queried.model), role_), std::move(queried.ids), queried.driver}
    {
    }

    result<void> Source::finish()
    {
        assert(not features_);
        if (not probed_)
        {
            auto probed = controls_.probe();
            if (not probed)
            {
                return probed;
            }
            probed_ = true;
        }
        auto calibration = resumed(read_all(std::bind_front(&Source::fetch, this), {}));
        if (not calibration and calibration.error() == Errc::busy)
        {
            return std::unexpected(calibration.error());
        }
        status_ = calibration.transform([](Calibration const&) {});
        Facts facts{"", 0.0f, 0.0f, {}};
        if (calibration)
        {
            firmware_ = calibration->firmware;
            facts.firmware = firmware_;
            if (role_ == Role::depth)
            {
                facts = Facts{firmware_, calibration->depth_units * 1000.0f, calibration->baseline, std::move(calibration->depth)};
            }
        }
        features_.emplace(xu_, node_.registers(), std::move(facts));
        node_.registers().add_controls(controls_.controls(), "RealSenseControl", controls_);
        return {};
    }

    Source::~Source()
    {
        if (monitor_fd_ >= 0)
        {
            ::close(monitor_fd_);
        }
    }

    uvc::v4l2::Node& Source::node()
    {
        return node_;
    }

    result<void> Source::read(uint64_t address, std::span<uint8_t> data)
    {
        return node_.read(address, data);
    }

    result<void> Source::write(uint64_t address, std::span<uint8_t const> data)
    {
        bool const starting = address == node_.registers().address("AcquisitionStart") and data.size() == 4 and not node_.acquiring();
        if (starting and role_ == Role::depth and status_)
        {
            auto calibration = resumed(read_depth(std::bind_front(&Source::fetch, this)));
            if (not calibration and calibration.error() == Errc::busy)
            {
                return std::unexpected(calibration.error());
            }
            if (calibration)
            {
                features_->update({firmware_, calibration->depth_units * 1000.0f, calibration->baseline, std::move(calibration->depth)});
            }
        }
        if (starting and on_start_)
        {
            on_start_();
        }
        return node_.write(address, data);
    }

    void Source::on_start(std::function<void()> callback)
    {
        on_start_ = std::move(callback);
    }

    result<std::string> Source::xml()
    {
        return node_.registers().xml({"RealSenseControl", "Scan3dControl"});
    }

    steady_clock::time_point Source::ready_at() const
    {
        return std::max(controls_.ready_at(), monitor_.ready_at());
    }

    result<void> Source::monitor_status() const
    {
        return status_;
    }

    result<Calibration> Source::calibration()
    {
        std::vector<uvc::Size> sizes;
        if (role_ == Role::color)
        {
            sizes = uvc::frame_sizes(node_.model());
        }
        return resumed(read_all(std::bind_front(&Source::fetch, this), sizes));
    }

    result<std::vector<uint8_t>> Source::fetch(Command const& command)
    {
        auto const cached = std::ranges::find(replies_, command, &Reply::command);
        if (cached != replies_.end())
        {
            return cached->data;
        }
        auto reply = monitor_.send(command);
        if (reply)
        {
            replies_.push_back({command, *reply});
        }
        return reply;
    }

    result<Calibration> Source::resumed(result<Calibration> read)
    {
        if (read or read.error() != Errc::busy)
        {
            replies_.clear();
        }
        return read;
    }
}
