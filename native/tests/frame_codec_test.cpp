#include <string>
#include <vector>

#include "frame_codec.hpp"
#include "protocol.hpp"
#include "test_util.hpp"

using namespace eb;
using Status = FrameDecoder::Status;

static void pushStr(FrameDecoder& d, const std::string& s) {
    d.push(reinterpret_cast<const std::uint8_t*>(s.data()), s.size());
}

int main() {
    // round trip
    {
        FrameDecoder d(1024);
        pushStr(d, encodeFrame("hello"));
        std::string out;
        EB_CHECK(d.next(out) == Status::Frame);
        EB_CHECK_EQ(out, std::string("hello"));
        EB_CHECK(d.next(out) == Status::NeedMore);
        EB_CHECK(!d.hasPartial());
    }
    // one byte at a time (split header and body)
    {
        FrameDecoder d(1024);
        const std::string wire = encodeFrame("fragmented-payload");
        std::string out;
        int frames = 0;
        for (char c : wire) {
            d.push(reinterpret_cast<const std::uint8_t*>(&c), 1);
            if (d.next(out) == Status::Frame) {
                ++frames;
            }
        }
        EB_CHECK_EQ(frames, 1);
        EB_CHECK_EQ(out, std::string("fragmented-payload"));
    }
    // partial header, partial body are reported as partial
    {
        FrameDecoder d(1024);
        const std::string wire = encodeFrame("abcdef");
        pushStr(d, wire.substr(0, 2));
        std::string out;
        EB_CHECK(d.next(out) == Status::NeedMore);
        EB_CHECK(d.hasPartial());
        pushStr(d, wire.substr(2, 5));
        EB_CHECK(d.next(out) == Status::NeedMore);
        EB_CHECK(d.hasPartial());
        pushStr(d, wire.substr(7));
        EB_CHECK(d.next(out) == Status::Frame);
        EB_CHECK(!d.hasPartial());
    }
    // coalesced frames
    {
        FrameDecoder d(1024);
        pushStr(d, encodeFrame("one") + encodeFrame("two") + encodeFrame("three"));
        std::string out;
        EB_CHECK(d.next(out) == Status::Frame);
        EB_CHECK_EQ(out, std::string("one"));
        EB_CHECK(d.next(out) == Status::Frame);
        EB_CHECK_EQ(out, std::string("two"));
        EB_CHECK(d.next(out) == Status::Frame);
        EB_CHECK_EQ(out, std::string("three"));
        EB_CHECK(d.next(out) == Status::NeedMore);
    }
    // zero length rejected immediately, decoder stays poisoned
    {
        FrameDecoder d(1024);
        const std::string zero(4, '\0');
        pushStr(d, zero);
        std::string out;
        EB_CHECK(d.next(out) == Status::ZeroLength);
        pushStr(d, encodeFrame("ok"));
        EB_CHECK(d.next(out) == Status::ZeroLength);
    }
    // oversize rejected on the 4 header bytes alone (before any body arrives)
    {
        FrameDecoder d(protocol::kPreAuthMaxFrameBytes);
        const std::uint32_t len = static_cast<std::uint32_t>(protocol::kPreAuthMaxFrameBytes) + 1;
        std::string hdr = {static_cast<char>(len >> 24), static_cast<char>(len >> 16), static_cast<char>(len >> 8),
                           static_cast<char>(len)};
        pushStr(d, hdr);
        std::string out;
        EB_CHECK(d.next(out) == Status::TooLarge);
        EB_CHECK_EQ(d.bufferedBytes(), static_cast<std::size_t>(0));
    }
    // exact pre-auth limit accepted
    {
        FrameDecoder d(protocol::kPreAuthMaxFrameBytes);
        pushStr(d, encodeFrame(std::string(protocol::kPreAuthMaxFrameBytes, 'x')));
        std::string out;
        EB_CHECK(d.next(out) == Status::Frame);
        EB_CHECK_EQ(out.size(), protocol::kPreAuthMaxFrameBytes);
    }
    // post-auth limit is larger; changing the limit between frames takes effect
    {
        FrameDecoder d(protocol::kPreAuthMaxFrameBytes);
        pushStr(d, encodeFrame("small") + encodeFrame(std::string(protocol::kPreAuthMaxFrameBytes + 100, 'y')));
        std::string out;
        EB_CHECK(d.next(out) == Status::Frame);  // "small"
        d.setMaxFrameBytes(protocol::kPostAuthMaxFrameBytes);
        EB_CHECK(d.next(out) == Status::Frame);
        EB_CHECK_EQ(out.size(), protocol::kPreAuthMaxFrameBytes + 100);
    }
    {
        FrameDecoder d(protocol::kPostAuthMaxFrameBytes);
        const std::uint32_t len = static_cast<std::uint32_t>(protocol::kPostAuthMaxFrameBytes) + 1;
        std::string hdr = {static_cast<char>(len >> 24), static_cast<char>(len >> 16), static_cast<char>(len >> 8),
                           static_cast<char>(len)};
        pushStr(d, hdr);
        std::string out;
        EB_CHECK(d.next(out) == Status::TooLarge);
    }
    // huge declared length (0xFFFFFFFF) rejected
    {
        FrameDecoder d(protocol::kPostAuthMaxFrameBytes);
        pushStr(d, std::string(4, '\xff'));
        std::string out;
        EB_CHECK(d.next(out) == Status::TooLarge);
    }
    // wire format is big-endian
    {
        const std::string w = encodeFrame(std::string(258, 'z'));
        EB_CHECK_EQ(static_cast<unsigned char>(w[0]), 0);
        EB_CHECK_EQ(static_cast<unsigned char>(w[1]), 0);
        EB_CHECK_EQ(static_cast<unsigned char>(w[2]), 1);
        EB_CHECK_EQ(static_cast<unsigned char>(w[3]), 2);
    }

    EB_TEST_MAIN_END();
}
