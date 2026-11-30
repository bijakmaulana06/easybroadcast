#include "crypto.hpp"

#include <cstring>
#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace eb {

namespace {

constexpr std::uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline std::uint32_t rotr(std::uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

class Sha256Ctx {
public:
    Sha256Ctx() { reset(); }

    void reset() {
        state_ = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                  0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        bufLen_ = 0;
        total_ = 0;
    }

    void update(const std::uint8_t* data, std::size_t len) {
        total_ += len;
        while (len > 0) {
            const std::size_t take = std::min(len, buf_.size() - bufLen_);
            std::memcpy(buf_.data() + bufLen_, data, take);
            bufLen_ += take;
            data += take;
            len -= take;
            if (bufLen_ == buf_.size()) {
                block(buf_.data());
                bufLen_ = 0;
            }
        }
    }

    Bytes32 finish() {
        const std::uint64_t bitLen = total_ * 8;
        const std::uint8_t pad80 = 0x80;
        update(&pad80, 1);
        const std::uint8_t zero = 0;
        while (bufLen_ != 56) {
            update(&zero, 1);
        }
        std::uint8_t lenBytes[8];
        for (int i = 0; i < 8; ++i) {
            lenBytes[i] = static_cast<std::uint8_t>(bitLen >> (56 - 8 * i));
        }
        update(lenBytes, 8);
        Bytes32 out{};
        for (std::size_t i = 0; i < 8; ++i) {
            out[i * 4 + 0] = static_cast<std::uint8_t>(state_[i] >> 24);
            out[i * 4 + 1] = static_cast<std::uint8_t>(state_[i] >> 16);
            out[i * 4 + 2] = static_cast<std::uint8_t>(state_[i] >> 8);
            out[i * 4 + 3] = static_cast<std::uint8_t>(state_[i]);
        }
        return out;
    }

private:
    void block(const std::uint8_t* p) {
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<std::uint32_t>(p[i * 4]) << 24) |
                   (static_cast<std::uint32_t>(p[i * 4 + 1]) << 16) |
                   (static_cast<std::uint32_t>(p[i * 4 + 2]) << 8) |
                   static_cast<std::uint32_t>(p[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
        std::uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ (~e & g);
            const std::uint32_t t1 = h + S1 + ch + K[i] + w[i];
            const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t t2 = S0 + maj;
            h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        state_[0] += a; state_[1] += b; state_[2] += c; state_[3] += d;
        state_[4] += e; state_[5] += f; state_[6] += g; state_[7] += h;
    }

    std::array<std::uint32_t, 8> state_{};
    std::array<std::uint8_t, 64> buf_{};
    std::size_t bufLen_ = 0;
    std::uint64_t total_ = 0;
};

}  // namespace

Bytes32 sha256(const std::uint8_t* data, std::size_t len) {
    Sha256Ctx ctx;
    ctx.update(data, len);
    return ctx.finish();
}

Bytes32 sha256(std::string_view s) {
    return sha256(reinterpret_cast<const std::uint8_t*>(s.data()), s.size());
}

Bytes32 hmacSha256(const std::uint8_t* key, std::size_t keyLen, std::string_view message) {
    std::array<std::uint8_t, 64> k{};
    if (keyLen > k.size()) {
        const Bytes32 hk = sha256(key, keyLen);
        std::memcpy(k.data(), hk.data(), hk.size());
    } else if (keyLen > 0) {
        std::memcpy(k.data(), key, keyLen);
    }
    std::array<std::uint8_t, 64> ipad{}, opad{};
    for (std::size_t i = 0; i < 64; ++i) {
        ipad[i] = static_cast<std::uint8_t>(k[i] ^ 0x36);
        opad[i] = static_cast<std::uint8_t>(k[i] ^ 0x5c);
    }
    Sha256Ctx inner;
    inner.update(ipad.data(), ipad.size());
    inner.update(reinterpret_cast<const std::uint8_t*>(message.data()), message.size());
    const Bytes32 innerHash = inner.finish();
    Sha256Ctx outer;
    outer.update(opad.data(), opad.size());
    outer.update(innerHash.data(), innerHash.size());
    const Bytes32 out = outer.finish();
    secureZero(k.data(), k.size());
    secureZero(ipad.data(), ipad.size());
    secureZero(opad.data(), opad.size());
    return out;
}

Bytes32 hmacSha256(const Bytes32& key, std::string_view message) {
    return hmacSha256(key.data(), key.size(), message);
}

std::string toHex(const std::uint8_t* data, std::size_t len) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string s;
    s.resize(len * 2);
    for (std::size_t i = 0; i < len; ++i) {
        s[i * 2] = digits[data[i] >> 4];
        s[i * 2 + 1] = digits[data[i] & 0x0f];
    }
    return s;
}

std::string toHex(const Bytes32& b) { return toHex(b.data(), b.size()); }

bool fromHexLower(std::string_view hex, std::vector<std::uint8_t>& out) {
    if (hex.size() % 2 != 0) {
        return false;
    }
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    std::vector<std::uint8_t> tmp(hex.size() / 2);
    for (std::size_t i = 0; i < tmp.size(); ++i) {
        const int hi = nibble(hex[i * 2]);
        const int lo = nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        tmp[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    out = std::move(tmp);
    return true;
}

bool fromHexLower32(std::string_view hex, Bytes32& out) {
    if (hex.size() != 64) {
        return false;
    }
    std::vector<std::uint8_t> v;
    if (!fromHexLower(hex, v) || v.size() != 32) {
        return false;
    }
    std::memcpy(out.data(), v.data(), 32);
    return true;
}

bool constantTimeEqual(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        diff = static_cast<unsigned char>(diff | (static_cast<unsigned char>(a[i]) ^
                                                  static_cast<unsigned char>(b[i])));
    }
    return diff == 0;
}

void randomBytes(std::uint8_t* out, std::size_t len) {
#ifdef _WIN32
    const NTSTATUS st = BCryptGenRandom(nullptr, out, static_cast<ULONG>(len),
                                        BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (st != 0) {
        throw std::runtime_error("BCryptGenRandom failed");
    }
#else
    const int fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        throw std::runtime_error("cannot open /dev/urandom");
    }
    std::size_t got = 0;
    while (got < len) {
        const ssize_t n = ::read(fd, out + got, len - got);
        if (n <= 0) {
            ::close(fd);
            throw std::runtime_error("read from /dev/urandom failed");
        }
        got += static_cast<std::size_t>(n);
    }
    ::close(fd);
#endif
}

std::string randomHex(std::size_t byteCount) {
    std::vector<std::uint8_t> v(byteCount);
    randomBytes(v.data(), v.size());
    std::string s = toHex(v.data(), v.size());
    secureZero(v.data(), v.size());
    return s;
}

std::string randomUuidV4() {
    std::uint8_t b[16];
    randomBytes(b, sizeof b);
    b[6] = static_cast<std::uint8_t>((b[6] & 0x0f) | 0x40);
    b[8] = static_cast<std::uint8_t>((b[8] & 0x3f) | 0x80);
    const std::string h = toHex(b, sizeof b);
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) +
           "-" + h.substr(20, 12);
}

void secureZero(void* p, std::size_t len) {
#ifdef _WIN32
    SecureZeroMemory(p, len);
#else
    volatile unsigned char* vp = static_cast<volatile unsigned char*>(p);
    while (len--) {
        *vp++ = 0;
    }
#endif
}

}  // namespace eb
