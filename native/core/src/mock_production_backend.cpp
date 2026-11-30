#include "mock_production_backend.hpp"

#include <algorithm>
#include <cmath>

namespace eb {

namespace {

double mulToDb(double mul) {
    if (mul <= 0.00001) {
        return -100.0;
    }
    const double db = 20.0 * std::log10(mul);
    return std::clamp(db, -100.0, 0.0);
}

double dbToMul(double db) {
    if (db <= -99.9) {
        return 0.0;
    }
    return std::clamp(std::pow(10.0, db / 20.0), 0.0, 1.0);
}

}  // namespace

InMemoryProductionBackend::InMemoryProductionBackend(Clock clock) : clock_(std::move(clock)) {
    activeSceneName_ = "Program Main";
    scenes_ = {
        {"Program Main",
         "10000000-0000-4000-8000-000000000001",
         {{1, "Main Camera", true, false, false},
          {2, "Lower Third", true, false, false},
          {3, "Host Mic", true, false, false}}},
        {"Presentation",
         "10000000-0000-4000-8000-000000000002",
         {{1, "Slide Deck", true, false, false},
          {2, "Main Camera", false, false, false},
          {3, "Host Mic", true, false, false}}},
        {"Standby", "10000000-0000-4000-8000-000000000003", {{1, "Standby Card", true, false, false}}},
    };

    sources_ = {
        {"Main Camera", "20000000-0000-4000-8000-000000000001", "dshow_input", "dshow_input", true, false, true, true,
         1920, 1080, "mock-cam-01", "", 1.0, false, 0},
        {"Slide Deck", "20000000-0000-4000-8000-000000000002", "window_capture", "window_capture", true, false, false,
         false, 1920, 1080, "", "", 1.0, false, 0},
        {"Lower Third", "20000000-0000-4000-8000-000000000003", "text_gdiplus_v3", "text_gdiplus", true, false, true,
         true, 800, 120, "", "", 1.0, false, 0},
        {"Standby Card", "20000000-0000-4000-8000-000000000004", "color_source_v3", "color_source", true, false, false,
         false, 1920, 1080, "", "", 1.0, false, 0},
        {"Host Mic", "20000000-0000-4000-8000-000000000005", "wasapi_input_capture", "wasapi_input_capture", false,
         true, true, true, 0, 0, "mock-mic-01", "", 0.85, false, 63},
        {"Program Audio", "20000000-0000-4000-8000-000000000006", "wasapi_output_capture", "wasapi_output_capture",
         false, true, true, true, 0, 0, "default", "", 1.0, false, 63},
        {"Missing Mic", "20000000-0000-4000-8000-000000000007", "wasapi_input_capture", "wasapi_input_capture", false,
         true, false, false, 0, 0, "disconnected-mic-99", "", 1.0, false, 63},
    };

    osDevices_ = {
        {"mock-cam-01", "Mock Studio Camera", "video_input", true, true},
        {"mock-mic-01", "Mock Broadcast Microphone", "audio_input", true, true},
        {"default", "Default Desktop Audio", "audio_output", true, true},
    };
}

void InMemoryProductionBackend::setEventSink(ProductionEventSink sink) {
    std::lock_guard<std::mutex> lock(mutex_);
    eventSink_ = std::move(sink);
}

void InMemoryProductionBackend::emit(const std::string& eventType, const jsoncons::json& data) {
    ProductionEventSink sinkCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sinkCopy = eventSink_;
    }
    if (sinkCopy) {
        sinkCopy(eventType, data);
    }
}

void InMemoryProductionBackend::setDeviceAvailable(const std::string& deviceId, bool available) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& d : osDevices_) {
            if (d.deviceId == deviceId) {
                d.available = available;
            }
        }
    }
    jsoncons::json d(jsoncons::json_object_arg);
    d["deviceId"] = deviceId;
    d["available"] = available;
    emit("device.availabilityChanged", d);
}

