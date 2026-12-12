#include "load_workspace.hpp"

#include "client/exit.hpp"

namespace x3::engine3d {

// B3DB_Shutdown. Linux 0x08067f80 | Windows 0x0048ae70
LoadRegion::~LoadRegion() {
    if (data_) {
        system::freeMemory(data_, committed_, flags_);
    }
}

void LoadRegion::reserve() {
    if (data_) {
        return;
    }
    data_ = static_cast<std::byte*>(system::allocateMemory(limit_, flags_ | system::kReserveMemory));
    if (!data_) {
        client::P_Leave(3);
    }
}

void LoadRegion::resize(std::size_t bytes) {
    reserve();
    if (bytes > limit_ || !system::reallocateMemory(data_, bytes, committed_, flags_)) {
        client::P_Leave(3);
    }
    committed_ = bytes;
}

void LoadRegion::decommit() {
    if (committed_) {
        system::freeMemory(data_, committed_, flags_ | system::kReserveMemory);
    }
    committed_ = 0;
}

} // namespace x3::engine3d
