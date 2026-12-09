#include <poll.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cerrno>
#include <optional>

#include "System.h"
#include "kickcam/Error.h"
#include "kickcam/bytes.h"
#include "kickcam/gev/Server.h"
#include "gev/Bootstrap.h"
#include "gev/Gvcp.h"
#include "gev/Gvsp.h"
#include "gev/Socket.h"
#include "gev/Transmitter.h"

namespace kickcam::gev
{
    namespace
    {
        using namespace gvcp::status;

        constexpr uint32_t VERSION_2_2 = 0x00020002;
        constexpr uint32_t DEFAULT_HEARTBEAT_TIMEOUT = 3000;
        constexpr uint32_t MIN_HEARTBEAT_TIMEOUT = 500;
        constexpr uint32_t TICK_FREQUENCY = 1'000'000'000;
        constexpr int COMMANDS_PAST_DEADLINE = 8;

        class ControlServer final : public Server
        {
        public:
            ControlServer(Socket socket, std::optional<Socket> listener, Socket stream_socket, ServerOptions const& options, genapi::Port& device_space)
                : socket_{std::move(socket)}
                , listener_{std::move(listener)}
                , descriptors_{{{socket_.descriptor(), POLLIN, 0}, {-1, POLLIN, 0}}}
                , endpoint_{options.identity.control.address, socket_.port(), options.identity.control.interface_index}
                , device_space_{device_space}
                , max_packet_size_{options.max_packet_size}
                , transmitter_{std::move(stream_socket), bootstrap_, endpoint_.interface_index, options.max_packet_size, options.resend_history,
                               options.pace_rate}
            {
                if (listener_)
                {
                    descriptors_[1].fd = listener_->descriptor();
                }
                using namespace bootstrap;
                Discovered const& identity = options.identity;
                auto const& ip = identity.control.address.bytes;
                MacAddress mac = identity.mac;
                if (mac == MacAddress{})
                {
                    mac = {{0x02, 0x00, ip[0], ip[1], ip[2], ip[3]}};
                }
                store32(VERSION, VERSION_2_2);
                store32(DEVICE_MODE, DEVICE_MODE_BIG_ENDIAN | DEVICE_MODE_UTF8);
                std::ranges::copy(std::span{mac.bytes}.first(2), bootstrap_.begin() + MAC_HIGH + 2);
                std::ranges::copy(std::span{mac.bytes}.subspan(2), bootstrap_.begin() + MAC_LOW);
                // The address is the host's static configuration, which FORCEIP does not change.
                store32(INTERFACE_CAPABILITY, INTERFACE_PERSISTENT_IP | INTERFACE_DHCP | INTERFACE_LLA);
                store32(INTERFACE_CONFIGURATION, INTERFACE_PERSISTENT_IP | INTERFACE_LLA);
                std::ranges::copy(ip, bootstrap_.begin() + CURRENT_IP);
                std::ranges::copy(identity.netmask.bytes, bootstrap_.begin() + CURRENT_NETMASK);
                std::ranges::copy(identity.gateway.bytes, bootstrap_.begin() + CURRENT_GATEWAY);
                std::ranges::copy(ip, bootstrap_.begin() + PERSISTENT_IP);
                std::ranges::copy(identity.netmask.bytes, bootstrap_.begin() + PERSISTENT_NETMASK);
                std::ranges::copy(identity.gateway.bytes, bootstrap_.begin() + PERSISTENT_GATEWAY);
                store_text(MANUFACTURER_NAME, NAME_SIZE, identity.info.vendor);
                store_text(MODEL_NAME, NAME_SIZE, identity.info.model);
                store_text(DEVICE_VERSION, DEVICE_VERSION_SIZE, identity.info.version);
                store_text(SERIAL_NUMBER, SERIAL_NUMBER_SIZE, identity.info.serial);
                store_text(USER_DEFINED_NAME, USER_DEFINED_NAME_SIZE, identity.info.user_name);
                store_text(FIRST_URL, URL_SIZE, options.first_url);
                store_text(SECOND_URL, URL_SIZE, options.second_url);
                store32(NUMBER_OF_INTERFACES, 1);
                store32(NUMBER_OF_STREAM_CHANNELS, 1);
                store32(NUMBER_OF_ACTIVE_LINKS, 1);
                if (options.extended_ids_only)
                {
                    required_streaming_ = STREAMING_EXTENDED_IDS;
                    store32(STREAMING_CAPABILITY, STREAMING_SCSP);
                }
                else
                {
                    store32(STREAMING_CAPABILITY, STREAMING_SCSP | STREAMING_LEGACY_IDS);
                }
                store32(STREAMING_CONFIGURATION, required_streaming_);
                store32(GVCP_CAPABILITY, CAPABILITY_USER_DEFINED_NAME
                                         | CAPABILITY_SERIAL_NUMBER
                                         | CAPABILITY_HEARTBEAT_DISABLE
                                         | CAPABILITY_ALWAYS_SET
                                         | CAPABILITY_PACKETRESEND
                                         | CAPABILITY_CONCATENATION);
                store32(HEARTBEAT_TIMEOUT, DEFAULT_HEARTBEAT_TIMEOUT);
                store32(TIMESTAMP_TICK_FREQUENCY_LOW, TICK_FREQUENCY);
                store32(PENDING_TIMEOUT, static_cast<uint32_t>(options.pending_timeout.count()));
                store32(SCPS, max_packet_size_);
                store32(SCSP, transmitter_.port());
            }

