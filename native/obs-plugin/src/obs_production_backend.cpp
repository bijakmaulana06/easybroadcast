#include "obs_production_backend.hpp"

#include <windows.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <functiondiscoverykeys_devpkey.h>
#pragma warning(push, 0)
#include <dshow.h>
#pragma warning(pop)

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <set>

#include "clock.hpp"
#include "command_dispatcher.hpp"
#include "obs_raii.hpp"

namespace eb::obs {

namespace {

std::string safeStr(const char* s) { return s != nullptr ? std::string(s) : std::string(); }

std::string wideToUtf8(const wchar_t* w) {
    if (w == nullptr || *w == L'\0') {
        return {};
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) {
        return {};
    }
    std::string out(static_cast<std::size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
    return out;
}

double mulToDbClamped(float mul) {
    if (mul <= 0.00001f) {
        return -100.0;
    }
    const double db = static_cast<double>(obs_mul_to_db(mul));
    if (!std::isfinite(db)) {
        return -100.0;
    }
    return std::clamp(db, -100.0, 0.0);
}

std::string sourceConfiguredDeviceId(obs_source_t* src) {
    ObsDataRef settings(obs_source_get_settings(src));
    if (!settings) {
        return {};
    }
    const char* dev = obs_data_get_string(settings.get(), "device_id");
    if (dev != nullptr && *dev != '\0') {
        return std::string(dev);
    }
    const char* vdev = obs_data_get_string(settings.get(), "video_device_id");
    if (vdev != nullptr && *vdev != '\0') {
        return std::string(vdev);
    }
    return {};
}

std::string sourceLocalFile(obs_source_t* src) {
    ObsDataRef settings(obs_source_get_settings(src));
    if (!settings) {
        return {};
    }
    const char* lf = obs_data_get_string(settings.get(), "local_file");
    return lf != nullptr ? std::string(lf) : std::string();
}

ObsSourceRef findSceneByNameOrUuid(const jsoncons::json& req) {
    const std::string targetName =
        req.contains("sceneName") && req["sceneName"].is_string() ? req["sceneName"].as<std::string>() : "";
    const std::string targetUuid =
        req.contains("sceneUuid") && req["sceneUuid"].is_string() ? req["sceneUuid"].as<std::string>() : "";

    ObsFrontendSourceList list;
    obs_frontend_get_scenes(list.raw());
    for (std::size_t i = 0; i < list.size(); ++i) {
        obs_source_t* s = list.at(i);
        const std::string name = safeStr(obs_source_get_name(s));
        const std::string uuid = safeStr(obs_source_get_uuid(s));
        if ((!targetName.empty() && name == targetName) || (!targetUuid.empty() && uuid == targetUuid)) {
            return ObsSourceRef(obs_source_get_ref(s));
        }
    }
    return ObsSourceRef{};
}

ObsSourceRef findSourceByNameOrUuid(const jsoncons::json& req) {
    const std::string targetName =
        req.contains("sourceName") && req["sourceName"].is_string() ? req["sourceName"].as<std::string>() : "";
    const std::string targetUuid =
        req.contains("sourceUuid") && req["sourceUuid"].is_string() ? req["sourceUuid"].as<std::string>() : "";

    if (!targetUuid.empty()) {
        obs_source_t* s = obs_get_source_by_uuid(targetUuid.c_str());
        if (s != nullptr) {
            if (targetName.empty() || safeStr(obs_source_get_name(s)) == targetName) {
                return ObsSourceRef(s);
            }
            obs_source_release(s);
            return ObsSourceRef{};
        }
    }
    if (!targetName.empty()) {
        return ObsSourceRef(obs_get_source_by_name(targetName.c_str()));
    }
    return ObsSourceRef{};
}

struct OsDeviceEntry {
    std::string deviceId;
    std::string name;
    std::string kind;
    bool isDefault = false;
    std::string discoverySource;
};

void collectObsPropertyDevices(const char* sourceId, const char* propName, const char* kind,
                               std::vector<OsDeviceEntry>& out) {
    ObsPropertiesRef props(obs_get_source_properties(sourceId));
    if (!props) {
        return;
    }
    obs_property_t* p = obs_properties_get(props.get(), propName);
    if (p == nullptr) {
        return;
    }
    const std::size_t count = obs_property_list_item_count(p);
    for (std::size_t i = 0; i < count; ++i) {
        if (obs_property_list_item_disabled(p, i)) {
            continue;
        }
        const std::string id = safeStr(obs_property_list_item_string(p, i));
        const std::string name = safeStr(obs_property_list_item_name(p, i));
        if (id.empty() || name.empty()) {
            continue;
        }
        OsDeviceEntry e;
        e.deviceId = id;
        e.name = name;
        e.kind = kind;
        e.isDefault = (id == "default");
        e.discoverySource = "obs-plugin-properties";
        out.push_back(std::move(e));
    }
}

void collectWin32AudioDevices(std::vector<OsDeviceEntry>& out) {
    const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didInit = (hrInit == S_OK || hrInit == S_FALSE);
    if (FAILED(hrInit) && hrInit != RPC_E_CHANGED_MODE) {
        return;
    }

    IMMDeviceEnumerator* enumerator = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator))) &&
        enumerator != nullptr) {
        auto scanFlow = [&](EDataFlow flow, const char* kind) {
            std::string defaultId;
            IMMDevice* defDev = nullptr;
            if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(flow, eConsole, &defDev)) && defDev != nullptr) {
                LPWSTR idW = nullptr;
                if (SUCCEEDED(defDev->GetId(&idW)) && idW != nullptr) {
                    defaultId = wideToUtf8(idW);
                    CoTaskMemFree(idW);
                }
                defDev->Release();
            }

            IMMDeviceCollection* col = nullptr;
            if (FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col)) || col == nullptr) {
                return;
            }
            UINT count = 0;
            col->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* dev = nullptr;
                if (FAILED(col->Item(i, &dev)) || dev == nullptr) {
                    continue;
                }
                LPWSTR idW = nullptr;
                std::string id;
                if (SUCCEEDED(dev->GetId(&idW)) && idW != nullptr) {
                    id = wideToUtf8(idW);
                    CoTaskMemFree(idW);
                }
                std::string friendly = id;
                IPropertyStore* props = nullptr;
                if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props != nullptr) {
                    PROPVARIANT pv;
                    PropVariantInit(&pv);
                    if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR) {
                        friendly = wideToUtf8(pv.pwszVal);
                    }
                    PropVariantClear(&pv);
                    props->Release();
                }
                dev->Release();
                if (!id.empty()) {
                    OsDeviceEntry e;
                    e.deviceId = id;
                    e.name = friendly.empty() ? id : friendly;
                    e.kind = kind;
                    e.isDefault = (!defaultId.empty() && id == defaultId);
                    e.discoverySource = "win32-mmdevice";
                    out.push_back(std::move(e));
                }
            }
            col->Release();
        };

        scanFlow(eCapture, "audio_input");
        scanFlow(eRender, "audio_output");
        enumerator->Release();
    }

    if (didInit) {
        CoUninitialize();
    }
}

std::vector<OsDeviceEntry> collectAudioOsDevices() {
    std::vector<OsDeviceEntry> all;
    collectWin32AudioDevices(all);
    collectObsPropertyDevices("wasapi_input_capture", "device_id", "audio_input", all);
    collectObsPropertyDevices("wasapi_output_capture", "device_id", "audio_output", all);

    // Deduplicate by (kind, deviceId), keeping earlier/more-specific entries.
    std::vector<OsDeviceEntry> unique;
    std::set<std::pair<std::string, std::string>> seen;
    for (auto& d : all) {
        if (seen.emplace(d.kind, d.deviceId).second) {
            unique.push_back(std::move(d));
        }
    }
    return unique;
}

