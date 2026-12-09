#include <algorithm>
#include <array>
#include <tuple>
#include <vector>

#include "GencpStatus.h"
#include "kickcam/Error.h"
#include "kickcam/Xml.h"
#include "ChunkedReads.h"
#include "kickcam/bytes.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Device.h"
#include "gev/Bootstrap.h"
#include "gev/Gvcp.h"
#include "gev/Register32.h"
#include "gev/Socket.h"

namespace kickcam::gev
{
    namespace
    {
        // Aligned, and within one READMEM even when the XML ends unaligned.
        constexpr std::size_t XML_CHUNK = 512;

        result<uint32_t> device_address(uint64_t address, std::size_t size)
        {
            if (address >= gvcp::ADDRESS_SPACE or size > gvcp::ADDRESS_SPACE - address)
            {
                return make_unexpected(Errc::invalid_address);
            }
            return static_cast<uint32_t>(address);
        }

        class ControlChannel final : public Device
        {
        public:
            ControlChannel(Socket socket, Endpoint endpoint, ControlOptions options)
                : socket_{std::move(socket)}
                , endpoint_{endpoint}
                , options_{options}
            {
            }

            void set_schema_version(genapi::SchemaVersion version) override
            {
                legacy_registers_ = version < genapi::SchemaVersion{1, 1, 0};
            }

            ~ControlChannel() override
            {
                if (controlling_)
                {
                    std::ignore = release_control();
                }
            }

            result<void> take_control(bool exclusive) override
            {
                auto period = read_heartbeat_period();
                if (not period)
                {
                    return period;
                }
                // Mandatory only since GigE Vision 2.0 [R-472cd].
                auto pending = read_optional32(*this, bootstrap::PENDING_TIMEOUT);
                if (not pending)
                {
                    return std::unexpected(pending.error());
                }
                pending_timeout_ = milliseconds{*pending};
                uint32_t privilege = bootstrap::CCP_CONTROL;
                if (exclusive)
                {
                    privilege = bootstrap::CCP_EXCLUSIVE;
                }
                auto taken = write_reg(bootstrap::CCP, privilege);
                if (not taken)
                {
                    return taken;
                }
                controlling_ = true;
                return {};
            }

            result<void> release_control() override
            {
                auto released = write_reg(bootstrap::CCP, 0);
                if (released or released.error() == Errc::access_denied)
                {
                    controlling_ = false;
                }
                return released;
            }

            void abandon() override
            {
                controlling_ = false;
            }

            // Any answered command resets the heartbeat timer. Read CCP only after an idle interval.
            result<void> heartbeat() override
            {
                if (not controlling_)
                {
                    return make_unexpected(Errc::access_denied);
                }
                if (steady_clock::now() < heartbeat_due())
                {
                    return {};
                }
                auto privilege = read_reg(bootstrap::CCP, 0ms);
                if (not privilege)
                {
                    if (privilege.error() == Errc::access_denied)
                    {
                        controlling_ = false;
                    }
                    return std::unexpected(privilege.error());
                }
                if ((*privilege & (bootstrap::CCP_CONTROL | bootstrap::CCP_EXCLUSIVE)) == 0)
                {
                    controlling_ = false;
                    return make_unexpected(Errc::access_denied);
                }
                return {};
            }

            bool has_control() const override
            {
                return controlling_;
            }

            Endpoint const& endpoint() const override
            {
                return endpoint_;
            }

            Ipv4 local_address() const override
            {
                return local_address_;
            }

            result<std::string> xml() override
            {
                xml_reads_.rerun();
                auto xml = [this]() -> result<std::string>
                {
                    auto first = xml_at(bootstrap::FIRST_URL);
                    if (first or first.error() == Errc::again)
                    {
                        return first;
                    }
                    auto second = xml_at(bootstrap::SECOND_URL);
                    if (second or second.error() == Errc::again)
                    {
                        return second;
                    }
                    return first;
                }();
                if (xml or xml.error() != Errc::again)
                {
                    xml_reads_.clear();
                }
                return xml;
            }

