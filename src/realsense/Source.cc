#include <unistd.h>

#include <bit>
#include <cmath>
#include <tuple>

#include "kickcam/bytes.h"
#include "realsense/Source.h"
#include "realsense/Tables.h"
#include "uvc/Description.h"
#include "uvc/Registers.h"

namespace kickcam::realsense
{
    namespace
    {
        // Depth units, baseline and the rectified modes: what the Scan3d features show.
        result<Calibration> read_depth(Monitor& monitor)
        {
            auto depth = monitor.send({opcode::GETINTCAL, COEFFICIENTS_TABLE, 0, 0, 0}).and_then([](std::vector<uint8_t> const& table)
            {
                return parse_depth(table);
            });
            auto advanced = depth.and_then([&](DepthTable const&) { return monitor.send({opcode::UAMG, 0, 0, 0, 0}); })
                            .and_then([](std::vector<uint8_t> const& uamg) { return advanced_mode(uamg); });
            if (not advanced)
            {
                return std::unexpected(advanced.error());
            }
            Calibration calibration{DEPTH_UNITS, std::abs(depth->baseline) / 1000.0f, std::move(depth->modes), {}, {}, {}};
            if (*advanced)
            {
                auto units = monitor.send({opcode::GET_ADV, DEPTH_TABLE, 0, 0, 0}).and_then([](std::vector<uint8_t> const& table)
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

        result<Calibration> read_all(Monitor& monitor, std::vector<uvc::Size> const& color_sizes)
        {
            auto firmware = monitor.send({opcode::GVD, 0, 0, 0, 0}).and_then([](std::vector<uint8_t> const& gvd) { return firmware_of(gvd); });
            auto calibration = firmware.and_then([&](std::string const&) { return read_depth(monitor); });
            auto color = calibration.and_then([&](Calibration const&) { return monitor.send({opcode::GETINTCAL, COLOR_TABLE, 0, 0, 0}); })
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
        , own_{queried.ids.size()}
        , xu_{std::move(xu)}
        , controls_{xu_}
        , node_{queried.fd, model_of(std::move(queried.model), controls_.controls(), role_), std::move(queried.ids), &controls_}
        , window_{xu_, node_, Facts{"", 0.0f, 0.0f, {}}}
    {
        auto calibration = read_all(monitor_, {});
        status_ = calibration.transform([](Calibration const&) {});
        if (not calibration)
        {
            return;
        }
        firmware_ = calibration->firmware;
        Facts facts{firmware_, 0.0f, 0.0f, {}};
        if (role_ == Role::depth)
        {
            facts = {firmware_, calibration->depth_units * 1000.0f, calibration->baseline * 1000.0f, std::move(calibration->depth)};
        }
        window_.update(std::move(facts));
    }

    Source::~Source()
    {
        if (monitor_fd_ >= 0)
        {
            ::close(monitor_fd_);
        }
    }

    result<void> Source::probed() const
    {
        return controls_.probed();
    }

    uvc::v4l2::Node& Source::node()
    {
        return node_;
    }

    result<void> Source::read(uint64_t address, std::span<uint8_t> data)
    {
        if (address >= uvc::address::EXTENSION)
        {
            return window_.read(address, data);
        }
        return node_.read(address, data);
    }

    bool Source::acquiring()
    {
        std::array<uint8_t, 4> locked{};
        return node_.read(uvc::address::TL_PARAMS_LOCKED, locked) and load<std::endian::little, uint32_t>(locked.data()) != 0;
    }

    result<void> Source::write(uint64_t address, std::span<uint8_t const> data)
    {
        if (address >= uvc::address::EXTENSION)
        {
            return window_.write(address, data);
        }
        bool const starting = address == uvc::address::ACQUISITION_START and data.size() == 4 and not acquiring();
        if (starting and role_ == Role::depth and status_)
        {
            auto calibration = read_depth(monitor_);
            if (calibration)
            {
                window_.update({firmware_, calibration->depth_units * 1000.0f, calibration->baseline * 1000.0f, std::move(calibration->depth)});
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
        return uvc::describe(node_.model(), window_.extension(own_));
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
        return read_all(monitor_, sizes);
    }
}
