#include <algorithm>
#include <format>
#include <utility>

#include "kickcam/Acquisition.h"
#include "kickcam/genapi/NodeMap.h"
#include "genapi/Number.h"

namespace kickcam
{
    namespace
    {
        result<std::unique_ptr<Request>> submit(genapi::NodeMap& features, Requests& queue, Setting const& setting)
        {
            auto const never = steady_clock::time_point::max();
            std::string_view const text = setting.value;
            auto invalid = [&](std::string_view kind)
            {
                return make_unexpected(Errc::invalid_value, std::format("{}: {} is not {}", setting.feature, text, kind));
            };
            if (auto* integer = features.get<genapi::Integer>(setting.feature))
            {
                auto value = genapi::to_int(text);
                if (not value)
                {
                    return invalid("an integer");
                }
                auto request = std::make_unique<Request>(queue, *integer);
                request->set<int64_t>(*value, never);
                return request;
            }
            if (auto* real = features.get<genapi::Float>(setting.feature))
            {
                auto value = genapi::to_double(text);
                if (not value)
                {
                    return invalid("a number");
                }
                auto request = std::make_unique<Request>(queue, *real);
                request->set<double>(*value, never);
                return request;
            }
            if (auto* boolean = features.get<genapi::Boolean>(setting.feature))
            {
                bool const value = text == "1" or text == "true" or text == "True";
                if (not value and text != "0" and text != "false" and text != "False")
                {
                    return invalid("a boolean");
                }
                auto request = std::make_unique<Request>(queue, *boolean);
                request->set<bool>(value, never);
                return request;
            }
            if (auto* enumeration = features.get<genapi::Enumeration>(setting.feature))
            {
                auto entries = enumeration->entries();
                auto entry = std::ranges::find(entries, text, [](genapi::EnumEntry const* found) { return found->name(); });
                if (entry == entries.end())
                {
                    return invalid("an entry");
                }
                auto request = std::make_unique<Request>(queue, *enumeration);
                request->set<int64_t>((*entry)->value(), never);
                return request;
            }
            if (auto* string = features.get<genapi::String>(setting.feature))
            {
                auto request = std::make_unique<Request>(queue, *string);
                request->set(text, never);
                return request;
            }
            if (auto* command = features.get<genapi::Command>(setting.feature))
            {
                auto request = std::make_unique<Request>(queue, *command);
                request->execute(never);
                return request;
            }
            return make_unexpected(Errc::not_available,
                                   std::format("{}: no integer, float, boolean, enumeration, string or command feature", setting.feature));
        }
    }

    Acquisition::Acquisition(std::unique_ptr<Opening<AnyCamera>> opening, std::vector<Setting> settings, std::size_t buffers)
        : settings_{std::move(settings)}
        , buffer_count_{buffers}
        , opening_{std::move(opening)}
    {
    }

    Acquisition::Acquisition(Acquisition&&) = default;
    Acquisition::~Acquisition() = default;

    result<Acquisition> Acquisition::open(std::string_view spec, std::vector<Setting> settings, AcquisitionOptions const& options)
    {
        return open(AnyCamera::open(spec, options.camera), std::move(settings), options);
    }

    result<Acquisition> Acquisition::open(result<std::unique_ptr<Opening<AnyCamera>>> opening, std::vector<Setting> settings,
                                          AcquisitionOptions const& options)
    {
        if (not opening)
        {
            return std::unexpected(std::move(opening.error()));
        }
        if (options.buffers == 0)
        {
            return make_unexpected(Errc::out_of_range, "buffers must be at least 1");
        }
        return Acquisition{std::move(*opening), std::move(settings), options.buffers};
    }

    Acquisition::State Acquisition::state() const
    {
        return state_;
    }

    AnyCamera* Acquisition::camera()
    {
        return camera_.get();
    }

    Stream* Acquisition::stream()
    {
        if (state_ != State::streaming)
        {
            return nullptr;
        }
        return camera_->stream();
    }

    Readiness readiness(Acquisition const& acquisition)
    {
        switch (acquisition.state_)
        {
            case Acquisition::State::opening:
            {
                return readiness(*acquisition.opening_);
            }
            case Acquisition::State::failed:
            {
                return {};
            }
            default:
            {
                Readiness ready = readiness(*acquisition.camera_);
                ready.due = std::min(ready.due, acquisition.due_);
                return ready;
            }
        }
    }

