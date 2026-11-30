#include <obs-frontend-api.h>
#include <obs-module.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

#include "clock.hpp"
#include "obs_production_backend.hpp"
#include "win32/named_pipe_server.hpp"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("obs-easybroadcast", "en-US")

namespace {

std::atomic<bool> g_frontendReady{false};
std::unique_ptr<eb::obs::ObsProductionBackend> g_backend;
std::unique_ptr<eb::win32::NamedPipeServer> g_server;

std::filesystem::path resolveSchemasDir() {
    wchar_t* envBuf = nullptr;
    std::size_t envLen = 0;
    if (_wdupenv_s(&envBuf, &envLen, L"EASYBROADCAST_SCHEMAS_DIR") == 0 && envBuf != nullptr) {
        std::filesystem::path p(envBuf);
        free(envBuf);
        if (std::filesystem::is_directory(p)) {
            return p;
        }
    }
    char* dataPath = obs_module_file("schemas");
    if (dataPath != nullptr) {
        std::filesystem::path p(dataPath);
        bfree(dataPath);
        if (std::filesystem::is_directory(p)) {
            return p;
        }
    }
    return {};
}

void onFrontendEvent(enum obs_frontend_event event, void*) {
    if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
        g_frontendReady.store(true);
    }
    if (event == OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN || event == OBS_FRONTEND_EVENT_EXIT) {
        g_frontendReady.store(false);
        if (g_backend) {
            g_backend->onFrontendEvent(event);
        }
        if (g_server) {
            g_server->stop();
        }
        return;
    }
    if (g_backend) {
        g_backend->onFrontendEvent(event);
    }
}

}  // namespace

const char* obs_module_name(void) { return "EasyBroadcast"; }

const char* obs_module_description(void) {
    return "EasyBroadcast authenticated local IPC bridge and Production Command Engine for OBS Studio";
}

bool obs_module_load(void) {
    obs_frontend_add_event_callback(onFrontendEvent, nullptr);

    const std::filesystem::path schemasDir = resolveSchemasDir();
    if (schemasDir.empty()) {
        blog(LOG_WARNING,
             "[obs-easybroadcast] Schemas directory not configured (set EASYBROADCAST_SCHEMAS_DIR or "
             "bundle data/schemas). IPC server will remain inactive.");
        return true;
    }

    g_backend = std::make_unique<eb::obs::ObsProductionBackend>();
    g_backend->initialize();

    eb::win32::NamedPipeServerConfig cfg;
    cfg.schemasDir = schemasDir;
    cfg.mode = "obs-plugin";
    cfg.productionBackend = g_backend.get();
    cfg.obsStatusProvider = [] {
        eb::ObsStatus st;
        st.pluginLoaded = true;
        const char* ver = obs_get_version_string();
        st.obsVersion = ver != nullptr ? ver : "unknown";
        st.frontendReady = g_frontendReady.load();
        return st;
    };
    cfg.log = [](const std::string& msg) { blog(LOG_INFO, "[obs-easybroadcast] %s", msg.c_str()); };

    g_server = std::make_unique<eb::win32::NamedPipeServer>(std::move(cfg));
    g_backend->setEventSink([](const std::string& eventType, const jsoncons::json& data) {
        if (!g_server || !g_server->running()) {
            return;
        }
        jsoncons::json ev(jsoncons::json_object_arg);
        ev["eventType"] = eventType;
        ev["occurredAtMs"] = eb::systemNowMs();
        ev["data"] = data;
        g_server->publishEvent("obs.event", ev.to_string());
    });

    const eb::TransportResult res = g_server->start();
    if (!res.ok) {
        blog(LOG_ERROR, "[obs-easybroadcast] Failed to start IPC server: %s", res.error.c_str());
        g_server.reset();
        g_backend->shutdown();
        g_backend.reset();
    } else {
        blog(LOG_INFO, "[obs-easybroadcast] plugin loaded");
    }
    return true;
}

void obs_module_unload(void) {
    obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
    g_frontendReady.store(false);
    if (g_backend) {
        g_backend->shutdown();
    }
    if (g_server) {
        g_server->stop();
        g_server.reset();
    }
    g_backend.reset();
    blog(LOG_INFO, "[obs-easybroadcast] plugin unloaded");
}
