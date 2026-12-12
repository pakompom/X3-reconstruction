#pragma once
#include "system/native_memory.hpp"

#include <cstddef>
#include <cstdint>

namespace x3::engine3d {

// The body loader reserves stable virtual addresses when B3DB initializes.
// Linux 0x08067ba0 | Windows 0x0048aac0 (B3DB_InitCatalogs)
class LoadRegion {
public:
    LoadRegion(std::size_t byteLimit, unsigned cls)
        : limit_(byteLimit), flags_(system::memoryClass(cls) | system::kVirtualMemory) {}

    LoadRegion(const LoadRegion&) = delete;
    LoadRegion& operator=(const LoadRegion&) = delete;
    ~LoadRegion();
    void reserve();
    void resize(std::size_t bytes);
    void decommit();

    std::byte* data() const {
        return data_;
    }

private:
    std::size_t limit_;
    std::size_t committed_{};
    std::uint32_t flags_;
    std::byte* data_{};
};

} // namespace x3::engine3d
