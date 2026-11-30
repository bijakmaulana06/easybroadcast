#pragma once
#include <functional>
#include <map>
#include <stdexcept>
#include <string>

#include <jsoncons/json.hpp>

#include "clock.hpp"
#include "contract_validator.hpp"

namespace eb {

/// Typed domain error thrown by command handlers and mapped to a structured IpcError envelope.
class CommandException : public std::runtime_error {
public:
    CommandException(std::string code, std::string message, bool retryable = false)
        : std::runtime_error(std::move(message)), code_(std::move(code)), retryable_(retryable) {}

    const std::string& code() const { return code_; }
    bool retryable() const { return retryable_; }

private:
    std::string code_;
    bool retryable_;
};

struct ObsStatus {
    bool pluginLoaded = false;
    std::string obsVersion;
    bool frontendReady = false;
    int ipcClientsConnected = 0;
};

/// Typed, allowlisted command execution. Nothing outside protocol::kAllowlistedCommands is ever
/// routed to a handler, and every request/response payload is schema-validated.
class CommandDispatcher {
public:
    using Handler = std::function<jsoncons::json(const jsoncons::json& payload)>;

    CommandDispatcher(const ContractValidator& validator, Clock clock);

    /// Throws std::invalid_argument if the command is not allowlisted.
    void registerHandler(const std::string& command, Handler handler);

    /// Takes the inner envelope JSON of an *authenticated* frame and returns the response envelope
    /// JSON. Never throws.
    std::string dispatch(const std::string& envelopeJson) const;

private:
    const ContractValidator& validator_;
    Clock clock_;
    std::map<std::string, Handler> handlers_;
};

struct BuiltinContext {
    std::string mode;  // "standalone-host" | "obs-plugin"
    std::int64_t startTimeMs = 0;
    std::function<ObsStatus()> obsStatus;  // must be thread-safe
};

/// Registers system.ping, system.getStatus and obs.getPluginStatus.
void registerBuiltinHandlers(CommandDispatcher& dispatcher, const BuiltinContext& ctx, Clock clock);

}  // namespace eb