void collectWin32VideoDevices(std::vector<OsDeviceEntry>& out) {
    const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didInit = (hrInit == S_OK || hrInit == S_FALSE);
    if (FAILED(hrInit) && hrInit != RPC_E_CHANGED_MODE) {
        return;
    }

    ICreateDevEnum* devEnum = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_ICreateDevEnum, reinterpret_cast<void**>(&devEnum))) &&
        devEnum != nullptr) {
        IEnumMoniker* enumMoniker = nullptr;
        const HRESULT hr = devEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &enumMoniker, 0);
        if (hr == S_OK && enumMoniker != nullptr) {
            IMoniker* moniker = nullptr;
            while (enumMoniker->Next(1, &moniker, nullptr) == S_OK && moniker != nullptr) {
                IPropertyBag* bag = nullptr;
                if (SUCCEEDED(moniker->BindToStorage(nullptr, nullptr, IID_IPropertyBag,
                                                     reinterpret_cast<void**>(&bag))) &&
                    bag != nullptr) {
                    auto readProp = [&](LPCOLESTR propName) -> std::string {
                        VARIANT var;
                        VariantInit(&var);
                        std::string val;
                        if (SUCCEEDED(bag->Read(propName, &var, nullptr)) && var.vt == VT_BSTR &&
                            var.bstrVal != nullptr) {
                            val = wideToUtf8(var.bstrVal);
                        }
                        VariantClear(&var);
                        return val;
                    };

                    const std::string friendly = readProp(L"FriendlyName");
                    const std::string path = readProp(L"DevicePath");
                    if (!friendly.empty()) {
                        OsDeviceEntry e;
                        e.name = friendly;
                        e.deviceId = path.empty() ? friendly : (friendly + ":" + path);
                        e.kind = "video_input";
                        e.isDefault = false;
                        e.discoverySource = "win32-dshow";
                        out.push_back(std::move(e));
                    }
                    bag->Release();
                }
                moniker->Release();
            }
            enumMoniker->Release();
        }
        devEnum->Release();
    }

    if (didInit) {
        CoUninitialize();
    }
}

std::vector<OsDeviceEntry> collectAllOsDevices() {
    std::vector<OsDeviceEntry> all = collectAudioOsDevices();
    std::vector<OsDeviceEntry> videoDevs;
    collectWin32VideoDevices(videoDevs);

    std::set<std::pair<std::string, std::string>> seen;
    for (const auto& d : all) {
        seen.emplace(d.kind, d.deviceId);
    }
    for (auto& d : videoDevs) {
        if (seen.emplace(d.kind, d.deviceId).second) {
            all.push_back(std::move(d));
        }
    }
    return all;
}

bool isConfiguredDeviceAvailable(const std::string& kind, const std::string& deviceId,
                                 const std::vector<OsDeviceEntry>& osDevices, std::string& matchedName) {
    if (deviceId.empty()) {
        return false;
    }
    if (deviceId == "default") {
        for (const auto& d : osDevices) {
            if (d.kind == kind && (d.isDefault || d.deviceId == "default")) {
                matchedName = d.name;
                return true;
            }
        }
        return false;
    }
    for (const auto& d : osDevices) {
        if (d.kind != kind) {
            continue;
        }
        if (d.deviceId == deviceId ||
            (kind == "video_input" &&
             (d.name == deviceId || deviceId.rfind(d.name + ":", 0) == 0))) {
            matchedName = d.name;
            return true;
        }
    }
    return false;
}

jsoncons::json outputStatsJson(obs_output_t* out, bool& activeFlag) {
    jsoncons::json j(jsoncons::json_object_arg);
    if (out == nullptr) {
        activeFlag = false;
        j["totalBytes"] = 0;
        j["totalFrames"] = 0;
        j["droppedFrames"] = 0;
        j["congestion"] = 0.0;
        j["lastError"] = jsoncons::json::null();
        return j;
    }
    activeFlag = obs_output_active(out);
    j["totalBytes"] = static_cast<std::int64_t>(obs_output_get_total_bytes(out));
    const int tot = obs_output_get_total_frames(out);
    const int drp = obs_output_get_frames_dropped(out);
    j["totalFrames"] = tot < 0 ? 0 : tot;
    j["droppedFrames"] = drp < 0 ? 0 : drp;
    const double cong = static_cast<double>(obs_output_get_congestion(out));
    j["congestion"] = (std::isfinite(cong) && cong >= 0.0) ? cong : 0.0;
    const char* err = obs_output_get_last_error(out);
    j["lastError"] = (err != nullptr && *err != '\0') ? jsoncons::json(std::string(err)) : jsoncons::json::null();
    return j;
}

}  // namespace

// ------------------------------------------------------------------ Lifecycle

ObsProductionBackend::ObsProductionBackend() = default;

ObsProductionBackend::~ObsProductionBackend() { shutdown(); }

void ObsProductionBackend::setEventSink(ProductionEventSink sink) {
    std::lock_guard<std::mutex> lock(eventMutex_);
    eventSink_ = std::move(sink);
}

void ObsProductionBackend::emit(const std::string& eventType, const jsoncons::json& data) {
    ProductionEventSink sinkCopy;
    {
        std::lock_guard<std::mutex> lock(eventMutex_);
        sinkCopy = eventSink_;
    }
    if (sinkCopy) {
        sinkCopy(eventType, data);
    }
}

void ObsProductionBackend::initialize() {
    {
        std::lock_guard<std::mutex> lock(cpuMutex_);
        if (cpuInfo_ == nullptr) {
            cpuInfo_ = os_cpu_usage_info_start();
        }
    }
    if (!signalsConnected_) {
        signal_handler_t* sh = obs_get_signal_handler();
        if (sh != nullptr) {
            signal_handler_connect_global(sh, &ObsProductionBackend::onGlobalSignal, this);
            signalsConnected_ = true;
        }
    }
}

void ObsProductionBackend::shutdown() {
    if (shuttingDown_.exchange(true)) {
        return;
    }
    stateCv_.notify_all();

    if (signalsConnected_) {
        signal_handler_t* sh = obs_get_signal_handler();
        if (sh != nullptr) {
            signal_handler_disconnect_global(sh, &ObsProductionBackend::onGlobalSignal, this);
        }
        signalsConnected_ = false;
    }

    destroyAllVolmeters();

    {
        std::lock_guard<std::mutex> lock(cpuMutex_);
        if (cpuInfo_ != nullptr) {
            os_cpu_usage_info_destroy(cpuInfo_);
            cpuInfo_ = nullptr;
        }
    }
}

