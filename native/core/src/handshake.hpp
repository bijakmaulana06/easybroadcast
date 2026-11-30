#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "clock.hpp"
#include "command_dispatcher.hpp"
#include "contract_validator.hpp"
#include "crypto.hpp"

namespace eb {

/// Bounded, thread-safe cache of recently seen client nonces.
class NonceReplayCache {
public:
    NonceReplayCache(std::size_t maxEntries, std::int64_t ttlMs);

    /// Returns true when the nonce is fresh and was recorded; false when it is a replay.
    bool checkAndInsert(const std::string& nonce, std::int64_t nowMs);
    std::size_t size() const;

private:
    void evict(std::int64_t nowMs);

    mutable std::mutex mutex_;
    std::size_t maxEntries_;
    std::int64_t ttlMs_;
    std::unordered_map<std::string, std::int64_t> seen_;
    std::deque<std::string> order_;
};

struct SessionSecret {
    std::string sessionId;
    Bytes32 secret{};
};

struct ServerSessionHooks {
    /// Reserve the single authenticated-session slot. Returning false -> CONNECTION_LIMIT_EXCEEDED.
    std::function<bool()> tryAcquireSlot = [] { return true; };
    std::function<void()> releaseSlot = [] {};
};

/// Server side of one connection: 4-step mutual HMAC handshake, then signed/sequenced frames.
/// Pure logic (no I/O): the transport feeds decoded frame payloads and writes returned payloads.
class ServerSession {
public:
    enum class State { AwaitingHello, AwaitingAuth, Authenticated, Failed };

    struct Result {
        std::vector<std::string> outPayloads;  ///< Frame payloads to send, in order.
        bool disconnect = false;               ///< Close after sending outPayloads.
        std::string failureCode;               ///< Set when the session failed (for logs/tests).
    };

    using Hooks = ServerSessionHooks;

    ServerSession(const SessionSecret& secret, NonceReplayCache& replayCache, const ContractValidator& validator,
                  const CommandDispatcher& dispatcher, Clock clock);
    ServerSession(const SessionSecret& secret, NonceReplayCache& replayCache, const ContractValidator& validator,
                  const CommandDispatcher& dispatcher, Clock clock, Hooks hooks);
    ~ServerSession();
    ServerSession(const ServerSession&) = delete;
    ServerSession& operator=(const ServerSession&) = delete;

    Result onFrame(const std::string& payload);

    /// Wraps an outgoing server-initiated event in a signed s2c frame. Empty if not authenticated.
    std::string makeSignedEvent(const std::string& command, const std::string& payloadJson);

    /// Unauthenticated error + disconnect used when the transport refuses a connection.
    Result rejectConnectionLimit();

    State state() const { return state_; }
    std::size_t maxFrameBytes() const;

private:
    Result fail(const std::string& command, const std::string& code, const std::string& message,
                const std::string& correlationId);
    Result onHello(const jsoncons::json& env);
    Result onAuthenticate(const jsoncons::json& env);
    Result onSignedFrame(const std::string& payload);
    std::string signOutgoing(const std::string& envelopeJson);

    SessionSecret secret_;
    NonceReplayCache& replay_;
    const ContractValidator& validator_;
    const CommandDispatcher& dispatcher_;
    Clock clock_;
    Hooks hooks_;

    State state_ = State::AwaitingHello;
    bool slotAcquired_ = false;
    std::string clientNonce_;
    std::string serverNonce_;
    std::uint64_t txSeq_ = 1;
    std::uint64_t rxSeq_ = 1;
};

}  // namespace eb
