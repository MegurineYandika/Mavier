#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace mc::lzma {

// Minimal standalone LZMA1 decoder for .osr replay streams
// Format: 5-byte props (lc/lp/pb + 4-byte dict_size LE), 8-byte uncompressed size LE, followed by range-coded stream.
inline std::vector<uint8_t> decompress_osr_lzma(const uint8_t* src, size_t len) {
    if (len < 13) throw std::runtime_error("LZMA stream too short");

    uint8_t d = src[0];
    if (d >= 9 * 5 * 5) throw std::runtime_error("Invalid LZMA properties");
    int lc = d % 9;
    d /= 9;
    int lp = d % 5;
    int pb = d / 5;

    uint32_t dict_size = uint32_t(src[1]) | (uint32_t(src[2]) << 8) |
                         (uint32_t(src[3]) << 16) | (uint32_t(src[4]) << 24);
    if (dict_size < 4096) dict_size = 4096;

    uint64_t unpack_size = 0;
    for (int i = 0; i < 8; ++i) {
        unpack_size |= uint64_t(src[5 + i]) << (8 * i);
    }
    bool size_defined = (unpack_size != 0xFFFFFFFFFFFFFFFFULL);
    if (size_defined && unpack_size > (256ULL << 20)) {
        throw std::runtime_error("LZMA unpack size exceeds 256MB safety limit");
    }

    const uint8_t* ptr = src + 13;
    const uint8_t* end = src + len;
    if (ptr + 5 > end) throw std::runtime_error("Truncated LZMA range coder header");

    uint32_t range = 0xFFFFFFFFU;
    uint32_t code = 0;
    ++ptr; // ignore first 0x00 byte
    for (int i = 0; i < 4; ++i) {
        code = (code << 8) | (*ptr++);
    }

    auto normalize = [&]() {
        if (range < 0x01000000U) {
            range <<= 8;
            code = (code << 8) | (ptr < end ? *ptr++ : 0);
        }
    };

    auto decode_bit = [&](uint16_t& prob) -> int {
        uint32_t bound = (range >> 11) * prob;
        if (code < bound) {
            range = bound;
            prob += (2048 - prob) >> 5;
            normalize();
            return 0;
        } else {
            range -= bound;
            code -= bound;
            prob -= prob >> 5;
            normalize();
            return 1;
        }
    };

    auto decode_direct = [&](int num_bits) -> uint32_t {
        uint32_t res = 0;
        for (int i = num_bits; i > 0; --i) {
            range >>= 1;
            code -= range;
            uint32_t t = 0U - (code >> 31);
            code += range & t;
            res = (res << 1) + (t + 1);
            normalize();
        }
        return res;
    };

    auto bit_tree = [&](uint16_t* probs, int num_bits) -> uint32_t {
        uint32_t m = 1;
        for (int i = 0; i < num_bits; ++i) {
            m = (m << 1) + decode_bit(probs[m]);
        }
        return m - (1U << num_bits);
    };

    auto bit_tree_rev = [&](uint16_t* probs, int num_bits) -> uint32_t {
        uint32_t m = 1;
        uint32_t sym = 0;
        for (int i = 0; i < num_bits; ++i) {
            int bit = decode_bit(probs[m]);
            m = (m << 1) + bit;
            sym |= uint32_t(bit) << i;
        }
        return sym;
    };

    constexpr int kNumStates = 12;
    constexpr int kNumPosBitsMax = 4;
    constexpr int kNumPosStatesMax = 1 << kNumPosBitsMax;
    constexpr int kNumLenToPosStates = 4;
    constexpr int kNumAlignBits = 4;
    constexpr int kStartPosModelIndex = 4;
    constexpr int kEndPosModelIndex = 14;
    constexpr int kNumFullDistances = 1 << (kEndPosModelIndex >> 1);
    constexpr int kMatchMinLen = 2;

    std::vector<uint16_t> is_match(kNumStates * kNumPosStatesMax, 1024);
    std::vector<uint16_t> is_rep(kNumStates, 1024);
    std::vector<uint16_t> is_rep_g0(kNumStates, 1024);
    std::vector<uint16_t> is_rep_g1(kNumStates, 1024);
    std::vector<uint16_t> is_rep_g2(kNumStates, 1024);
    std::vector<uint16_t> is_rep0_long(kNumStates * kNumPosStatesMax, 1024);
    std::vector<uint16_t> pos_slot_probs(kNumLenToPosStates * 64, 1024);
    std::vector<uint16_t> pos_decoders(1 + kNumFullDistances - kEndPosModelIndex, 1024);
    std::vector<uint16_t> align_probs(1 << kNumAlignBits, 1024);

    struct LenDecoder {
        uint16_t choice = 1024;
        uint16_t choice2 = 1024;
        std::vector<uint16_t> low;
        std::vector<uint16_t> mid;
        std::vector<uint16_t> high;
        LenDecoder() : low(kNumPosStatesMax * 8, 1024), mid(kNumPosStatesMax * 8, 1024), high(256, 1024) {}
    };
    LenDecoder len_dec, rep_len_dec;

    auto decode_len = [&](LenDecoder& ld, int pos_state) -> uint32_t {
        if (decode_bit(ld.choice) == 0) {
            return bit_tree(&ld.low[pos_state * 8], 3);
        }
        if (decode_bit(ld.choice2) == 0) {
            return 8 + bit_tree(&ld.mid[pos_state * 8], 3);
        }
        return 16 + bit_tree(ld.high.data(), 8);
    };

    uint32_t num_lit_states = 1U << (lc + lp);
    std::vector<uint16_t> lit_probs(num_lit_states * 0x300, 1024);

    uint32_t rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;
    int state = 0;
    uint32_t pos_mask = (1U << pb) - 1;
    uint32_t lp_mask = (1U << lp) - 1;

    std::vector<uint8_t> out;
    if (size_defined) out.reserve(static_cast<size_t>(unpack_size));

    while (!size_defined || out.size() < unpack_size) {
        if (!size_defined && ptr >= end && range < 0x01000000U) break;
        int pos_state = static_cast<int>(out.size() & pos_mask);
        if (decode_bit(is_match[(state << kNumPosBitsMax) + pos_state]) == 0) {
            uint8_t prev_byte = out.empty() ? 0 : out.back();
            uint32_t lit_state = ((uint32_t(out.size()) & lp_mask) << lc) + (prev_byte >> (8 - lc));
            uint16_t* probs = &lit_probs[lit_state * 0x300];
            uint32_t sym = 1;
            if (state >= 7) {
                uint8_t match_byte = (rep0 + 1 <= out.size()) ? out[out.size() - rep0 - 1] : 0;
                do {
                    int match_bit = (match_byte >> 7) & 1;
                    match_byte <<= 1;
                    int bit = decode_bit(probs[((1 + match_bit) << 8) + sym]);
                    sym = (sym << 1) | bit;
                    if (match_bit != bit) break;
                } while (sym < 0x100);
            }
            while (sym < 0x100) {
                sym = (sym << 1) | decode_bit(probs[sym]);
            }
            out.push_back(static_cast<uint8_t>(sym - 0x100));
            state = state < 4 ? 0 : (state < 10 ? state - 3 : state - 6);
        } else {
            uint32_t len = 0;
            if (decode_bit(is_rep[state]) == 1) {
                if (decode_bit(is_rep_g0[state]) == 0) {
                    if (decode_bit(is_rep0_long[(state << kNumPosBitsMax) + pos_state]) == 0) {
                        state = state < 7 ? 9 : 11;
                        uint8_t b = (rep0 + 1 <= out.size()) ? out[out.size() - rep0 - 1] : 0;
                        out.push_back(b);
                        continue;
                    }
                } else {
                    uint32_t dist = 0;
                    if (decode_bit(is_rep_g1[state]) == 0) {
                        dist = rep1;
                    } else {
                        if (decode_bit(is_rep_g2[state]) == 0) {
                            dist = rep2;
                        } else {
                            dist = rep3;
                            rep3 = rep2;
                        }
                        rep2 = rep1;
                    }
                    rep1 = rep0;
                    rep0 = dist;
                }
                len = decode_len(rep_len_dec, pos_state) + kMatchMinLen;
                state = state < 7 ? 8 : 11;
            } else {
                rep3 = rep2;
                rep2 = rep1;
                rep1 = rep0;
                len = kMatchMinLen + decode_len(len_dec, pos_state);
                state = state < 7 ? 7 : 10;
                int len_state = static_cast<int>(std::min<uint32_t>(len - kMatchMinLen, kNumLenToPosStates - 1));
                uint32_t pos_slot = bit_tree(&pos_slot_probs[len_state * 64], 6);
                if (pos_slot >= kStartPosModelIndex) {
                    int num_direct_bits = static_cast<int>((pos_slot >> 1) - 1);
                    rep0 = (2 | (pos_slot & 1)) << num_direct_bits;
                    if (pos_slot < kEndPosModelIndex) {
                        rep0 += bit_tree_rev(&pos_decoders[rep0 - pos_slot], num_direct_bits);
                    } else {
                        rep0 += decode_direct(num_direct_bits - kNumAlignBits) << kNumAlignBits;
                        rep0 += bit_tree_rev(align_probs.data(), kNumAlignBits);
                        if (rep0 == 0xFFFFFFFFU) break;
                    }
                } else {
                    rep0 = pos_slot;
                }
            }
            if (rep0 + 1 > out.size()) break;
            for (uint32_t i = 0; i < len; ++i) {
                if (size_defined && out.size() >= unpack_size) break;
                out.push_back(out[out.size() - rep0 - 1]);
            }
        }
    }
    return out;
}

} // namespace mc::lzma
