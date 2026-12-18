// C++20 names_stream.cpp ICE (Windows x64) - lazy combo name space iterator
#include "names_stream.hpp"
#include "config.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace sniper {

uint64_t NameStream::pow_sat(uint64_t b, int len) const {
    uint64_t r = 1;
    for (int i = 0; i < len; ++i) {
        if (b != 0 && r > (UINT64_MAX / b)) return UINT64_MAX;
        r *= b;
    }
    return r;
}

uint64_t NameStream::count_len(int len) const {
    if (len <= 0) return 0;
    return pow_sat(base_, len);
}

uint64_t NameStream::cum_upto(int len) const {
    uint64_t sum = 0;
    for (int l = spec_.len_min; l < len; ++l) {
        const uint64_t c = count_len(l);
        if (c == UINT64_MAX || sum > UINT64_MAX - c) return UINT64_MAX;
        sum += c;
    }
    return sum;
}

NameStream::NameStream(const ComboSpec& spec) : spec_(spec), charset_(spec.charset) {
    base_ = uint64_t(charset_.size());
    if (base_ == 0) {
        total_ = 0;
        space_ = 0;
        start_ = 0;
        offset_ = 0;
        return;
    }

    // Full size of the space (saturating).
    space_ = 0;
    bool overflow = false;
    for (int l = std::max(1, spec_.len_min); l <= spec_.len_max; ++l) {
        const uint64_t c = count_len(l);
        if (c == UINT64_MAX || space_ > UINT64_MAX - c) {
            space_ = UINT64_MAX;
            overflow = true;
            break;
        }
        space_ += c;
    }
    if (!overflow && spec_.len_max < std::max(1, spec_.len_min)) space_ = 0;

    // start at `offset` (clamped) and walk at most `limit` names (0 = all).
    start_ = spec_.offset < space_ ? spec_.offset : space_;
    const uint64_t avail = space_ - start_;
    total_ = spec_.limit > 0 ? std::min(spec_.limit, avail) : avail;
    offset_ = start_;
}

uint64_t NameStream::total() const { return total_; }

bool NameStream::empty() const {
    return !spec_.enabled || spec_.len_min > spec_.len_max || base_ == 0 || total_ == 0;
}

bool NameStream::at(uint64_t idx, std::string* out) const {
    if (empty() || idx < start_ || idx - start_ >= total_) return false;

    // Find which length band idx falls in.
    uint64_t cum = 0;
    int chosen = spec_.len_min;
    for (int l = spec_.len_min; l <= spec_.len_max; ++l) {
        const uint64_t c = count_len(l);
        if (c == UINT64_MAX || cum > idx || idx - cum < c) {
            chosen = l;
            break;
        }
        cum += c;
    }
    const uint64_t within = idx - cum; // index within this length band

    // Digits are least-significant first; the first char of the name is the
    // most significant digit, so emit them in reverse.
    std::vector<uint8_t> digits;
    digits.reserve(size_t(chosen));
    uint64_t v = within;
    for (int i = 0; i < chosen; ++i) {
        digits.push_back(uint8_t(v % base_));
        v /= base_;
    }
    std::string name;
    name.reserve(spec_.prefix.size() + size_t(chosen) + spec_.suffix.size());
    name += spec_.prefix;
    for (int i = int(digits.size()) - 1; i >= 0; --i) {
        name += charset_[size_t(digits[i])];
    }
    name += spec_.suffix;
    *out = std::move(name);
    return true;
}

uint64_t NameStream::skip(uint64_t n) {
    const uint64_t done = offset_ - start_;
    const uint64_t remaining = total_ - done;
    const uint64_t step = std::min(n, remaining);
    offset_ += step;
    return step;
}

} // namespace sniper
