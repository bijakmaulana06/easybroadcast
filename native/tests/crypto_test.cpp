#include <regex>
#include <set>
#include <string>
#include <vector>

#include "crypto.hpp"
#include "test_util.hpp"

using namespace eb;

static std::string hmacHex(const std::string& key, const std::string& msg) {
    return toHex(hmacSha256(reinterpret_cast<const std::uint8_t*>(key.data()), key.size(), msg));
}

int main() {
    // FIPS 180-4 vectors
    EB_CHECK_EQ(toHex(sha256("")), std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    EB_CHECK_EQ(toHex(sha256("abc")), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    EB_CHECK_EQ(toHex(sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
                std::string("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    EB_CHECK_EQ(toHex(sha256(std::string(1000000, 'a'))),
                std::string("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));

    // RFC 4231 test cases 1, 2, 3, 6
    EB_CHECK_EQ(hmacHex(std::string(20, '\x0b'), "Hi There"),
                std::string("b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"));
    EB_CHECK_EQ(hmacHex("Jefe", "what do ya want for nothing?"),
                std::string("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
    EB_CHECK_EQ(hmacHex(std::string(20, '\xaa'), std::string(50, '\xdd')),
                std::string("773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe"));
    EB_CHECK_EQ(hmacHex(std::string(131, '\xaa'), "Test Using Larger Than Block-Size Key - Hash Key First"),
                std::string("60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"));

    // hex helpers
    std::vector<std::uint8_t> v;
    EB_CHECK(fromHexLower("00ff10", v));
    EB_CHECK_EQ(v.size(), static_cast<std::size_t>(3));
    EB_CHECK(!fromHexLower("0G", v));
    EB_CHECK(!fromHexLower("ABCD", v));  // uppercase rejected
    EB_CHECK(!fromHexLower("abc", v));   // odd length
    Bytes32 b{};
    EB_CHECK(!fromHexLower32("ab", b));
    EB_CHECK(fromHexLower32(std::string(64, 'a'), b));
    EB_CHECK_EQ(b[0], static_cast<std::uint8_t>(0xaa));

    // constant-time compare
    EB_CHECK(constantTimeEqual("abc", "abc"));
    EB_CHECK(!constantTimeEqual("abc", "abd"));
    EB_CHECK(!constantTimeEqual("abc", "abcd"));
    EB_CHECK(constantTimeEqual("", ""));

    // CSPRNG: uniqueness + formats
    std::set<std::string> seen;
    for (int i = 0; i < 200; ++i) {
        seen.insert(randomHex(32));
    }
    EB_CHECK_EQ(seen.size(), static_cast<std::size_t>(200));
    EB_CHECK_EQ(randomHex(32).size(), static_cast<std::size_t>(64));
    const std::regex uuid("^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$");
    for (int i = 0; i < 50; ++i) {
        EB_CHECK(std::regex_match(randomUuidV4(), uuid));
    }

    // secureZero
    std::uint8_t buf[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    secureZero(buf, sizeof buf);
    EB_CHECK_EQ(buf[0] | buf[7], 0);

    EB_TEST_MAIN_END();
}