void ObsProductionBackend::runOnUiThread(const std::function<void()>& fn) {
    if (shuttingDown_.load()) {
        throw CommandException("TARGET_UNAVAILABLE", "OBS is shutting down", true);
    }
    if (obs_in_task_thread(OBS_TASK_UI)) {
        fn();
        return;
    }

    struct TaskBox {
        std::function<void()> fn;
        std::mutex m;
        std::condition_variable cv;
        bool done = false;
        std::exception_ptr err;
    };
    auto box = std::make_shared<TaskBox>();
    box->fn = fn;
    auto* heapHolder = new std::shared_ptr<TaskBox>(box);

    obs_queue_task(
        OBS_TASK_UI,
        [](void* param) {
            auto* holder = static_cast<std::shared_ptr<TaskBox>*>(param);
            std::shared_ptr<TaskBox> b = *holder;
            delete holder;
            try {
                b->fn();
            } catch (...) {
                b->err = std::current_exception();
            }
            {
                std::lock_guard<std::mutex> lk(b->m);
                b->done = true;
            }
            b->cv.notify_all();
        },
        heapHolder, false);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
    std::unique_lock<std::mutex> lk(box->m);
    while (!box->done && !shuttingDown_.load()) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            break;
        }
        const auto slice = std::min(deadline, now + std::chrono::milliseconds(50));
        box->cv.wait_until(lk, slice);
    }
    if (!box->done) {
        throw CommandException("REQUEST_TIMEOUT", "OBS UI task timed out or OBS is exiting", true);
    }
    if (box->err) {
        std::rethrow_exception(box->err);
    }
}

void ObsProductionBackend::onFrontendEvent(enum obs_frontend_event event) {
    switch (event) {
        case OBS_FRONTEND_EVENT_FINISHED_LOADING:
            ensureVolmetersForAudioSources();
            break;
        case OBS_FRONTEND_EVENT_SCENE_CHANGED: {
            ObsSourceRef cur(obs_frontend_get_current_scene());
            jsoncons::json d(jsoncons::json_object_arg);
            if (cur) {
                d["sceneName"] = safeStr(obs_source_get_name(cur.get()));
                d["sceneUuid"] = safeStr(obs_source_get_uuid(cur.get()));
            }
            emit("scene.changed", d);
            break;
        }
        case OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED:
            emit("scene.listChanged", jsoncons::json(jsoncons::json_object_arg));
            break;
        case OBS_FRONTEND_EVENT_STREAMING_STARTING:
            streamingStarting_.store(true);
            break;
        case OBS_FRONTEND_EVENT_STREAMING_STARTED:
            streamingStarting_.store(false);
            streamingStopping_.store(false);
            stateCv_.notify_all();
            emit("output.streamingStarted", jsoncons::json(jsoncons::json_object_arg));
            break;
        case OBS_FRONTEND_EVENT_STREAMING_STOPPING:
            streamingStopping_.store(true);
            break;
        case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
            streamingStarting_.store(false);
            streamingStopping_.store(false);
            stateCv_.notify_all();
            emit("output.streamingStopped", jsoncons::json(jsoncons::json_object_arg));
            break;
        case OBS_FRONTEND_EVENT_RECORDING_STARTING:
            recordingStarting_.store(true);
            break;
        case OBS_FRONTEND_EVENT_RECORDING_STARTED:
            recordingStarting_.store(false);
            recordingStopping_.store(false);
            stateCv_.notify_all();
            emit("output.recordingStarted", jsoncons::json(jsoncons::json_object_arg));
            break;
        case OBS_FRONTEND_EVENT_RECORDING_STOPPING:
            recordingStopping_.store(true);
            break;
        case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
            recordingStarting_.store(false);
            recordingStopping_.store(false);
            stateCv_.notify_all();
            emit("output.recordingStopped", jsoncons::json(jsoncons::json_object_arg));
            break;
        case OBS_FRONTEND_EVENT_VIRTUALCAM_STARTED:
            stateCv_.notify_all();
            emit("output.virtualCamStarted", jsoncons::json(jsoncons::json_object_arg));
            break;
        case OBS_FRONTEND_EVENT_VIRTUALCAM_STOPPED:
            stateCv_.notify_all();
            emit("output.virtualCamStopped", jsoncons::json(jsoncons::json_object_arg));
            break;
        case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
            destroyAllVolmeters();
            break;
        case OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN:
        case OBS_FRONTEND_EVENT_EXIT:
            if (!shuttingDown_.load()) {
                emit("obs.exiting", jsoncons::json(jsoncons::json_object_arg));
            }
            shutdown();
            break;
        default:
            break;
    }
}

void ObsProductionBackend::onGlobalSignal(void* param, const char* signal, calldata_t* data) {
    auto* self = static_cast<ObsProductionBackend*>(param);
    if (self == nullptr || self->shuttingDown_.load() || signal == nullptr) {
        return;
    }
    const std::string sig(signal);
    if (sig == "source_volume") {
        obs_source_t* src = nullptr;
        double vol = 1.0;
        if (calldata_get_ptr(data, "source", &src) && src != nullptr) {
            calldata_get_float(data, "volume", &vol);
            jsoncons::json d(jsoncons::json_object_arg);
            d["sourceName"] = safeStr(obs_source_get_name(src));
            d["volumeMul"] = vol;
            self->emit("audio.volumeChanged", d);
        }
    } else if (sig == "source_mute") {
        obs_source_t* src = nullptr;
        bool muted = false;
        if (calldata_get_ptr(data, "source", &src) && src != nullptr) {
            calldata_get_bool(data, "muted", &muted);
            jsoncons::json d(jsoncons::json_object_arg);
            d["sourceName"] = safeStr(obs_source_get_name(src));
            d["muted"] = muted;
            self->emit("audio.muteChanged", d);
        }
    } else if (sig == "source_create" || sig == "source_destroy" || sig == "source_rename") {
        obs_source_t* src = nullptr;
        jsoncons::json d(jsoncons::json_object_arg);
        d["signal"] = sig;
        if (calldata_get_ptr(data, "source", &src) && src != nullptr) {
            d["sourceName"] = safeStr(obs_source_get_name(src));
        }
        self->emit("source.changed", d);
    }
}

void ObsProductionBackend::onVolmeterData(void* param, const float magnitude[MAX_AUDIO_CHANNELS],
                                          const float peak[MAX_AUDIO_CHANNELS],
                                          const float inputPeak[MAX_AUDIO_CHANNELS]) {
    auto* entry = static_cast<VolmeterEntry*>(param);
    if (entry == nullptr || entry->owner == nullptr || entry->owner->shuttingDown_.load()) {
        return;
    }
    const int ch = std::clamp(obs_volmeter_get_nr_channels(entry->meter), 0, MAX_AUDIO_CHANNELS);
    MeterReading reading;
    reading.channels = ch;
    reading.updatedAtMs = systemNowMs();
    for (int i = 0; i < ch; ++i) {
        auto clampDb = [](float v) {
            if (!std::isfinite(v)) return -100.0;
            return std::clamp(static_cast<double>(v), -100.0, 0.0);
        };
        reading.magnitudeDb.push_back(clampDb(magnitude[i]));
        reading.peakDb.push_back(clampDb(peak[i]));
        reading.inputPeakDb.push_back(clampDb(inputPeak[i]));
    }
    std::lock_guard<std::mutex> lock(entry->owner->meterMutex_);
    entry->owner->meterCache_[entry->sourceUuid] = std::move(reading);
}

