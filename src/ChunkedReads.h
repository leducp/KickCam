#ifndef KICKCAM_CHUNKED_READS_H
#define KICKCAM_CHUNKED_READS_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"

namespace kickcam
{
    // Each run replays saved chunks and errors and reads at most one new chunk. A second miss returns Errc::again.
    // A read fills its destination only once all its bytes are saved.
    class ChunkedReads final : public genapi::Port
    {
    public:
        ChunkedReads(genapi::Port& device, std::size_t chunk);

        // Before each run.
        void rerun();
        // Once a run ends without Errc::again.
        void clear();

        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override; // Errc::not_writable
        result<void> prefetch(uint64_t address, std::size_t size) override;

    private:
        struct Block
        {
            uint64_t address;
            std::vector<uint8_t> bytes;
            Error error; // the bytes a failed read would have covered
            uint64_t size;
        };

        std::vector<Block>::iterator holding(uint64_t at);

        genapi::Port& device_;
        std::size_t chunk_;
        std::vector<Block> blocks_;
        bool fetched_{false};
    };
}

#endif
