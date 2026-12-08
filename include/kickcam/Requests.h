#ifndef KICKCAM_REQUESTS_H
#define KICKCAM_REQUESTS_H

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <system_error>

#include "kickcam/Device.h"
#include "kickcam/Readiness.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/Node.h"

namespace kickcam
{
    enum class RequestStatus
    {
        idle,      // never submitted
        queued,    // waiting for its turn, or for a busy device
        done,
        failed,    // error() says why
        timed_out, // its deadline passed while queued
        cancelled, // cancel()ed before it ran
    };

    class Requests;

    // A feature access owned by the caller, typically one member per controlled feature. Not copyable, not movable:
    // the queue links it by address. Destroying it cancels it if it has not run. It must not outlive its queue.
    class Request
    {
    public:
        // The feature must belong to the node map of the camera that owns the queue.
        Request(Requests& queue, genapi::Node& feature);
        ~Request();

        Request(Request const&) = delete;
        Request& operator=(Request const&) = delete;

        // Submit. deadline is absolute: from it on, a request still queued times out. A request already queued is
        // updated in place: it keeps its place and takes the new value and deadline, so the camera never trails the
        // caller by more than one value per feature. Fails at once with Errc::device_lost once the queue lost its
        // device.
        // int64_t for an Integer or an Enumeration by entry value, double for a Float, bool for a Boolean. T is one of
        // the three exactly: name it for a literal, set<int64_t>(640, deadline).
        template<typename T>
        requires std::same_as<T, int64_t> or std::same_as<T, double> or std::same_as<T, bool>
        void set(T value, steady_clock::time_point deadline)
        {
            submit_value(value, deadline);
        }
        void execute(steady_clock::time_point deadline);              // Command feature
        void get(steady_clock::time_point deadline);                  // read, is_done() for a Command feature; value_*() once done

        // When the device answers busy without saying when it accepts again, retry after this. 10 ms by default.
        void retry_after(nanoseconds interval);

        void cancel();

        RequestStatus status() const;
        std::error_code error() const;
        int64_t value_int() const;
        double value_float() const;
        bool value_bool() const;

    private:
        friend class Requests;

        enum class Operation
        {
            set_int,
            set_float,
            set_bool,
            execute,
            get,
        };

        void submit_value(int64_t value, steady_clock::time_point deadline);
        void submit_value(double value, steady_clock::time_point deadline);
        void submit_value(bool value, steady_clock::time_point deadline);
        void submit(Operation operation, steady_clock::time_point deadline);
        result<void> run();
        void finish(RequestStatus status, std::error_code error);

        Requests& queue_;
        genapi::Node& feature_;
        Operation operation_{Operation::get};
        int64_t int_{0};
        double float_{0.0};
        bool bool_{false};
        steady_clock::time_point deadline_{};
        steady_clock::time_point due_{};
        nanoseconds retry_after_{10ms};
        RequestStatus status_{RequestStatus::idle};
        std::error_code error_{};
        Request* next_{nullptr};
    };

    // The queue of one camera, driven from the caller's single thread.
    class Requests
    {
    public:
        // ready_at() of the device tells when a busy head is due again.
        Requests(Device const& device);
        ~Requests();

        Requests(Requests const&) = delete;
        Requests& operator=(Requests const&) = delete;

        // Runs at most one request: the head, if due. Success or a failure finishes it; a busy answer leaves it queued
        // and due again at the device's ready_at() (or now + the request's retry_after when the device gives none). A
        // request whose deadline passed times out before it runs. Errc::device_lost fails every queued request.
        // Never sleeps, never loops on a device; blocks for the register transactions of the one request it runs.
        void step(steady_clock::time_point now = steady_clock::now());

        // due: when the head can run (its retry time when the device is busy) or the earliest deadline, max when
        // empty; no descriptor.
        friend Readiness readiness(Requests const& requests);

        bool empty() const;

    private:
        friend class Request;

        steady_clock::time_point due() const;
        void push(Request& request);
        void unlink(Request& request);
        void fail_all(std::error_code error);

        Device const& device_;
        Request* head_{nullptr};
        Request* tail_{nullptr};
        std::size_t attached_{0};
        bool lost_{false};
    };
}

#endif
