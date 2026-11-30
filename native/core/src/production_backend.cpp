#include "production_backend.hpp"

namespace eb {

void registerProductionHandlers(CommandDispatcher& d, IProductionBackend& b) {
    d.registerHandler("scene.list", [&b](const jsoncons::json&) { return b.listScenes(); });
    d.registerHandler("scene.getActive", [&b](const jsoncons::json&) { return b.getActiveScene(); });
    d.registerHandler("scene.switch", [&b](const jsoncons::json& p) { return b.switchScene(p); });

    d.registerHandler("source.list", [&b](const jsoncons::json&) { return b.listSources(); });
    d.registerHandler("source.getInfo", [&b](const jsoncons::json& p) { return b.getSourceInfo(p); });
    d.registerHandler("source.listForScene", [&b](const jsoncons::json& p) { return b.listSourcesForScene(p); });
    d.registerHandler("source.getVisibility", [&b](const jsoncons::json& p) { return b.getSourceVisibility(p); });
    d.registerHandler("source.setVisibility", [&b](const jsoncons::json& p) { return b.setSourceVisibility(p); });

    d.registerHandler("audio.listSources", [&b](const jsoncons::json&) { return b.listAudioSources(); });
    d.registerHandler("audio.getSource", [&b](const jsoncons::json& p) { return b.getAudioSource(p); });
    d.registerHandler("audio.setVolume", [&b](const jsoncons::json& p) { return b.setAudioVolume(p); });
    d.registerHandler("audio.setMute", [&b](const jsoncons::json& p) { return b.setAudioMute(p); });
    d.registerHandler("audio.listDevices", [&b](const jsoncons::json&) { return b.listAudioDevices(); });

    d.registerHandler("output.getStatus", [&b](const jsoncons::json&) { return b.getOutputStatus(); });
    d.registerHandler("output.startStreaming", [&b](const jsoncons::json&) { return b.startStreaming(); });
    d.registerHandler("output.stopStreaming", [&b](const jsoncons::json&) { return b.stopStreaming(); });
    d.registerHandler("output.startRecording", [&b](const jsoncons::json&) { return b.startRecording(); });
    d.registerHandler("output.stopRecording", [&b](const jsoncons::json&) { return b.stopRecording(); });
    d.registerHandler("output.startVirtualCam", [&b](const jsoncons::json&) { return b.startVirtualCam(); });
    d.registerHandler("output.stopVirtualCam", [&b](const jsoncons::json&) { return b.stopVirtualCam(); });

    d.registerHandler("device.list", [&b](const jsoncons::json&) { return b.listDevices(); });
    d.registerHandler("system.getTelemetry", [&b](const jsoncons::json&) { return b.getSystemTelemetry(); });
}

}  // namespace eb
