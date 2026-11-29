#include <obs-frontend-api.h>
#include <obs-module.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

#include "win32/named_pipe_server.hpp"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("obs-easybroadcast", "en-US")

namespace {

std::atomic<bool> g_frontendReady{false};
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
    } else if (event == OBS_FRONTEND_EVENT_EXIT) {
        g_frontendReady.store(false);
        if (g_server) {
            g_server->stop();
        }
    }
}

}  // namespace

const char* obs_module_name(void) { return "EasyBroadcast"; }

const char* obs_module_description(void) {
    return "EasyBroadcast authenticated local IPC bridge for OBS Studio";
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

    eb::win32::NamedPipeServerConfig cfg;
    cfg.schemasDir = schemasDir;
    cfg.mode = "obs-plugin";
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
    const eb::TransportResult res = g_server->start();
    if (!res.ok) {
        blog(LOG_ERROR, "[obs-easybroadcast] Failed to start IPC server: %s", res.error.c_str());
        g_server.reset();
    }
    return true;
}

void obs_module_unload(void) {
    obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
    g_frontendReady.store(false);
    if (g_server) {
        g_server->stop();
        g_server.reset();
    }
}
