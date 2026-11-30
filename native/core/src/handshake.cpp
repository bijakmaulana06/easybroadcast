#include "handshake.hpp"

#include <cstdlib>
#include <regex>

#include "protocol.hpp"

namespace eb {

// ---------------------------------------------------------------- NonceReplayCache

NonceReplayCache::NonceReplayCache(std::size_t maxEntries, std::int64_t ttlMs)
    : maxEntries_(maxEntries), ttlMs_(ttlMs) {}

void NonceReplayCache::evict(std::int64_t nowMs) {
    while (!order_.empty()) {
        const auto it = seen_.find(order_.front());
        if (it == seen_.end()) {
            order_.pop_front();
            continue;
        }
        if (nowMs - it->second > ttlMs_ || seen_.size() > maxEntries_) {
            seen_.erase(it);
            order_.pop_front();
        } else {
            break;
        }
    }
}

bool NonceReplayCache::checkAndInsert(const std::string& nonce, std::int64_t nowMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    evict(nowMs);
    if (seen_.count(nonce) != 0) {
        return false;
    }
    seen_[nonce] = nowMs;
    order_.push_back(nonce);
    // Hard bound: drop the oldest entries beyond capacity.
    while (seen_.size() > maxEntries_ && !order_.empty()) {
        seen_.erase(order_.front());
        order_.pop_front();
    }
    return true;
}

std::size_t NonceReplayCache::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return seen_.size();
}

// ---------------------------------------------------------------- ServerSession

namespace {

std::string correlationOf(const jsoncons::json& env) {
    static const std::regex re("^[a-zA-Z0-9_-]{8,64}$");
    if (env.is_object() && env.contains("messageId") && env["messageId"].is_string()) {
        const std::string id = env["messageId"].as<std::string>();
        if (std::regex_match(id, re)) {
            return id;
        }
    }
    return "unknown__";
}

std::string commandOf(const jsoncons::json& env) {
    static const std::regex re("^[a-z]+\\.[a-zA-Z0-9]+$");
    if (env.is_object() && env.contains("command") && env["command"].is_string()) {
        const std::string c = env["command"].as<std::string>();
        if (c.size() <= 64 && std::regex_match(c, re)) {
            return c;
        }
    }
    return "system.error";
}

bool skewOk(std::int64_t now, std::int64_t ts) {
    const std::int64_t d = now - ts;
    return (d < 0 ? -d : d) <= protocol::kMaxClockSkewMs;
}

}  // namespace

ServerSession::ServerSession(const SessionSecret& secret, NonceReplayCache& replayCache,
                             const ContractValidator& validator, const CommandDispatcher& dispatcher, Clock clock)
    : ServerSession(secret, replayCache, validator, dispatcher, std::move(clock), Hooks{}) {}

ServerSession::ServerSession(const SessionSecret& secret, NonceReplayCache& replayCache,
                             const ContractValidator& validator, const CommandDispatcher& dispatcher, Clock clock,
                             Hooks hooks)
    : secret_(secret),
      replay_(replayCache),
      validator_(validator),
      dispatcher_(dispatcher),
      clock_(std::move(clock)),
      hooks_(std::move(hooks)) {}

ServerSession::~ServerSession() {
    if (slotAcquired_) {
        hooks_.releaseSlot();
    }
    secureZero(secret_.secret.data(), secret_.secret.size());
}

std::size_t ServerSession::maxFrameBytes() const {
    return state_ == State::Authenticated ? protocol::kPostAuthMaxFrameBytes : protocol::kPreAuthMaxFrameBytes;
}

ServerSession::Result ServerSession::fail(const std::string& command, const std::string& code,
                                          const std::string& message, const std::string& correlationId) {
    state_ = State::Failed;
    Result r;
    r.disconnect = true;
    r.failureCode = code;
    r.outPayloads.push_back(protocol::makeErrorEnvelope(command, code, message, false, correlationId, clock_()));
    return r;
}

ServerSession::Result ServerSession::rejectConnectionLimit() {
    return fail("auth.hello", "CONNECTION_LIMIT_EXCEEDED", "another session is already active", "unknown__");
}

