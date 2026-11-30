#pragma once
#include <obs-frontend-api.h>
#include <obs.h>
#include <util/platform.h>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "production_backend.hpp"

namespace eb::obs {

/// Real OBS Studio 32.1.2 implementation of IProductionBackend.
/// Thread-safety:
///  - NamedPipeServer worker threads dispatch commands here; UI/frontend operations are
///    marshaled to the OBS UI thread via obs_queue_task(OBS_TASK_UI, ...) with bounded waits.
///  - Audio meters are sampled asynchronously via obs_volmeter_t callbacks into meterCache_.
///  - shutdown() must be called on OBS_FRONTEND_EVENT_EXIT / obs_module_unload before
///    OBS tears down its sources and outputs.
class ObsProductionBackend : public IProductionBackend {
public:
    ObsProductionBackend();
    ~ObsProductionBackend() override;
    ObsProductionBackend(const ObsProductionBackend&) = delete;
    ObsProductionBackend& operator=(const ObsProductionBackend&) = delete;

    void setEventSink(ProductionEventSink sink) override;

    /// Called from obs_frontend_add_event_callback on the OBS UI thread.
    void onFrontendEvent(enum obs_frontend_event event);
    /// Connects global OBS signals (volume, mute, source changes) and starts CPU tracker.
    void initialize();
    /// Detaches volmeters, disconnects signals, unblocks any waiting UI tasks.
    void shutdown();

    bool isShuttingDown() const { return shuttingDown_.load(); }

    // IProductionBackend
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
    struct MeterReading {
        int channels = 0;
        std::vector<double> magnitudeDb;
        std::vector<double> peakDb;
        std::vector<double> inputPeakDb;
        std::int64_t updatedAtMs = 0;
    };

    struct VolmeterEntry {
        obs_volmeter_t* meter = nullptr;
        std::string sourceUuid;
        ObsProductionBackend* owner = nullptr;
    };

    static void onGlobalSignal(void* param, const char* signal, calldata_t* data);
    static void onVolmeterData(void* param, const float magnitude[MAX_AUDIO_CHANNELS],
                               const float peak[MAX_AUDIO_CHANNELS],
                               const float inputPeak[MAX_AUDIO_CHANNELS]);

    void runOnUiThread(const std::function<void()>& fn);
    void emit(const std::string& eventType, const jsoncons::json& data);
    void ensureVolmetersForAudioSources();
    void destroyAllVolmeters();

    std::atomic<bool> shuttingDown_{false};
    std::atomic<bool> streamingStarting_{false};
    std::atomic<bool> streamingStopping_{false};
    std::atomic<bool> recordingStarting_{false};
    std::atomic<bool> recordingStopping_{false};

    std::mutex eventMutex_;
    ProductionEventSink eventSink_;

    std::mutex stateMutex_;
    std::condition_variable stateCv_;

    std::mutex meterMutex_;
    std::map<std::string, MeterReading> meterCache_;
    std::map<std::string, std::unique_ptr<VolmeterEntry>> volmeters_;

    std::mutex cpuMutex_;
    os_cpu_usage_info_t* cpuInfo_ = nullptr;
    bool signalsConnected_ = false;
};

}  // namespace eb::obs