void InMemoryProductionBackend::simulateUnexpectedStreamDrop(const std::string& errorMessage) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        streamingActive_ = false;
        streamLastError_ = errorMessage;
    }
    jsoncons::json d(jsoncons::json_object_arg);
    d["error"] = errorMessage;
    d["unexpected"] = true;
    emit("output.streamingStopped", d);
}

InMemoryProductionBackend::SourceRec* InMemoryProductionBackend::findSource(const jsoncons::json& req) {
    const std::string byName =
        req.contains("sourceName") && req["sourceName"].is_string() ? req["sourceName"].as<std::string>() : "";
    const std::string byUuid =
        req.contains("sourceUuid") && req["sourceUuid"].is_string() ? req["sourceUuid"].as<std::string>() : "";
    for (auto& s : sources_) {
        if ((!byName.empty() && s.name == byName) || (!byUuid.empty() && s.uuid == byUuid)) {
            return &s;
        }
    }
    return nullptr;
}

InMemoryProductionBackend::SceneRec* InMemoryProductionBackend::findScene(const jsoncons::json& req) {
    const std::string byName =
        req.contains("sceneName") && req["sceneName"].is_string() ? req["sceneName"].as<std::string>() : "";
    const std::string byUuid =
        req.contains("sceneUuid") && req["sceneUuid"].is_string() ? req["sceneUuid"].as<std::string>() : "";
    for (auto& sc : scenes_) {
        if ((!byName.empty() && sc.name == byName) || (!byUuid.empty() && sc.uuid == byUuid)) {
            return &sc;
        }
    }
    return nullptr;
}

bool InMemoryProductionBackend::isDeviceAvailableLocked(const std::string& deviceId) const {
    if (deviceId.empty()) {
        return false;
    }
    for (const auto& d : osDevices_) {
        if (d.deviceId == deviceId && d.available) {
            return true;
        }
    }
    return false;
}

std::string InMemoryProductionBackend::deviceNameLocked(const std::string& deviceId) const {
    for (const auto& d : osDevices_) {
        if (d.deviceId == deviceId && d.available) {
            return d.name;
        }
    }
    return {};
}

jsoncons::json InMemoryProductionBackend::audioSourceJsonLocked(const SourceRec& s) const {
    jsoncons::json r(jsoncons::json_object_arg);
    r["name"] = s.name;
    r["uuid"] = s.uuid;
    r["typeId"] = s.typeId;
    r["volumeMul"] = s.volumeMul;
    r["volumeDb"] = mulToDb(s.volumeMul);
    r["muted"] = s.muted;
    r["active"] = s.active;
    r["audioMixers"] = s.audioMixers;
    if (s.configuredDeviceId.empty()) {
        r["configuredDeviceId"] = jsoncons::json::null();
        r["deviceAvailable"] = jsoncons::json::null();
    } else {
        r["configuredDeviceId"] = s.configuredDeviceId;
        r["deviceAvailable"] = isDeviceAvailableLocked(s.configuredDeviceId);
    }
    jsoncons::json meter(jsoncons::json_object_arg);
    meter["available"] = false;
    meter["channels"] = 0;
    meter["magnitudeDb"] = jsoncons::json::array();
    meter["peakDb"] = jsoncons::json::array();
    meter["inputPeakDb"] = jsoncons::json::array();
    meter["updatedAtMs"] = jsoncons::json::null();
    r["meter"] = std::move(meter);
    return r;
}

jsoncons::json InMemoryProductionBackend::listScenes() {
    std::lock_guard<std::mutex> lock(mutex_);
    jsoncons::json arr = jsoncons::json::array();
    for (std::size_t i = 0; i < scenes_.size(); ++i) {
        jsoncons::json item(jsoncons::json_object_arg);
        item["name"] = scenes_[i].name;
        item["uuid"] = scenes_[i].uuid;
        item["index"] = static_cast<std::int64_t>(i);
        item["itemCount"] = static_cast<std::int64_t>(scenes_[i].items.size());
        item["isActive"] = (scenes_[i].name == activeSceneName_);
        arr.push_back(std::move(item));
    }
    jsoncons::json r(jsoncons::json_object_arg);
    r["activeSceneName"] = activeSceneName_;
    r["previewSceneName"] = jsoncons::json::null();
    r["studioMode"] = false;
    r["scenes"] = std::move(arr);
    return r;
}

