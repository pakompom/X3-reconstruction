#pragma once

#include "heap_ref.hpp"
#include "system/native_memory.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace x3::story {

// All values in a directory use the same release operation. Only the key is per value.
using HeapRelease = std::shared_ptr<const std::function<void(std::uint32_t)>>;

struct HeapEntry {
    explicit HeapEntry(std::uint32_t savedId = 0) : id(savedId) {}

    ~HeapEntry() {
        if (release_) {
            (*release_)(id);
        }
    }

    HeapEntry(const HeapEntry&) = delete;
    HeapEntry& operator=(const HeapEntry&) = delete;
    HeapEntry(HeapEntry&&) noexcept = default;

    void registerAt(const HeapRelease& release, std::uint32_t key) {
        if (release_) {
            (*release_)(id);
        }
        release_ = release;
        id = key;
    }

    std::uint32_t id;

private:
    HeapRelease release_;
};

// StoryString in SV_SetString/SV_Release. Linux 0x080ade70, 0x080ad880 | Windows 0x004c5b50, 0x004c56a0
struct HeapString : HeapEntry {
    explicit HeapString(std::string value = {}, std::uint32_t savedId = 0)
        : HeapEntry(savedId), text(std::move(value)) {}

    HeapString(const HeapString&) = delete;

    HeapString(HeapString&& rhs) noexcept
        : HeapEntry(std::move(rhs)), text(std::move(rhs.text)), tracked_(std::exchange(rhs.tracked_, false)) {
    }

    ~HeapString() {
        releaseText();
    }

    void trackText() {
        if (tracked_) {
            return;
        }
        tracked_ = true;
        system::accountRepresentedAllocation(0, std::uint32_t(text.size() + 1));
    }

    // X_CopyStringN frees the old contents before allocating the replacement.
    // Linux 0x080cc4c0 | Windows 0x0050bc70
    void replaceText(std::string value) {
        releaseText();
        text = std::move(value);
        if (tracked_) {
            system::accountRepresentedAllocation(0, std::uint32_t(text.size() + 1));
        }
    }

    std::string text;

private:
    bool tracked_ = false;

    void releaseText() const {
        if (tracked_) {
            system::accountRepresentedRelease(
                0, std::uint32_t(std::char_traits<char>::length(text.c_str()) + 1));
        }
    }
};

using HeapStringRef = HeapRef<HeapString>;

} // namespace x3::story
