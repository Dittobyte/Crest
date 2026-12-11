// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_opus_file.h"

#if NXRT_HAVE_LIBOPUS
#include <algorithm>
#include <array>
#include <memory>
#include <utility>

#include <opus.h>
#endif

namespace nxrt::media {
#if NXRT_HAVE_LIBOPUS
namespace {

uint32_t le32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

}  // namespace
#endif

bool decode_nx_opus(const std::vector<uint8_t>& file, std::vector<float>& interleaved, uint32_t& channels, std::string& error) {
    interleaved.clear();
    channels = 0;
#if NXRT_HAVE_LIBOPUS
    constexpr size_t kChunkPrefix = 8, kBasicSize = 0x18, kPacketHeader = 8;
    constexpr int kRate = 48000, kMaxPacketFrames = kRate * 120 / 1000;
    constexpr size_t kMaxFrames = 30 * kRate;
    const auto fail = [&](const char* reason) {
        error = reason;
        return false;
    };

    // Standard basic-info and data chunks (VGAudio's NxOpus reader/writer and vgmstream's Opus parser).
    // Chunk lengths omit the prefix. The pre-skip at 0x1c is a u16 followed by two padding bytes.
    if (file.size() > kNxOpusFileLimit) return fail("Opus file exceeds 8 MiB");
    if (file.size() < kChunkPrefix + kBasicSize || le32(file.data()) != 0x80000001 || file[8] != 0)
        return fail("invalid Opus basic-info chunk");
    const size_t basic_size = le32(file.data() + 4), data_offset = le32(file.data() + 0x10);
    if (basic_size < kBasicSize || data_offset < kChunkPrefix || data_offset > file.size() - kChunkPrefix ||
        basic_size > data_offset - kChunkPrefix || le32(file.data() + data_offset) != 0x80000004)
        return fail("invalid Opus data offset or chunk ID");
    const uint32_t ch = file[9];
    if (ch < 1 || ch > 2 || le32(file.data() + 0x0c) != kRate)
        return fail("Opus sound must be mono or stereo at 48 kHz");
    size_t skip = uint32_t(file[0x1c]) | (uint32_t(file[0x1d]) << 8);
    size_t pos = data_offset + kChunkPrefix;
    const size_t data_size = le32(file.data() + data_offset + 4);
    if (!data_size || data_size > file.size() - pos) return fail("invalid Opus data size");
    const size_t end = pos + data_size;

    int status = OPUS_OK;
    std::unique_ptr<OpusDecoder, decltype(&opus_decoder_destroy)> decoder(opus_decoder_create(kRate, ch, &status), opus_decoder_destroy);
    if (!decoder) return fail(opus_strerror(status));
    std::array<float, 2 * kMaxPacketFrames> pcm;
    std::vector<float> decoded;
    while (pos < end) {
        if (end - pos < kPacketHeader) return fail("truncated Opus packet header");
        const uint32_t size = be32(file.data() + pos), range = be32(file.data() + pos + 4);
        pos += kPacketHeader;
        if (!size || size > end - pos) return fail("invalid Opus packet size");
        const int frames = opus_decode_float(decoder.get(), file.data() + pos, static_cast<int32_t>(size), pcm.data(), kMaxPacketFrames, 0);
        if (frames < 0) return fail(opus_strerror(frames));
        if (!frames) return fail("empty Opus packet");
        opus_uint32 actual_range = 0;
        if (range && (opus_decoder_ctl(decoder.get(), OPUS_GET_FINAL_RANGE(&actual_range)) != OPUS_OK || range != actual_range))
            return fail("Opus packet final range mismatch");
        pos += size;
        const size_t discard = std::min(skip, static_cast<size_t>(frames));
        skip -= discard;
        if (static_cast<size_t>(frames) - discard > kMaxFrames - decoded.size() / ch) return fail("Opus sound exceeds 30 seconds");
        decoded.insert(decoded.end(), pcm.data() + discard * ch, pcm.data() + frames * ch);
    }
    if (decoded.empty()) return fail("Opus sound has no samples after pre-skip");
    interleaved = std::move(decoded);
    channels = ch;
    error.clear();
    return true;
#else
    (void)file;
    error = "built without libopus";
    return false;
#endif
}

}  // namespace nxrt::media
