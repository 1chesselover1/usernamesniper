// C++20 names_stream.hpp ICE (Windows x64) - lazy combo name space iterator
#pragma once

#include <cstdint>
#include <string>

#include "config.hpp"

namespace sniper {

// Walks every string `prefix + base(charset, len) + suffix` for
// len_min <= L <= len_max, in length-major then lexicographic order.
// at(idx) is O(len) and needs no storage, so a space of hundreds of
// millions of names is just one counter.
class NameStream {
public:
    NameStream() = default;
    explicit NameStream(const ComboSpec& spec);

    bool empty() const;                       // nothing to walk
    uint64_t total() const;                   // names this walk will check
    uint64_t offset() const { return offset_; } // absolute cursor in the space
    uint64_t done() const { return offset_ - start_; } // names already walked
    bool at(uint64_t idx, std::string* out) const; // false outside the walk
    uint64_t skip(uint64_t n);                // advance cursor; returns skipped

private:
    ComboSpec spec_;
    std::string charset_;
    uint64_t base_ = 1;
    uint64_t space_ = 0;   // full size of the space, saturating
    uint64_t start_ = 0;   // absolute index the walk starts at
    uint64_t total_ = 0;   // names to check: limit, or the rest of the space
    uint64_t offset_ = 0;  // absolute cursor
    uint64_t pow_sat(uint64_t b, int len) const;
    uint64_t count_len(int len) const;
    uint64_t cum_upto(int len) const;         // names with length < len
};

} // namespace sniper