    result<void> Acquisition::step(steady_clock::time_point now)
    {
        switch (state_)
        {
            case State::opening:
            {
                return open_step();
            }
            case State::configuring:
            {
                return configure(now);
            }
            case State::configured:
            case State::starting:
            {
                state_ = State::starting;
                return start(now);
            }
            case State::streaming:
            {
                auto stepped = camera_->step(now);
                if (not stepped)
                {
                    return fail(std::move(stepped.error()));
                }
                return {};
            }
            case State::failed:
            {
                return std::unexpected(error_);
            }
        }
        return {};
    }

    result<void> Acquisition::open_step()
    {
        auto camera = opening_->step();
        if (not camera)
        {
            if (camera.error() == Errc::again)
            {
                return std::unexpected(std::move(camera.error()));
            }
            return fail(std::move(camera.error()));
        }
        opening_.reset();
        camera_ = std::move(*camera);
        state_ = State::configuring;
        if (settings_.empty())
        {
            state_ = State::configured;
        }
        due_ = steady_clock::time_point::min();
        return make_unexpected(Errc::again);
    }

    result<void> Acquisition::configure(steady_clock::time_point now)
    {
        Setting const& setting = settings_[written_];
        if (request_ == nullptr)
        {
            auto submitted = submit(camera_->features(), camera_->requests(), setting);
            if (not submitted)
            {
                return fail(std::move(submitted.error()));
            }
            request_ = std::move(*submitted);
        }
        auto done = run(now);
        if (not done)
        {
            return fail(Error{done.error().code, std::format("{}={}: {}", setting.feature, setting.value, done.error().message())});
        }
        if (*done)
        {
            request_.reset();
            ++written_;
            if (written_ == settings_.size())
            {
                state_ = State::configured;
            }
        }
        return make_unexpected(Errc::again);
    }

    result<void> Acquisition::start(steady_clock::time_point now)
    {
        if (buffers_.empty())
        {
            if (request_ == nullptr)
            {
                auto* payload = camera_->features().get<genapi::Integer>("PayloadSize");
                if (payload == nullptr)
                {
                    return fail(Error{Errc::not_available, "PayloadSize"});
                }
                request_ = std::make_unique<Request>(camera_->requests(), *payload);
                request_->get(steady_clock::time_point::max());
            }
            auto done = run(now);
            if (not done)
            {
                return fail(Error{done.error().code, std::format("PayloadSize: {}", done.error().message())});
            }
            if (not *done)
            {
                return make_unexpected(Errc::again);
            }
            int64_t const size = request_->value_int();
            request_.reset();
            if (size <= 0)
            {
                return fail(Error{Errc::out_of_range, std::format("PayloadSize {}", size)});
            }
            storage_.assign(buffer_count_, std::vector<uint8_t>(static_cast<std::size_t>(size)));
            buffers_.assign(storage_.begin(), storage_.end());
            return make_unexpected(Errc::again);
        }
        auto started = camera_->start(buffers_);
        if (not started)
        {
            if (started.error() == Errc::again)
            {
                due_ = steady_clock::time_point::max();
                return std::unexpected(std::move(started.error()));
            }
            return fail(std::move(started.error()));
        }
        state_ = State::streaming;
        due_ = steady_clock::time_point::max();
        return {};
    }

    // Steps the camera, which runs its next request: true once request_ is done.
    result<bool> Acquisition::run(steady_clock::time_point now)
    {
        due_ = steady_clock::time_point::max();
        auto stepped = camera_->step(now);
        if (not stepped)
        {
            return std::unexpected(std::move(stepped.error()));
        }
        RequestStatus const status = request_->status();
        if (status == RequestStatus::queued)
        {
            return false;
        }
        due_ = steady_clock::time_point::min();
        if (status != RequestStatus::done)
        {
            return std::unexpected(request_->error());
        }
        return true;
    }

    result<void> Acquisition::fail(Error error)
    {
        if (camera_ != nullptr and (error == Errc::device_lost or error == Errc::timeout))
        {
            camera_->abandon();
        }
        request_.reset();
        state_ = State::failed;
        error_ = error;
        return std::unexpected(std::move(error));
    }
}
