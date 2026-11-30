#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace eb {

/// Incremental decoder for `uint32 big-endian length` + payload frames.
///
/// The length header is validated the moment its 4 bytes are available, against the *current*
/// maximum, before any payload bytes are buffered for that frame. The maximum can be changed
/// between frames (pre-auth 16 KiB -> post-auth 1 MiB).
class FrameDecoder {
public:
    enum class Status { NeedMore, Frame, ZeroLength, TooLarge };

    explicit FrameDecoder(std::size_t maxFrameBytes) : maxFrameBytes_(maxFrameBytes) {}

    void setMaxFrameBytes(std::size_t n) { maxFrameBytes_ = n; }
    std::size_t maxFrameBytes() const { return maxFrameBytes_; }

    /// Append received bytes. Callers must drain with next() after every push.
    void push(const std::uint8_t* data, std::size_t len);

    /// Extract the next complete frame payload. After ZeroLength/TooLarge the decoder is
    /// poisoned and every further call returns the same error.
    Status next(std::string& payload);

    /// True when bytes of an incomplete frame (header or body) are buffered.
    bool hasPartial() const { return !buffer_.empty() || poisoned_ != Status::NeedMore; }

    std::size_t bufferedBytes() const { return buffer_.size(); }

private:
    std::string buffer_;
    std::size_t maxFrameBytes_;
    Status poisoned_ = Status::NeedMore;
};

/// Encodes payload with a 4-byte big-endian length. Throws std::length_error if > 0xFFFFFFFF.
std::string encodeFrame(const std::string& payload);

}  // namespace eb
