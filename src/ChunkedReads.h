#ifndef KICKCAM_CHUNKED_READS_H
#define KICKCAM_CHUNKED_READS_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <system_error>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"

namespace kickcam
{
    // Splits a sequence of reads into calls of one device read each: a run replays the reads over what earlier runs
    // fetched, fetches at most one chunk, and ends with Errc::again at the next miss. Failed reads replay their error.
    class ChunkedReads final : public genapi::Port
    {
    public:
        // chunk: the most one device transaction reads.
        ChunkedReads(genapi::Port& device, std::size_t chunk);

        // Before each run.
        void rerun();
        // Once a run ends without Errc::again.
        void clear();

        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override; // Errc::not_writable

    private:
        struct Block
        {
            uint64_t address;
            std::vector<uint8_t> bytes;
            std::error_code error; // the bytes a failed read would have covered
            uint64_t size;
        };

        genapi::Port& device_;
        std::size_t chunk_;
        std::vector<Block> blocks_;
        bool fetched_{false};
    };
}

#endif
