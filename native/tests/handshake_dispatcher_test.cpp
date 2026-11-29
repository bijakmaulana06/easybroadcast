#include <string>

#include <jsoncons/json.hpp>

#include "command_dispatcher.hpp"
#include "contract_validator.hpp"
#include "crypto.hpp"
#include "handshake.hpp"
#include "protocol.hpp"
#include "test_util.hpp"

using namespace eb;

namespace {

struct Harness {
    std::int64_t now = 1790000000000;
    ContractValidator validator{std::filesystem::path(EB_SCHEMAS_DIR)};
    NonceReplayCache replay{4, 60'000};
    CommandDispatcher dispatcher{validator, [this] { return now; }};
    SessionSecret secret;

    Harness() {
        secret.sessionId = "123e4567-e89b-42d3-a456-426614174000";
        fromHexLower32(std::string(64, 'a'), secret.secret);
        BuiltinContext ctx;
        ctx.mode = "standalone-host";
        ctx.startTimeMs = now - 500;
        ctx.obsStatus = [] { return ObsStatus{true, "32.1.2", true, 1}; };
        registerBuiltinHandlers(dispatcher, ctx, [this] { return now; });
    }

    std::string makeHello(const std::string& sid, const std::string& clientNonce, std::int64_t ts) const {
        jsoncons::json p(jsoncons::json_object_arg);
        p["protocolVersion"] = "1.0";
        p["clientName"] = "test";
        p["clientVersion"] = "0.1.0";
        p["sessionId"] = sid;
        p["clientNonce"] = clientNonce;
        p["clientTimestampMs"] = ts;
        return protocol::makeEnvelope("request", "auth.hello", p.to_string(), "", ts);
    }

    std::string makeAuth(const std::string& sid, const std::string& cn, const std::string& sn,
                         std::int64_t ts, const Bytes32& key) const {
        jsoncons::json p(jsoncons::json_object_arg);
        p["sessionId"] = sid;
        p["clientNonce"] = cn;
        p["serverNonce"] = sn;
        p["clientAuthTimestampMs"] = ts;
        p["clientProof"] = toHex(hmacSha256(key, protocol::clientProofInput(sid, cn, sn, ts)));
        return protocol::makeEnvelope("request", "auth.authenticate", p.to_string(), "", ts);
    }

    std::string sign(const std::string& cn, const std::string& sn, std::uint64_t seq,
                     const std::string& envJson, const Bytes32& key) const {
        jsoncons::json f(jsoncons::json_object_arg);
        f["seq"] = seq;
        f["direction"] = "c2s";
        f["envelopeJson"] = envJson;
        f["mac"] = toHex(hmacSha256(key, protocol::frameMacInput(secret.sessionId, cn, sn, "c2s", seq, envJson)));
        return f.to_string();
    }
};

}  // namespace

int main() {
    // 1. Happy path + s2c seq=1 auth.authenticated + signed ping/status/pluginStatus + allowlist rejection
    {
        Harness h;
        ServerSession sess(h.secret, h.replay, h.validator, h.dispatcher, [&] { return h.now; });
        const std::string cn(64, 'b');

        auto r1 = sess.onFrame(h.makeHello(h.secret.sessionId, cn, h.now));
        EB_CHECK(!r1.disconnect);
        EB_CHECK_EQ(r1.outPayloads.size(), static_cast<std::size_t>(1));
        EB_CHECK(sess.state() == ServerSession::State::AwaitingAuth);

        const auto chalEnv = jsoncons::json::parse(r1.outPayloads[0]);
        EB_CHECK_EQ(chalEnv["command"].as<std::string>(), std::string("auth.challenge"));
        const auto& chal = chalEnv["payload"];
        const std::string sn = chal["serverNonce"].as<std::string>();
        const std::string expectedSrvProof = toHex(hmacSha256(
            h.secret.secret,
            protocol::serverProofInput(h.secret.sessionId, cn, sn, chal["serverTimestampMs"].as<std::int64_t>())));
        EB_CHECK_EQ(chal["serverProof"].as<std::string>(), expectedSrvProof);

        auto r2 = sess.onFrame(h.makeAuth(h.secret.sessionId, cn, sn, h.now, h.secret.secret));
        EB_CHECK(!r2.disconnect);
        EB_CHECK(sess.state() == ServerSession::State::Authenticated);
        EB_CHECK_EQ(r2.outPayloads.size(), static_cast<std::size_t>(1));

        // First signed frame must be s2c seq 1 with auth.authenticated
        const auto authFrame = jsoncons::json::parse(r2.outPayloads[0]);
        EB_CHECK_EQ(authFrame["seq"].as<std::uint64_t>(), static_cast<std::uint64_t>(1));
        EB_CHECK_EQ(authFrame["direction"].as<std::string>(), std::string("s2c"));
        const auto authInner = jsoncons::json::parse(authFrame["envelopeJson"].as<std::string>());
        EB_CHECK_EQ(authInner["command"].as<std::string>(), std::string("auth.authenticated"));
        EB_CHECK(authInner["payload"]["authenticated"].as<bool>());

        // Signed system.ping (c2s seq 1 -> s2c seq 2)
        const std::string pingEnv =
            protocol::makeEnvelope("request", "system.ping", R"({"echo":"hi"})", "", h.now);
        auto r3 = sess.onFrame(h.sign(cn, sn, 1, pingEnv, h.secret.secret));
        EB_CHECK(!r3.disconnect);
        const auto pingFrame = jsoncons::json::parse(r3.outPayloads[0]);
        EB_CHECK_EQ(pingFrame["seq"].as<std::uint64_t>(), static_cast<std::uint64_t>(2));
        const auto pingInner = jsoncons::json::parse(pingFrame["envelopeJson"].as<std::string>());
        EB_CHECK_EQ(pingInner["payload"]["echo"].as<std::string>(), std::string("hi"));

        // Signed system.getStatus (c2s seq 2 -> s2c seq 3)
        auto r4 = sess.onFrame(h.sign(cn, sn, 2, protocol::makeEnvelope("request", "system.getStatus", "{}", "", h.now),
                                      h.secret.secret));
        EB_CHECK(!r4.disconnect);
        const auto stInner =
            jsoncons::json::parse(jsoncons::json::parse(r4.outPayloads[0])["envelopeJson"].as<std::string>());
        EB_CHECK_EQ(stInner["payload"]["mode"].as<std::string>(), std::string("standalone-host"));

        // Disallowed command -> COMMAND_NOT_ALLOWED error response, session stays up!
        auto r5 = sess.onFrame(h.sign(cn, sn, 3, protocol::makeEnvelope("request", "shell.exec", "{}", "", h.now),
                                      h.secret.secret));
        EB_CHECK(!r5.disconnect);
        const auto badInner =
            jsoncons::json::parse(jsoncons::json::parse(r5.outPayloads[0])["envelopeJson"].as<std::string>());
        EB_CHECK_EQ(badInner["error"]["code"].as<std::string>(), std::string("COMMAND_NOT_ALLOWED"));

        // Replay of c2s seq 3 -> immediate disconnect
        auto r6 = sess.onFrame(h.sign(cn, sn, 3, protocol::makeEnvelope("request", "system.ping", "{}", "", h.now),
                                      h.secret.secret));
        EB_CHECK(r6.disconnect);
        EB_CHECK_EQ(r6.failureCode, std::string("REPLAY_DETECTED"));
    }

    // 2. Pre-auth command -> UNAUTHORIZED + disconnect
    {
        Harness h;
        ServerSession sess(h.secret, h.replay, h.validator, h.dispatcher, [&] { return h.now; });
        auto r = sess.onFrame(protocol::makeEnvelope("request", "system.ping", "{}", "", h.now));
        EB_CHECK(r.disconnect);
        EB_CHECK_EQ(r.failureCode, std::string("UNAUTHORIZED"));
    }

    // 3. Wrong sessionId -> UNAUTHORIZED + disconnect
    {
        Harness h;
        ServerSession sess(h.secret, h.replay, h.validator, h.dispatcher, [&] { return h.now; });
        auto r = sess.onFrame(h.makeHello("00000000-0000-4000-8000-000000000000", std::string(64, 'c'), h.now));
        EB_CHECK(r.disconnect);
        EB_CHECK_EQ(r.failureCode, std::string("UNAUTHORIZED"));
    }

    // 4. Tampered clientProof -> UNAUTHORIZED + disconnect
    {
        Harness h;
        ServerSession sess(h.secret, h.replay, h.validator, h.dispatcher, [&] { return h.now; });
        const std::string cn(64, 'd');
        auto r1 = sess.onFrame(h.makeHello(h.secret.sessionId, cn, h.now));
        const std::string sn = jsoncons::json::parse(r1.outPayloads[0])["payload"]["serverNonce"].as<std::string>();
        Bytes32 wrongKey{};
        fromHexLower32(std::string(64, 'f'), wrongKey);
        auto r2 = sess.onFrame(h.makeAuth(h.secret.sessionId, cn, sn, h.now, wrongKey));
        EB_CHECK(r2.disconnect);
        EB_CHECK_EQ(r2.failureCode, std::string("UNAUTHORIZED"));
    }

    // 5. Nonce replay across sessions -> REPLAY_DETECTED
    {
        Harness h;
        const std::string cn(64, 'e');
        ServerSession s1(h.secret, h.replay, h.validator, h.dispatcher, [&] { return h.now; });
        EB_CHECK(!s1.onFrame(h.makeHello(h.secret.sessionId, cn, h.now)).disconnect);
        ServerSession s2(h.secret, h.replay, h.validator, h.dispatcher, [&] { return h.now; });
        auto r = s2.onFrame(h.makeHello(h.secret.sessionId, cn, h.now));
        EB_CHECK(r.disconnect);
        EB_CHECK_EQ(r.failureCode, std::string("REPLAY_DETECTED"));
    }

    // 6. Stale timestamp -> TIMESTAMP_OUT_OF_RANGE
    {
        Harness h;
        ServerSession sess(h.secret, h.replay, h.validator, h.dispatcher, [&] { return h.now; });
        auto r = sess.onFrame(h.makeHello(h.secret.sessionId, std::string(64, '1'), h.now - 31'000));
        EB_CHECK(r.disconnect);
        EB_CHECK_EQ(r.failureCode, std::string("TIMESTAMP_OUT_OF_RANGE"));
    }

    // 7. Concurrent slot -> CONNECTION_LIMIT_EXCEEDED
    {
        Harness h;
        ServerSession::Hooks hooks;
        hooks.tryAcquireSlot = [] { return false; };
        ServerSession sess(h.secret, h.replay, h.validator, h.dispatcher, [&] { return h.now; }, hooks);
        const std::string cn(64, '2');
        auto r1 = sess.onFrame(h.makeHello(h.secret.sessionId, cn, h.now));
        const std::string sn = jsoncons::json::parse(r1.outPayloads[0])["payload"]["serverNonce"].as<std::string>();
        auto r2 = sess.onFrame(h.makeAuth(h.secret.sessionId, cn, sn, h.now, h.secret.secret));
        EB_CHECK(r2.disconnect);
        EB_CHECK_EQ(r2.failureCode, std::string("CONNECTION_LIMIT_EXCEEDED"));
    }

    // 8. NonceReplayCache capacity & TTL eviction
    {
        NonceReplayCache cache(2, 1000);
        EB_CHECK(cache.checkAndInsert("n1", 100));
        EB_CHECK(cache.checkAndInsert("n2", 200));
        EB_CHECK(cache.checkAndInsert("n3", 300));  // evicts n1
        EB_CHECK_EQ(cache.size(), static_cast<std::size_t>(2));
        EB_CHECK(!cache.checkAndInsert("n3", 400));  // still present
        EB_CHECK(cache.checkAndInsert("n3", 1500));  // expired after >1000ms
    }

    EB_TEST_MAIN_END();
}
