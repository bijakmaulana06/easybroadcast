#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "clock.hpp"

namespace eb::protocol {

inline constexpr const char* kProtocolVersion = "1.0";
inline constexpr const char* kServerVersion = "0.1.0";

// Frame limits (bytes) — must match packages/contracts/src/types.ts.
inline constexpr std::size_t kPreAuthMaxFrameBytes = 16 * 1024;
inline constexpr std::size_t kPostAuthMaxFrameBytes = 1024 * 1024;

// Time windows (ms) — must match packages/contracts/src/types.ts.
inline constexpr std::int64_t kMaxClockSkewMs = 30'000;
inline constexpr int kHandshakeTimeoutMs = 3'000;
inline constexpr int kFrameStallTimeoutMs = 5'000;
inline constexpr int kIdleTimeoutMs = 45'000;
inline constexpr std::size_t kReplayCacheMaxEntries = 1024;
inline constexpr std::int64_t kReplayCacheTtlMs = 60'000;

/// Commands accepted after authentication. Anything else -> COMMAND_NOT_ALLOWED.
inline constexpr std::array<std::string_view, 25> kAllowlistedCommands = {
    "system.ping",
    "system.getStatus",
    "obs.getPluginStatus",
    "scene.list",
    "scene.getActive",
    "scene.switch",
    "source.list",
    "source.getInfo",
    "source.listForScene",
    "source.getVisibility",
    "source.setVisibility",
    "audio.listSources",
    "audio.getSource",
    "audio.setVolume",
    "audio.setMute",
    "audio.listDevices",
    "output.getStatus",
    "output.startStreaming",
    "output.stopStreaming",
    "output.startRecording",
    "output.stopRecording",
    "output.startVirtualCam",
    "output.stopVirtualCam",
    "device.list",
    "system.getTelemetry",
};

bool isAllowlisted(std::string_view command);

struct CommandSchemas {
    const char* request;
    const char* response;
};
/// Returns nullptr-members when the command has no schemas (i.e. is not allowlisted).
CommandSchemas schemasFor(std::string_view command);

// Canonical HMAC inputs — byte-for-byte identical to packages/contracts/src/crypto.ts.
std::string serverProofInput(const std::string& sessionId, const std::string& clientNonce,
                             const std::string& serverNonce, std::int64_t serverTimestampMs);
std::string clientProofInput(const std::string& sessionId, const std::string& clientNonce,
                             const std::string& serverNonce, std::int64_t clientAuthTimestampMs);
std::string frameMacInput(const std::string& sessionId, const std::string& clientNonce,
                          const std::string& serverNonce, std::string_view direction,
                          std::uint64_t seq, const std::string& envelopeJson);

/// Envelope builders (compact JSON). `payloadJson` must be a JSON object text.
std::string makeEnvelope(const std::string& kind, const std::string& command,
                         const std::string& payloadJson, const std::string& correlationId,
                         std::int64_t timestampMs);
std::string makeErrorEnvelope(const std::string& command, const std::string& code,
                              const std::string& message, bool retryable,
                              const std::string& correlationId, std::int64_t timestampMs);

}  // namespace eb::protocol
