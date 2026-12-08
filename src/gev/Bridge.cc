#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "kickcam/gev/Bridge.h"
#include "gev/Gvsp.h"
#include "gev/ServedXml.h"

namespace kickcam::gev
{
    namespace
    {
        constexpr uint64_t XML_ADDRESS = 0x0001'0000;
        constexpr uint64_t SOURCE_ADDRESS = 0x1000'0000;
        constexpr uint64_t SOURCE_END = 0x1001'0000;
        constexpr std::size_t COMMANDS_PER_STEP = 8;
        constexpr std::size_t MAX_BUFFERS = 32;

        class WriteRecorder final : public genapi::Port
        {
        public:
            WriteRecorder(genapi::Port& device)
                : device_{device}
            {
            }

            result<void> read(uint64_t address, std::span<uint8_t> data) override
            {
                return device_.read(address, data);
            }

            result<void> write(uint64_t address, std::span<uint8_t const>) override
            {
                written = address;
                return {};
            }

            std::optional<uint64_t> written;

        private:
            genapi::Port& device_;
        };

        result<uint64_t, Error> start_register(std::string_view xml, genapi::Port& device)
        {
            WriteRecorder recorder{device};
            auto map = genapi::NodeMap::parse(xml, recorder);
            if (not map)
            {
                return std::unexpected(Error{Errc::invalid_xml, std::move(map.error())});
            }
            auto* start = map->get<genapi::Command>("AcquisitionStart");
            if (start == nullptr)
            {
                return std::unexpected(Error{Errc::not_available, "no AcquisitionStart command"});
            }
            auto executed = start->execute();
            if (not executed)
            {
                return std::unexpected(Error{executed.error(), "AcquisitionStart"});
            }
            if (not recorder.written)
            {
                return std::unexpected(Error{Errc::not_available, "AcquisitionStart writes no register"});
            }
            return *recorder.written;
        }

        result<std::size_t> payload_size(genapi::NodeMap& features)
        {
            auto* node = features.get<genapi::Integer>("PayloadSize");
            if (node == nullptr)
            {
                return make_unexpected(Errc::not_available);
            }
            auto size = node->get();
            if (not size)
            {
                return std::unexpected(size.error());
            }
            if (*size <= 0)
            {
                return make_unexpected(Errc::out_of_range);
            }
            return static_cast<std::size_t>(*size);
        }

        bool offers_jpeg(genapi::NodeMap& features)
        {
            auto* format = features.get<genapi::Enumeration>("PixelFormat");
            if (format == nullptr)
            {
                return false;
            }
            return std::ranges::any_of(format->entries(), [](genapi::EnumEntry const* entry) { return entry->value() == pfnc::JPEG; });
        }

        class SourceBridge;

        class SourceWindow final : public genapi::Port
        {
        public:
            SourceWindow(SourceBridge& bridge, genapi::Port& source, std::string xml, uint64_t start)
                : bridge_{bridge}
                , source_{source}
                , xml_{std::move(xml)}
                , start_{start}
            {
                xml_.resize((xml_.size() + 3) / 4 * 4, '\0');
            }

            result<void> read(uint64_t address, std::span<uint8_t> data) override
            {
                if (address >= XML_ADDRESS and address + data.size() <= XML_ADDRESS + xml_.size())
                {
                    std::memcpy(data.data(), xml_.data() + (address - XML_ADDRESS), data.size());
                    return {};
                }
                if (address >= SOURCE_ADDRESS and address + data.size() <= SOURCE_END)
                {
                    return checked(source_.read(address, data));
                }
                return make_unexpected(Errc::invalid_address);
            }

            result<void> write(uint64_t address, std::span<uint8_t const> data) override;

            // A forwarded feature access may be the first to report device loss.
            result<void> checked(result<void> done)
            {
                if (not done and done.error() == Errc::device_lost)
                {
                    fail(done.error());
                }
                return done;
            }

            void fail(std::error_code error)
            {
                if (not fatal_)
                {
                    fatal_ = error;
                }
            }

            std::error_code fatal() const
            {
                return fatal_;
            }

        private:
            SourceBridge& bridge_;
            genapi::Port& source_;
            std::string xml_; // zero-padded to whole registers
            uint64_t start_;
            std::error_code fatal_;
        };

        class SourceBridge final : public Bridge
        {
        public:
            SourceBridge(BridgeSource source, std::size_t buffers, std::size_t capacity, std::string xml, uint64_t start)
                : source_{std::move(source)}
                , window_{*this, source_.device, std::move(xml), start}
                , pool_(buffers, std::vector<uint8_t>(capacity))
            {
            }

