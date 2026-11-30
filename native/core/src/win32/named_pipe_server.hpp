#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include "../clock.hpp"
#include "../command_dispatcher.hpp"
#include "../production_backend.hpp"
#include "../transport.hpp"

namespace eb::win32 {

struct NamedPipeServerConfig {
    std::filesystem::path runDir;      ///< Empty -> %LOCALAPPDATA%\EasyBroadcast\run
    std::filesystem::path schemasDir;  ///< packages/contracts/schemas
    std::string pipeSuffix;            ///< Optional [A-Za-z0-9_.-]{1,64}; isolates test instances.
    std::string mode = "standalone-host";  ///< "standalone-host" | "obs-plugin"
    std::function<ObsStatus()> obsStatusProvider;  ///< Optional. ipcClientsConnected is filled in.
    IProductionBackend* productionBackend = nullptr;  ///< Optional Phase 1 backend (non-owning; must outlive server).
    TransportLimits limits;
    Clock clock = systemNowMs;
    std::function<void(const std::string&)> log;  ///< Optional diagnostic sink.
};

/// Windows Named Pipe server (the native side of the IPC channel).
///
/// Security properties (see docs/architecture/ipc-protocol.md):
///  - protected DACL: SYSTEM + current user SID only;
///  - FILE_FLAG_FIRST_PIPE_INSTANCE on creation (fails closed if the name is already taken);
///  - PIPE_REJECT_REMOTE_CLIENTS;
///  - both pipe instances are created up-front and re-used (DisconnectNamedPipe), so the pipe name is
///    never unowned while the server runs;
///  - at most one authenticated session; handshake / frame-stall / idle deadlines.
class NamedPipeServer : public ITransportServer {
public:
    explicit NamedPipeServer(NamedPipeServerConfig config);
    ~NamedPipeServer() override;
    NamedPipeServer(const NamedPipeServer&) = delete;
    NamedPipeServer& operator=(const NamedPipeServer&) = delete;

    TransportResult start() override;
    void stop() override;
    bool running() const override;
    std::string transportName() const override { return "windows-named-pipe"; }

    std::string pipeName() const;
    std::filesystem::path tokenPath() const;
    int authenticatedSessions() const;

    /// Queues a server-initiated event (e.g. "obs.event") for the active authenticated client.
    /// Non-blocking; drops oldest if bounded queue is full or no authenticated session is active.
    void publishEvent(const std::string& command, const std::string& payloadJson);

    /// Pipe name for the current user (+ optional suffix). Exposed for tests/tools.
    static std::string computePipeName(const std::string& suffix);

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace eb::win32
