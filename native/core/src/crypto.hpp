#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace eb {

using Bytes32 = std::array<std::uint8_t, 32>;

/// FIPS 180-4 SHA-256.
Bytes32 sha256(const std::uint8_t* data, std::size_t len);
Bytes32 sha256(std::string_view s);

/// RFC 2104 HMAC-SHA256.
Bytes32 hmacSha256(const std::uint8_t* key, std::size_t keyLen, std::string_view message);
Bytes32 hmacSha256(const Bytes32& key, std::string_view message);

std::string toHex(const std::uint8_t* data, std::size_t len);
std::string toHex(const Bytes32& b);

/// Strict lowercase-hex decode. Returns false on odd length or any non [0-9a-f] character.
bool fromHexLower(std::string_view hex, std::vector<std::uint8_t>& out);
bool fromHexLower32(std::string_view hex, Bytes32& out);

/// Constant-time comparison. Different lengths compare unequal (length is not secret).
bool constantTimeEqual(std::string_view a, std::string_view b);

/// OS CSPRNG. Throws std::runtime_error on failure (never falls back to a weak source).
void randomBytes(std::uint8_t* out, std::size_t len);
std::string randomHex(std::size_t byteCount);
/// RFC 4122 version-4 UUID, lowercase.
std::string randomUuidV4();

/// Overwrites memory in a way the optimizer must not remove.
void secureZero(void* p, std::size_t len);

}  // namespace eb
