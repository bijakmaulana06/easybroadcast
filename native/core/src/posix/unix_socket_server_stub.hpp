#pragma once
#include <string>

#include "../transport.hpp"

namespace eb::posix {

/// Placeholder for the future Unix Domain Socket transport. It is intentionally NOT implemented:
/// start() reports `notImplemented` so nothing can mistake it for a working transport.
class UnixSocketServerStub : public ITransportServer {
public:
    TransportResult start() override {
        return TransportResult::unsupported("Unix Domain Socket transport is not implemented yet");
    }
    void stop() override {}
    bool running() const override { return false; }
    std::string transportName() const override { return "unix-domain-socket (not implemented)"; }
};

}  // namespace eb::posix