void ObsProductionBackend::ensureVolmetersForAudioSources() {
    if (shuttingDown_.load()) {
        return;
    }
    std::vector<ObsSourceRef> audioSources;
    obs_enum_sources(
        [](void* param, obs_source_t* src) -> bool {
            auto* vec = static_cast<std::vector<ObsSourceRef>*>(param);
            if ((obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO) != 0) {
                if (obs_source_t* ref = obs_source_get_ref(src)) {
                    vec->emplace_back(ref);
                }
            }
            return true;
        },
        &audioSources);

    for (const auto& s : audioSources) {
        const std::string uuid = safeStr(obs_source_get_uuid(s.get()));
        if (uuid.empty()) {
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(meterMutex_);
            if (volmeters_.count(uuid) != 0) {
                continue;
            }
        }
        auto entry = std::make_unique<VolmeterEntry>();
        entry->sourceUuid = uuid;
        entry->owner = this;
        entry->meter = obs_volmeter_create(OBS_FADER_LOG);
        if (entry->meter == nullptr) {
            continue;
        }
        obs_volmeter_add_callback(entry->meter, &ObsProductionBackend::onVolmeterData, entry.get());
        if (!obs_volmeter_attach_source(entry->meter, s.get())) {
            obs_volmeter_remove_callback(entry->meter, &ObsProductionBackend::onVolmeterData, entry.get());
            obs_volmeter_destroy(entry->meter);
            entry->meter = nullptr;
            continue;
        }
        bool inserted = false;
        {
            std::lock_guard<std::mutex> lock(meterMutex_);
            if (volmeters_.count(uuid) == 0 && !shuttingDown_.load()) {
                volmeters_[uuid] = std::move(entry);
                inserted = true;
            }
        }
        if (!inserted && entry && entry->meter != nullptr) {
            obs_volmeter_remove_callback(entry->meter, &ObsProductionBackend::onVolmeterData, entry.get());
            obs_volmeter_detach_source(entry->meter);
            obs_volmeter_destroy(entry->meter);
            entry->meter = nullptr;
        }
    }
}

void ObsProductionBackend::destroyAllVolmeters() {
    decltype(volmeters_) local;
    {
        std::lock_guard<std::mutex> lock(meterMutex_);
        local.swap(volmeters_);
    }
    for (auto& [uuid, entry] : local) {
        if (entry && entry->meter != nullptr) {
            obs_volmeter_remove_callback(entry->meter, &ObsProductionBackend::onVolmeterData, entry.get());
            obs_volmeter_detach_source(entry->meter);
            obs_volmeter_destroy(entry->meter);
            entry->meter = nullptr;
        }
    }
}

// ------------------------------------------------------------------ Module B — Scenes

jsoncons::json ObsProductionBackend::listScenes() {
    jsoncons::json r(jsoncons::json_object_arg);
    runOnUiThread([&] {
        ObsSourceRef active(obs_frontend_get_current_scene());
        const std::string activeName = active ? safeStr(obs_source_get_name(active.get())) : "";
        const bool studio = obs_frontend_preview_program_mode_active();
        ObsSourceRef preview(studio ? obs_frontend_get_current_preview_scene() : nullptr);

        ObsFrontendSourceList list;
        obs_frontend_get_scenes(list.raw());
        jsoncons::json arr = jsoncons::json::array();
        for (std::size_t i = 0; i < list.size(); ++i) {
            obs_source_t* src = list.at(i);
            const std::string name = safeStr(obs_source_get_name(src));
            const std::string uuid = safeStr(obs_source_get_uuid(src));
            int count = 0;
            if (obs_scene_t* sc = obs_scene_from_source(src)) {
                obs_scene_enum_items(
                    sc,
                    [](obs_scene_t*, obs_sceneitem_t*, void* p) -> bool {
                        ++(*static_cast<int*>(p));
                        return true;
                    },
                    &count);
            }
            jsoncons::json row(jsoncons::json_object_arg);
            row["name"] = name;
            row["uuid"] = uuid;
            row["index"] = static_cast<std::int64_t>(i);
            row["itemCount"] = count;
            row["isActive"] = (!activeName.empty() && name == activeName);
            arr.push_back(std::move(row));
        }

        r["activeSceneName"] = activeName.empty() ? jsoncons::json::null() : jsoncons::json(activeName);
        r["previewSceneName"] =
            preview ? jsoncons::json(safeStr(obs_source_get_name(preview.get()))) : jsoncons::json::null();
        r["studioMode"] = studio;
        r["scenes"] = std::move(arr);
    });
    return r;
}

jsoncons::json ObsProductionBackend::getActiveScene() {
    jsoncons::json r(jsoncons::json_object_arg);
    runOnUiThread([&] {
        ObsSourceRef active(obs_frontend_get_current_scene());
        ObsSourceRef tr(obs_frontend_get_current_transition());
        int count = 0;
        if (active) {
            if (obs_scene_t* sc = obs_scene_from_source(active.get())) {
                obs_scene_enum_items(
                    sc,
                    [](obs_scene_t*, obs_sceneitem_t*, void* p) -> bool {
                        ++(*static_cast<int*>(p));
                        return true;
                    },
                    &count);
            }
        }
        r["name"] = active ? jsoncons::json(safeStr(obs_source_get_name(active.get()))) : jsoncons::json::null();
        r["uuid"] = active ? jsoncons::json(safeStr(obs_source_get_uuid(active.get()))) : jsoncons::json::null();
        r["itemCount"] = count;
        r["transitionName"] = tr ? jsoncons::json(safeStr(obs_source_get_name(tr.get()))) : jsoncons::json::null();
        r["transitionDurationMs"] = obs_frontend_get_transition_duration();
    });
    return r;
}

jsoncons::json ObsProductionBackend::switchScene(const jsoncons::json& request) {
    jsoncons::json r(jsoncons::json_object_arg);
    runOnUiThread([&] {
        ObsSourceRef prev(obs_frontend_get_current_scene());
        const std::string prevName = prev ? safeStr(obs_source_get_name(prev.get())) : "";

        ObsSourceRef target = findSceneByNameOrUuid(request);
        if (!target) {
            throw CommandException("TARGET_NOT_FOUND", "Target scene not found in OBS");
        }
        const std::string expectedName = safeStr(obs_source_get_name(target.get()));
        obs_frontend_set_current_scene(target.get());

        // Verify actual OBS active scene state immediately after switch.
        ObsSourceRef actual(obs_frontend_get_current_scene());
        const std::string actualName = actual ? safeStr(obs_source_get_name(actual.get())) : "";
        const std::string actualUuid = actual ? safeStr(obs_source_get_uuid(actual.get())) : "";
        if (actualName != expectedName) {
            throw CommandException("STATE_VERIFICATION_FAILED",
                                   "OBS active scene did not match requested scene '" + expectedName + "'", true);
        }

        r["previousSceneName"] = prevName.empty() ? jsoncons::json::null() : jsoncons::json(prevName);
        r["activeSceneName"] = actualName;
        r["activeSceneUuid"] = actualUuid;
        r["verified"] = true;
    });
    return r;
}

// ------------------------------------------------------------------ Module C — Sources

jsoncons::json ObsProductionBackend::listSources() {
    jsoncons::json arr = jsoncons::json::array();
    obs_enum_sources(
        [](void* param, obs_source_t* src) -> bool {
            auto* a = static_cast<jsoncons::json*>(param);
            const std::uint32_t flags = obs_source_get_output_flags(src);
            jsoncons::json row(jsoncons::json_object_arg);
            row["name"] = safeStr(obs_source_get_name(src));
            row["uuid"] = safeStr(obs_source_get_uuid(src));
            row["typeId"] = safeStr(obs_source_get_id(src));
            row["unversionedTypeId"] = safeStr(obs_source_get_unversioned_id(src));
            row["hasVideo"] = (flags & OBS_SOURCE_VIDEO) != 0;
            row["hasAudio"] = (flags & OBS_SOURCE_AUDIO) != 0;
            row["active"] = obs_source_active(src);
            row["showing"] = obs_source_showing(src);
            a->push_back(std::move(row));
            return true;
        },
        &arr);
    jsoncons::json r(jsoncons::json_object_arg);
    r["sources"] = std::move(arr);
    return r;
}

