#pragma once
#include <string>

namespace eb {

/// Per-connection time limits (milliseconds).
struct TransportLimits {
    int handshakeTimeoutMs = 3'000;   ///< Whole pre-authentication handshake.
    int frameStallTimeoutMs = 5'000;  ///< A frame must complete this long after its first byte.
    int idleTimeoutMs = 45'000;       ///< No complete frame on an authenticated connection.
    int writeTimeoutMs = 5'000;
};

struct TransportResult {
    bool ok = true;
    bool notImplemented = false;
    std::string error;

    static TransportResult success() { return {}; }
    static TransportResult failure(std::string message) {
        TransportResult r;
        r.ok = false;
        r.error = std::move(message);
        return r;
    }
    static TransportResult unsupported(std::string message) {
        TransportResult r;
        r.ok = false;
        r.notImplemented = true;
        r.error = std::move(message);
        return r;
    }
};

/// Platform-neutral server transport. The protocol layer (framing, handshake, dispatch) never
/// touches OS APIs; each platform provides one implementation of this interface.
class ITransportServer {
public:
    virtual ~ITransportServer() = default;
    virtual TransportResult start() = 0;
    /// Stops accepting, disconnects clients and releases resources within a bounded time.
    virtual void stop() = 0;
    virtual bool running() const = 0;
    virtual std::string transportName() const = 0;
};

}  // namespace eb