            result<void> poll(steady_clock::time_point deadline) override
            {
                for (int past_deadline = 0; past_deadline < COMMANDS_PAST_DEADLINE;)
                {
                    auto request = receive(deadline);
                    if (not request)
                    {
                        if (request.error() == Errc::timeout)
                        {
                            return {};
                        }
                        return std::unexpected(request.error());
                    }
                    Answer const answered = answer(*request);
                    if (not answered.datagram.empty())
                    {
                        std::ignore = reply(answered.to, answered.datagram);
                    }
                    if (steady_clock::now() >= deadline)
                    {
                        ++past_deadline;
                    }
                }
                return {};
            }

            result<Request> receive(steady_clock::time_point deadline) override
            {
                drop_released_control();
                std::array<Socket*, 2> sockets{&socket_, nullptr};
                std::array<pollfd, 2> waiting = descriptors_;
                if (listener_)
                {
                    sockets[1] = &*listener_;
                }
                while (true)
                {
                    int const ready = ::poll(waiting.data(), waiting.size(), poll_timeout(std::min(deadline, control_expiry())));
                    if (ready < 0)
                    {
                        if (errno == EINTR)
                        {
                            continue;
                        }
                        return last_error();
                    }
                    // A queued command may be the heartbeat that keeps control alive.
                    if (ready == 0)
                    {
                        if (steady_clock::now() > control_expiry())
                        {
                            close_control();
                        }
                        if (steady_clock::now() >= deadline)
                        {
                            return make_unexpected(Errc::timeout);
                        }
                        continue;
                    }
                    for (std::size_t i = 0; i < sockets.size(); ++i)
                    {
                        if (waiting[i].revents == 0)
                        {
                            continue;
                        }
                        auto received = sockets[i]->receive(request_, steady_clock::time_point{});
                        if (not received)
                        {
                            if (received.error() == Errc::timeout)
                            {
                                continue;
                            }
                            return std::unexpected(received.error());
                        }
                        auto const datagram = std::span{request_}.first(received->size);
                        auto const command = gvcp::decode_command(datagram);
                        // Anything else is not GVCP and gets no answer [R-131c].
                        bool wanted = command and (endpoint_.interface_index == 0 or received->from.interface_index == endpoint_.interface_index);
                        if (sockets[i] != &socket_)
                        {
                            wanted = wanted and command->command == gvcp::Command::discovery and is_broadcast(received->to);
                        }
                        if (wanted)
                        {
                            return Request{datagram, received->from, received->to};
                        }
                    }
                    if (steady_clock::now() >= deadline)
                    {
                        return make_unexpected(Errc::timeout);
                    }
                }
            }