            result<void> read(uint64_t address, std::span<uint8_t> data) override
            {
                if (address % 4 != 0 or data.size() % 4 != 0)
                {
                    uint64_t const first = address - address % 4;
                    std::vector<uint8_t> aligned((address - first + data.size() + 3) / 4 * 4);
                    auto done = read(first, aligned);
                    if (not done)
                    {
                        return done;
                    }
                    std::ranges::copy(std::span{aligned}.subspan(address - first, data.size()), data.begin());
                    return {};
                }
                auto start = device_address(address, data.size());
                if (not start)
                {
                    return std::unexpected(start.error());
                }
                if (takes_register_commands(*start, data.size()))
                {
                    auto value = read_reg(*start);
                    if (not value)
                    {
                        return std::unexpected(value.error());
                    }
                    store<std::endian::big, uint32_t>(data.data(), *value);
                    return {};
                }
                for (std::size_t offset = 0; offset < data.size(); offset += gvcp::MAX_MEMORY_BLOCK)
                {
                    auto done = read_mem(*start + static_cast<uint32_t>(offset), data.subspan(offset, std::min(gvcp::MAX_MEMORY_BLOCK, data.size() - offset)));
                    if (not done)
                    {
                        return done;
                    }
                }
                return {};
            }

            result<void> write(uint64_t address, std::span<uint8_t const> data) override
            {
                if (address % 4 != 0 or data.size() % 4 != 0)
                {
                    return make_unexpected(Errc::bad_alignment);
                }
                auto start = device_address(address, data.size());
                if (not start)
                {
                    return std::unexpected(start.error());
                }
                if (takes_register_commands(*start, data.size()))
                {
                    auto written = write_reg(*start, load<std::endian::big, uint32_t>(data.data()));
                    if (written and *start == bootstrap::HEARTBEAT_TIMEOUT)
                    {
                        return read_heartbeat_period();
                    }
                    return written;
                }
                // GigE Vision 1.x devices may lack WRITEMEM.
                std::size_t block = 4;
                if ((capabilities_ & bootstrap::CAPABILITY_WRITEMEM) != 0)
                {
                    block = gvcp::MAX_MEMORY_BLOCK;
                }
                for (std::size_t offset = 0; offset < data.size(); offset += block)
                {
                    auto chunk = data.subspan(offset, std::min(block, data.size() - offset));
                    uint32_t const at = *start + static_cast<uint32_t>(offset);
                    result<void> done;
                    if (block == 4)
                    {
                        done = write_reg(at, load<std::endian::big, uint32_t>(chunk.data()));
                    }
                    else
                    {
                        done = write_mem(at, chunk);
                    }
                    if (not done)
                    {
                        return done;
                    }
                }
                return {};
            }

            result<void> load_bootstrap()
            {
                auto mode = read_reg(bootstrap::DEVICE_MODE);
                if (not mode)
                {
                    return std::unexpected(mode.error());
                }
                // A clear bit marks little-endian GigE Vision 1.x bootstrap registers. Version 2.0 requires big-endian
                // [R-416cd].
                if ((*mode & bootstrap::DEVICE_MODE_BIG_ENDIAN) == 0)
                {
                    return make_unexpected(Errc::not_implemented);
                }
                auto capabilities = read_reg(bootstrap::GVCP_CAPABILITY);
                if (not capabilities)
                {
                    return std::unexpected(capabilities.error());
                }
                capabilities_ = *capabilities;
                return {};
            }

        private:
            Readiness current_readiness() const override
            {
                if (not controlling_)
                {
                    return {};
                }
                return {{}, heartbeat_due()};
            }

