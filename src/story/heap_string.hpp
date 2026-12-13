#pragma once

#include "heap_ref.hpp"
#include "system/native_memory.hpp"

#include <cstdint>
#include <string>
#include <utility>

namespace x3::story {

// StoryString in SV_SetString/SV_Release. Linux 0x080ade70, 0x080ad880 | Windows 0x004c5b50, 0x004c56a0
struct HeapString {
    explicit HeapString(std::string value = {}) : text(std::move(value)) {}

    HeapString(const HeapString&) = delete;

    HeapString(HeapString&& rhs) noexcept
        : text(std::move(rhs.text)), trackedBytes_(std::exchange(rhs.trackedBytes_, 0)) {}

    ~HeapString() {
        releaseText();
    }

    void trackText() noexcept {
        if (!trackedBytes_) {
            trackedBytes_ = std::uint32_t(text.size() + 1);
            system::accountRepresentedAllocation(0, trackedBytes_);
        }
    }

    // X_CopyStringN frees the old contents before allocating the replacement.
    // Linux 0x080cc4c0 | Windows 0x0050bc70
    void replaceText(std::string value) {
        const bool tracked = trackedBytes_ != 0;
        releaseText();
        text = std::move(value);
        if (tracked) {
            trackText();
        }
    }

    std::string text;

private:
    // ORIGINAL_DEVIATION: Debit the full allocation even if formatting truncates the
    // string at an embedded NUL. Using strlen leaves the suffix charged to Story.
    std::uint32_t trackedBytes_{};

    void releaseText() {
        if (trackedBytes_) {
            system::accountRepresentedRelease(0, std::exchange(trackedBytes_, 0));
        }
    }
};

using HeapStringRef = HeapRef<HeapString>;

} // namespace x3::story
