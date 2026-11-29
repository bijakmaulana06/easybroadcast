#include "frame_codec.hpp"

#include <limits>
#include <stdexcept>

namespace eb {

void FrameDecoder::push(const std::uint8_t* data, std::size_t len) {
    if (poisoned_ != Status::NeedMore) {
        return;  // never buffer after a protocol violation
    }
    buffer_.append(reinterpret_cast<const char*>(data), len);
}

FrameDecoder::Status FrameDecoder::next(std::string& payload) {
    if (poisoned_ != Status::NeedMore) {
        return poisoned_;
    }
    if (buffer_.size() < 4) {
        return Status::NeedMore;
    }
    const auto b = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(buffer_[i])); };
    const std::uint32_t len = (b(0) << 24) | (b(1) << 16) | (b(2) << 8) | b(3);
    if (len == 0) {
        poisoned_ = Status::ZeroLength;
        buffer_.clear();
        return poisoned_;
    }
    if (len > maxFrameBytes_) {
        poisoned_ = Status::TooLarge;
        buffer_.clear();
        return poisoned_;
    }
    if (buffer_.size() < 4 + static_cast<std::size_t>(len)) {
        return Status::NeedMore;
    }
    payload.assign(buffer_, 4, len);
    buffer_.erase(0, 4 + static_cast<std::size_t>(len));
    return Status::Frame;
}

std::string encodeFrame(const std::string& payload) {
    if (payload.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw std::length_error("frame too large");
    }
    const auto len = static_cast<std::uint32_t>(payload.size());
    std::string out;
    out.reserve(4 + payload.size());
    out.push_back(static_cast<char>((len >> 24) & 0xff));
    out.push_back(static_cast<char>((len >> 16) & 0xff));
    out.push_back(static_cast<char>((len >> 8) & 0xff));
    out.push_back(static_cast<char>(len & 0xff));
    out.append(payload);
    return out;
}

}  // namespace eb
