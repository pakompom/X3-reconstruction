#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace x3::save {

// A cursor over uncompressed XFile bytes. A span returned by bytes() remains
// valid until the next read. A short read sets the sticky error flag.
class Reader {
public:
    using Source = std::function<std::size_t(std::span<std::uint8_t>)>;

    explicit Reader(std::span<const std::uint8_t> data) : input_(data) {}

    explicit Reader(Source source, std::size_t readAhead = 0);

    std::span<const std::uint8_t> bytes(std::size_t size);
    bool cookie(std::string_view expected);
    // A u32 byte count followed by text. Consume the full count even for an embedded NUL.
    bool text(std::string& value, std::uint32_t maximum = UINT32_MAX, bool keepPartial = false);

    std::uint8_t u8() {
        return integer<1>();
    }

    // Linux 0x080dc850 | Windows inlined in GS_LoadGame 0x00418510
    std::uint16_t u16() {
        return integer<2>();
    }

    // Linux 0x080dc810 | Windows 0x00506f30
    std::uint32_t u32() {
        return integer<4>();
    }

    bool good() const {
        return good_;
    }

    std::size_t position() const {
        return position_;
    }

private:
    // STOR alternates one-byte tags and four-byte words millions of times.
    // A truncated big-endian field retains its high bytes and zero-fills the rest.
    template <unsigned N> std::uint32_t integer() {
        const auto part = available_ >= N ? consume(N) : bytes(N);
        std::uint32_t value = 0;
        for (unsigned i = 0; i < N; ++i) {
            value = (value << 8) | (i < part.size() ? part[i] : 0);
        }
        return value;
    }

    std::span<const std::uint8_t> consume(std::size_t size) {
        auto part = std::span(scratch_).subspan(scratch_.size() - available_, size);
        available_ -= size;
        position_ += size;
        return part;
    }

    Source source_;
    std::span<const std::uint8_t> input_;
    std::vector<std::uint8_t> scratch_;
    std::size_t readAhead_ = 0;
    std::size_t available_ = 0;
    std::size_t position_ = 0;
    bool good_ = true;
};

class Writer {
public:
    using Sink = std::function<bool(std::span<const std::uint8_t>)>;
    explicit Writer(Sink sink);
    explicit Writer(std::vector<std::uint8_t>& target);
    void bytes(std::span<const std::uint8_t> data);
    void cookie(std::string_view value);
    bool text(std::string_view value, std::uint32_t maximum);
    void assetName(std::string_view name);
    void u8(std::uint8_t value);
    void u16(std::uint16_t value);
    void u32(std::uint32_t value);
    // A length that the retail reader cannot represent invalidates the stream.
    std::uint32_t checkedSize(std::size_t size, std::uint32_t maximum = UINT32_MAX);

    std::int32_t checkedCount(std::size_t count) {
        return static_cast<std::int32_t>(checkedSize(count, INT32_MAX));
    }

    bool good() const {
        return good_;
    }

private:
    Sink sink_;
    bool good_ = true;
};

} // namespace x3::save