jsoncons::json ObsProductionBackend::getSourceInfo(const jsoncons::json& request) {
    ObsSourceRef src = findSourceByNameOrUuid(request);
    if (!src) {
        throw CommandException("TARGET_NOT_FOUND", "Source not found in OBS");
    }
    const std::uint32_t flags = obs_source_get_output_flags(src.get());
    const std::string devId = sourceConfiguredDeviceId(src.get());
    jsoncons::json r(jsoncons::json_object_arg);
    r["name"] = safeStr(obs_source_get_name(src.get()));
    r["uuid"] = safeStr(obs_source_get_uuid(src.get()));
    r["typeId"] = safeStr(obs_source_get_id(src.get()));
    r["unversionedTypeId"] = safeStr(obs_source_get_unversioned_id(src.get()));
    r["hasVideo"] = (flags & OBS_SOURCE_VIDEO) != 0;
    r["hasAudio"] = (flags & OBS_SOURCE_AUDIO) != 0;
    r["active"] = obs_source_active(src.get());
    r["showing"] = obs_source_showing(src.get());
    r["width"] = static_cast<std::int64_t>(obs_source_get_width(src.get()));
    r["height"] = static_cast<std::int64_t>(obs_source_get_height(src.get()));
    r["configuredDeviceId"] = devId.empty() ? jsoncons::json::null() : jsoncons::json(devId);
    return r;
}

jsoncons::json ObsProductionBackend::listSourcesForScene(const jsoncons::json& request) {
    jsoncons::json r(jsoncons::json_object_arg);
    runOnUiThread([&] {
        ObsSourceRef sceneSrc = findSceneByNameOrUuid(request);
        if (!sceneSrc) {
            throw CommandException("TARGET_NOT_FOUND", "Scene not found in OBS");
        }
        obs_scene_t* sc = obs_scene_from_source(sceneSrc.get());
        if (sc == nullptr) {
            throw CommandException("TARGET_NOT_FOUND", "Target is not an OBS scene");
        }
        jsoncons::json items = jsoncons::json::array();
        obs_scene_enum_items(
            sc,
            [](obs_scene_t*, obs_sceneitem_t* item, void* param) -> bool {
                auto* arr = static_cast<jsoncons::json*>(param);
                obs_source_t* s = obs_sceneitem_get_source(item);
                jsoncons::json row(jsoncons::json_object_arg);
                row["sceneItemId"] = obs_sceneitem_get_id(item);
                row["sourceName"] = s != nullptr ? safeStr(obs_source_get_name(s)) : std::string("unknown");
                row["sourceUuid"] = s != nullptr ? safeStr(obs_source_get_uuid(s)) : std::string();
                row["sourceTypeId"] = s != nullptr ? safeStr(obs_source_get_id(s)) : std::string("unknown");
                row["visible"] = obs_sceneitem_visible(item);
                row["locked"] = obs_sceneitem_locked(item);
                row["isGroup"] = obs_sceneitem_is_group(item);
                arr->push_back(std::move(row));
                return true;
            },
            &items);

        r["sceneName"] = safeStr(obs_source_get_name(sceneSrc.get()));
        r["sceneUuid"] = safeStr(obs_source_get_uuid(sceneSrc.get()));
        r["items"] = std::move(items);
    });
    return r;
}

namespace {

ObsSceneItemRef resolveSceneItem(obs_scene_t* sc, const jsoncons::json& req) {
    if (req.contains("sceneItemId") && req["sceneItemId"].is_int64()) {
        obs_sceneitem_t* byId = obs_scene_find_sceneitem_by_id(sc, req["sceneItemId"].as<std::int64_t>());
        if (byId != nullptr) {
            obs_sceneitem_addref(byId);
            return ObsSceneItemRef(byId);
        }
    }
    if (req.contains("sourceName") && req["sourceName"].is_string()) {
        obs_sceneitem_t* byName = obs_scene_find_source(sc, req["sourceName"].as<std::string>().c_str());
        if (byName != nullptr) {
            obs_sceneitem_addref(byName);
            return ObsSceneItemRef(byName);
        }
    }
    return ObsSceneItemRef{};
}

}  // namespace

jsoncons::json ObsProductionBackend::getSourceVisibility(const jsoncons::json& request) {
    jsoncons::json r(jsoncons::json_object_arg);
    runOnUiThread([&] {
        ObsSourceRef sceneSrc = findSceneByNameOrUuid(request);
        if (!sceneSrc) {
            throw CommandException("TARGET_NOT_FOUND", "Scene not found in OBS");
        }
        obs_scene_t* sc = obs_scene_from_source(sceneSrc.get());
        ObsSceneItemRef item = sc != nullptr ? resolveSceneItem(sc, request) : ObsSceneItemRef{};
        if (!item) {
            throw CommandException("TARGET_NOT_FOUND", "Source item not found in scene");
        }
        obs_source_t* src = obs_sceneitem_get_source(item.get());
        r["sceneName"] = safeStr(obs_source_get_name(sceneSrc.get()));
        r["sceneItemId"] = obs_sceneitem_get_id(item.get());
        r["sourceName"] = src != nullptr ? safeStr(obs_source_get_name(src)) : std::string("unknown");
        r["visible"] = obs_sceneitem_visible(item.get());
    });
    return r;
}

jsoncons::json ObsProductionBackend::setSourceVisibility(const jsoncons::json& request) {
    const bool desired = request["visible"].as<bool>();
    jsoncons::json r(jsoncons::json_object_arg);
    std::string sceneName;
    std::int64_t itemId = 0;
    std::string sourceName;

    runOnUiThread([&] {
        ObsSourceRef sceneSrc = findSceneByNameOrUuid(request);
        if (!sceneSrc) {
            throw CommandException("TARGET_NOT_FOUND", "Scene not found in OBS");
        }
        obs_scene_t* sc = obs_scene_from_source(sceneSrc.get());
        ObsSceneItemRef item = sc != nullptr ? resolveSceneItem(sc, request) : ObsSceneItemRef{};
        if (!item) {
            throw CommandException("TARGET_NOT_FOUND", "Source item not found in scene");
        }
        obs_sceneitem_set_visible(item.get(), desired);
        const bool actual = obs_sceneitem_visible(item.get());
        obs_source_t* src = obs_sceneitem_get_source(item.get());
        sceneName = safeStr(obs_source_get_name(sceneSrc.get()));
        itemId = obs_sceneitem_get_id(item.get());
        sourceName = src != nullptr ? safeStr(obs_source_get_name(src)) : std::string("unknown");

        if (actual != desired) {
            throw CommandException("STATE_VERIFICATION_FAILED", "Scene item visibility did not match target", true);
        }
    });

    jsoncons::json ev(jsoncons::json_object_arg);
    ev["sceneName"] = sceneName;
    ev["sceneItemId"] = itemId;
    ev["sourceName"] = sourceName;
    ev["visible"] = desired;
    emit("source.visibilityChanged", ev);

    r["sceneName"] = sceneName;
    r["sceneItemId"] = itemId;
    r["sourceName"] = sourceName;
    r["visible"] = desired;
    r["verified"] = true;
    return r;
}

// ------------------------------------------------------------------ Module D — Audio

