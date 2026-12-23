#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace mc::zip {

// Minimal standalone ZIP + DEFLATE (RFC 1951) reader for .osk skin archives
namespace detail {

struct BitReader {
    const uint8_t* data;
    size_t size;
    size_t byte_pos = 0;
    uint32_t bit_buf = 0;
    int bit_cnt = 0;

    void fill(int n) {
        while (bit_cnt < n && byte_pos < size) {
            bit_buf |= uint32_t(data[byte_pos++]) << bit_cnt;
            bit_cnt += 8;
        }
    }

    uint32_t read_bits(int n) {
        fill(n);
        uint32_t v = bit_buf & ((1U << n) - 1U);
        bit_buf >>= n;
        bit_cnt -= n;
        return v;
    }

    void align_byte() {
        int skip = bit_cnt & 7;
        bit_buf >>= skip;
        bit_cnt -= skip;
    }
};

struct HuffTree {
    static constexpr int MAX_BITS = 15;
    int counts[MAX_BITS + 1]{};
    int symbols[320]{};

    bool build(const int* lengths, int num_syms) {
        std::memset(counts, 0, sizeof(counts));
        for (int i = 0; i < num_syms; ++i) {
            if (lengths[i] > MAX_BITS) return false;
            if (lengths[i] > 0) counts[lengths[i]]++;
        }
        int offs[MAX_BITS + 1]{};
        int total = 0;
        for (int b = 1; b <= MAX_BITS; ++b) {
            offs[b] = total;
            total += counts[b];
        }
        for (int i = 0; i < num_syms; ++i) {
            if (lengths[i] > 0) {
                symbols[offs[lengths[i]]++] = i;
            }
        }
        return true;
    }

    int decode(BitReader& br) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= MAX_BITS; ++len) {
            code |= static_cast<int>(br.read_bits(1));
            int count = counts[len];
            if (code - count < first) {
                return symbols[index + (code - first)];
            }
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }
};

inline std::vector<uint8_t> inflate_raw(const uint8_t* src, size_t len, size_t expected_size) {
    BitReader br{src, len};
    std::vector<uint8_t> out;
    if (expected_size > 0 && expected_size < (64ULL << 20)) out.reserve(expected_size);

    static const int len_base[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const int len_extra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const int dist_base[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static const int dist_extra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    static const int cl_order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };

    bool bfinal = false;
    while (!bfinal) {
        bfinal = br.read_bits(1) != 0;
        uint32_t btype = br.read_bits(2);
        if (btype == 0) {
            br.align_byte();
            uint16_t nlen = static_cast<uint16_t>(br.read_bits(16));
            br.read_bits(16); // ~nlen
            for (uint16_t i = 0; i < nlen; ++i) {
                out.push_back(static_cast<uint8_t>(br.read_bits(8)));
            }
        } else if (btype == 1 || btype == 2) {
            HuffTree lit_tree, dist_tree;
            if (btype == 1) {
                int ll[288], dl[32];
                for (int i = 0; i <= 143; ++i) ll[i] = 8;
                for (int i = 144; i <= 255; ++i) ll[i] = 9;
                for (int i = 256; i <= 279; ++i) ll[i] = 7;
                for (int i = 280; i <= 287; ++i) ll[i] = 8;
                for (int i = 0; i < 32; ++i) dl[i] = 5;
                lit_tree.build(ll, 288);
                dist_tree.build(dl, 32);
            } else {
                int hlit = static_cast<int>(br.read_bits(5)) + 257;
                int hdist = static_cast<int>(br.read_bits(5)) + 1;
                int hclen = static_cast<int>(br.read_bits(4)) + 4;
                int cl_lens[19]{};
                for (int i = 0; i < hclen; ++i) {
                    cl_lens[cl_order[i]] = static_cast<int>(br.read_bits(3));
                }
                HuffTree cl_tree;
                cl_tree.build(cl_lens, 19);
                std::vector<int> lengths(hlit + hdist, 0);
                int idx = 0;
                while (idx < hlit + hdist) {
                    int sym = cl_tree.decode(br);
                    if (sym < 0) break;
                    if (sym < 16) {
                        lengths[idx++] = sym;
                    } else {
                        int rep = 0, val = 0;
                        if (sym == 16) {
                            rep = 3 + static_cast<int>(br.read_bits(2));
                            val = idx > 0 ? lengths[idx - 1] : 0;
                        } else if (sym == 17) {
                            rep = 3 + static_cast<int>(br.read_bits(3));
                        } else {
                            rep = 11 + static_cast<int>(br.read_bits(7));
                        }
                        for (int r = 0; r < rep && idx < hlit + hdist; ++r) {
                            lengths[idx++] = val;
                        }
                    }
                }
                lit_tree.build(lengths.data(), hlit);
                dist_tree.build(lengths.data() + hlit, hdist);
            }
            while (true) {
                int sym = lit_tree.decode(br);
                if (sym < 0 || sym == 256) break;
                if (sym < 256) {
                    out.push_back(static_cast<uint8_t>(sym));
                } else {
                    int lidx = sym - 257;
                    if (lidx >= 29) break;
                    int mlen = len_base[lidx] + static_cast<int>(br.read_bits(len_extra[lidx]));
                    int dsym = dist_tree.decode(br);
                    if (dsym < 0 || dsym >= 30) break;
                    int mdist = dist_base[dsym] + static_cast<int>(br.read_bits(dist_extra[dsym]));
                    if (mdist <= 0 || static_cast<size_t>(mdist) > out.size()) break;
                    for (int i = 0; i < mlen; ++i) {
                        out.push_back(out[out.size() - mdist]);
                    }
                }
            }
        } else {
            break;
        }
    }
    return out;
}

inline uint16_t rd16(const uint8_t* p) {
    return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}
inline uint32_t rd32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

} // namespace detail

