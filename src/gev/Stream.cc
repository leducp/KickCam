#include <array>
#include <cassert>
#include <cstdint>
#include <tuple>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/bytes.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Stream.h"
#include "gev/Bootstrap.h"
#include "gev/Gvcp.h"
#include "gev/Socket.h"

namespace kickcam::gev
{
    namespace
    {
        // Every IPv4 path carries 576-byte datagrams.
        constexpr uint16_t MIN_PACKET_SIZE = 576;
        constexpr uint16_t IP_UDP_HEADERS = 28;

        class StreamChannel final : public Stream
        {
        public:
            StreamChannel(Device& device, Socket socket)
                : device_{device}
                , socket_{std::move(socket)}
            {
            }

            ~StreamChannel() override
            {
                if (open_)
                {
                    std::ignore = close();
                }
            }

            std::expected<void, std::error_code> configure(StreamOptions const& options)
            {
                // Port 0 first: the channel takes no new destination while open [R-561ca].
                auto done = write32(bootstrap::SCP, 0);
                if (done and options.packet_size != 0)
                {
                    done = write32(bootstrap::SCPS, bootstrap::SCPS_DO_NOT_FRAGMENT | options.packet_size);
                }
                if (done)
                {
                    done = write32(bootstrap::SCDA, load<std::endian::big, uint32_t>(device_.local_address().bytes.data()));
                }
                if (done)
                {
                    done = write32(bootstrap::SCP, socket_.port());
                }
                if (not done)
                {
                    return done;
                }
                open_ = true;
                return open_firewall();
            }

            std::expected<uint16_t, std::error_code> negotiate_packet_size(uint16_t max) override
            {
                std::vector<uint8_t> buffer(UINT16_MAX);
                uint16_t best = 0;
                uint32_t low = MIN_PACKET_SIZE;
                uint32_t high = max;
                while (low <= high)
                {
                    uint32_t const size = (low + high) / 2 / 4 * 4;
                    auto reached = test_packet(static_cast<uint16_t>(size), buffer);
                    if (not reached)
                    {
                        return std::unexpected(reached.error());
                    }
                    if (*reached != 0)
                    {
                        best = *reached;
                        low = size + 4;
                    }
                    else
                    {
                        high = size - 4;
                    }
                }
                if (best == 0)
                {
                    return make_unexpected(Errc::timeout);
                }
                auto kept = write32(bootstrap::SCPS, bootstrap::SCPS_DO_NOT_FRAGMENT | best);
                if (not kept)
                {
                    return std::unexpected(kept.error());
                }
                return best;
            }

            std::expected<void, std::error_code> close() override
            {
                open_ = false;
                return write32(bootstrap::SCP, 0);
            }

        private:
            std::expected<uint32_t, std::error_code> read32(uint32_t address)
            {
                std::array<uint8_t, 4> bytes{};
                auto done = device_.read(address, bytes);
                if (not done)
                {
                    return std::unexpected(done.error());
                }
                return load<std::endian::big, uint32_t>(bytes.data());
            }

            std::expected<void, std::error_code> write32(uint32_t address, uint32_t value)
            {
                std::array<uint8_t, 4> bytes{};
                store<std::endian::big, uint32_t>(bytes.data(), value);
                return device_.write(address, bytes);
            }

            // A packet from the host to the device's stream source port lets the device's packets through a
            // stateful firewall (GigE Vision 11.11). Devices without SCSP need none.
            std::expected<void, std::error_code> open_firewall()
            {
                auto capability = read32(bootstrap::STREAMING_CAPABILITY);
                if (not capability or (*capability & bootstrap::STREAMING_SCSP) == 0)
                {
                    return {};
                }
                auto source = read32(bootstrap::SCSP);
                if (not source)
                {
                    return std::unexpected(source.error());
                }
                uint16_t const port = static_cast<uint16_t>(*source & 0xFFFF);
                if (port == 0)
                {
                    return {};
                }
                std::array<uint8_t, 4> const knock{};
                Endpoint const& device = device_.endpoint();
                return socket_.send({device.address, port, device.interface_index}, knock);
            }

            // Returns the size the device sent at, or 0 when its test packet did not arrive.
            std::expected<uint16_t, std::error_code> test_packet(uint16_t size, std::span<uint8_t> buffer)
            {
                auto set = write32(bootstrap::SCPS, bootstrap::SCPS_DO_NOT_FRAGMENT | size);
                if (not set)
                {
                    return std::unexpected(set.error());
                }
                // The device rounds the size to what it supports.
                auto rounded = read32(bootstrap::SCPS);
                if (not rounded)
                {
                    return std::unexpected(rounded.error());
                }
                uint16_t const actual = static_cast<uint16_t>(*rounded & bootstrap::SCPS_SIZE);
                auto fired = write32(bootstrap::SCPS, bootstrap::SCPS_FIRE_TEST_PACKET | bootstrap::SCPS_DO_NOT_FRAGMENT | actual);
                if (not fired)
                {
                    return std::unexpected(fired.error());
                }
                // A test packet of an earlier size may still arrive: only one of this size counts.
                auto const deadline = steady_clock::now() + 30ms;
                while (true)
                {
                    auto received = socket_.receive(buffer, deadline);
                    if (not received)
                    {
                        if (received.error() == Errc::timeout)
                        {
                            return uint16_t{0};
                        }
                        return std::unexpected(received.error());
                    }
                    if (received->size + IP_UDP_HEADERS == actual)
                    {
                        return actual;
                    }
                }
            }

            Device& device_;
            Socket socket_;
            bool open_{false};
        };
    }

    std::expected<std::unique_ptr<Stream>, std::error_code> Stream::open(Device& device, StreamOptions options)
    {
        assert(device.has_control());
        auto socket = Socket::open(0);
        if (not socket)
        {
            return std::unexpected(socket.error());
        }
        auto sized = socket->set_receive_buffer(options.receive_buffer);
        if (not sized)
        {
            return std::unexpected(sized.error());
        }
        auto stream = std::make_unique<StreamChannel>(device, std::move(*socket));
        auto configured = stream->configure(options);
        if (not configured)
        {
            return std::unexpected(configured.error());
        }
        return stream;
    }
}