jsoncons::json InMemoryProductionBackend::getActiveScene() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& sc : scenes_) {
        if (sc.name == activeSceneName_) {
            jsoncons::json r(jsoncons::json_object_arg);
            r["name"] = sc.name;
            r["uuid"] = sc.uuid;
            r["itemCount"] = static_cast<std::int64_t>(sc.items.size());
            r["transitionName"] = "Fade";
            r["transitionDurationMs"] = 300;
            return r;
        }
    }
    throw CommandException("TARGET_NOT_FOUND", "Active scene missing");
}

jsoncons::json InMemoryProductionBackend::switchScene(const jsoncons::json& request) {
    std::string prev;
    std::string nextName;
    std::string nextUuid;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        SceneRec* target = findScene(request);
        if (target == nullptr) {
            throw CommandException("TARGET_NOT_FOUND", "Scene not found");
        }
        prev = activeSceneName_;
        activeSceneName_ = target->name;
        nextName = target->name;
        nextUuid = target->uuid;
    }
    jsoncons::json ev(jsoncons::json_object_arg);
    ev["sceneName"] = nextName;
    ev["sceneUuid"] = nextUuid;
    emit("scene.changed", ev);

    jsoncons::json r(jsoncons::json_object_arg);
    r["previousSceneName"] = prev;
    r["activeSceneName"] = nextName;
    r["activeSceneUuid"] = nextUuid;
    r["verified"] = true;
    return r;
}

jsoncons::json InMemoryProductionBackend::listSources() {
    std::lock_guard<std::mutex> lock(mutex_);
    jsoncons::json arr = jsoncons::json::array();
    for (const auto& s : sources_) {
        jsoncons::json item(jsoncons::json_object_arg);
        item["name"] = s.name;
        item["uuid"] = s.uuid;
        item["typeId"] = s.typeId;
        item["unversionedTypeId"] = s.unversionedTypeId;
        item["hasVideo"] = s.hasVideo;
        item["hasAudio"] = s.hasAudio;
        item["active"] = s.active;
        item["showing"] = s.showing;
        arr.push_back(std::move(item));
    }
    jsoncons::json r(jsoncons::json_object_arg);
    r["sources"] = std::move(arr);
    return r;
}

jsoncons::json InMemoryProductionBackend::getSourceInfo(const jsoncons::json& request) {
    std::lock_guard<std::mutex> lock(mutex_);
    const SourceRec* s = findSource(request);
    if (s == nullptr) {
        throw CommandException("TARGET_NOT_FOUND", "Source not found");
    }
    jsoncons::json r(jsoncons::json_object_arg);
    r["name"] = s->name;
    r["uuid"] = s->uuid;
    r["typeId"] = s->typeId;
    r["unversionedTypeId"] = s->unversionedTypeId;
    r["hasVideo"] = s->hasVideo;
    r["hasAudio"] = s->hasAudio;
    r["active"] = s->active;
    r["showing"] = s->showing;
    r["width"] = s->width;
    r["height"] = s->height;
    r["configuredDeviceId"] = s->configuredDeviceId.empty() ? jsoncons::json::null()
                                                            : jsoncons::json(s->configuredDeviceId);
    return r;
}

