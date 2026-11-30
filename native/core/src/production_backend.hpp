#pragma once
#include <functional>
#include <string>

#include <jsoncons/json.hpp>

#include "clock.hpp"
#include "command_dispatcher.hpp"
#include "contract_validator.hpp"

namespace eb {

/// Callback invoked by a backend when OBS or device state changes asynchronously.
/// Arguments: (eventType, dataJsonObject)
using ProductionEventSink = std::function<void(const std::string& eventType, const jsoncons::json& data)>;

/// Platform-independent interface for Phase 1 production commands.
/// Implemented by InMemoryProductionBackend (for standalone host & C++ tests) and
/// ObsProductionBackend (for the real OBS Studio 32.1.2 plugin).
class IProductionBackend {
public:
    virtual ~IProductionBackend() = default;

    virtual void setEventSink(ProductionEventSink sink) = 0;

    // Module B — Scene Controller
    virtual jsoncons::json listScenes() = 0;
    virtual jsoncons::json getActiveScene() = 0;
    virtual jsoncons::json switchScene(const jsoncons::json& request) = 0;

    // Module C — Source Controller
    virtual jsoncons::json listSources() = 0;
    virtual jsoncons::json getSourceInfo(const jsoncons::json& request) = 0;
    virtual jsoncons::json listSourcesForScene(const jsoncons::json& request) = 0;
    virtual jsoncons::json getSourceVisibility(const jsoncons::json& request) = 0;
    virtual jsoncons::json setSourceVisibility(const jsoncons::json& request) = 0;

    // Module D — Audio Controller
    virtual jsoncons::json listAudioSources() = 0;
    virtual jsoncons::json getAudioSource(const jsoncons::json& request) = 0;
    virtual jsoncons::json setAudioVolume(const jsoncons::json& request) = 0;
    virtual jsoncons::json setAudioMute(const jsoncons::json& request) = 0;
    virtual jsoncons::json listAudioDevices() = 0;

    // Module E — Output Controller
    virtual jsoncons::json getOutputStatus() = 0;
    virtual jsoncons::json startStreaming() = 0;
    virtual jsoncons::json stopStreaming() = 0;
    virtual jsoncons::json startRecording() = 0;
    virtual jsoncons::json stopRecording() = 0;
    virtual jsoncons::json startVirtualCam() = 0;
    virtual jsoncons::json stopVirtualCam() = 0;

    // Module F & G — Device Detection & System Telemetry
    virtual jsoncons::json listDevices() = 0;
    virtual jsoncons::json getSystemTelemetry() = 0;
};

/// Registers all 22 Phase 1 allowlisted command handlers on `dispatcher`.
void registerProductionHandlers(CommandDispatcher& dispatcher, IProductionBackend& backend);

}  // namespace eb
