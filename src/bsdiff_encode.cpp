// BSDIFF40 encoder, a C++17 port of Colin Percival's bsdiff 4.3
// (qsufsort + recursive suffix search + the greedy control loop), with the
// three output streams compressed by bzip2 exactly as the original does.

#include "bsdiff_encode.hpp"

#include <bzlib.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <vector>

#include "error.hpp"

namespace saturn {
namespace {

using OffT = std::int64_t;

constexpr std::size_t kMinBufSize = 32;

// Sign-magnitude little-endian encoding used by the patch format.
void offtout(OffT value, std::uint8_t* buffer) {
    std::uint64_t magnitude =
        value < 0 ? static_cast<std::uint64_t>(-value)
                  : static_cast<std::uint64_t>(value);
    for (int i = 0; i < 8; ++i) {
        buffer[i] = static_cast<std::uint8_t>(magnitude & 0xFF);
        magnitude >>= 8;
    }
    if (value < 0) {
        buffer[7] |= 0x80;
    }
}

std::vector<std::uint8_t> bz2_compress(const std::uint8_t* data,
                                       std::size_t size) {
    unsigned int capacity = static_cast<unsigned int>(size + size / 100 + 601);
    std::vector<std::uint8_t> out(capacity);
    char* dest = reinterpret_cast<char*>(out.data());
    int rc = BZ2_bzBuffToBuffCompress(
        dest, &capacity, const_cast<char*>(reinterpret_cast<const char*>(data)),
        static_cast<unsigned int>(size), 9, 0, 0);
    if (rc != BZ_OK) {
        throw Error("bzip2 compression failed");
    }
    out.resize(capacity);
    return out;
}

// Larsson-Sadakane suffix sort, straight from bsdiff.
void split(OffT* I, OffT* V, OffT start, OffT len, OffT h) {
    OffT i, j, k, x, tmp, jj, kk;

    if (len < 16) {
        for (k = start; k < start + len; k += j) {
            j = 1;
            x = V[I[k] + h];
            for (i = 1; k + i < start + len; i++) {
                if (V[I[k + i] + h] < x) {
                    x = V[I[k + i] + h];
                    j = 0;
                }
                if (V[I[k + i] + h] == x) {
                    tmp = I[k + j];
                    I[k + j] = I[k + i];
                    I[k + i] = tmp;
                    j++;
                }
            }
            for (i = 0; i < j; i++) {
                V[I[k + i]] = k + j - 1;
            }
            if (j == 1) {
                I[k] = -1;
            }
        }
        return;
    }

    x = V[I[start + len / 2] + h];
    jj = 0;
    kk = 0;
    for (i = start; i < start + len; i++) {
        if (V[I[i] + h] < x) {
            jj++;
        }
        if (V[I[i] + h] == x) {
            kk++;
        }
    }
    jj += start;
    kk += jj;

    i = start;
    j = 0;
    k = 0;
    while (i < jj) {
        if (V[I[i] + h] < x) {
            i++;
        } else if (V[I[i] + h] == x) {
            tmp = I[i];
            I[i] = I[jj + j];
            I[jj + j] = tmp;
            j++;
        } else {
            tmp = I[i];
            I[i] = I[kk + k];
            I[kk + k] = tmp;
            k++;
        }
    }

    while (jj + j < kk) {
        if (V[I[jj + j] + h] == x) {
            j++;
        } else {
            tmp = I[jj + j];
            I[jj + j] = I[kk + k];
            I[kk + k] = tmp;
            k++;
        }
    }

    if (jj > start) {
        split(I, V, start, jj - start, h);
    }

    for (i = 0; i < kk - jj; i++) {
        V[I[jj + i]] = kk - 1;
    }
    if (jj == kk - 1) {
        I[jj] = -1;
    }

    if (start + len > kk) {
        split(I, V, kk, start + len - kk, h);
    }
}

void qsufsort(OffT* I, OffT* V, const std::uint8_t* old_data, OffT old_size) {
    OffT buckets[256];
    OffT i, h, len;

    for (i = 0; i < 256; i++) {
        buckets[i] = 0;
    }
    for (i = 0; i < old_size; i++) {
        buckets[old_data[i]]++;
    }
    for (i = 1; i < 256; i++) {
        buckets[i] += buckets[i - 1];
    }
    for (i = 255; i > 0; i--) {
        buckets[i] = buckets[i - 1];
    }
    buckets[0] = 0;

    for (i = 0; i < old_size; i++) {
        I[++buckets[old_data[i]]] = i;
    }
    I[0] = old_size;
    for (i = 0; i < old_size; i++) {
        V[i] = buckets[old_data[i]];
    }
    V[old_size] = 0;
    for (i = 1; i < 256; i++) {
        if (buckets[i] == buckets[i - 1] + 1) {
            I[buckets[i]] = -1;
        }
    }
    I[0] = -1;

    for (h = 1; I[0] != -(old_size + 1); h += h) {
        len = 0;
        for (i = 0; i < old_size + 1;) {
            if (I[i] < 0) {
                len -= I[i];
                i -= I[i];
            } else {
                if (len) {
                    I[i - len] = -len;
                }
                len = V[I[i]] + 1 - i;
                split(I, V, i, len, h);
                i += len;
                len = 0;
            }
        }
        if (len) {
            I[i - len] = -len;
        }
    }

    for (i = 0; i < old_size + 1; i++) {
        I[V[i]] = i;
    }
}

OffT matchlen(const std::uint8_t* old_data, OffT old_size,
              const std::uint8_t* new_data, OffT new_size) {
    OffT i = 0;
    while (i < old_size && i < new_size && old_data[i] == new_data[i]) {
        i++;
    }
    return i;
}

OffT search(OffT* I, const std::uint8_t* old_data, OffT old_size,
            const std::uint8_t* new_data, OffT new_size, OffT st, OffT en,
            OffT* pos) {
    OffT x, y;

    if (en - st < 2) {
        x = matchlen(old_data + I[st], old_size - I[st], new_data, new_size);
        y = matchlen(old_data + I[en], old_size - I[en], new_data, new_size);

        if (x > y) {
            *pos = I[st];
            return x;
        }
        *pos = I[en];
        return y;
    }

    x = st + (en - st) / 2;
    const OffT len = std::min(old_size - I[x], new_size);
    if (std::memcmp(old_data + I[x], new_data, static_cast<std::size_t>(len)) <
        0) {
        return search(I, old_data, old_size, new_data, new_size, x, en, pos);
    }
    return search(I, old_data, old_size, new_data, new_size, st, x, pos);
}

}  // namespace

std::vector<std::uint8_t> bsdiff40_encode(
    const std::vector<std::uint8_t>& old_data,
    const std::vector<std::uint8_t>& new_data) {
    const OffT old_size = static_cast<OffT>(old_data.size());
    const OffT new_size = static_cast<OffT>(new_data.size());

    std::vector<OffT> I(static_cast<std::size_t>(old_size) + 1);
    std::vector<OffT> V(static_cast<std::size_t>(old_size) + 1);
    qsufsort(I.data(), V.data(), old_data.data(), old_size);

    std::vector<std::uint8_t> control;
    std::vector<std::uint8_t> diff;
    std::vector<std::uint8_t> extra;
    control.reserve(24 * 64);
    diff.reserve(std::max<std::size_t>(new_data.size(), kMinBufSize));
    extra.reserve(kMinBufSize);

    OffT scan = 0;
    OffT len = 0;
    OffT pos = 0;
    OffT last_scan = 0;
    OffT last_pos = 0;
    OffT last_offset = 0;

    while (scan < new_size) {
        OffT old_score = 0;
        OffT scan_count = scan + len;

        for (scan += len; scan < new_size; scan++) {
            len = search(I.data(), old_data.data(), old_size,
                         new_data.data() + scan, new_size - scan, 0, old_size,
                         &pos);

            for (; scan_count < scan + len; scan_count++) {
                if (scan_count + last_offset < old_size &&
                    old_data[scan_count + last_offset] ==
                        new_data[scan_count]) {
                    old_score++;
                }
            }

            if ((len == old_score && len != 0) || (len > old_score + 8)) {
                break;
            }

            if (scan + last_offset < old_size &&
                old_data[scan + last_offset] == new_data[scan]) {
                old_score--;
            }
        }

        if (len != old_score || scan == new_size) {
            OffT s = 0;
            OffT sf = 0;
            OffT len_f = 0;

            for (OffT i = 0; (last_scan + i < scan) && (last_pos + i < old_size);) {
                if (old_data[last_pos + i] == new_data[last_scan + i]) {
                    s++;
                }
                i++;
                if (s * 2 - i > sf * 2 - len_f) {
                    sf = s;
                    len_f = i;
                }
            }

            OffT len_b = 0;
            if (scan < new_size) {
                s = 0;
                OffT sb = 0;
                for (OffT i = 1; (scan >= last_scan + i) && (pos >= i); i++) {
                    if (old_data[pos - i] == new_data[scan - i]) {
                        s++;
                    }
                    if (s * 2 - i > sb * 2 - len_b) {
                        sb = s;
                        len_b = i;
                    }
                }
            }

            if (last_scan + len_f > scan - len_b) {
                const OffT overlap = (last_scan + len_f) - (scan - len_b);
                s = 0;
                OffT ss = 0;
                OffT len_s = 0;
                for (OffT i = 0; i < overlap; i++) {
                    if (new_data[last_scan + len_f - overlap + i] ==
                        old_data[last_pos + len_f - overlap + i]) {
                        s++;
                    }
                    if (new_data[last_scan + len_f - overlap + i] ==
                        old_data[pos - len_b + i]) {
                        s--;
                    }
                    if (s > ss) {
                        ss = s;
                        len_s = i + 1;
                    }
                }

                len_f += len_s - overlap;
                len_b -= len_s;
            }

            for (OffT i = 0; i < len_f; i++) {
                diff.push_back(static_cast<std::uint8_t>(
                    new_data[last_scan + i] - old_data[last_pos + i]));
            }
            const OffT extra_len = (scan - len_b) - (last_scan + len_f);
            for (OffT i = 0; i < extra_len; i++) {
                extra.push_back(new_data[last_scan + len_f + i]);
            }

            std::uint8_t buffer[8];
            offtout(len_f, buffer);
            control.insert(control.end(), buffer, buffer + 8);
            offtout(extra_len, buffer);
            control.insert(control.end(), buffer, buffer + 8);
            offtout((pos - len_b) - (last_pos + len_f), buffer);
            control.insert(control.end(), buffer, buffer + 8);

            last_scan = scan - len_b;
            last_pos = pos - len_b;
            last_offset = pos - scan;
        }
    }

    const std::vector<std::uint8_t> ctrl_block =
        bz2_compress(control.data(), control.size());
    const std::vector<std::uint8_t> diff_block =
        bz2_compress(diff.data(), diff.size());
    const std::vector<std::uint8_t> extra_block =
        bz2_compress(extra.data(), extra.size());

    std::vector<std::uint8_t> patch;
    patch.reserve(32 + ctrl_block.size() + diff_block.size() +
                  extra_block.size());
    patch.insert(patch.end(), {'B', 'S', 'D', 'I', 'F', 'F', '4', '0'});
    std::uint8_t header[8];
    offtout(static_cast<OffT>(ctrl_block.size()), header);
    patch.insert(patch.end(), header, header + 8);
    offtout(static_cast<OffT>(diff_block.size()), header);
    patch.insert(patch.end(), header, header + 8);
    offtout(new_size, header);
    patch.insert(patch.end(), header, header + 8);
    patch.insert(patch.end(), ctrl_block.begin(), ctrl_block.end());
    patch.insert(patch.end(), diff_block.begin(), diff_block.end());
    patch.insert(patch.end(), extra_block.begin(), extra_block.end());
    return patch;
}

}  // namespace saturn