            Answer answer(Request const& request) override
            {
                auto const decoded = gvcp::decode_command(request.datagram);
                assert(decoded);
                gvcp::Cmd const& cmd = *decoded;
                auto const acknowledge = gvcp::ack_of(cmd.command);
                // Linux refuses to send to UDP port 0, which a datagram may still come from.
                bool const wanted = (cmd.flags & gvcp::ACK_REQUIRED) != 0 and request.from.port != 0;
                Endpoint const sender{request.from.address, request.from.port, 0};
                Answer none{{}, request.from};

                // Discovery also works under exclusive control and bypasses heartbeat and retry tracking.
                if (cmd.command == gvcp::Command::discovery)
                {
                    if (not wanted)
                    {
                        return none;
                    }
                    Endpoint to = request.from;
                    uint32_t const sender_ip = load<std::endian::big, uint32_t>(request.from.address.bytes.data());
                    bool const other_subnet = ((sender_ip ^ load32(bootstrap::CURRENT_IP)) & load32(bootstrap::CURRENT_NETMASK)) != 0;
                    if ((cmd.flags & gvcp::BROADCAST_ACK) != 0 and other_subnet)
                    {
                        to.address = BROADCAST;
                    }
                    return {gvcp::encode_ack(answer_, SUCCESS, acknowledge, cmd.id, std::span{bootstrap_}.first(bootstrap::DISCOVERY_SIZE)), to};
                }
                // FORCEIP is broadcast to every device and must stay unanswered unless it names this one [R-149cd].
                if (cmd.command == gvcp::Command::force_ip)
                {
                    return none;
                }
                // Serve PACKETRESEND for any application [CR-199cd], without an ACK [CR-198ca].
                if (cmd.command == gvcp::Command::packet_resend)
                {
                    auto const resend = gvcp::decode_resend(cmd);
                    if (resend)
                    {
                        transmitter_.resend(*resend);
                    }
                    return none;
                }

                drop_released_control();
                if (is_primary(sender))
                {
                    last_seen_ = steady_clock::now();
                }
                if (cmd.id == last_id_ and sender == last_sender_)
                {
                    if (not wanted)
                    {
                        return none;
                    }
                    return {std::span{last_answer_}.first(last_size_), request.from};
                }

                std::size_t size = 0;
                uint16_t status = INVALID_HEADER;
                if (cmd.payload.size() == cmd.length)
                {
                    status = execute(cmd.command, cmd.payload, sender, size);
                }
                auto const ack = gvcp::encode_ack(answer_, status, acknowledge, cmd.id, std::span{payload_}.first(size));

                // Request ids are tracked for the primary application only, or for anyone while there is none.
                if (not primary_ or is_primary(sender))
                {
                    std::ranges::copy(ack, last_answer_.begin());
                    last_size_ = ack.size();
                    last_id_ = cmd.id;
                    last_sender_ = sender;
                }
                if (not wanted)
                {
                    return none;
                }
                return {ack, request.from};
            }

            result<void> reply(Endpoint const& to, std::span<uint8_t const> datagram) override
            {
                return socket_.send(to, datagram);
            }

            bool channel_open() const override
            {
                return (load32(bootstrap::SCP) & bootstrap::SCP_HOST_PORT) != 0;
            }

            Sender& sender() override
            {
                return transmitter_;
            }

            uint64_t control_closures() const override
            {
                return control_closures_;
            }

            std::span<uint8_t> bootstrap() override
            {
                return bootstrap_;
            }

            Endpoint endpoint() const override
            {
                return endpoint_;
            }

        private:
            Readiness current_readiness() const override
            {
                if (control_released())
                {
                    return {descriptors_, steady_clock::time_point::min()};
                }
                return {descriptors_, control_expiry()};
            }

            uint32_t load32(uint32_t address) const
            {
                return load<std::endian::big, uint32_t>(&bootstrap_[address]);
            }

            void store32(uint32_t address, uint32_t value)
            {
                store<std::endian::big, uint32_t>(&bootstrap_[address], value);
            }

            // A full-width GVCP string needs no terminator [R-418cd].
            void store_text(uint32_t address, uint32_t size, std::string_view text)
            {
                std::ranges::copy(text.substr(0, size), bootstrap_.begin() + address);
            }

            bool is_primary(Endpoint const& sender) const
            {
                return primary_ == sender;
            }

            bool is_broadcast(Ipv4 address) const
            {
                uint32_t const subnet = load32(bootstrap::CURRENT_IP) | ~load32(bootstrap::CURRENT_NETMASK);
                return address == BROADCAST or load<std::endian::big, uint32_t>(address.bytes.data()) == subnet;
            }

