#include "protocol.hpp"

#include <jsoncons/json.hpp>

#include "crypto.hpp"

namespace eb::protocol {

bool isAllowlisted(std::string_view command) {
    for (const auto& c : kAllowlistedCommands) {
        if (c == command) {
            return true;
        }
    }
    return false;
}

CommandSchemas schemasFor(std::string_view command) {
    if (command == "system.ping") return {"system-ping-request", "system-ping-response"};
    if (command == "system.getStatus") return {"empty-request", "system-getStatus-response"};
    if (command == "obs.getPluginStatus") return {"empty-request", "obs-getPluginStatus-response"};
    if (command == "scene.list") return {"empty-request", "scene-list-response"};
    if (command == "scene.getActive") return {"empty-request", "scene-getActive-response"};
    if (command == "scene.switch") return {"scene-switch-request", "scene-switch-response"};
    if (command == "source.list") return {"empty-request", "source-list-response"};
    if (command == "source.getInfo") return {"source-target-request", "source-getInfo-response"};
    if (command == "source.listForScene") return {"source-listForScene-request", "source-listForScene-response"};
    if (command == "source.getVisibility") return {"source-getVisibility-request", "source-getVisibility-response"};
    if (command == "source.setVisibility") return {"source-setVisibility-request", "source-setVisibility-response"};
    if (command == "audio.listSources") return {"empty-request", "audio-listSources-response"};
    if (command == "audio.getSource") return {"source-target-request", "audio-source-info"};
    if (command == "audio.setVolume") return {"audio-setVolume-request", "audio-setVolume-response"};
    if (command == "audio.setMute") return {"audio-setMute-request", "audio-setMute-response"};
    if (command == "audio.listDevices") return {"empty-request", "audio-listDevices-response"};
    if (command == "output.getStatus") return {"empty-request", "output-getStatus-response"};
    if (command == "output.startStreaming" || command == "output.stopStreaming") {
        return {"empty-request", "output-streaming-change-response"};
    }
    if (command == "output.startRecording" || command == "output.stopRecording") {
        return {"empty-request", "output-recording-change-response"};
    }
    if (command == "output.startVirtualCam" || command == "output.stopVirtualCam") {
        return {"empty-request", "output-virtualCam-change-response"};
    }
    if (command == "device.list") return {"empty-request", "device-list-response"};
    if (command == "system.getTelemetry") return {"empty-request", "system-getTelemetry-response"};
    return {nullptr, nullptr};
}

std::string serverProofInput(const std::string& sessionId, const std::string& clientNonce,
                             const std::string& serverNonce, std::int64_t serverTimestampMs) {
    return "eb-v1|srv|" + sessionId + "|" + clientNonce + "|" + serverNonce + "|" +
           std::to_string(serverTimestampMs);
}

std::string clientProofInput(const std::string& sessionId, const std::string& clientNonce,
                             const std::string& serverNonce, std::int64_t clientAuthTimestampMs) {
    return "eb-v1|cli|" + sessionId + "|" + clientNonce + "|" + serverNonce + "|" +
           std::to_string(clientAuthTimestampMs);
}

std::string frameMacInput(const std::string& sessionId, const std::string& clientNonce,
                          const std::string& serverNonce, std::string_view direction,
                          std::uint64_t seq, const std::string& envelopeJson) {
    return "eb-v1|msg|" + sessionId + "|" + clientNonce + "|" + serverNonce + "|" +
           std::string(direction) + "|" + std::to_string(seq) + "|" + envelopeJson;
}

std::string makeEnvelope(const std::string& kind, const std::string& command,
                         const std::string& payloadJson, const std::string& correlationId,
                         std::int64_t timestampMs) {
    jsoncons::json env(jsoncons::json_object_arg);
    env["protocolVersion"] = kProtocolVersion;
    env["messageId"] = "m" + randomHex(8);
    if (!correlationId.empty()) {
        env["correlationId"] = correlationId;
    }
    env["timestampMs"] = timestampMs;
    env["kind"] = kind;
    env["command"] = command;
    env["payload"] = jsoncons::json::parse(payloadJson);
    return env.to_string();
}

std::string makeErrorEnvelope(const std::string& command, const std::string& code,
                              const std::string& message, bool retryable,
                              const std::string& correlationId, std::int64_t timestampMs) {
    jsoncons::json env(jsoncons::json_object_arg);
    env["protocolVersion"] = kProtocolVersion;
    env["messageId"] = "m" + randomHex(8);
    env["correlationId"] = correlationId.empty() ? std::string("unknown__") : correlationId;
    env["timestampMs"] = timestampMs;
    env["kind"] = "response";
    env["command"] = command;
    env["payload"] = jsoncons::json(jsoncons::json_object_arg);
    jsoncons::json err(jsoncons::json_object_arg);
    err["code"] = code;
    err["message"] = message.substr(0, 400);
    err["retryable"] = retryable;
    env["error"] = std::move(err);
    return env.to_string();
}

}  // namespace eb::protocol