jsoncons::json InMemoryProductionBackend::listSourcesForScene(const jsoncons::json& request) {
    std::lock_guard<std::mutex> lock(mutex_);
    const SceneRec* sc = findScene(request);
    if (sc == nullptr) {
        throw CommandException("TARGET_NOT_FOUND", "Scene not found");
    }
    jsoncons::json arr = jsoncons::json::array();
    for (const auto& it : sc->items) {
        std::string uuid;
        std::string typeId = "unknown";
        for (const auto& s : sources_) {
            if (s.name == it.sourceName) {
                uuid = s.uuid;
                typeId = s.typeId;
                break;
            }
        }
        jsoncons::json row(jsoncons::json_object_arg);
        row["sceneItemId"] = it.sceneItemId;
        row["sourceName"] = it.sourceName;
        row["sourceUuid"] = uuid;
        row["sourceTypeId"] = typeId;
        row["visible"] = it.visible;
        row["locked"] = it.locked;
        row["isGroup"] = it.isGroup;
        arr.push_back(std::move(row));
    }
    jsoncons::json r(jsoncons::json_object_arg);
    r["sceneName"] = sc->name;
    r["sceneUuid"] = sc->uuid;
    r["items"] = std::move(arr);
    return r;
}

jsoncons::json InMemoryProductionBackend::getSourceVisibility(const jsoncons::json& request) {
    std::lock_guard<std::mutex> lock(mutex_);
    SceneRec* sc = findScene(request);
    if (sc == nullptr) {
        throw CommandException("TARGET_NOT_FOUND", "Scene not found");
    }
    const bool hasId = request.contains("sceneItemId");
    const std::int64_t targetId = hasId ? request["sceneItemId"].as<std::int64_t>() : -1;
    const std::string targetName =
        request.contains("sourceName") ? request["sourceName"].as<std::string>() : "";
    for (const auto& it : sc->items) {
        if ((hasId && it.sceneItemId == targetId) || (!targetName.empty() && it.sourceName == targetName)) {
            jsoncons::json r(jsoncons::json_object_arg);
            r["sceneName"] = sc->name;
            r["sceneItemId"] = it.sceneItemId;
            r["sourceName"] = it.sourceName;
            r["visible"] = it.visible;
            return r;
        }
    }
    throw CommandException("TARGET_NOT_FOUND", "Source not found in scene");
}

jsoncons::json InMemoryProductionBackend::setSourceVisibility(const jsoncons::json& request) {
    std::string sceneName;
    std::int64_t itemId = 0;
    std::string sourceName;
    const bool visible = request["visible"].as<bool>();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        SceneRec* sc = findScene(request);
        if (sc == nullptr) {
            throw CommandException("TARGET_NOT_FOUND", "Scene not found");
        }
        const bool hasId = request.contains("sceneItemId");
        const std::int64_t targetId = hasId ? request["sceneItemId"].as<std::int64_t>() : -1;
        const std::string targetName =
            request.contains("sourceName") ? request["sourceName"].as<std::string>() : "";
        SceneItemRec* found = nullptr;
        for (auto& it : sc->items) {
            if ((hasId && it.sceneItemId == targetId) || (!targetName.empty() && it.sourceName == targetName)) {
                found = &it;
                break;
            }
        }
        if (found == nullptr) {
            throw CommandException("TARGET_NOT_FOUND", "Source not found in scene");
        }
        found->visible = visible;
        sceneName = sc->name;
        itemId = found->sceneItemId;
        sourceName = found->sourceName;
    }
    jsoncons::json ev(jsoncons::json_object_arg);
    ev["sceneName"] = sceneName;
    ev["sceneItemId"] = itemId;
    ev["sourceName"] = sourceName;
    ev["visible"] = visible;
    emit("source.visibilityChanged", ev);

    jsoncons::json r(jsoncons::json_object_arg);
    r["sceneName"] = sceneName;
    r["sceneItemId"] = itemId;
    r["sourceName"] = sourceName;
    r["visible"] = visible;
    r["verified"] = true;
    return r;
}

jsoncons::json InMemoryProductionBackend::listAudioSources() {
    std::lock_guard<std::mutex> lock(mutex_);
    jsoncons::json arr = jsoncons::json::array();
    for (const auto& s : sources_) {
        if (s.hasAudio) {
            arr.push_back(audioSourceJsonLocked(s));
        }
    }
    jsoncons::json r(jsoncons::json_object_arg);
    r["sources"] = std::move(arr);
    return r;
}