jsoncons::json ObsProductionBackend::listAudioSources() {
    ensureVolmetersForAudioSources();
    const std::vector<OsDeviceEntry> osDevs = collectAudioOsDevices();

    std::vector<ObsSourceRef> audioList;
    obs_enum_sources(
        [](void* param, obs_source_t* src) -> bool {
            auto* vec = static_cast<std::vector<ObsSourceRef>*>(param);
            if ((obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO) != 0) {
                if (obs_source_t* ref = obs_source_get_ref(src)) {
                    vec->emplace_back(ref);
                }
            }
            return true;
        },
        &audioList);

    jsoncons::json arr = jsoncons::json::array();
    std::lock_guard<std::mutex> lock(meterMutex_);
    for (const auto& s : audioList) {
        const std::string uuid = safeStr(obs_source_get_uuid(s.get()));
        const std::string typeId = safeStr(obs_source_get_id(s.get()));
        const float mul = obs_source_get_volume(s.get());
        const std::string devId = sourceConfiguredDeviceId(s.get());

        jsoncons::json row(jsoncons::json_object_arg);
        row["name"] = safeStr(obs_source_get_name(s.get()));
        row["uuid"] = uuid;
        row["typeId"] = typeId;
        row["volumeMul"] = std::clamp(static_cast<double>(mul), 0.0, 1.0);
        row["volumeDb"] = mulToDbClamped(mul);
        row["muted"] = obs_source_muted(s.get());
        row["active"] = obs_source_active(s.get());
        row["audioMixers"] = static_cast<std::int64_t>(obs_source_get_audio_mixers(s.get()));

        if (devId.empty()) {
            row["configuredDeviceId"] = jsoncons::json::null();
            row["deviceAvailable"] = jsoncons::json::null();
        } else {
            const std::string kind = (typeId == "wasapi_output_capture") ? "audio_output" : "audio_input";
            std::string matched;
            row["configuredDeviceId"] = devId;
            row["deviceAvailable"] = isConfiguredDeviceAvailable(kind, devId, osDevs, matched);
        }

        jsoncons::json meter(jsoncons::json_object_arg);
        const auto mit = meterCache_.find(uuid);
        if (mit != meterCache_.end()) {
            meter["available"] = true;
            meter["channels"] = mit->second.channels;
            meter["magnitudeDb"] = jsoncons::json(mit->second.magnitudeDb);
            meter["peakDb"] = jsoncons::json(mit->second.peakDb);
            meter["inputPeakDb"] = jsoncons::json(mit->second.inputPeakDb);
            meter["updatedAtMs"] = mit->second.updatedAtMs;
        } else {
            meter["available"] = false;
            meter["channels"] = 0;
            meter["magnitudeDb"] = jsoncons::json::array();
            meter["peakDb"] = jsoncons::json::array();
            meter["inputPeakDb"] = jsoncons::json::array();
            meter["updatedAtMs"] = jsoncons::json::null();
        }
        row["meter"] = std::move(meter);
        arr.push_back(std::move(row));
    }

    jsoncons::json r(jsoncons::json_object_arg);
    r["sources"] = std::move(arr);
    return r;
}

jsoncons::json ObsProductionBackend::getAudioSource(const jsoncons::json& request) {
    ObsSourceRef target = findSourceByNameOrUuid(request);
    if (!target || (obs_source_get_output_flags(target.get()) & OBS_SOURCE_AUDIO) == 0) {
        throw CommandException("TARGET_NOT_FOUND", "Audio source not found in OBS");
    }
    const std::string uuid = safeStr(obs_source_get_uuid(target.get()));
    const jsoncons::json all = listAudioSources();
    for (const auto& row : all["sources"].array_range()) {
        if (row["uuid"].as<std::string>() == uuid) {
            return row;
        }
    }
    throw CommandException("TARGET_NOT_FOUND", "Audio source not found in OBS");
}

jsoncons::json ObsProductionBackend::setAudioVolume(const jsoncons::json& request) {
    if (!request.contains("volumeMul") && !request.contains("volumeDb")) {
        throw CommandException("INVALID_SCHEMA", "volumeMul or volumeDb is required");
    }
    ObsSourceRef target = findSourceByNameOrUuid(request);
    if (!target || (obs_source_get_output_flags(target.get()) & OBS_SOURCE_AUDIO) == 0) {
        throw CommandException("TARGET_NOT_FOUND", "Audio source not found in OBS");
    }

    float desiredMul = 1.0f;
    if (request.contains("volumeMul")) {
        desiredMul = static_cast<float>(std::clamp(request["volumeMul"].as<double>(), 0.0, 1.0));
    } else {
        const double db = request["volumeDb"].as<double>();
        desiredMul = db <= -99.9 ? 0.0f : std::clamp(obs_db_to_mul(static_cast<float>(db)), 0.0f, 1.0f);
    }

    obs_source_set_volume(target.get(), desiredMul);
    const float actualMul = obs_source_get_volume(target.get());
    if (std::fabs(actualMul - desiredMul) > 0.01f) {
        throw CommandException("STATE_VERIFICATION_FAILED", "OBS source volume read-back mismatch", true);
    }

    jsoncons::json r(jsoncons::json_object_arg);
    r["name"] = safeStr(obs_source_get_name(target.get()));
    r["uuid"] = safeStr(obs_source_get_uuid(target.get()));
    r["volumeMul"] = std::clamp(static_cast<double>(actualMul), 0.0, 1.0);
    r["volumeDb"] = mulToDbClamped(actualMul);
    r["verified"] = true;
    return r;
}

jsoncons::json ObsProductionBackend::setAudioMute(const jsoncons::json& request) {
    const bool muted = request["muted"].as<bool>();
    ObsSourceRef target = findSourceByNameOrUuid(request);
    if (!target || (obs_source_get_output_flags(target.get()) & OBS_SOURCE_AUDIO) == 0) {
        throw CommandException("TARGET_NOT_FOUND", "Audio source not found in OBS");
    }

    obs_source_set_muted(target.get(), muted);
    const bool actual = obs_source_muted(target.get());
    if (actual != muted) {
        throw CommandException("STATE_VERIFICATION_FAILED", "OBS source mute read-back mismatch", true);
    }

    jsoncons::json r(jsoncons::json_object_arg);
    r["name"] = safeStr(obs_source_get_name(target.get()));
    r["uuid"] = safeStr(obs_source_get_uuid(target.get()));
    r["muted"] = actual;
    r["verified"] = true;
    return r;
}

jsoncons::json ObsProductionBackend::listAudioDevices() {
    const std::vector<OsDeviceEntry> all = collectAudioOsDevices();
    jsoncons::json inputs = jsoncons::json::array();
    jsoncons::json outputs = jsoncons::json::array();
    for (const auto& d : all) {
        if (d.kind != "audio_input" && d.kind != "audio_output") {
            continue;
        }
        jsoncons::json row(jsoncons::json_object_arg);
        row["deviceId"] = d.deviceId;
        row["name"] = d.name;
        row["isDefault"] = d.isDefault;
        row["state"] = "AVAILABLE";
        row["discoverySource"] = d.discoverySource;
        if (d.kind == "audio_input") {
            inputs.push_back(std::move(row));
        } else {
            outputs.push_back(std::move(row));
        }
    }
    jsoncons::json r(jsoncons::json_object_arg);
    r["inputDevices"] = std::move(inputs);
    r["outputDevices"] = std::move(outputs);
    return r;
}

// ------------------------------------------------------------------ Module E — Outputs

