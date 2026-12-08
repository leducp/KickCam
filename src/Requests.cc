#include "kickcam/Requests.h"

#include <algorithm>
#include <cassert>
#include <utility>

namespace kickcam
{
    namespace
    {
        template<typename T>
        result<void> store(result<T> const& value, T& into)
        {
            if (not value)
            {
                return std::unexpected(value.error());
            }
            into = *value;
            return {};
        }
    }

    Request::Request(Requests& queue, genapi::Node& feature)
        : queue_{queue}
        , feature_{feature}
    {
        ++queue_.attached_;
    }

    Request::~Request()
    {
        cancel();
        --queue_.attached_;
    }

    void Request::submit_value(int64_t value, steady_clock::time_point deadline)
    {
        int_ = value;
        submit(Operation::set_int, deadline);
    }

    void Request::submit_value(double value, steady_clock::time_point deadline)
    {
        float_ = value;
        submit(Operation::set_float, deadline);
    }

    void Request::submit_value(bool value, steady_clock::time_point deadline)
    {
        bool_ = value;
        submit(Operation::set_bool, deadline);
    }

    void Request::set(std::string_view value, steady_clock::time_point deadline)
    {
        string_ = value;
        submit(Operation::set_string, deadline);
    }

    void Request::execute(steady_clock::time_point deadline)
    {
        submit(Operation::execute, deadline);
    }

    void Request::get(steady_clock::time_point deadline)
    {
        submit(Operation::get, deadline);
    }

    void Request::retry_after(nanoseconds interval)
    {
        retry_after_ = interval;
    }

    void Request::cancel()
    {
        if (status_ != RequestStatus::queued)
        {
            return;
        }
        queue_.unlink(*this);
        finish(RequestStatus::cancelled, {});
    }

    RequestStatus Request::status() const
    {
        return status_;
    }

    Error const& Request::error() const
    {
        return error_;
    }

    int64_t Request::value_int() const
    {
        return int_;
    }

    double Request::value_float() const
    {
        return float_;
    }

    bool Request::value_bool() const
    {
        return bool_;
    }

    void Request::submit(Operation operation, steady_clock::time_point deadline)
    {
        operation_ = operation;
        deadline_ = deadline;
        if (status_ == RequestStatus::queued)
        {
            return;
        }
        if (queue_.lost_)
        {
            finish(RequestStatus::failed, Errc::device_lost);
            return;
        }
        finish(RequestStatus::queued, {});
        due_ = steady_clock::time_point::min();
        queue_.push(*this);
    }

    result<void> Request::run()
    {
        switch (operation_)
        {
            case Operation::set_int:
            {
                if (auto* integer = dynamic_cast<genapi::Integer*>(&feature_))
                {
                    return integer->set(int_);
                }
                if (auto* enumeration = dynamic_cast<genapi::Enumeration*>(&feature_))
                {
                    return enumeration->set_int(int_);
                }
                break;
            }
            case Operation::set_float:
            {
                if (auto* number = dynamic_cast<genapi::Float*>(&feature_))
                {
                    return number->set(float_);
                }
                break;
            }
            case Operation::set_bool:
            {
                if (auto* boolean = dynamic_cast<genapi::Boolean*>(&feature_))
                {
                    return boolean->set(bool_);
                }
                break;
            }
            case Operation::set_string:
            {
                if (auto* text = dynamic_cast<genapi::String*>(&feature_))
                {
                    return text->set(string_);
                }
                break;
            }
            case Operation::execute:
            {
                if (auto* request = dynamic_cast<genapi::Command*>(&feature_))
                {
                    return request->execute();
                }
                break;
            }
            case Operation::get:
            {
                if (auto* integer = dynamic_cast<genapi::Integer*>(&feature_))
                {
                    return store(integer->get(), int_);
                }
                if (auto* enumeration = dynamic_cast<genapi::Enumeration*>(&feature_))
                {
                    return store(enumeration->get_int(), int_);
                }
                if (auto* number = dynamic_cast<genapi::Float*>(&feature_))
                {
                    return store(number->get(), float_);
                }
                if (auto* boolean = dynamic_cast<genapi::Boolean*>(&feature_))
                {
                    return store(boolean->get(), bool_);
                }
                if (auto* request = dynamic_cast<genapi::Command*>(&feature_))
                {
                    return store(request->is_done(), bool_);
                }
                break;
            }
        }
        assert(false and "the feature does not take this access");
        return make_unexpected(Errc::invalid_parameter);
    }

    void Request::finish(RequestStatus status, Error error)
    {
        status_ = status;
        error_ = std::move(error);
    }

    Requests::Requests(Device const& device)
        : device_{device}
    {
    }

    Requests::~Requests()
    {
        assert(attached_ == 0 and "a request outlives its queue");
    }

    void Requests::step(steady_clock::time_point now)
    {
        for (Request* request = head_; request != nullptr;)
        {
            Request* next = request->next_;
            if (request->deadline_ <= now)
            {
                unlink(*request);
                request->finish(RequestStatus::timed_out, {});
            }
            request = next;
        }

        if (head_ == nullptr or head_->due_ > now)
        {
            return;
        }
        Request& head = *head_;
        auto done = head.run();
        if (not done and done.error() == Errc::busy)
        {
            head.due_ = now + head.retry_after_;
            if (device_.ready_at() > now)
            {
                head.due_ = device_.ready_at();
            }
            return;
        }

        unlink(head);
        if (done)
        {
            head.finish(RequestStatus::done, {});
            return;
        }
        head.finish(RequestStatus::failed, done.error());
        if (done.error() == Errc::device_lost)
        {
            lost_ = true;
            fail_all(done.error());
        }
    }

    Readiness readiness(Requests const& requests)
    {
        return {{}, requests.due()};
    }

    bool Requests::empty() const
    {
        return head_ == nullptr;
    }

    steady_clock::time_point Requests::due() const
    {
        auto due = steady_clock::time_point::max();
        for (Request const* request = head_; request != nullptr; request = request->next_)
        {
            due = std::min(due, request->deadline_);
        }
        if (head_ != nullptr)
        {
            due = std::min(due, head_->due_);
        }
        return due;
    }

    void Requests::push(Request& request)
    {
        request.next_ = nullptr;
        if (tail_ == nullptr)
        {
            head_ = &request;
        }
        else
        {
            tail_->next_ = &request;
        }
        tail_ = &request;
    }

    void Requests::unlink(Request& request)
    {
        Request* previous = nullptr;
        Request* current = head_;
        while (current != &request)
        {
            previous = current;
            current = current->next_;
        }
        if (previous == nullptr)
        {
            head_ = request.next_;
        }
        else
        {
            previous->next_ = request.next_;
        }
        if (tail_ == &request)
        {
            tail_ = previous;
        }
        request.next_ = nullptr;
    }

    void Requests::fail_all(Error const& error)
    {
        while (head_ != nullptr)
        {
            Request& request = *head_;
            unlink(request);
            request.finish(RequestStatus::failed, error);
        }
    }
}
