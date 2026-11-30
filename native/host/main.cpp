// easybroadcast_native_host: standalone native IPC endpoint used for end-to-end verification of the
// authenticated Named Pipe protocol without OBS. It hosts exactly the same core as the OBS plugin.
//
//   easybroadcast_native_host --schemas-dir <dir> [--runtime-dir <dir>] [--pipe-suffix <s>] [--duration-ms <n>]
//
// Prints one JSON "ready" line on stdout, then runs until stdin reaches EOF, Ctrl+C, or --duration-ms.

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

#include <jsoncons/json.hpp>

#include "clock.hpp"
#include "mock_production_backend.hpp"
#include "win32/named_pipe_server.hpp"

namespace {

std::mutex g_mutex;
std::condition_variable g_cv;
std::atomic<bool> g_stop{false};

void requestStop() {
    g_stop.store(true);
    g_cv.notify_all();
}

BOOL WINAPI onConsoleEvent(DWORD) {
    requestStop();
    return TRUE;
}

}  // namespace

int main(int argc, char** argv) {
    eb::win32::NamedPipeServerConfig cfg;
    cfg.mode = "standalone-host";
    long long durationMs = -1;
    bool failStreamStart = false;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "missing value for " << a << "\n";
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--runtime-dir") {
            cfg.runDir = next();
        } else if (a == "--schemas-dir") {
            cfg.schemasDir = next();
        } else if (a == "--pipe-suffix") {
            cfg.pipeSuffix = next();
        } else if (a == "--duration-ms") {
            durationMs = std::atoll(next().c_str());
        } else if (a == "--fail-stream-start") {
            failStreamStart = true;
        } else {
            std::cerr << "unknown argument: " << a << "\n";
            return 2;
        }
    }
    if (cfg.schemasDir.empty()) {
        std::cerr << "--schemas-dir is required\n";
        return 2;
    }
    cfg.log = [](const std::string& m) { std::cerr << "[native-host] " << m << std::endl; };

    SetConsoleCtrlHandler(onConsoleEvent, TRUE);

    eb::InMemoryProductionBackend backend;
    backend.setSimulateStreamStartFailure(failStreamStart);
    cfg.productionBackend = &backend;

    eb::win32::NamedPipeServer server(cfg);
    backend.setEventSink([&server](const std::string& eventType, const jsoncons::json& data) {
        jsoncons::json ev(jsoncons::json_object_arg);
        ev["eventType"] = eventType;
        ev["occurredAtMs"] = eb::systemNowMs();
        ev["data"] = data;
        server.publishEvent("obs.event", ev.to_string());
    });
    const eb::TransportResult r = server.start();
    if (!r.ok) {
        std::cerr << "start failed: " << r.error << "\n";
        return 1;
    }

    jsoncons::json ready(jsoncons::json_object_arg);
    ready["event"] = "ready";
    ready["pipeName"] = server.pipeName();
    ready["tokenPath"] = server.tokenPath().string();
    ready["pid"] = static_cast<std::int64_t>(GetCurrentProcessId());
    std::cout << ready.to_string() << std::endl;

    std::thread stdinWatcher([] {
        char c;
        while (std::cin.get(c)) {
        }
        requestStop();  // stdin closed: parent wants us to exit gracefully
    });
    stdinWatcher.detach();

    {
        std::unique_lock<std::mutex> lock(g_mutex);
        if (durationMs >= 0) {
            g_cv.wait_for(lock, std::chrono::milliseconds(durationMs), [] { return g_stop.load(); });
        } else {
            g_cv.wait(lock, [] { return g_stop.load(); });
        }
    }
    server.stop();
    std::cerr << "[native-host] stopped\n";
    return 0;
}
