#include "named_pipe_server.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <regex>
#include <stdexcept>
#include <thread>
#include <vector>

#include "../contract_validator.hpp"
#include "../frame_codec.hpp"
#include "../handshake.hpp"
#include "../protocol.hpp"
#include "secure_token_store.hpp"
#include "win32_security.hpp"

namespace eb::win32 {

namespace {

using SteadyClock = std::chrono::steady_clock;

std::int64_t steadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(SteadyClock::now().time_since_epoch()).count();
}

std::string narrow(const std::wstring& w) {
    std::string s;
    s.reserve(w.size());
    for (wchar_t c : w) {
        s.push_back(static_cast<char>(c));  // SIDs are ASCII
    }
    return s;
}

std::wstring widen(const std::string& s) {
    std::wstring w;
    w.reserve(s.size());
    for (char c : s) {
        w.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
    }
    return w;
}

enum class IoStatus { Ok, Timeout, Closed, Stopped, Error };

}  // namespace

struct NamedPipeServer::Impl {
    NamedPipeServerConfig cfg;
    std::unique_ptr<ContractValidator> validator;
    std::unique_ptr<CommandDispatcher> dispatcher;
    std::unique_ptr<NonceReplayCache> replay;
    std::unique_ptr<SecureTokenStore> store;
    SessionInfo session;
    std::wstring pipeNameW;
    std::int64_t startMs = 0;

    HANDLE stopEvent = nullptr;
    HANDLE wakeEvent = nullptr;
    HANDLE pipes[2] = {nullptr, nullptr};
    std::thread threads[2];
    std::atomic<bool> running{false};
    std::atomic<bool> sessionActive{false};

    struct PendingEvent {
        std::string command;
        std::string payloadJson;
    };
    std::mutex eventMutex;
    std::deque<PendingEvent> eventQueue;

    std::mutex doneMutex;
    std::condition_variable doneCv;
    int doneCount = 0;

    void log(const std::string& m) const {
        if (cfg.log) {
            cfg.log(m);
        }
    }

    // ------------------------------------------------------------------ I/O helpers