jsoncons::json InMemoryProductionBackend::getAudioSource(const jsoncons::json& request) {
    std::lock_guard<std::mutex> lock(mutex_);
    const SourceRec* s = findSource(request);
    if (s == nullptr || !s->hasAudio) {
        throw CommandException("TARGET_NOT_FOUND", "Audio source not found");
    }
    return audioSourceJsonLocked(*s);
}

jsoncons::json InMemoryProductionBackend::setAudioVolume(const jsoncons::json& request) {
    if (!request.contains("volumeMul") && !request.contains("volumeDb")) {
        throw CommandException("INVALID_SCHEMA", "volumeMul or volumeDb is required");
    }
    std::string name;
    std::string uuid;
    double mul = 0.0;
    double db = -100.0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        SourceRec* s = findSource(request);
        if (s == nullptr || !s->hasAudio) {
            throw CommandException("TARGET_NOT_FOUND", "Audio source not found");
        }
        if (request.contains("volumeMul")) {
            mul = std::clamp(request["volumeMul"].as<double>(), 0.0, 1.0);
        } else {
            mul = dbToMul(request["volumeDb"].as<double>());
        }
        s->volumeMul = mul;
        name = s->name;
        uuid = s->uuid;
        db = mulToDb(mul);
    }
    jsoncons::json ev(jsoncons::json_object_arg);
    ev["sourceName"] = name;
    ev["volumeMul"] = mul;
    ev["volumeDb"] = db;
    emit("audio.volumeChanged", ev);

    jsoncons::json r(jsoncons::json_object_arg);
    r["name"] = name;
    r["uuid"] = uuid;
    r["volumeMul"] = mul;
    r["volumeDb"] = db;
    r["verified"] = true;
    return r;
}

jsoncons::json InMemoryProductionBackend::setAudioMute(const jsoncons::json& request) {
    std::string name;
    std::string uuid;
    const bool muted = request["muted"].as<bool>();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        SourceRec* s = findSource(request);
        if (s == nullptr || !s->hasAudio) {
            throw CommandException("TARGET_NOT_FOUND", "Audio source not found");
        }
        s->muted = muted;
        name = s->name;
        uuid = s->uuid;
    }
    jsoncons::json ev(jsoncons::json_object_arg);
    ev["sourceName"] = name;
    ev["muted"] = muted;
    emit("audio.muteChanged", ev);

    jsoncons::json r(jsoncons::json_object_arg);
    r["name"] = name;
    r["uuid"] = uuid;
    r["muted"] = muted;
    r["verified"] = true;
    return r;
}

jsoncons::json InMemoryProductionBackend::listAudioDevices() {
    std::lock_guard<std::mutex> lock(mutex_);
    jsoncons::json inputs = jsoncons::json::array();
    jsoncons::json outputs = jsoncons::json::array();
    for (const auto& d : osDevices_) {
        if (d.kind != "audio_input" && d.kind != "audio_output") {
            continue;
        }
        jsoncons::json item(jsoncons::json_object_arg);
        item["deviceId"] = d.deviceId;
        item["name"] = d.name;
        item["isDefault"] = d.isDefault;
        item["state"] = d.available ? "AVAILABLE" : "UNAVAILABLE";
        item["discoverySource"] = "mock";
        if (d.kind == "audio_input") {
            inputs.push_back(std::move(item));
        } else {
            outputs.push_back(std::move(item));
        }
    }
    jsoncons::json r(jsoncons::json_object_arg);
    r["inputDevices"] = std::move(inputs);
    r["outputDevices"] = std::move(outputs);
    return r;
}

