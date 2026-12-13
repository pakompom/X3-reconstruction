#pragma once

#include "record_allocator.hpp"

#include <cstdint>
#include <forward_list>
#include <optional>
#include <utility>
#include <vector>

namespace x3::system {

inline constexpr std::uint32_t kLastTableKey = 0x7ffffffe;

inline std::uint32_t normalizeTableCursor(std::uint32_t value) {
    return value > kLastTableKey ? value % (kLastTableKey - 1) + 1 : value;
}

// Linux 0x080e39d0 | Windows 0x0050d560
inline std::uint32_t allocateTableKey(std::uint32_t& cursor, auto contains) {
    auto advance = [&] { return cursor = cursor == kLastTableKey ? 1 : cursor + 1; };
    const auto first = advance();
    do {
        if (!contains(cursor)) {
            return cursor;
        }
    } while (advance() != first);
    return 0;
}

// Game integer-key table. Save files expose the order in which it visits keys.
template <class T> class HashTable {
public:
    using Key = std::int32_t;

    // Linux 0x080e3750, 0x080e3bd0 | Windows 0x0050d450, 0x0050d6a0
    HashTable() = default;
    HashTable(const HashTable&) = default;
    HashTable& operator=(const HashTable&) = default;

    HashTable(HashTable&& other) noexcept {
        swap(other);
    }

    HashTable& operator=(HashTable&& other) noexcept {
        HashTable moved(std::move(other));
        swap(moved);
        return *this;
    }

    // Linux 0x080e37c0, 0x080e3b10 | Windows inlined in 0x004b4da0, 0x0050d560
    std::size_t count() const {
        return count_;
    }

    std::uint32_t keyCursor() const {
        return cursor_;
    }

    // Linux 0x080e3780 | Windows 0x0050d470
    void setKeyCursor(std::uint32_t value) {
        cursor_ = normalizeTableCursor(value);
    }

    // Linux lookup inlined in 0x08099960 | Windows 0x00482710
    const T* find(Key key) const {
        if (buckets_.empty()) {
            return nullptr;
        }
        for (const auto& entry : buckets_[bucket(key)]) {
            if (entry.first == key) {
                return &entry.second;
            }
        }
        return nullptr;
    }

    T* find(Key key) {
        return const_cast<T*>(std::as_const(*this).find(key));
    }

    // Linux 0x080e37d0 | Windows inlined in 0x0050d560
    bool contains(Key key) const {
        return find(key) != nullptr;
    }

    // Linux 0x080e3820 | Windows 0x0050d4b0
    bool add(Key key, T value) {
        if (key == 0) {
            return false;
        }
        if (buckets_.empty()) {
            buckets_.resize(8);
        }
        auto& chain = buckets_[bucket(key)];
        auto previous = chain.before_begin();
        for (auto it = chain.begin(); it != chain.end(); previous = it++) {
            if (it->first == key) {
                it->second = std::move(value);
                return false;
            }
        }
        chain.emplace_after(previous, key, std::move(value));
        if (++count_ >= buckets_.size()) {
            try {
                grow();
            } catch (...) {
                chain.erase_after(previous);
                --count_;
                throw;
            }
        }
        return true;
    }

    // Linux 0x080e39d0 | Windows 0x0050d560
    Key allocateKey(T value) {
        Key key = allocateTableKey(cursor_, [this](Key k) { return contains(k); });
        if (key) {
            add(key, std::move(value));
        }
        return key;
    }

    // Linux 0x080e3a70 | Windows 0x0050d5c0
    std::optional<T> remove(Key key) {
        if (buckets_.empty()) {
            return std::nullopt;
        }
        auto& chain = buckets_[bucket(key)];
        auto previous = chain.before_begin();
        for (auto it = chain.begin(); it != chain.end(); previous = it++) {
            if (it->first == key) {
                auto result = std::move(it->second);
                chain.erase_after(previous);
                --count_;
                return result;
            }
        }
        return std::nullopt;
    }

    // SB_FreeLocation removes entries individually without resetting the X_Table key allocator.
    // Linux 0x080a0750 | Windows 0x004babf0
    void clearEntries() {
        if (!count_) {
            return;
        }
        for (auto& chain : buckets_) {
            chain.clear();
        }
        count_ = 0;
    }

    HashTable emptyWithSameLayout() const {
        HashTable empty;
        empty.buckets_.resize(buckets_.size());
        empty.cursor_ = cursor_;
        return empty;
    }

    // Linux 0x080e3b20 | Windows 0x0050d630
    Key nextKey(Key current = 0) const {
        if (buckets_.empty()) {
            return 0;
        }
        std::size_t start = 0;
        if (current) {
            const auto n = bucket(current);
            const auto& chain = buckets_[n];
            for (auto it = chain.begin(); it != chain.end(); ++it) {
                if (it->first == current) {
                    if (++it != chain.end()) {
                        return it->first;
                    }
                    start = n + 1;
                    break;
                }
            }
            // ORIGINAL_BEHAVIOR: An unknown or previously removed key restarts iteration at bucket zero.
        }
        for (auto n = start; n < buckets_.size(); ++n) {
            if (!buckets_[n].empty()) {
                return buckets_[n].front().first;
            }
        }
        return 0;
    }

private:
    struct Header {
        Header() {
            accountRepresentedAllocation(0, 16);
        }

        Header(const Header&) : Header() {}

        Header& operator=(const Header&) = default;

        ~Header() {
            accountRepresentedRelease(0, 16);
        }
    } header_;

    using Pair = std::pair<Key, T>;
    // The Story directories have millions of buckets. A single head pointer
    // suffices since the duplicate check already walks to the insertion point.
    using Chain = std::forward_list<Pair, RecordAllocator<Pair, 0, 12>>;
    using Buckets = std::vector<Chain, RecordAllocator<Chain, 0, 4>>;
    Buckets buckets_;
    std::size_t count_ = 0;
    std::uint32_t cursor_ = 1;

    void swap(HashTable& other) noexcept {
        buckets_.swap(other.buckets_);
        std::swap(count_, other.count_);
        std::swap(cursor_, other.cursor_);
    }

    std::size_t bucket(Key key) const {
        return std::uint32_t(key) & (buckets_.size() - 1);
    }

    // Linux inlined in 0x080e3820 | Windows 0x0050d730
    void grow() {
        Buckets grown(4 * buckets_.size());
        for (auto& old : buckets_) {
            while (!old.empty()) {
                auto& chain = grown[std::uint32_t(old.front().first) & (grown.size() - 1)];
                // ORIGINAL_BEHAVIOR: Ordinary insert appends, but rehash prepends each old node.
                chain.splice_after(chain.before_begin(), old, old.before_begin());
            }
        }
        buckets_ = std::move(grown);
    }
};

} // namespace x3::system
