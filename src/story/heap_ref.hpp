#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace x3::story {

class StoryMemory;

struct HeapBlock {
    std::uint32_t strong = 1, id = 0;
    const StoryMemory* registeredWith = nullptr;
    void (*destroy)(HeapBlock*) noexcept;
    static void release(HeapBlock* block) noexcept;
};

// Only registered values need a directory link. Keep it alive while destroying the
// payload, since releasing a child can unlink another entry in the same bucket.
using HeapRelease = std::shared_ptr<const std::function<void(std::uint32_t)>>;

struct HeapNode : HeapBlock {
    HeapNode* next = nullptr;
    HeapRelease releaseEntry;

    HeapNode() = default;
    HeapNode(const HeapNode&) = delete;
    HeapNode& operator=(const HeapNode&) = delete;

    ~HeapNode() {
        if (releaseEntry) {
            (*releaseEntry)(id);
        }
    }
};

struct Array;
class Table;
struct HeapString;

template <class T>
using HeapHeader =
    std::conditional_t<std::is_same_v<T, Array> || std::is_same_v<T, Table> || std::is_same_v<T, HeapString>,
                       HeapNode, HeapBlock>;

// The 64-bit Value stores its type in the low four bits of a HeapStorage address.
inline constexpr std::size_t kHeapAlignment = sizeof(void*) == 8 ? 16 : alignof(HeapBlock);

template <class T> struct alignas(std::max(kHeapAlignment, alignof(T))) HeapStorage final : HeapHeader<T> {
    T value;

    static void destroyValue(HeapBlock* p) noexcept {
        delete static_cast<HeapStorage*>(p);
    }

    template <class... Args> explicit HeapStorage(Args&&... args) : value(std::forward<Args>(args)...) {
        this->destroy = destroyValue;
    }
};

// A view borrows the tagged cell's strong reference. Copying a HeapRef takes ownership.
// The VM and its heap directories are confined to the game thread.
template <class T> struct HeapView {
    using Element = T;
    HeapBlock* block = nullptr;

    T* get() const noexcept {
        return block ? &static_cast<HeapStorage<T>*>(block)->value : nullptr;
    }

    T& operator*() const noexcept {
        return *get();
    }

    T* operator->() const noexcept {
        return get();
    }

    explicit operator bool() const noexcept {
        return block != nullptr;
    }

    long use_count() const noexcept {
        return block ? block->strong : 0;
    }

    friend bool operator==(HeapView, HeapView) = default;
};

template <class T> class HeapRef : public HeapView<T> {
    using View = HeapView<T>;

public:
    HeapRef() noexcept = default;

    HeapRef(std::nullptr_t) noexcept {}

    HeapRef(View value) noexcept : View(value) {
        if (this->block) {
            ++this->block->strong;
        }
    }

    HeapRef(const HeapRef& other) noexcept : HeapRef(View(other)) {}

    HeapRef(HeapRef&& other) noexcept : View{std::exchange(other.block, nullptr)} {}

    HeapRef& operator=(HeapRef other) noexcept {
        std::swap(this->block, other.block);
        return *this;
    }

    ~HeapRef() {
        if (this->block) {
            HeapBlock::release(this->block);
        }
    }

    template <class... Args> static HeapRef make(Args&&... args) {
        static_assert(alignof(HeapStorage<T>) >= kHeapAlignment);
        HeapRef result;
        result.block = new HeapStorage<T>(std::forward<Args>(args)...);
        return result;
    }
};

template <class T, class... Args> HeapRef<T> makeHeapRef(Args&&... args) {
    return HeapRef<T>::make(std::forward<Args>(args)...);
}

} // namespace x3::story