    IoStatus readSome(HANDLE h, HANDLE evt, std::uint8_t* buf, DWORD cap, DWORD& got, std::int64_t timeoutMs) {
        got = 0;
        OVERLAPPED ov{};
        ov.hEvent = evt;
        ResetEvent(evt);
        if (!ReadFile(h, buf, cap, nullptr, &ov)) {
            const DWORD err = GetLastError();
            if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED || err == ERROR_NO_DATA) {
                return IoStatus::Closed;
            }
            if (err != ERROR_IO_PENDING) {
                return IoStatus::Error;
            }
            HANDLE waits[2] = {evt, stopEvent};
            const DWORD to = timeoutMs < 0 ? INFINITE : static_cast<DWORD>(std::min<std::int64_t>(timeoutMs, 0x7fffffff));
            const DWORD w = WaitForMultipleObjects(2, waits, FALSE, to);
            if (w != WAIT_OBJECT_0) {
                CancelIoEx(h, &ov);
                DWORD n = 0;
                const BOOL done = GetOverlappedResult(h, &ov, &n, TRUE);
                if (done && n > 0) {
                    got = n;
                    return IoStatus::Ok;  // data raced with the cancel; do not lose it
                }
                return w == WAIT_OBJECT_0 + 1 ? IoStatus::Stopped : IoStatus::Timeout;
            }
        }
        DWORD n = 0;
        if (!GetOverlappedResult(h, &ov, &n, FALSE)) {
            const DWORD err = GetLastError();
            return (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED) ? IoStatus::Closed : IoStatus::Error;
        }
        if (n == 0) {
            return IoStatus::Closed;
        }
        got = n;
        return IoStatus::Ok;
    }

    bool writeAll(HANDLE h, HANDLE evt, const std::string& data) {
        std::size_t off = 0;
        while (off < data.size()) {
            OVERLAPPED ov{};
            ov.hEvent = evt;
            ResetEvent(evt);
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(data.size() - off, 32768));
            if (!WriteFile(h, data.data() + off, chunk, nullptr, &ov)) {
                if (GetLastError() != ERROR_IO_PENDING) {
                    return false;
                }
                HANDLE waits[2] = {evt, stopEvent};
                const DWORD w = WaitForMultipleObjects(2, waits, FALSE, static_cast<DWORD>(cfg.limits.writeTimeoutMs));
                if (w != WAIT_OBJECT_0) {
                    CancelIoEx(h, &ov);
                    DWORD n = 0;
                    GetOverlappedResult(h, &ov, &n, TRUE);
                    return false;
                }
            }
            DWORD n = 0;
            if (!GetOverlappedResult(h, &ov, &n, FALSE) || n == 0) {
                return false;
            }
            off += n;
        }
        return true;
    }

    /// After sending a final error, give the peer a moment to read it before the pipe is disconnected
    /// (DisconnectNamedPipe discards unread data). Bounded to 500 ms.
    void lingerClose(HANDLE h, HANDLE evt) {
        const std::int64_t deadline = steadyMs() + 500;
        std::uint8_t sink[512];
        for (;;) {
            const std::int64_t left = deadline - steadyMs();
            if (left <= 0) {
                return;
            }
            DWORD got = 0;
            const IoStatus st = readSome(h, evt, sink, sizeof sink, got, left);
            if (st != IoStatus::Ok) {
                return;
            }
        }
    }

    // ------------------------------------------------------------------ connection handling

    SessionSecret sessionSecret() const {
        SessionSecret s;
        s.sessionId = session.sessionId;
        s.secret = session.secret;
        return s;
    }

    void serve(HANDLE h, HANDLE evt) {
        if (sessionActive.load()) {
            ServerSession tmp(sessionSecret(), *replay, *validator, *dispatcher, cfg.clock);
            const auto r = tmp.rejectConnectionLimit();
            for (const auto& p : r.outPayloads) {
                writeAll(h, evt, encodeFrame(p));
            }
            lingerClose(h, evt);
            log("connection rejected: session limit");
            return;
        }

        ServerSession::Hooks hooks;
        hooks.tryAcquireSlot = [this] {
            bool expected = false;
            return sessionActive.compare_exchange_strong(expected, true);
        };
        hooks.releaseSlot = [this] { sessionActive.store(false); };
        ServerSession sess(sessionSecret(), *replay, *validator, *dispatcher, cfg.clock, hooks);
        FrameDecoder dec(protocol::kPreAuthMaxFrameBytes);

        HANDLE writeEvt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        const auto cancelPendingRead = [&](OVERLAPPED& ov, bool& pending) {
            if (pending) {
                CancelIoEx(h, &ov);
                DWORD n = 0;
                GetOverlappedResult(h, &ov, &n, TRUE);
                pending = false;
            }
        };

        const std::int64_t connectTime = steadyMs();
        std::int64_t lastActivity = connectTime;
        bool partialActive = false;
        std::int64_t partialStart = 0;
        std::vector<std::uint8_t> buf(8192);
        OVERLAPPED readOv{};
        bool readPending = false;

        const auto flushEvents = [&]() -> bool {
            if (sess.state() != ServerSession::State::Authenticated) {
                return true;
            }
            std::deque<PendingEvent> local;
            {
                std::lock_guard<std::mutex> lock(eventMutex);
                local.swap(eventQueue);
                ResetEvent(wakeEvent);
            }
            for (const auto& ev : local) {
                const std::string signedFrame = sess.makeSignedEvent(ev.command, ev.payloadJson);
                if (!signedFrame.empty() && !writeAll(h, writeEvt, encodeFrame(signedFrame))) {
                    return false;
                }
            }
            return true;
        };

        for (;;) {
            // 1. Drain every complete frame already buffered.
            for (;;) {
                dec.setMaxFrameBytes(sess.maxFrameBytes());
                std::string frame;
                const FrameDecoder::Status st = dec.next(frame);
                if (st == FrameDecoder::Status::NeedMore) {
                    break;
                }
                if (st != FrameDecoder::Status::Frame) {
                    log(st == FrameDecoder::Status::ZeroLength ? "closing: zero-length frame"
                                                               : "closing: oversize frame");
                    cancelPendingRead(readOv, readPending);
                    CloseHandle(writeEvt);
                    return;
                }
                lastActivity = steadyMs();
                const ServerSession::Result r = sess.onFrame(frame);
                for (const auto& p : r.outPayloads) {
                    if (!writeAll(h, writeEvt, encodeFrame(p))) {
                        cancelPendingRead(readOv, readPending);
                        CloseHandle(writeEvt);
                        return;
                    }
                }
                if (r.disconnect) {
                    log("closing: " + (r.failureCode.empty() ? std::string("session ended") : r.failureCode));
                    cancelPendingRead(readOv, readPending);
                    lingerClose(h, writeEvt);
                    CloseHandle(writeEvt);
                    return;
                }
            }

            if (!flushEvents()) {
                cancelPendingRead(readOv, readPending);
                CloseHandle(writeEvt);
                return;
            }

            // 2. Frame-stall bookkeeping and deadlines.
            const std::int64_t now = steadyMs();
            if (dec.bufferedBytes() > 0) {
                if (!partialActive) {
                    partialActive = true;
                    partialStart = now;
                }
            } else {
                partialActive = false;
            }
            std::int64_t remaining = INT64_MAX;
            if (sess.state() != ServerSession::State::Authenticated) {
                remaining = std::min<std::int64_t>(remaining, connectTime + cfg.limits.handshakeTimeoutMs - now);
            } else {
                remaining = std::min<std::int64_t>(remaining, lastActivity + cfg.limits.idleTimeoutMs - now);
            }
            if (partialActive) {
                remaining = std::min<std::int64_t>(remaining, partialStart + cfg.limits.frameStallTimeoutMs - now);
            }
            if (remaining <= 0) {
                log("closing: deadline exceeded");
                cancelPendingRead(readOv, readPending);
                CloseHandle(writeEvt);
                return;
            }

            // 3. Issue overlapped read if none is pending, then wait for read, event wake, or stop.
            if (!readPending) {
                readOv = OVERLAPPED{};
                readOv.hEvent = evt;
                ResetEvent(evt);
                if (ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), nullptr, &readOv)) {
                    DWORD n = 0;
                    if (!GetOverlappedResult(h, &readOv, &n, FALSE) || n == 0) {
                        CloseHandle(writeEvt);
                        return;
                    }
                    dec.push(buf.data(), n);
                    continue;
                }
                const DWORD err = GetLastError();
                if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED || err == ERROR_NO_DATA) {
                    CloseHandle(writeEvt);
                    return;
                }
                if (err != ERROR_IO_PENDING) {
                    CloseHandle(writeEvt);
                    return;
                }
                readPending = true;
            }

            HANDLE waits[3] = {evt, wakeEvent, stopEvent};
            const DWORD to = static_cast<DWORD>(std::min<std::int64_t>(remaining, 0x7fffffff));
            const DWORD w = WaitForMultipleObjects(3, waits, FALSE, to);
            if (w == WAIT_OBJECT_0) {
                readPending = false;
                DWORD n = 0;
                if (!GetOverlappedResult(h, &readOv, &n, FALSE) || n == 0) {
                    CloseHandle(writeEvt);
                    return;
                }
                dec.push(buf.data(), n);
            } else if (w == WAIT_OBJECT_0 + 1) {
                if (!flushEvents()) {
                    cancelPendingRead(readOv, readPending);
                    CloseHandle(writeEvt);
                    return;
                }
            } else if (w == WAIT_TIMEOUT) {
                continue;  // deadline check at top of loop
            } else {
                cancelPendingRead(readOv, readPending);
                CloseHandle(writeEvt);
                return;
            }
        }
    }

    void worker(int slot) {
        HANDLE h = pipes[slot];
        HANDLE connectEvt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE ioEvt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        while (running.load() && WaitForSingleObject(stopEvent, 0) != WAIT_OBJECT_0) {
            OVERLAPPED ov{};
            ov.hEvent = connectEvt;
            ResetEvent(connectEvt);
            bool connected = false;
            if (ConnectNamedPipe(h, &ov)) {
                connected = true;
            } else {
                const DWORD err = GetLastError();
                if (err == ERROR_PIPE_CONNECTED) {
                    connected = true;
                } else if (err == ERROR_IO_PENDING) {
                    HANDLE waits[2] = {connectEvt, stopEvent};
                    const DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
                    if (w == WAIT_OBJECT_0) {
                        DWORD n = 0;
                        connected = GetOverlappedResult(h, &ov, &n, FALSE) != 0;
                    } else {
                        CancelIoEx(h, &ov);
                        DWORD n = 0;
                        GetOverlappedResult(h, &ov, &n, TRUE);
                        break;
                    }
                } else {
                    log("ConnectNamedPipe failed: " + std::to_string(err));
                    Sleep(100);
                }
            }
            if (connected) {
                try {
                    serve(h, ioEvt);
                } catch (const std::exception& e) {
                    log(std::string("serve exception: ") + e.what());
                }
            }
            DisconnectNamedPipe(h);
        }
        CloseHandle(connectEvt);
        CloseHandle(ioEvt);
        CloseHandle(h);
        pipes[slot] = nullptr;
        {
            std::lock_guard<std::mutex> lock(doneMutex);
            ++doneCount;
        }
        doneCv.notify_all();
    }
};