jsoncons::json InMemoryProductionBackend::getOutputStatus() {
    std::lock_guard<std::mutex> lock(mutex_);
    jsoncons::json st(jsoncons::json_object_arg);
    st["active"] = streamingActive_;
    st["starting"] = false;
    st["stopping"] = false;
    st["reconnecting"] = false;
    st["totalBytes"] = streamingActive_ ? 102400 : 0;
    st["totalFrames"] = streamFrames_;
    st["droppedFrames"] = 0;
    st["congestion"] = 0.0;
    st["lastError"] = streamLastError_.empty() ? jsoncons::json::null() : jsoncons::json(streamLastError_);
    st["serviceConfigured"] = streamServiceConfigured_;

    jsoncons::json rec(jsoncons::json_object_arg);
    rec["active"] = recordingActive_;
    rec["paused"] = false;
    rec["starting"] = false;
    rec["stopping"] = false;
    rec["outputPath"] = recordingActive_ ? jsoncons::json("/mock/recordings/current.mkv") : jsoncons::json::null();
    rec["lastRecordingPath"] =
        recordingLastPath_.empty() ? jsoncons::json::null() : jsoncons::json(recordingLastPath_);
    rec["totalBytes"] = recordingActive_ ? 204800 : 0;
    rec["totalFrames"] = recordingFrames_;
    rec["droppedFrames"] = 0;
    rec["lastError"] = jsoncons::json::null();

    jsoncons::json vcam(jsoncons::json_object_arg);
    vcam["active"] = virtualCamActive_;

    jsoncons::json r(jsoncons::json_object_arg);
    r["streaming"] = std::move(st);
    r["recording"] = std::move(rec);
    r["virtualCam"] = std::move(vcam);
    return r;
}

jsoncons::json InMemoryProductionBackend::startStreaming() {
    std::int64_t frames = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (streamingActive_) {
            throw CommandException("CONFLICT_STATE", "Streaming is already active");
        }
        if (!streamServiceConfigured_) {
            throw CommandException("TARGET_UNAVAILABLE", "Streaming service is not configured");
        }
        if (simulateStreamStartFailure_) {
            streamLastError_ = "Simulated RTMP handshake failure";
            throw CommandException("STATE_VERIFICATION_FAILED", streamLastError_, true);
        }
        streamingActive_ = true;
        streamLastError_.clear();
        streamFrames_ = 60;
        frames = streamFrames_;
    }
    emit("output.streamingStarted", jsoncons::json(jsoncons::json_object_arg));
    jsoncons::json r(jsoncons::json_object_arg);
    r["active"] = true;
    r["verified"] = true;
    r["totalFrames"] = frames;
    return r;
}

jsoncons::json InMemoryProductionBackend::stopStreaming() {
    std::int64_t frames = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!streamingActive_) {
            throw CommandException("CONFLICT_STATE", "Streaming is not active");
        }
        streamingActive_ = false;
        frames = streamFrames_;
    }
    emit("output.streamingStopped", jsoncons::json(jsoncons::json_object_arg));
    jsoncons::json r(jsoncons::json_object_arg);
    r["active"] = false;
    r["verified"] = true;
    r["totalFrames"] = frames;
    return r;
}

jsoncons::json InMemoryProductionBackend::startRecording() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (recordingActive_) {
            throw CommandException("CONFLICT_STATE", "Recording is already active");
        }
        recordingActive_ = true;
        recordingFrames_ = 60;
    }
    emit("output.recordingStarted", jsoncons::json(jsoncons::json_object_arg));
    jsoncons::json r(jsoncons::json_object_arg);
    r["active"] = true;
    r["verified"] = true;
    r["outputPath"] = "/mock/recordings/current.mkv";
    r["lastRecordingPath"] = jsoncons::json::null();
    return r;
}

jsoncons::json InMemoryProductionBackend::stopRecording() {
    std::string lastPath;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!recordingActive_) {
            throw CommandException("CONFLICT_STATE", "Recording is not active");
        }
        recordingActive_ = false;
        recordingLastPath_ = "/mock/recordings/last.mkv";
        lastPath = recordingLastPath_;
    }
    emit("output.recordingStopped", jsoncons::json(jsoncons::json_object_arg));
    jsoncons::json r(jsoncons::json_object_arg);
    r["active"] = false;
    r["verified"] = true;
    r["outputPath"] = jsoncons::json::null();
    r["lastRecordingPath"] = lastPath;
    return r;
}