            ~SourceBridge() override
            {
                if (stream_ and not stream_->close())
                {
                    if (source_.keep)
                    {
                        source_.keep(std::move(pool_));
                    }
                    else
                    {
                        // The source's transfers may write into them until its device closes, after the bridge.
                        std::ignore = new std::vector<std::vector<uint8_t>>(std::move(pool_));
                    }
                }
            }

            result<void> open_server(ServerOptions const& options)
            {
                auto opened = Server::open(options, window_);
                if (not opened)
                {
                    return std::unexpected(opened.error());
                }
                server_ = std::move(*opened);
                return {};
            }

            result<void> open_stream()
            {
                auto opened = source_.open_stream();
                if (not opened)
                {
                    return std::unexpected(opened.error());
                }
                stream_ = std::move(*opened);
                for (auto& buffer : pool_)
                {
                    stream_->queue(buffer);
                }
                last_block_.reset();
                return {};
            }

            Readiness current_readiness() const override
            {
                Readiness const served = readiness(*server_);
                steady_clock::time_point due = served.due;
                std::size_t count = 0;
                auto add = [&](std::span<pollfd const> fds)
                {
                    for (pollfd const& fd : fds)
                    {
                        assert(count < descriptors_.size());
                        descriptors_[count] = fd;
                        ++count;
                    }
                };
                add(served.fds);
                due = std::min(due, readiness(server_->sender()).due);
                if (stream_)
                {
                    Readiness const streamed = readiness(*stream_);
                    add(streamed.fds);
                    due = std::min(due, streamed.due);
                }
                if (commands_left_ or window_.fatal())
                {
                    due = steady_clock::time_point::min();
                }
                return {std::span{descriptors_}.first(count), due};
            }

            result<void> step() override
            {
                commands_left_ = false;
                for (std::size_t served = 0; not window_.fatal(); ++served)
                {
                    if (served == COMMANDS_PER_STEP)
                    {
                        commands_left_ = true;
                        break;
                    }
                    auto request = server_->receive(steady_clock::time_point{});
                    settle();
                    if (not request)
                    {
                        if (request.error() == Errc::timeout)
                        {
                            break;
                        }
                        return std::unexpected(request.error());
                    }
                    Server::Answer const answer = server_->answer(*request);
                    settle();
                    if (not answer.datagram.empty())
                    {
                        std::ignore = server_->reply(answer.to, answer.datagram);
                    }
                }
                if (window_.fatal())
                {
                    return std::unexpected(window_.fatal());
                }
                auto stepped = server_->sender().step();
                if (not stepped)
                {
                    ++counters_.unsent;
                }
                else if (*stepped)
                {
                    stream_->queue(**stepped);
                }
                return forward_frame();
            }

            Counters counters() const override
            {
                return counters_;
            }

            Server& server() override
            {
                return *server_;
            }

            // PayloadSize can change before AcquisitionStart.
            result<void> prepare_start()
            {
                auto payload = payload_size(source_.features);
                if (not payload)
                {
                    return std::unexpected(payload.error());
                }
                if (*payload <= pool_.front().size())
                {
                    return {};
                }
                server_->sender().forget();
                requeue_reclaimed();
                auto closed = stream_->close();
                if (not closed)
                {
                    return closed;
                }
                stream_.reset();
                for (auto& buffer : pool_)
                {
                    buffer = std::vector<uint8_t>(*payload);
                }
                auto reopened = open_stream();
                if (not reopened)
                {
                    window_.fail(reopened.error());
                }
                return reopened;
            }

        private:
            void requeue_reclaimed()
            {
                while (auto buffer = server_->sender().reclaim())
                {
                    stream_->queue(*buffer);
                }
            }

            // Stop acquisition and unlock between commands so the next control owner sees an idle source, or fail.
            void settle()
            {
                if (server_->control_closures() != closures_)
                {
                    closures_ = server_->control_closures();
                    auto* stop = source_.features.get<genapi::Command>("AcquisitionStop");
                    if (stop != nullptr)
                    {
                        auto stopped = stop->execute();
                        if (not stopped)
                        {
                            window_.fail(stopped.error());
                        }
                    }
                    auto* lock = source_.features.get<genapi::Integer>("TLParamsLocked");
                    if (lock != nullptr)
                    {
                        auto unlocked = lock->set(0);
                        if (not unlocked)
                        {
                            window_.fail(unlocked.error());
                        }
                    }
                }
                requeue_reclaimed();
            }