// ---------------------------------------------------------------------------------------------

NamedPipeServer::NamedPipeServer(NamedPipeServerConfig config) : impl_(std::make_shared<Impl>()) {
    impl_->cfg = std::move(config);
    if (!impl_->cfg.clock) {
        impl_->cfg.clock = systemNowMs;
    }
}

NamedPipeServer::~NamedPipeServer() { stop(); }

std::string NamedPipeServer::computePipeName(const std::string& suffix) {
    const std::string sid = narrow(currentUserSidString());
    const std::string hash = toHex(sha256(sid)).substr(0, 16);
    std::string name = "\\\\.\\pipe\\easybroadcast-ipc-v1-" + hash;
    if (!suffix.empty()) {
        name += "-" + suffix;
    }
    return name;
}

TransportResult NamedPipeServer::start() {
    Impl& s = *impl_;
    if (s.running.load()) {
        return TransportResult::failure("already running");
    }
    try {
        static const std::regex suffixRe("^[A-Za-z0-9_.-]{1,64}$");
        if (!s.cfg.pipeSuffix.empty() && !std::regex_match(s.cfg.pipeSuffix, suffixRe)) {
            return TransportResult::failure("invalid pipe suffix");
        }
        s.validator = std::make_unique<ContractValidator>(s.cfg.schemasDir);
        s.dispatcher = std::make_unique<CommandDispatcher>(*s.validator, s.cfg.clock);
        s.replay = std::make_unique<NonceReplayCache>(protocol::kReplayCacheMaxEntries, protocol::kReplayCacheTtlMs);
        s.startMs = s.cfg.clock();

        BuiltinContext ctx;
        ctx.mode = s.cfg.mode;
        ctx.startTimeMs = s.startMs;
        Impl* raw = &s;
        ctx.obsStatus = [raw] {
            ObsStatus st;
            if (raw->cfg.obsStatusProvider) {
                st = raw->cfg.obsStatusProvider();
            }
            st.ipcClientsConnected = raw->sessionActive.load() ? 1 : 0;
            return st;
        };
        registerBuiltinHandlers(*s.dispatcher, ctx, s.cfg.clock);
        if (s.cfg.productionBackend != nullptr) {
            registerProductionHandlers(*s.dispatcher, *s.cfg.productionBackend);
        }

        const std::filesystem::path runDir =
            s.cfg.runDir.empty() ? SecureTokenStore::defaultRunDir() : s.cfg.runDir;
        s.store = std::make_unique<SecureTokenStore>(runDir);
        s.store->prepareDirectory();

        const std::string pipeName = computePipeName(s.cfg.pipeSuffix);
        s.session = SecureTokenStore::generateSession(pipeName);
        s.pipeNameW = widen(pipeName);

        const std::wstring sid = currentUserSidString();
        SecurityAttributes sa(pipeSddl(sid));
        const DWORD mode = PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS;
        for (int i = 0; i < 2; ++i) {
            DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
            if (i == 0) {
                openMode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
            }
            s.pipes[i] = CreateNamedPipeW(s.pipeNameW.c_str(), openMode, mode, 2, 65536, 65536, 0, sa.get());
            if (s.pipes[i] == INVALID_HANDLE_VALUE) {
                const DWORD err = GetLastError();
                s.pipes[i] = nullptr;
                for (HANDLE& p : s.pipes) {
                    if (p != nullptr) {
                        CloseHandle(p);
                        p = nullptr;
                    }
                }
                return TransportResult::failure("CreateNamedPipeW failed (" + std::to_string(err) +
                                                (err == ERROR_ACCESS_DENIED ? ", pipe name already in use)" : ")"));
            }
        }

        // Publish the token only after the pipe exists, so a reader never sees a token without a pipe.
        s.store->publish(s.session);

        s.stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        s.wakeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        s.running.store(true);
        s.doneCount = 0;
        for (int i = 0; i < 2; ++i) {
            std::shared_ptr<Impl> keep = impl_;
            s.threads[i] = std::thread([keep, i] { keep->worker(i); });
        }
        s.log("listening on " + pipeName);
        return TransportResult::success();
    } catch (const std::exception& e) {
        for (HANDLE& p : s.pipes) {
            if (p != nullptr) {
                CloseHandle(p);
                p = nullptr;
            }
        }
        if (s.store) {
            s.store->removeSecure();
        }
        return TransportResult::failure(e.what());
    }
}