            steady_clock::time_point control_expiry() const
            {
                bool const disabled = (load32(bootstrap::GVCP_CONFIGURATION) & bootstrap::CONFIGURATION_HEARTBEAT_DISABLE) != 0;
                if (not primary_ or disabled)
                {
                    return steady_clock::time_point::max();
                }
                return last_seen_ + milliseconds{load32(bootstrap::HEARTBEAT_TIMEOUT)};
            }

            bool control_released() const
            {
                return primary_ and (load32(bootstrap::CCP) & (bootstrap::CCP_EXCLUSIVE | bootstrap::CCP_CONTROL)) == 0;
            }

            void drop_released_control()
            {
                if (control_released())
                {
                    close_control();
                }
            }

            void close_control()
            {
                if (primary_)
                {
                    ++control_closures_;
                }
                primary_.reset();
                store32(bootstrap::CCP, 0);
                store32(bootstrap::GVCP_CONFIGURATION, load32(bootstrap::GVCP_CONFIGURATION) & ~bootstrap::CONFIGURATION_HEARTBEAT_DISABLE);
                store32(bootstrap::SCCFG, 0);
                // A bi-mode transmitter returns to its factory id mode [CR-569s].
                store32(bootstrap::STREAMING_CONFIGURATION, required_streaming_);
                close_channel();
            }

            void close_channel()
            {
                store32(bootstrap::SCP, 0);
                transmitter_.forget();
            }

            uint16_t execute(gvcp::Command command, std::span<uint8_t const> payload, Endpoint const& sender, std::size_t& size)
            {
                bool const excluded = primary_ and not is_primary(sender) and (load32(bootstrap::CCP) & bootstrap::CCP_EXCLUSIVE) != 0;
                switch (command)
                {
                    case gvcp::Command::read_reg:
                    {
                        if (payload.empty() or payload.size() % 4 != 0)
                        {
                            return INVALID_HEADER;
                        }
                        if (excluded)
                        {
                            return ACCESS_DENIED;
                        }
                        // Stops at the first error; the length tells how many registers were read [CR-160cd].
                        for (; size < payload.size(); size += 4)
                        {
                            uint16_t const status = read(load<std::endian::big, uint32_t>(&payload[size]), std::span{payload_}.subspan(size, 4));
                            if (status != SUCCESS)
                            {
                                return status;
                            }
                        }
                        return SUCCESS;
                    }
                    case gvcp::Command::write_reg:
                    {
                        if (payload.empty() or payload.size() % 8 != 0)
                        {
                            return INVALID_HEADER;
                        }
                        if (excluded)
                        {
                            return ACCESS_DENIED;
                        }
                        std::size_t index = 0;
                        for (; index < payload.size() / 8; ++index)
                        {
                            std::size_t written = 0;
                            uint16_t const status = write(load<std::endian::big, uint32_t>(&payload[index * 8]), payload.subspan(index * 8 + 4, 4), sender, written);
                            if (status != SUCCESS)
                            {
                                return acknowledge_write(status, index, size);
                            }
                        }
                        return acknowledge_write(SUCCESS, index, size);
                    }
                    case gvcp::Command::read_mem:
                    {
                        if (payload.size() != 8)
                        {
                            return INVALID_HEADER;
                        }
                        if (excluded)
                        {
                            return ACCESS_DENIED;
                        }
                        uint32_t const address = load<std::endian::big, uint32_t>(&payload[0]);
                        uint16_t const count = load<std::endian::big, uint16_t>(&payload[6]);
                        if (count == 0 or count > gvcp::MAX_MEMORY_BLOCK)
                        {
                            return INVALID_PARAMETER;
                        }
                        // All or nothing [R-184cd].
                        uint16_t const status = read(address, std::span{payload_}.subspan(4, count));
                        if (status != SUCCESS)
                        {
                            return status;
                        }
                        store<std::endian::big, uint32_t>(payload_.data(), address);
                        size = 4 + count;
                        return SUCCESS;
                    }
                    case gvcp::Command::write_mem:
                    {
                        if (payload.size() < 4)
                        {
                            return INVALID_HEADER;
                        }
                        if (excluded)
                        {
                            return ACCESS_DENIED;
                        }
                        auto const data = payload.subspan(4);
                        if (data.empty() or data.size() > gvcp::MAX_MEMORY_BLOCK)
                        {
                            return INVALID_PARAMETER;
                        }
                        std::size_t written = 0;
                        uint16_t const status = write(load<std::endian::big, uint32_t>(&payload[0]), data, sender, written);
                        return acknowledge_write(status, written, size);
                    }
                    default:
                    {
                        return NOT_IMPLEMENTED;
                    }
                }
            }