struct Entry {
    std::string name;
    uint16_t method = 0;
    uint32_t comp_size = 0;
    uint32_t uncomp_size = 0;
    uint32_t local_header_off = 0;
};

class Archive {
    std::vector<uint8_t> raw_;
    std::map<std::string, Entry> entries_;

    static std::string to_lower(std::string s) {
        for (char& c : s) {
            if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
            if (c == '\\') c = '/';
        }
        return s;
    }

public:
    bool open(const std::string& path) {
        std::ifstream ifs(path, std::ios::binary | std::ios::ate);
        if (!ifs) return false;
        size_t sz = static_cast<size_t>(ifs.tellg());
        ifs.seekg(0);
        raw_.resize(sz);
        ifs.read(reinterpret_cast<char*>(raw_.data()), static_cast<std::streamsize>(sz));
        if (sz < 22) return false;

        // Locate End of Central Directory (PK\x05\x06)
        size_t min_off = sz > 65557 ? sz - 65557 : 0;
        size_t eocd = std::string::npos;
        for (size_t i = sz - 22;; --i) {
            if (raw_[i] == 0x50 && raw_[i + 1] == 0x4B && raw_[i + 2] == 0x05 && raw_[i + 3] == 0x06) {
                eocd = i;
                break;
            }
            if (i == min_off) break;
        }
        if (eocd == std::string::npos) return false;

        uint16_t count = detail::rd16(&raw_[eocd + 10]);
        uint32_t cd_off = detail::rd32(&raw_[eocd + 16]);
        size_t pos = cd_off;
        for (uint16_t i = 0; i < count && pos + 46 <= sz; ++i) {
            if (detail::rd32(&raw_[pos]) != 0x02014B50U) break;
            uint16_t method = detail::rd16(&raw_[pos + 10]);
            uint32_t csz = detail::rd32(&raw_[pos + 20]);
            uint32_t usz = detail::rd32(&raw_[pos + 24]);
            uint16_t fn_len = detail::rd16(&raw_[pos + 28]);
            uint16_t ex_len = detail::rd16(&raw_[pos + 30]);
            uint16_t cm_len = detail::rd16(&raw_[pos + 32]);
            uint32_t lhoff = detail::rd32(&raw_[pos + 42]);
            if (pos + 46 + fn_len > sz) break;
            std::string name(reinterpret_cast<const char*>(&raw_[pos + 46]), fn_len);
            Entry e{name, method, csz, usz, lhoff};
            entries_[to_lower(name)] = e;
            pos += 46 + fn_len + ex_len + cm_len;
        }
        return !entries_.empty();
    }

    bool read_file(const std::string& rel_path, std::vector<uint8_t>& out) const {
        auto it = entries_.find(to_lower(rel_path));
        if (it == entries_.end()) return false;
        const Entry& e = it->second;
        if (e.local_header_off + 30 > raw_.size()) return false;
        const uint8_t* lh = &raw_[e.local_header_off];
        if (detail::rd32(lh) != 0x04034B50U) return false;
        uint16_t fn_len = detail::rd16(lh + 26);
        uint16_t ex_len = detail::rd16(lh + 28);
        size_t data_off = e.local_header_off + 30 + fn_len + ex_len;
        if (data_off + e.comp_size > raw_.size()) return false;

        if (e.method == 0) {
            out.assign(raw_.begin() + data_off, raw_.begin() + data_off + e.comp_size);
            return true;
        }
        if (e.method == 8) {
            out = detail::inflate_raw(&raw_[data_off], e.comp_size, e.uncomp_size);
            return true;
        }
        return false;
    }

    std::vector<std::string> list_names() const {
        std::vector<std::string> res;
        res.reserve(entries_.size());
        for (const auto& kv : entries_) res.push_back(kv.second.name);
        return res;
    }
};

} // namespace mc::zip