jsoncons::json ObsProductionBackend::getOutputStatus() {
    jsoncons::json r(jsoncons::json_object_arg);
    runOnUiThread([&] {
        ObsOutputRef streamOut(obs_frontend_get_streaming_output());
        bool streamActive = obs_frontend_streaming_active();
        jsoncons::json st = outputStatsJson(streamOut.get(), streamActive);
        streamActive = obs_frontend_streaming_active();
        st["active"] = streamActive;
        st["starting"] = streamingStarting_.load();
        st["stopping"] = streamingStopping_.load();
        st["reconnecting"] = streamOut ? obs_output_reconnecting(streamOut.get()) : false;
        obs_service_t* svc = obs_frontend_get_streaming_service();
        const char* url = svc != nullptr ? obs_service_get_connect_info(svc, OBS_SERVICE_CONNECT_INFO_SERVER_URL) : nullptr;
        st["serviceConfigured"] = (url != nullptr && *url != '\0');

        ObsOutputRef recOut(obs_frontend_get_recording_output());
        bool recActive = obs_frontend_recording_active();
        jsoncons::json rec = outputStatsJson(recOut.get(), recActive);
        rec.erase("congestion");
        recActive = obs_frontend_recording_active();
        rec["active"] = recActive;
        rec["paused"] = obs_frontend_recording_paused();
        rec["starting"] = recordingStarting_.load();
        rec["stopping"] = recordingStopping_.load();

        std::unique_ptr<char, ObsBfreeDeleter> curPath(obs_frontend_get_current_record_output_path());
        std::unique_ptr<char, ObsBfreeDeleter> lastPath(obs_frontend_get_last_recording());
        rec["outputPath"] =
            (recActive && curPath && *curPath.get() != '\0') ? jsoncons::json(std::string(curPath.get()))
                                                             : jsoncons::json::null();
        rec["lastRecordingPath"] =
            (lastPath && *lastPath.get() != '\0') ? jsoncons::json(std::string(lastPath.get())) : jsoncons::json::null();

        jsoncons::json vcam(jsoncons::json_object_arg);
        vcam["active"] = obs_frontend_virtualcam_active();

        r["streaming"] = std::move(st);
        r["recording"] = std::move(rec);
        r["virtualCam"] = std::move(vcam);
    });
    return r;
}

jsoncons::json ObsProductionBackend::startStreaming() {
    runOnUiThread([&] {
        if (obs_frontend_streaming_active() || streamingStarting_.load()) {
            throw CommandException("CONFLICT_STATE", "Streaming is already active or starting");
        }
        obs_service_t* svc = obs_frontend_get_streaming_service();
        const char* url = svc != nullptr ? obs_service_get_connect_info(svc, OBS_SERVICE_CONNECT_INFO_SERVER_URL) : nullptr;
        if (url == nullptr || *url == '\0') {
            throw CommandException("TARGET_UNAVAILABLE", "OBS streaming service URL is not configured");
        }
        streamingStarting_.store(true);
        obs_frontend_streaming_start();
    });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4000);
    std::unique_lock<std::mutex> lk(stateMutex_);
    while (std::chrono::steady_clock::now() < deadline && !shuttingDown_.load()) {
        if (obs_frontend_streaming_active()) {
            break;
        }
        if (!streamingStarting_.load()) {
            break;  // failed to initialize
        }
        stateCv_.wait_for(lk, std::chrono::milliseconds(100));
    }
    if (!obs_frontend_streaming_active()) {
        streamingStarting_.store(false);
        ObsOutputRef out(obs_frontend_get_streaming_output());
        const char* err = out ? obs_output_get_last_error(out.get()) : nullptr;
        throw CommandException("STATE_VERIFICATION_FAILED",
                               err != nullptr && *err != '\0' ? std::string(err)
                                                              : std::string("Streaming failed to reach active state"),
                               true);
    }

    ObsOutputRef out(obs_frontend_get_streaming_output());
    const int frames = out ? obs_output_get_total_frames(out.get()) : 0;
    jsoncons::json r(jsoncons::json_object_arg);
    r["active"] = true;
    r["verified"] = true;
    r["totalFrames"] = frames < 0 ? 0 : frames;
    return r;
}

jsoncons::json ObsProductionBackend::stopStreaming() {
    runOnUiThread([&] {
        if (!obs_frontend_streaming_active() && !streamingStarting_.load()) {
            throw CommandException("CONFLICT_STATE", "Streaming is not active");
        }
        streamingStopping_.store(true);
        obs_frontend_streaming_stop();
    });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4000);
    std::unique_lock<std::mutex> lk(stateMutex_);
    while (std::chrono::steady_clock::now() < deadline && !shuttingDown_.load()) {
        if (!obs_frontend_streaming_active()) {
            break;
        }
        stateCv_.wait_for(lk, std::chrono::milliseconds(100));
    }
    if (obs_frontend_streaming_active()) {
        throw CommandException("STATE_VERIFICATION_FAILED", "Streaming did not stop within timeout", true);
    }
    jsoncons::json r(jsoncons::json_object_arg);
    r["active"] = false;
    r["verified"] = true;
    r["totalFrames"] = 0;
    return r;
}

jsoncons::json ObsProductionBackend::startRecording() {
    runOnUiThread([&] {
        if (obs_frontend_recording_active() || recordingStarting_.load()) {
            throw CommandException("CONFLICT_STATE", "Recording is already active or starting");
        }
        recordingStarting_.store(true);
        obs_frontend_recording_start();
    });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4000);
    std::unique_lock<std::mutex> lk(stateMutex_);
    while (std::chrono::steady_clock::now() < deadline && !shuttingDown_.load()) {
        if (obs_frontend_recording_active()) {
            break;
        }
        stateCv_.wait_for(lk, std::chrono::milliseconds(100));
    }
    if (!obs_frontend_recording_active()) {
        recordingStarting_.store(false);
        ObsOutputRef out(obs_frontend_get_recording_output());
        const char* err = out ? obs_output_get_last_error(out.get()) : nullptr;
        throw CommandException("STATE_VERIFICATION_FAILED",
                               err != nullptr && *err != '\0' ? std::string(err)
                                                              : std::string("Recording failed to start"),
                               true);
    }

    jsoncons::json r(jsoncons::json_object_arg);
    std::unique_ptr<char, ObsBfreeDeleter> curPath(obs_frontend_get_current_record_output_path());
    std::unique_ptr<char, ObsBfreeDeleter> lastPath(obs_frontend_get_last_recording());
    r["active"] = true;
    r["verified"] = true;
    r["outputPath"] =
        (curPath && *curPath.get() != '\0') ? jsoncons::json(std::string(curPath.get())) : jsoncons::json::null();
    r["lastRecordingPath"] =
        (lastPath && *lastPath.get() != '\0') ? jsoncons::json(std::string(lastPath.get())) : jsoncons::json::null();
    return r;
}

jsoncons::json ObsProductionBackend::stopRecording() {
    runOnUiThread([&] {
        if (!obs_frontend_recording_active()) {
            throw CommandException("CONFLICT_STATE", "Recording is not active");
        }
        recordingStopping_.store(true);
        obs_frontend_recording_stop();
    });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);
    std::unique_lock<std::mutex> lk(stateMutex_);
    while (std::chrono::steady_clock::now() < deadline && !shuttingDown_.load()) {
        if (!obs_frontend_recording_active()) {
            break;
        }
        stateCv_.wait_for(lk, std::chrono::milliseconds(100));
    }
    if (obs_frontend_recording_active()) {
        throw CommandException("STATE_VERIFICATION_FAILED", "Recording did not stop within timeout", true);
    }

    // Give OBS frontend a brief tick to populate last_recording path on UI thread.
    jsoncons::json r(jsoncons::json_object_arg);
    runOnUiThread([&] {
        std::unique_ptr<char, ObsBfreeDeleter> lastPath(obs_frontend_get_last_recording());
        r["active"] = false;
        r["verified"] = true;
        r["outputPath"] = jsoncons::json::null();
        r["lastRecordingPath"] =
            (lastPath && *lastPath.get() != '\0') ? jsoncons::json(std::string(lastPath.get())) : jsoncons::json::null();
    });
    return r;
}