jsoncons::json InMemoryProductionBackend::startVirtualCam() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (virtualCamActive_) {
            throw CommandException("CONFLICT_STATE", "Virtual Camera is already active");
        }
        virtualCamActive_ = true;
    }
    emit("output.virtualCamStarted", jsoncons::json(jsoncons::json_object_arg));
    jsoncons::json r(jsoncons::json_object_arg);
    r["active"] = true;
    r["verified"] = true;
    return r;
}

jsoncons::json InMemoryProductionBackend::stopVirtualCam() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!virtualCamActive_) {
            throw CommandException("CONFLICT_STATE", "Virtual Camera is not active");
        }
        virtualCamActive_ = false;
    }
    emit("output.virtualCamStopped", jsoncons::json(jsoncons::json_object_arg));
    jsoncons::json r(jsoncons::json_object_arg);
    r["active"] = false;
    r["verified"] = true;
    return r;
}

jsoncons::json InMemoryProductionBackend::listDevices() {
    std::lock_guard<std::mutex> lock(mutex_);
    jsoncons::json osArr = jsoncons::json::array();
    for (const auto& d : osDevices_) {
        jsoncons::json item(jsoncons::json_object_arg);
        item["deviceId"] = d.deviceId;
        item["name"] = d.name;
        item["kind"] = d.kind;
        item["isDefault"] = d.isDefault;
        item["state"] = d.available ? "AVAILABLE" : "UNAVAILABLE";
        item["discoverySource"] = "mock";
        osArr.push_back(std::move(item));
    }

    jsoncons::json obsArr = jsoncons::json::array();
    for (const auto& s : sources_) {
        if (s.typeId != "dshow_input" && s.typeId != "wasapi_input_capture" && s.typeId != "wasapi_output_capture") {
            continue;
        }
        const std::string kind = s.typeId == "dshow_input"
                                     ? "video_input"
                                     : (s.typeId == "wasapi_input_capture" ? "audio_input" : "audio_output");
        const bool avail = isDeviceAvailableLocked(s.configuredDeviceId);
        const std::string matched = deviceNameLocked(s.configuredDeviceId);

        jsoncons::json row(jsoncons::json_object_arg);
        row["sourceName"] = s.name;
        row["sourceUuid"] = s.uuid;
        row["sourceTypeId"] = s.typeId;
        row["kind"] = kind;
        row["configuredDeviceId"] = s.configuredDeviceId.empty() ? jsoncons::json::null()
                                                                 : jsoncons::json(s.configuredDeviceId);
        row["localFile"] = jsoncons::json::null();
        row["availability"] = avail ? "AVAILABLE" : "UNAVAILABLE";
        row["matchedOsDeviceName"] = matched.empty() ? jsoncons::json::null() : jsoncons::json(matched);
        obsArr.push_back(std::move(row));
    }

    jsoncons::json r(jsoncons::json_object_arg);
    r["osDevices"] = std::move(osArr);
    r["obsConfiguredDevices"] = std::move(obsArr);
    return r;
}

jsoncons::json InMemoryProductionBackend::getSystemTelemetry() {
    jsoncons::json r(jsoncons::json_object_arg);
    r["obsVersion"] = jsoncons::json::null();
    r["activeFps"] = jsoncons::json::null();
    r["totalRenderedFrames"] = jsoncons::json::null();
    r["laggedRenderedFrames"] = jsoncons::json::null();
    r["cpuUsagePercent"] = jsoncons::json::null();
    r["processResidentBytes"] = jsoncons::json::null();
    r["physicalCores"] = jsoncons::json::null();
    r["systemTotalMemoryBytes"] = jsoncons::json::null();
    r["systemAvailableMemoryBytes"] = jsoncons::json::null();
    return r;
}

}  // namespace eb