            // Write replies give the count or failing index. ACCESS_DENIED has no payload [R-138cd].
            uint16_t acknowledge_write(uint16_t status, std::size_t index, std::size_t& size)
            {
                if (status != ACCESS_DENIED)
                {
                    store<std::endian::big, uint32_t>(payload_.data(), static_cast<uint32_t>(index));
                    size = 4;
                }
                return status;
            }

            uint16_t read(uint32_t address, std::span<uint8_t> data)
            {
                if (address % 4 != 0 or data.size() % 4 != 0)
                {
                    return BAD_ALIGNMENT;
                }
                if (uint64_t{address} + data.size() > gvcp::ADDRESS_SPACE)
                {
                    return INVALID_ADDRESS;
                }
                std::size_t local = 0;
                if (address < bootstrap::MANUFACTURER_SPACE)
                {
                    local = std::min<std::size_t>(data.size(), bootstrap::MANUFACTURER_SPACE - address);
                    std::ranges::copy(std::span{bootstrap_}.subspan(address, local), data.begin());
                }
                if (local < data.size())
                {
                    auto done = device_space_.read(address + local, data.subspan(local));
                    if (not done)
                    {
                        return gvcp::status_of(done.error().code);
                    }
                }
                return SUCCESS;
            }

            uint16_t write(uint32_t address, std::span<uint8_t const> data, Endpoint const& sender, std::size_t& written)
            {
                if (address % 4 != 0 or data.size() % 4 != 0)
                {
                    return BAD_ALIGNMENT;
                }
                if (uint64_t{address} + data.size() > gvcp::ADDRESS_SPACE)
                {
                    return INVALID_ADDRESS;
                }
                for (; written < data.size() and address + written < bootstrap::MANUFACTURER_SPACE; written += 4)
                {
                    uint16_t const status = write_bootstrap(static_cast<uint32_t>(address + written), load<std::endian::big, uint32_t>(&data[written]), sender);
                    if (status != SUCCESS)
                    {
                        return status;
                    }
                }
                if (written < data.size())
                {
                    if (not is_primary(sender))
                    {
                        return ACCESS_DENIED;
                    }
                    auto done = device_space_.write(address + written, data.subspan(written));
                    if (not done)
                    {
                        return gvcp::status_of(done.error().code);
                    }
                    written = data.size();
                }
                return SUCCESS;
            }

