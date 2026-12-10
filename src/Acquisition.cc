#include <format>
#include <utility>

#include "kickcam/Acquisition.h"
#include "kickcam/genapi/NodeMap.h"

namespace kickcam
{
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

    std::span<std::span<uint8_t> const> Acquisition::buffers() const
    {
        return buffers_;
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
                // Before the camera starts, a step with no request queued submits the next one at once.
                Readiness ready = readiness(*acquisition.camera_);
                if (acquisition.request_ == nullptr and acquisition.buffers_.empty())
                {
                    ready.due = steady_clock::time_point::min();
                }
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
            case State::failed:
            {
                return std::unexpected(error_);
            }
            default:
            {
                break;
            }
        }
        if (buffers_.empty())
        {
            state_ = State::starting;
            return start(now);
        }
        auto stepped = camera_->step(now);
        if (not stepped)
        {
            if (stepped.error() == Errc::again)
            {
                return stepped;
            }
            return fail(std::move(stepped.error()));
        }
        state_ = State::streaming;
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
        return make_unexpected(Errc::again);
    }

    result<void> Acquisition::configure(steady_clock::time_point now)
    {
        Setting const& setting = settings_[written_];
        if (request_ == nullptr)
        {
            genapi::Node* feature = camera_->features().get(setting.feature);
            if (feature == nullptr)
            {
                return fail(Error{Errc::not_available,
                                  std::format("{}: no integer, float, boolean, enumeration, string or command feature", setting.feature)});
            }
            request_ = std::make_unique<Request>(camera_->requests(), *feature);
            request_->set_text(setting.value, steady_clock::time_point::max());
        }
        auto done = run(now);
        if (not done)
        {
            return fail(std::move(done.error()));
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
        storage_.assign(buffer_count_, FrameBuffer(static_cast<std::size_t>(size)));
        buffers_.assign(storage_.begin(), storage_.end());
        camera_->start(buffers_);
        return make_unexpected(Errc::again);
    }

    // Steps the camera, which runs its next request: true once request_ is done.
    result<bool> Acquisition::run(steady_clock::time_point now)
    {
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