            steady_clock::time_point heartbeat_due() const
            {
                if (last_answer_ < previous_until_)
                {
                    return last_answer_ + std::min(heartbeat_period_, previous_period_);
                }
                return last_answer_ + heartbeat_period_;
            }

            // Use READREG/WRITEREG for bootstrap registers (GigE Vision 3.0, ch. 36) and schema 1.0 four-byte registers
            // (GenICam 2.0, appendix 3). Strings use READMEM.
            bool takes_register_commands(uint32_t address, std::size_t size) const
            {
                return size == 4 and (address < bootstrap::MANUFACTURER_SPACE or legacy_registers_);
            }

            // Read back: the device may adjust a written timeout.
            result<void> read_heartbeat_period()
            {
                auto timeout = read_reg(bootstrap::HEARTBEAT_TIMEOUT);
                if (not timeout)
                {
                    return std::unexpected(timeout.error());
                }
                milliseconds const period = milliseconds{*timeout} / 3;
                // A new timeout may take up to the previous one to apply [GigE Vision 2.2, 27.30].
                if (controlling_ and period > heartbeat_period_)
                {
                    previous_period_ = heartbeat_period_;
                    previous_until_ = last_answer_ + 3 * heartbeat_period_;
                }
                heartbeat_period_ = period;
                return {};
            }

            result<std::string> xml_at(uint32_t url_register)
            {
                std::array<uint8_t, bootstrap::URL_SIZE> url{};
                auto done = xml_reads_.read(url_register, url);
                if (not done)
                {
                    return std::unexpected(done.error());
                }
                auto const end = std::ranges::find(url, uint8_t{0});
                return read_xml(xml_reads_, std::string_view{reinterpret_cast<char const*>(url.data()), static_cast<std::size_t>(end - url.begin())});
            }

            // The reply borrows answer_ until the next command. Without PENDING_ACK the device may need its full
            // Pending Timeout.
            result<std::span<uint8_t const>> transact(gvcp::Command command, std::span<uint8_t const> payload, std::size_t min_answer, milliseconds patience)
            {
                id_ = gvcp::next_id(id_);
                auto const request = gvcp::encode(request_, gvcp::ACK_REQUIRED, command, id_, payload);
                auto const expected = gvcp::ack_of(command);

                auto const start = steady_clock::now();
                auto const give_up = start + options_.pending_limit;
                auto const patient_until = start + std::min(patience, options_.pending_limit);
                for (int attempt = 0; attempt <= options_.retries or steady_clock::now() < patient_until; ++attempt)
                {
                    auto sent = socket_.send(endpoint_, request);
                    if (not sent)
                    {
                        return std::unexpected(sent.error());
                    }
                    auto deadline = steady_clock::now() + options_.timeout;
                    while (true)
                    {
                        auto received = socket_.receive(answer_, deadline);
                        if (not received)
                        {
                            if (received.error() == Errc::timeout)
                            {
                                break;
                            }
                            return std::unexpected(received.error());
                        }
                        if (received->from.address != endpoint_.address or received->from.port != endpoint_.port)
                        {
                            continue;
                        }
                        auto ack = gvcp::decode(std::span{answer_}.first(received->size));
                        if (not ack or ack->id != id_)
                        {
                            continue;
                        }
                        last_answer_ = steady_clock::now();
                        local_address_ = received->to;
                        if (ack->answer == gvcp::Command::pending_ack)
                        {
                            // GVCP PENDING_ACK gives the remaining time in milliseconds [CR-215cd].
                            if (ack->payload.size() < 4)
                            {
                                return make_unexpected(Errc::protocol_error);
                            }
                            auto const announced = last_answer_ + milliseconds{load<std::endian::big, uint16_t>(&ack->payload[2])};
                            deadline = std::max(deadline, std::min(announced, give_up));
                            continue;
                        }
                        if (ack->status != 0)
                        {
                            return std::unexpected(gencp::status_error(ack->status));
                        }
                        if (ack->answer != expected or ack->payload.size() < min_answer)
                        {
                            return make_unexpected(Errc::protocol_error);
                        }
                        return ack->payload;
                    }
                }
                return make_unexpected(Errc::timeout);
            }