void NamedPipeServer::stop() {
    Impl& s = *impl_;
    if (!s.running.exchange(false)) {
        return;
    }
    SetEvent(s.stopEvent);
    s.store->removeSecure();  // clients must not find a token for a server that is going away

    bool allDone = false;
    {
        std::unique_lock<std::mutex> lock(s.doneMutex);
        allDone = s.doneCv.wait_for(lock, std::chrono::milliseconds(2000), [&] { return s.doneCount >= 2; });
    }
    for (auto& t : s.threads) {
        if (!t.joinable()) {
            continue;
        }
        if (allDone) {
            t.join();
        } else {
            t.detach();  // Impl stays alive through the thread's shared_ptr; OBS exit is never blocked
        }
    }
    if (!allDone) {
        s.log("stop: worker threads did not finish within 2000 ms; detached");
    }
}

bool NamedPipeServer::running() const { return impl_->running.load(); }
std::string NamedPipeServer::pipeName() const { return impl_->session.pipeName; }
std::filesystem::path NamedPipeServer::tokenPath() const { return impl_->store ? impl_->store->tokenPath() : std::filesystem::path(); }
int NamedPipeServer::authenticatedSessions() const { return impl_->sessionActive.load() ? 1 : 0; }

void NamedPipeServer::publishEvent(const std::string& command, const std::string& payloadJson) {
    Impl& s = *impl_;
    if (!s.running.load() || !s.sessionActive.load() || s.wakeEvent == nullptr) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(s.eventMutex);
        if (s.eventQueue.size() >= 256) {
            s.eventQueue.pop_front();
        }
        s.eventQueue.push_back({command, payloadJson});
        SetEvent(s.wakeEvent);
    }
}

}  // namespace eb::win32