            uint16_t write_bootstrap(uint32_t address, uint32_t value, Endpoint const& sender)
            {
                using namespace bootstrap;
                // Any application may open control while nobody holds it [R-172cd].
                if (address == CCP)
                {
                    if (primary_ and not is_primary(sender))
                    {
                        return ACCESS_DENIED;
                    }
                    uint32_t const privilege = value & (CCP_EXCLUSIVE | CCP_CONTROL);
                    if (privilege == 0)
                    {
                        close_control();
                        return SUCCESS;
                    }
                    primary_ = sender;
                    last_seen_ = steady_clock::now();
                    store32(CCP, privilege);
                    return SUCCESS;
                }
                if (not is_primary(sender))
                {
                    return ACCESS_DENIED;
                }
                if (address >= USER_DEFINED_NAME and address < USER_DEFINED_NAME + USER_DEFINED_NAME_SIZE)
                {
                    store32(address, value);
                    return SUCCESS;
                }
                switch (address)
                {
                    case HEARTBEAT_TIMEOUT:
                    {
                        store32(address, std::max(value, MIN_HEARTBEAT_TIMEOUT));
                        return SUCCESS;
                    }
                    case TIMESTAMP_CONTROL:
                    {
                        // Frames and timestamps share the steady clock, which cannot be reset.
                        if ((value & TIMESTAMP_LATCH) != 0)
                        {
                            auto const now = static_cast<uint64_t>(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
                            store32(TIMESTAMP_VALUE_HIGH, static_cast<uint32_t>(now >> 32));
                            store32(TIMESTAMP_VALUE_LOW, static_cast<uint32_t>(now));
                        }
                        return SUCCESS;
                    }
                    case GVCP_CONFIGURATION:
                    {
                        store32(address, value & CONFIGURATION_HEARTBEAT_DISABLE);
                        return SUCCESS;
                    }
                    case STREAMING_CONFIGURATION:
                    {
                        if (channel_open())
                        {
                            return BUSY;
                        }
                        store32(address, (value & STREAMING_EXTENDED_IDS) | required_streaming_);
                        return SUCCESS;
                    }
                    case SCP:
                    {
                        uint32_t const port = value & SCP_HOST_PORT;
                        if (port == 0)
                        {
                            close_channel();
                            return SUCCESS;
                        }
                        // A new destination needs the channel closed first [R-586cd].
                        if (channel_open())
                        {
                            return BUSY;
                        }
                        store32(address, port);
                        transmitter_.open();
                        return SUCCESS;
                    }
                    case SCPS:
                    {
                        // Out of range, the size is clamped and no test packet fires [R-562st].
                        uint32_t const size = value & SCPS_SIZE;
                        uint32_t const kept = std::clamp<uint32_t>(size, gvsp::MIN_PACKET_SIZE, max_packet_size_);
                        store32(address, (value & SCPS_DO_NOT_FRAGMENT) | kept);
                        if ((value & SCPS_FIRE_TEST_PACKET) != 0 and size == kept and channel_open())
                        {
                            transmitter_.send_test_packet(static_cast<uint16_t>(kept));
                        }
                        return SUCCESS;
                    }
                    case SCDA:
                    case SCCFG:
                    {
                        // Fixed while the channel is open [R-588cd, R-590cd].
                        if (channel_open())
                        {
                            return BUSY;
                        }
                        store32(address, value);
                        return SUCCESS;
                    }
                    case SCPD:
                    {
                        store32(address, value);
                        return SUCCESS;
                    }
                    default:
                    {
                        return WRITE_PROTECT;
                    }
                }
            }

            Socket socket_;
            std::optional<Socket> listener_; // broadcast DISCOVERY, when socket_ is bound to one address
            std::array<pollfd, 2> descriptors_; // socket_, then listener_ or -1
            Endpoint endpoint_;
            genapi::Port& device_space_;
            uint32_t max_packet_size_;
            std::array<uint8_t, bootstrap::MANUFACTURER_SPACE> bootstrap_{};
            Transmitter transmitter_;
            std::optional<Endpoint> primary_;
            steady_clock::time_point last_seen_;
            uint64_t control_closures_{0};
            uint32_t required_streaming_{0};
            gvcp::Packet request_;
            gvcp::Packet answer_;
            std::array<uint8_t, gvcp::MAX_PACKET - gvcp::HEADER_SIZE> payload_;

            // The last answer, sent again to a retransmission of its command [R-051cd].
            gvcp::Packet last_answer_;
            std::size_t last_size_{0};
            uint16_t last_id_{0}; // never a valid request id
            Endpoint last_sender_;
        };
    }

    Readiness readiness(Server const& server)
    {
        return server.current_readiness();
    }

    result<std::unique_ptr<Server>> Server::open(ServerOptions options, genapi::Port& device_space)
    {
        assert(options.max_packet_size >= gvsp::MIN_PACKET_SIZE);
        Ipv4 const address = options.identity.control.address;
        Socket::Sharing sharing = Socket::Sharing::exclusive;
        if (address != Ipv4{})
        {
            sharing = Socket::Sharing::shared;
        }
        // A socket bound to one address gets no broadcast. The listener on every address binds first: a port free on
        // one address can be taken on another.
        std::optional<Socket> listener;
        uint16_t port = options.identity.control.port;
        if (address != Ipv4{})
        {
            auto opened = Socket::open(port, {}, Socket::Sharing::shared);
            if (not opened)
            {
                return std::unexpected(opened.error());
            }
            port = opened->port();
            listener = std::move(*opened);
        }
        auto socket = Socket::open(port, address, sharing);
        if (not socket)
        {
            return std::unexpected(socket.error());
        }
        auto stream_socket = Socket::open(0, address);
        if (not stream_socket)
        {
            return std::unexpected(stream_socket.error());
        }
        auto prioritized = stream_socket->set_priority(options.priority, options.dscp);
        if (not prioritized)
        {
            return std::unexpected(prioritized.error());
        }
        return std::make_unique<ControlServer>(std::move(*socket), std::move(listener), std::move(*stream_socket), options, device_space);
    }
}
