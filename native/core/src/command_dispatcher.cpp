#include "command_dispatcher.hpp"

#include <regex>
#include <stdexcept>

#include "protocol.hpp"

namespace eb {

namespace {

std::string safeCorrelation(const jsoncons::json& j) {
    static const std::regex re("^[a-zA-Z0-9_-]{8,64}$");
    if (j.is_object() && j.contains("messageId") && j["messageId"].is_string()) {
        const std::string id = j["messageId"].as<std::string>();
        if (std::regex_match(id, re)) {
            return id;
        }
    }
    return "unknown__";
}

std::string firstError(const ValidationResult& r) {
    return r.errors.empty() ? std::string("invalid") : r.errors.front();
}

}  // namespace

CommandDispatcher::CommandDispatcher(const ContractValidator& validator, Clock clock)
    : validator_(validator), clock_(std::move(clock)) {}

void CommandDispatcher::registerHandler(const std::string& command, Handler handler) {
    if (!protocol::isAllowlisted(command)) {
        throw std::invalid_argument("command is not allowlisted: " + command);
    }
    handlers_[command] = std::move(handler);
}

std::string CommandDispatcher::dispatch(const std::string& envelopeJson) const {
    const std::int64_t now = clock_();
    jsoncons::json env;
    try {
        env = jsoncons::json::parse(envelopeJson);
    } catch (const std::exception&) {
        return protocol::makeErrorEnvelope("system.error", "INVALID_SCHEMA", "envelope is not valid JSON",
                                           false, "unknown__", now);
    }

    const std::string correlation = safeCorrelation(env);
    std::string command = "system.error";
    if (env.is_object() && env.contains("command") && env["command"].is_string()) {
        const std::string c = env["command"].as<std::string>();
        static const std::regex re("^[a-z]+\\.[a-zA-Z0-9]+$");
        if (c.size() <= 64 && std::regex_match(c, re)) {
            command = c;
        }
    }

    const ValidationResult envCheck = validator_.validate("ipc-envelope", env);
    if (!envCheck.valid) {
        return protocol::makeErrorEnvelope(command, "INVALID_SCHEMA", "envelope: " + firstError(envCheck), false,
                                           correlation, now);
    }
    if (env["kind"].as<std::string>() != "request") {
        return protocol::makeErrorEnvelope(command, "PROTOCOL_ERROR", "only requests are accepted", false,
                                           correlation, now);
    }
    if (!protocol::isAllowlisted(command)) {
        return protocol::makeErrorEnvelope(command, "COMMAND_NOT_ALLOWED", "command is not allowlisted", false,
                                           correlation, now);
    }

    const protocol::CommandSchemas schemas = protocol::schemasFor(command);
    const ValidationResult reqCheck = validator_.validate(schemas.request, env["payload"]);
    if (!reqCheck.valid) {
        return protocol::makeErrorEnvelope(command, "INVALID_SCHEMA", "payload: " + firstError(reqCheck), false,
                                           correlation, now);
    }

    const auto it = handlers_.find(command);
    if (it == handlers_.end()) {
        return protocol::makeErrorEnvelope(command, "INTERNAL_ERROR", "no handler registered", false, correlation,
                                           now);
    }

    jsoncons::json result;
    try {
        result = it->second(env["payload"]);
    } catch (const CommandException& ce) {
        return protocol::makeErrorEnvelope(command, ce.code(), ce.what(), ce.retryable(), correlation, now);
    } catch (const std::exception& e) {
        return protocol::makeErrorEnvelope(command, "INTERNAL_ERROR", e.what(), false, correlation, now);
    }

    // Never emit a response that violates its own contract.
    const ValidationResult resCheck = validator_.validate(schemas.response, result);
    if (!resCheck.valid) {
        return protocol::makeErrorEnvelope(command, "INTERNAL_ERROR", "response violated contract", false,
                                           correlation, now);
    }
    return protocol::makeEnvelope("response", command, result.to_string(), correlation, now);
}

void registerBuiltinHandlers(CommandDispatcher& dispatcher, const BuiltinContext& ctx, Clock clock) {
    dispatcher.registerHandler("system.ping", [clock](const jsoncons::json& payload) {
        jsoncons::json r(jsoncons::json_object_arg);
        r["pong"] = true;
        if (payload.contains("echo")) {
            r["echo"] = payload["echo"];
        }
        r["serverTimeMs"] = clock();
        return r;
    });

    dispatcher.registerHandler("system.getStatus", [ctx, clock](const jsoncons::json&) {
        jsoncons::json r(jsoncons::json_object_arg);
        r["service"] = "easybroadcast-native";
        r["version"] = protocol::kServerVersion;
        r["mode"] = ctx.mode;
        const std::int64_t up = clock() - ctx.startTimeMs;
        r["uptimeMs"] = up < 0 ? 0 : up;
        r["authenticated"] = true;
        return r;
    });

    dispatcher.registerHandler("obs.getPluginStatus", [ctx](const jsoncons::json&) {
        ObsStatus s;
        if (ctx.obsStatus) {
            s = ctx.obsStatus();
        }
        jsoncons::json r(jsoncons::json_object_arg);
        r["pluginLoaded"] = s.pluginLoaded;
        r["obsVersion"] = s.obsVersion;
        r["frontendReady"] = s.frontendReady;
        r["ipcClientsConnected"] = s.ipcClientsConnected;
        return r;
    });
}

}  // namespace eb
