#pragma once
#include <mutex>
#include <string>
#include <vector>

#include "clock.hpp"
#include "production_backend.hpp"

namespace eb {

/// Deterministic in-memory implementation of IProductionBackend used for C++ unit tests
/// (both Windows and Linux) and standalone easybroadcast_native_host E2E verification.
class InMemoryProductionBackend : public IProductionBackend {
public:
    explicit InMemoryProductionBackend(Clock clock = systemNowMs);

    void setEventSink(ProductionEventSink sink) override;

    // Test hooks for failure-path verification
    void setSimulateStreamStartFailure(bool fail) {
        std::lock_guard<std::mutex> lock(mutex_);
        simulateStreamStartFailure_ = fail;
    }
    void setDeviceAvailable(const std::string& deviceId, bool available);
    void simulateUnexpectedStreamDrop(const std::string& errorMessage);

    jsoncons::json listScenes() override;
    jsoncons::json getActiveScene() override;
    jsoncons::json switchScene(const jsoncons::json& request) override;

    jsoncons::json listSources() override;
    jsoncons::json getSourceInfo(const jsoncons::json& request) override;
    jsoncons::json listSourcesForScene(const jsoncons::json& request) override;
    jsoncons::json getSourceVisibility(const jsoncons::json& request) override;
    jsoncons::json setSourceVisibility(const jsoncons::json& request) override;

    jsoncons::json listAudioSources() override;
    jsoncons::json getAudioSource(const jsoncons::json& request) override;
    jsoncons::json setAudioVolume(const jsoncons::json& request) override;
    jsoncons::json setAudioMute(const jsoncons::json& request) override;
    jsoncons::json listAudioDevices() override;

    jsoncons::json getOutputStatus() override;
    jsoncons::json startStreaming() override;
    jsoncons::json stopStreaming() override;
    jsoncons::json startRecording() override;
    jsoncons::json stopRecording() override;
    jsoncons::json startVirtualCam() override;
    jsoncons::json stopVirtualCam() override;

    jsoncons::json listDevices() override;
    jsoncons::json getSystemTelemetry() override;

private:
    struct SourceRec {
        std::string name;
        std::string uuid;
        std::string typeId;
        std::string unversionedTypeId;
        bool hasVideo = false;
        bool hasAudio = false;
        bool active = true;
        bool showing = true;
        int width = 0;
        int height = 0;
        std::string configuredDeviceId;
        std::string localFile;
        double volumeMul = 1.0;
        bool muted = false;
        int audioMixers = 0;
    };

    struct SceneItemRec {
        std::int64_t sceneItemId = 0;
        std::string sourceName;
        bool visible = true;
        bool locked = false;
        bool isGroup = false;
    };

    struct SceneRec {
        std::string name;
        std::string uuid;
        std::vector<SceneItemRec> items;
    };

    struct OsDevRec {
        std::string deviceId;
        std::string name;
        std::string kind;  // video_input | audio_input | audio_output
        bool isDefault = false;
        bool available = true;
    };

    void emit(const std::string& eventType, const jsoncons::json& data);
    SourceRec* findSource(const jsoncons::json& req);
    SceneRec* findScene(const jsoncons::json& req);
    bool isDeviceAvailableLocked(const std::string& deviceId) const;
    std::string deviceNameLocked(const std::string& deviceId) const;
    jsoncons::json audioSourceJsonLocked(const SourceRec& s) const;

    Clock clock_;
    mutable std::mutex mutex_;
    ProductionEventSink eventSink_;

    std::string activeSceneName_;
    std::vector<SceneRec> scenes_;
    std::vector<SourceRec> sources_;
    std::vector<OsDevRec> osDevices_;

    bool streamingActive_ = false;
    bool streamServiceConfigured_ = true;
    bool simulateStreamStartFailure_ = false;
    std::string streamLastError_;
    std::int64_t streamFrames_ = 0;

    bool recordingActive_ = false;
    std::string recordingLastPath_;
    std::int64_t recordingFrames_ = 0;

    bool virtualCamActive_ = false;
};

}  // namespace eb