            result<void> forward_frame()
            {
                auto frame = stream_->wait(0ns);
                if (not frame)
                {
                    if (frame.error() == Errc::timeout)
                    {
                        return {};
                    }
                    return std::unexpected(frame.error());
                }
                if (last_block_ and frame->block_id > *last_block_ + 1)
                {
                    counters_.source_gaps += frame->block_id - *last_block_ - 1;
                }
                last_block_ = frame->block_id;

                if (frame->status != FrameStatus::complete)
                {
                    ++counters_.incomplete;
                    stream_->queue(frame->buffer);
                    return {};
                }
                if (not server_->channel_open())
                {
                    ++counters_.unsent;
                    stream_->queue(frame->buffer);
                    return {};
                }
                if (readiness(server_->sender()).due != steady_clock::time_point::max())
                {
                    ++counters_.overruns;
                }
                auto sent = server_->sender().send(*frame);
                if (not sent)
                {
                    stream_->queue(frame->buffer);
                    if (sent.error() == Errc::protocol_error or sent.error() == Errc::not_implemented)
                    {
                        ++counters_.incomplete;
                    }
                    else
                    {
                        ++counters_.unsent;
                    }
                    return {};
                }
                ++counters_.frames;
                counters_.bytes += frame->size;
                if (*sent)
                {
                    stream_->queue(**sent);
                }
                return {};
            }

            BridgeSource source_;
            SourceWindow window_;
            std::vector<std::vector<uint8_t>> pool_; // declared before the stream and server that hold its buffers
            std::unique_ptr<Server> server_;
            std::unique_ptr<kickcam::Stream> stream_;
            Counters counters_{};
            uint64_t closures_{0};
            std::optional<uint64_t> last_block_;
            bool commands_left_{false};
            mutable std::array<pollfd, 8> descriptors_{};
        };

        result<void> SourceWindow::write(uint64_t address, std::span<uint8_t const> data)
        {
            if (address >= XML_ADDRESS and address < XML_ADDRESS + xml_.size())
            {
                return make_unexpected(Errc::write_protect);
            }
            if (address < SOURCE_ADDRESS or address + data.size() > SOURCE_END)
            {
                return make_unexpected(Errc::invalid_address);
            }
            if (address <= start_ and start_ < address + data.size())
            {
                auto prepared = checked(bridge_.prepare_start());
                if (not prepared)
                {
                    return prepared;
                }
            }
            return checked(source_.write(address, data));
        }
    }

    result<std::unique_ptr<Bridge>, Error> Bridge::open(BridgeSource source, BridgeOptions options)
    {
        std::size_t const queued = options.queued;
        std::size_t const history = options.server.resend_history;
        if (queued == 0 or queued > MAX_BUFFERS or history > MAX_BUFFERS or queued + history + 1 > MAX_BUFFERS)
        {
            return std::unexpected(Error{Errc::out_of_range, "queued + resend_history + 1"});
        }
        if (options.server.max_packet_size < gvsp::MIN_PACKET_SIZE)
        {
            return std::unexpected(Error{Errc::out_of_range, "max_packet_size"});
        }
        auto xml = source.device.xml();
        if (not xml)
        {
            return std::unexpected(Error{xml.error(), "XML"});
        }
        auto payload = payload_size(source.features);
        if (not payload)
        {
            return std::unexpected(Error{payload.error(), "PayloadSize"});
        }
        bool const extended = offers_jpeg(source.features);
        auto served = serve_xml(*xml, XML_ADDRESS, options.server.max_packet_size, extended);
        if (not served)
        {
            return std::unexpected(Error{Errc::invalid_xml, std::move(served.error())});
        }
        auto start = start_register(*xml, source.device);
        if (not start)
        {
            return std::unexpected(start.error());
        }

        options.server.first_url = served->url;
        options.server.second_url.clear();
        options.server.extended_ids_only = extended;
        auto bridge = std::make_unique<SourceBridge>(std::move(source), queued + history + 1, *payload, std::move(served->xml), *start);
        auto opened = bridge->open_server(options.server);
        if (not opened)
        {
            return std::unexpected(Error{opened.error(), "server"});
        }
        opened = bridge->open_stream();
        if (not opened)
        {
            return std::unexpected(Error{opened.error(), "source stream"});
        }
        return bridge;
    }

    Readiness readiness(Bridge const& bridge)
    {
        return bridge.current_readiness();
    }
}