std::string ServerSession::signOutgoing(const std::string& envelopeJson) {
    const std::uint64_t seq = txSeq_++;
    const std::string mac = toHex(hmacSha256(
        secret_.secret, protocol::frameMacInput(secret_.sessionId, clientNonce_, serverNonce_, "s2c", seq, envelopeJson)));
    jsoncons::json frame(jsoncons::json_object_arg);
    frame["seq"] = seq;
    frame["direction"] = "s2c";
    frame["envelopeJson"] = envelopeJson;
    frame["mac"] = mac;
    return frame.to_string();
}

std::string ServerSession::makeSignedEvent(const std::string& command, const std::string& payloadJson) {
    if (state_ != State::Authenticated) {
        return {};
    }
    if (command == "obs.event" && !validator_.validate("obs-event", payloadJson).valid) {
        return {};
    }
    const std::string inner = protocol::makeEnvelope("event", command, payloadJson, "", clock_());
    return signOutgoing(inner);
}

ServerSession::Result ServerSession::onFrame(const std::string& payload) {
    if (state_ == State::Failed) {
        Result r;
        r.disconnect = true;
        r.failureCode = "SESSION_FAILED";
        return r;
    }
    if (state_ == State::Authenticated) {
        return onSignedFrame(payload);
    }

    // Pre-authentication: plain envelopes only.
    jsoncons::json env;
    try {
        env = jsoncons::json::parse(payload);
    } catch (const std::exception&) {
        return fail("system.error", "INVALID_SCHEMA", "frame is not valid JSON", "unknown__");
    }
    const std::string corr = correlationOf(env);
    const std::string cmd = commandOf(env);

    const ValidationResult envCheck = validator_.validate("ipc-envelope", env);
    if (!envCheck.valid) {
        return fail(cmd, "INVALID_SCHEMA", "envelope invalid", corr);
    }
    if (env["kind"].as<std::string>() != "request") {
        return fail(cmd, "PROTOCOL_ERROR", "only requests are accepted", corr);
    }

    if (state_ == State::AwaitingHello) {
        if (cmd != "auth.hello") {
            return fail(cmd, "UNAUTHORIZED", "authentication required", corr);
        }
        return onHello(env);
    }
    // AwaitingAuth
    if (cmd != "auth.authenticate") {
        return fail(cmd, "UNAUTHORIZED", "authentication required", corr);
    }
    return onAuthenticate(env);
}

ServerSession::Result ServerSession::onHello(const jsoncons::json& env) {
    const std::string corr = correlationOf(env);
    const jsoncons::json& p = env["payload"];
    const ValidationResult v = validator_.validate("auth-hello", p);
    if (!v.valid) {
        return fail("auth.hello", "INVALID_SCHEMA", "hello payload invalid", corr);
    }
    if (!constantTimeEqual(p["sessionId"].as<std::string>(), secret_.sessionId)) {
        return fail("auth.hello", "UNAUTHORIZED", "unknown session", corr);
    }
    const std::int64_t now = clock_();
    if (!skewOk(now, p["clientTimestampMs"].as<std::int64_t>())) {
        return fail("auth.hello", "TIMESTAMP_OUT_OF_RANGE", "clock skew too large", corr);
    }
    const std::string clientNonce = p["clientNonce"].as<std::string>();
    if (!replay_.checkAndInsert(clientNonce, now)) {
        return fail("auth.hello", "REPLAY_DETECTED", "nonce already used", corr);
    }

    clientNonce_ = clientNonce;
    serverNonce_ = randomHex(32);
    const std::int64_t serverTs = clock_();
    const std::string proof = toHex(hmacSha256(
        secret_.secret, protocol::serverProofInput(secret_.sessionId, clientNonce_, serverNonce_, serverTs)));

    jsoncons::json payload(jsoncons::json_object_arg);
    payload["protocolVersion"] = protocol::kProtocolVersion;
    payload["sessionId"] = secret_.sessionId;
    payload["serverNonce"] = serverNonce_;
    payload["serverTimestampMs"] = serverTs;
    payload["serverProof"] = proof;

    state_ = State::AwaitingAuth;
    Result r;
    r.outPayloads.push_back(protocol::makeEnvelope("response", "auth.challenge", payload.to_string(), corr, serverTs));
    return r;
}

