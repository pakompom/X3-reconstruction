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
        : HeapEntry(std::move(rhs)), text(std::move(rhs.text)),
          trackedBytes_(std::exchange(rhs.trackedBytes_, 0)) {}

    ~HeapString() {
        releaseText();
    }

    void trackText() {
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
