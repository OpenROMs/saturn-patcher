#include "bsdiff40.hpp"

#include <bzlib.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "error.hpp"

// The vendored bsdiff 4.3 header names a parameter "new", which is a C++
// keyword, so the C entry point is declared here with identical types instead
// of including it. The definition lives in vendor/bsdiff/bspatch.c.
extern "C" {
struct bspatch_stream {
    void* opaque;
    int (*read)(const struct bspatch_stream* stream, void* buffer, int length);
};
int bspatch(const std::uint8_t* old, std::int64_t oldsize,
            std::uint8_t* new_buffer, std::int64_t newsize,
            struct bspatch_stream* stream);
}

namespace saturn {
namespace {

// Patches are applied in place to a disc image; anything larger than this is a
// corrupt header rather than a real file.
constexpr std::uint64_t kMaxTargetSize = 4ull * 1024 * 1024 * 1024;

// bsdiff's sign-magnitude little-endian encoding.
std::int64_t offtin(const std::uint8_t* buf) {
    std::int64_t y = buf[7] & 0x7F;
    for (int i = 6; i >= 0; --i) {
        y = y * 256 + buf[i];
    }
    return (buf[7] & 0x80) != 0 ? -y : y;
}

std::vector<std::uint8_t> bunzip2(const std::uint8_t* data, std::size_t len,
                                  std::size_t hint) {
    std::vector<std::uint8_t> out;
    out.reserve(hint == 0 ? std::size_t{1} << 16 : hint);

    bz_stream strm{};
    if (BZ2_bzDecompressInit(&strm, 0, 0) != BZ_OK) {
        throw Error("corrupt bzip2 data");
    }
    struct Guard {
        bz_stream* strm;
        ~Guard() { BZ2_bzDecompressEnd(strm); }
    } guard{&strm};

    strm.next_in = const_cast<char*>(reinterpret_cast<const char*>(data));
    strm.avail_in = static_cast<unsigned int>(len);

    std::array<char, 1 << 16> buf{};
    int rc = BZ_OK;
    do {
        strm.next_out = buf.data();
        strm.avail_out = static_cast<unsigned int>(buf.size());
        rc = BZ2_bzDecompress(&strm);
        if (rc != BZ_OK && rc != BZ_STREAM_END) {
            throw Error("corrupt bzip2 data");
        }
        const auto produced = buf.size() - strm.avail_out;
        if (rc == BZ_OK && produced == 0 && strm.avail_in == 0) {
            // Truncated stream: bzip2 would otherwise report no progress forever.
            throw Error("decompression not finished but EOF reached");
        }
        out.insert(out.end(), buf.begin(), buf.begin() + produced);
    } while (rc != BZ_STREAM_END);
    return out;
}

// The bsdiff core pulls from one logical stream, but BSDIFF40 stores control,
// delta and extra in three separately compressed blocks. It reads a 24-byte
// control record (in three 8-byte reads), then the delta run, then the extra
// run, so this adapter serves each block in that fixed rotation.
struct BlockReader {
    const std::uint8_t* ctrl;
    std::size_t ctrl_size;
    std::size_t ctrl_pos;
    const std::uint8_t* delta;
    std::size_t delta_size;
    std::size_t delta_pos;
    const std::uint8_t* extra;
    std::size_t extra_size;
    std::size_t extra_pos;
    std::size_t ctrl_record_pos;
    int phase;  // 0 = control, 1 = delta, 2 = extra
    bool short_read;
};

int read_into(const bspatch_stream* stream, void* buffer, int length) {
    auto* reader = static_cast<BlockReader*>(stream->opaque);
    if (length < 0) {
        reader->short_read = true;
        return -1;
    }
    const auto want = static_cast<std::size_t>(length);

    const std::uint8_t* source = reader->ctrl;
    std::size_t* position = &reader->ctrl_pos;
    std::size_t size = reader->ctrl_size;
    if (reader->phase == 1) {
        source = reader->delta;
        position = &reader->delta_pos;
        size = reader->delta_size;
    } else if (reader->phase == 2) {
        source = reader->extra;
        position = &reader->extra_pos;
        size = reader->extra_size;
    }

    if (want > size - *position) {
        reader->short_read = true;
        return -1;
    }
    if (want != 0) {
        std::memcpy(buffer, source + *position, want);
    }
    *position += want;

    if (reader->phase == 0) {
        reader->ctrl_record_pos += want;
        if (reader->ctrl_record_pos == 24) {
            reader->ctrl_record_pos = 0;
            reader->phase = 1;
        }
    } else if (reader->phase == 1) {
        reader->phase = 2;
    } else {
        reader->phase = 0;
    }
    return 0;
}

}  // namespace

Bspatch40::Bspatch40(const std::vector<std::uint8_t>& patch) : patch_(patch) {
    if (patch.size() < 32 || std::memcmp(patch.data(), "BSDIFF40", 8) != 0) {
        throw Error("not a valid patch");
    }

    ctrl_size_ = static_cast<std::uint64_t>(offtin(patch.data() + 8));
    delta_size_ = static_cast<std::uint64_t>(offtin(patch.data() + 16));
    target_size_ = static_cast<std::uint64_t>(offtin(patch.data() + 24));

    const auto body = static_cast<std::uint64_t>(patch.size() - 32);
    if (ctrl_size_ > body || delta_size_ > body - ctrl_size_) {
        throw Error("patch corrupted");
    }
    if (target_size_ > kMaxTargetSize) {
        throw Error("patch corrupted");
    }
}

std::vector<std::uint8_t> Bspatch40::apply(
    const std::vector<std::uint8_t>& source) const {
    const auto body = static_cast<std::uint64_t>(patch_.size() - 32);
    const auto extra_size =
        static_cast<std::size_t>(body - ctrl_size_ - delta_size_);

    const std::vector<std::uint8_t> ctrl =
        bunzip2(patch_.data() + 32, static_cast<std::size_t>(ctrl_size_),
                ctrl_size_ * 8);
    const std::vector<std::uint8_t> delta =
        bunzip2(patch_.data() + 32 + ctrl_size_,
                static_cast<std::size_t>(delta_size_), delta_size_ * 8);
    const std::vector<std::uint8_t> extra =
        bunzip2(patch_.data() + 32 + ctrl_size_ + delta_size_, extra_size,
                extra_size * 8);

    std::vector<std::uint8_t> target(static_cast<std::size_t>(target_size_));
    BlockReader reader{ctrl.data(),    ctrl.size(),  0,
                       delta.data(),   delta.size(), 0,
                       extra.data(),   extra.size(), 0,
                       0,              0,             false};
    bspatch_stream patch_stream{&reader, &read_into};

    const int rc = bspatch(source.data(), static_cast<std::int64_t>(source.size()),
                           target.data(), static_cast<std::int64_t>(target.size()),
                           &patch_stream);
    if (rc != 0) {
        if (reader.short_read) {
            throw Error("failed to fill whole buffer");
        }
        throw Error("patch corrupted");
    }
    return target;
}

}  // namespace saturn