ServerSession::Result ServerSession::onAuthenticate(const jsoncons::json& env) {
    const std::string corr = correlationOf(env);
    const jsoncons::json& p = env["payload"];
    const ValidationResult v = validator_.validate("auth-authenticate", p);
    if (!v.valid) {
        return fail("auth.authenticate", "INVALID_SCHEMA", "authenticate payload invalid", corr);
    }
    const bool idsMatch = constantTimeEqual(p["sessionId"].as<std::string>(), secret_.sessionId) &&
                          constantTimeEqual(p["clientNonce"].as<std::string>(), clientNonce_) &&
                          constantTimeEqual(p["serverNonce"].as<std::string>(), serverNonce_);
    if (!idsMatch) {
        return fail("auth.authenticate", "UNAUTHORIZED", "handshake mismatch", corr);
    }
    const std::int64_t now = clock_();
    const std::int64_t ts = p["clientAuthTimestampMs"].as<std::int64_t>();
    if (!skewOk(now, ts)) {
        return fail("auth.authenticate", "TIMESTAMP_OUT_OF_RANGE", "clock skew too large", corr);
    }
    const std::string expected = toHex(hmacSha256(
        secret_.secret, protocol::clientProofInput(secret_.sessionId, clientNonce_, serverNonce_, ts)));
    if (!constantTimeEqual(expected, p["clientProof"].as<std::string>())) {
        return fail("auth.authenticate", "UNAUTHORIZED", "invalid proof", corr);
    }
    if (!hooks_.tryAcquireSlot()) {
        return fail("auth.authenticate", "CONNECTION_LIMIT_EXCEEDED", "another session is already active", corr);
    }
    slotAcquired_ = true;
    state_ = State::Authenticated;

    // auth.authenticated is the first *signed* frame (s2c seq 1), so the client can verify that the
    // acceptance really came from the key holder.
    jsoncons::json payload(jsoncons::json_object_arg);
    payload["authenticated"] = true;
    payload["serverVersion"] = protocol::kServerVersion;
    const std::string inner = protocol::makeEnvelope("response", "auth.authenticated", payload.to_string(), corr, clock_());
    Result r;
    r.outPayloads.push_back(signOutgoing(inner));
    return r;
}

ServerSession::Result ServerSession::onSignedFrame(const std::string& payload) {
    const auto failFrame = [&](const std::string& code) {
        state_ = State::Failed;
        Result r;
        r.disconnect = true;
        r.failureCode = code;
        return r;
    };

    jsoncons::json frame;
    try {
        frame = jsoncons::json::parse(payload);
    } catch (const std::exception&) {
        return failFrame("INVALID_SCHEMA");
    }
    if (!validator_.validate("signed-frame", frame).valid) {
        return failFrame("INVALID_SCHEMA");
    }
    if (frame["direction"].as<std::string>() != "c2s") {
        return failFrame("PROTOCOL_ERROR");
    }
    const std::uint64_t seq = frame["seq"].as<std::uint64_t>();
    if (seq != rxSeq_) {
        return failFrame("REPLAY_DETECTED");
    }
    const std::string envelopeJson = frame["envelopeJson"].as<std::string>();
    const std::string expected = toHex(hmacSha256(
        secret_.secret, protocol::frameMacInput(secret_.sessionId, clientNonce_, serverNonce_, "c2s", seq, envelopeJson)));
    if (!constantTimeEqual(expected, frame["mac"].as<std::string>())) {
        return failFrame("UNAUTHORIZED");
    }
    ++rxSeq_;

    Result r;
    r.outPayloads.push_back(signOutgoing(dispatcher_.dispatch(envelopeJson)));
    return r;
}

}  // namespace eb