jsoncons::json ObsProductionBackend::startVirtualCam() {
    runOnUiThread([&] {
        if (obs_frontend_virtualcam_active()) {
            throw CommandException("CONFLICT_STATE", "Virtual Camera is already active");
        }
        obs_frontend_start_virtualcam();
    });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
    std::unique_lock<std::mutex> lk(stateMutex_);
    while (std::chrono::steady_clock::now() < deadline && !shuttingDown_.load()) {
        if (obs_frontend_virtualcam_active()) {
            break;
        }
        stateCv_.wait_for(lk, std::chrono::milliseconds(100));
    }
    if (!obs_frontend_virtualcam_active()) {
        throw CommandException("STATE_VERIFICATION_FAILED",
                               "OBS Virtual Camera failed to start (verify OBS Virtual Camera driver/filter)", true);
    }
    jsoncons::json r(jsoncons::json_object_arg);
    r["active"] = true;
    r["verified"] = true;
    return r;
}

jsoncons::json ObsProductionBackend::stopVirtualCam() {
    runOnUiThread([&] {
        if (!obs_frontend_virtualcam_active()) {
            throw CommandException("CONFLICT_STATE", "Virtual Camera is not active");
        }
        obs_frontend_stop_virtualcam();
    });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
    std::unique_lock<std::mutex> lk(stateMutex_);
    while (std::chrono::steady_clock::now() < deadline && !shuttingDown_.load()) {
        if (!obs_frontend_virtualcam_active()) {
            break;
        }
        stateCv_.wait_for(lk, std::chrono::milliseconds(100));
    }
    if (obs_frontend_virtualcam_active()) {
        throw CommandException("STATE_VERIFICATION_FAILED", "OBS Virtual Camera failed to stop", true);
    }
    jsoncons::json r(jsoncons::json_object_arg);
    r["active"] = false;
    r["verified"] = true;
    return r;
}

// ------------------------------------------------------------------ Module F & G — Devices & Telemetry

jsoncons::json ObsProductionBackend::listDevices() {
    const std::vector<OsDeviceEntry> osDevs = collectAllOsDevices();
    jsoncons::json osArr = jsoncons::json::array();
    for (const auto& d : osDevs) {
        jsoncons::json row(jsoncons::json_object_arg);
        row["deviceId"] = d.deviceId;
        row["name"] = d.name;
        row["kind"] = d.kind;
        row["isDefault"] = d.isDefault;
        row["state"] = "AVAILABLE";
        row["discoverySource"] = d.discoverySource;
        osArr.push_back(std::move(row));
    }

    std::vector<ObsSourceRef> sources;
    obs_enum_sources(
        [](void* param, obs_source_t* src) -> bool {
            auto* vec = static_cast<std::vector<ObsSourceRef>*>(param);
            if (obs_source_t* ref = obs_source_get_ref(src)) {
                vec->emplace_back(ref);
            }
            return true;
        },
        &sources);

    jsoncons::json obsArr = jsoncons::json::array();
    for (const auto& s : sources) {
        const std::string typeId = safeStr(obs_source_get_id(s.get()));
        std::string kind;
        if (typeId == "dshow_input") {
            kind = "video_input";
        } else if (typeId == "wasapi_input_capture") {
            kind = "audio_input";
        } else if (typeId == "wasapi_output_capture") {
            kind = "audio_output";
        } else if (typeId == "ffmpeg_source" || typeId == "vlc_source") {
            kind = "media_source";
        } else {
            continue;
        }

        const std::string devId = sourceConfiguredDeviceId(s.get());
        const std::string localFile = sourceLocalFile(s.get());
        std::string avail = "UNSUPPORTED";
        std::string matchedName;

        if (kind == "media_source") {
            if (!localFile.empty()) {
                std::error_code ec;
                avail = std::filesystem::exists(localFile, ec) ? "AVAILABLE" : "UNAVAILABLE";
            }
        } else {
            avail = isConfiguredDeviceAvailable(kind, devId, osDevs, matchedName) ? "AVAILABLE" : "UNAVAILABLE";
        }

        jsoncons::json row(jsoncons::json_object_arg);
        row["sourceName"] = safeStr(obs_source_get_name(s.get()));
        row["sourceUuid"] = safeStr(obs_source_get_uuid(s.get()));
        row["sourceTypeId"] = typeId;
        row["kind"] = kind;
        row["configuredDeviceId"] = devId.empty() ? jsoncons::json::null() : jsoncons::json(devId);
        row["localFile"] = localFile.empty() ? jsoncons::json::null() : jsoncons::json(localFile);
        row["availability"] = avail;
        row["matchedOsDeviceName"] = matchedName.empty() ? jsoncons::json::null() : jsoncons::json(matchedName);
        obsArr.push_back(std::move(row));
    }

    jsoncons::json r(jsoncons::json_object_arg);
    r["osDevices"] = std::move(osArr);
    r["obsConfiguredDevices"] = std::move(obsArr);
    return r;
}

jsoncons::json ObsProductionBackend::getSystemTelemetry() {
    jsoncons::json r(jsoncons::json_object_arg);
    const char* ver = obs_get_version_string();
    r["obsVersion"] = ver != nullptr ? jsoncons::json(std::string(ver)) : jsoncons::json::null();

    const double fps = obs_get_active_fps();
    r["activeFps"] = (std::isfinite(fps) && fps >= 0.0) ? jsoncons::json(fps) : jsoncons::json::null();
    r["totalRenderedFrames"] = static_cast<std::int64_t>(obs_get_total_frames());
    r["laggedRenderedFrames"] = static_cast<std::int64_t>(obs_get_lagged_frames());

    double cpu = -1.0;
    {
        std::lock_guard<std::mutex> lock(cpuMutex_);
        if (cpuInfo_ != nullptr) {
            cpu = os_cpu_usage_info_query(cpuInfo_);
        }
    }
    r["cpuUsagePercent"] =
        (std::isfinite(cpu) && cpu >= 0.0) ? jsoncons::json(std::clamp(cpu, 0.0, 100.0)) : jsoncons::json::null();
    r["processResidentBytes"] = static_cast<std::int64_t>(os_get_proc_resident_size());
    const int cores = os_get_physical_cores();
    r["physicalCores"] = cores >= 1 ? jsoncons::json(cores) : jsoncons::json::null();

    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof mem;
    if (GlobalMemoryStatusEx(&mem)) {
        r["systemTotalMemoryBytes"] = static_cast<std::int64_t>(mem.ullTotalPhys);
        r["systemAvailableMemoryBytes"] = static_cast<std::int64_t>(mem.ullAvailPhys);
    } else {
        r["systemTotalMemoryBytes"] = jsoncons::json::null();
        r["systemAvailableMemoryBytes"] = jsoncons::json::null();
    }
    return r;
}

}  // namespace eb::obs