            result<uint32_t> read_reg(uint32_t address)
            {
                return read_reg(address, pending_timeout_);
            }

            result<uint32_t> read_reg(uint32_t address, milliseconds patience)
            {
                std::array<uint8_t, 4> payload;
                store<std::endian::big, uint32_t>(payload.data(), address);
                auto answer = transact(gvcp::Command::read_reg, payload, 4, patience);
                if (not answer)
                {
                    return std::unexpected(answer.error());
                }
                return load<std::endian::big, uint32_t>(answer->data());
            }

            result<void> write_reg(uint32_t address, uint32_t value)
            {
                std::array<uint8_t, 8> payload;
                store<std::endian::big, uint32_t>(&payload[0], address);
                store<std::endian::big, uint32_t>(&payload[4], value);
                auto answer = transact(gvcp::Command::write_reg, payload, 4, pending_timeout_);
                if (not answer)
                {
                    return std::unexpected(answer.error());
                }
                if (load<std::endian::big, uint16_t>(&(*answer)[2]) != 1)
                {
                    return make_unexpected(Errc::protocol_error);
                }
                return {};
            }

            result<void> read_mem(uint32_t address, std::span<uint8_t> data)
            {
                std::array<uint8_t, 8> payload{};
                store<std::endian::big, uint32_t>(&payload[0], address);
                store<std::endian::big, uint16_t>(&payload[6], static_cast<uint16_t>(data.size()));
                auto answer = transact(gvcp::Command::read_mem, payload, 4 + data.size(), pending_timeout_);
                if (not answer)
                {
                    return std::unexpected(answer.error());
                }
                if (load<std::endian::big, uint32_t>(answer->data()) != address)
                {
                    return make_unexpected(Errc::protocol_error);
                }
                std::ranges::copy(answer->subspan(4, data.size()), data.begin());
                return {};
            }

            result<void> write_mem(uint32_t address, std::span<uint8_t const> data)
            {
                std::array<uint8_t, 4 + gvcp::MAX_MEMORY_BLOCK> payload;
                store<std::endian::big, uint32_t>(&payload[0], address);
                std::ranges::copy(data, payload.begin() + 4);
                auto answer = transact(gvcp::Command::write_mem, std::span{payload}.first(4 + data.size()), 4, pending_timeout_);
                if (not answer)
                {
                    return std::unexpected(answer.error());
                }
                if (load<std::endian::big, uint16_t>(&(*answer)[2]) != data.size())
                {
                    return make_unexpected(Errc::protocol_error);
                }
                return {};
            }

            Socket socket_;
            Endpoint endpoint_;
            Ipv4 local_address_;
            ControlOptions options_;
            uint32_t capabilities_{0};
            bool legacy_registers_{false};
            bool controlling_{false};
            milliseconds heartbeat_period_{};
            milliseconds previous_period_{};
            steady_clock::time_point previous_until_{};
            milliseconds pending_timeout_{};
            uint16_t id_{0};
            gvcp::Packet request_;
            gvcp::Packet answer_;
            steady_clock::time_point last_answer_;
            ChunkedReads xml_reads_{*this, XML_CHUNK};
        };
    }

    Readiness readiness(Device const& device)
    {
        return device.current_readiness();
    }

    result<std::unique_ptr<Device>> Device::open(Endpoint endpoint, ControlOptions options)
    {
        auto socket = Socket::open(0);
        if (not socket)
        {
            return std::unexpected(socket.error());
        }
        auto device = std::make_unique<ControlChannel>(std::move(*socket), endpoint, options);
        auto loaded = device->load_bootstrap();
        if (not loaded)
        {
            return std::unexpected(loaded.error());
        }
        return device;
    }
}
