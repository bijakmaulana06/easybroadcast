#include <string>
#include <vector>

#include <jsoncons/json.hpp>

#include "command_dispatcher.hpp"
#include "contract_validator.hpp"
#include "mock_production_backend.hpp"
#include "protocol.hpp"
#include "test_util.hpp"

using namespace eb;

static jsoncons::json call(CommandDispatcher& d, const std::string& cmd, const std::string& payloadJson,
                           std::int64_t now = 1790000000000) {
    const std::string env = protocol::makeEnvelope("request", cmd, payloadJson, "", now);
    return jsoncons::json::parse(d.dispatch(env));
}

int main() {
    ContractValidator validator{std::filesystem::path(EB_SCHEMAS_DIR)};
    std::int64_t now = 1790000000000;
    CommandDispatcher d(validator, [&] { return now; });
    InMemoryProductionBackend backend([&] { return now; });

    std::vector<std::string> events;
    backend.setEventSink([&](const std::string& type, const jsoncons::json&) { events.push_back(type); });
    registerProductionHandlers(d, backend);

    // 1. Scenes
    auto r = call(d, "scene.list", "{}");
    EB_CHECK(!r.contains("error"));
    EB_CHECK_EQ(r["payload"]["activeSceneName"].as<std::string>(), std::string("Program Main"));
    EB_CHECK_EQ(r["payload"]["scenes"].size(), static_cast<std::size_t>(3));

    r = call(d, "scene.switch", R"({"sceneName":"Presentation"})");
    EB_CHECK(!r.contains("error"));
    EB_CHECK(r["payload"]["verified"].as<bool>());
    EB_CHECK_EQ(r["payload"]["activeSceneName"].as<std::string>(), std::string("Presentation"));
    EB_CHECK(!events.empty() && events.back() == "scene.changed");

    r = call(d, "scene.switch", R"({"sceneName":"DoesNotExist"})");
    EB_CHECK_EQ(r["error"]["code"].as<std::string>(), std::string("TARGET_NOT_FOUND"));

    // 2. Sources & visibility
    r = call(d, "source.listForScene", R"({"sceneName":"Presentation"})");
    EB_CHECK(!r.contains("error"));
    EB_CHECK_EQ(r["payload"]["items"].size(), static_cast<std::size_t>(3));

    r = call(d, "source.setVisibility", R"({"sceneName":"Presentation","sourceName":"Main Camera","visible":true})");
    EB_CHECK(!r.contains("error"));
    EB_CHECK(r["payload"]["verified"].as<bool>());
    EB_CHECK(r["payload"]["visible"].as<bool>());

    r = call(d, "source.getVisibility", R"({"sceneName":"Presentation","sourceName":"Main Camera"})");
    EB_CHECK(r["payload"]["visible"].as<bool>());

    r = call(d, "source.setVisibility", R"({"sceneName":"Presentation","sourceName":"Ghost","visible":false})");
    EB_CHECK_EQ(r["error"]["code"].as<std::string>(), std::string("TARGET_NOT_FOUND"));

    // 3. Audio & devices
    r = call(d, "audio.setVolume", R"({"sourceName":"Host Mic","volumeDb":-6.0})");
    EB_CHECK(!r.contains("error"));
    EB_CHECK(r["payload"]["verified"].as<bool>());

    r = call(d, "audio.setMute", R"({"sourceName":"Host Mic","muted":true})");
    EB_CHECK(!r.contains("error"));
    EB_CHECK(r["payload"]["muted"].as<bool>());

    r = call(d, "audio.listDevices", "{}");
    EB_CHECK(!r.contains("error"));
    EB_CHECK(!r["payload"]["inputDevices"].empty());

    // 4. Outputs & duplicate conflict prevention
    r = call(d, "output.startRecording", "{}");
    EB_CHECK(!r.contains("error"));
    EB_CHECK(r["payload"]["active"].as<bool>());

    r = call(d, "output.startRecording", "{}");
    EB_CHECK_EQ(r["error"]["code"].as<std::string>(), std::string("CONFLICT_STATE"));

    r = call(d, "output.stopRecording", "{}");
    EB_CHECK(!r.contains("error"));
    EB_CHECK(!r["payload"]["active"].as<bool>());

    r = call(d, "output.startVirtualCam", "{}");
    EB_CHECK(r["payload"]["active"].as<bool>());
    r = call(d, "output.stopVirtualCam", "{}");
    EB_CHECK(!r["payload"]["active"].as<bool>());

    backend.setSimulateStreamStartFailure(true);
    r = call(d, "output.startStreaming", "{}");
    EB_CHECK_EQ(r["error"]["code"].as<std::string>(), std::string("STATE_VERIFICATION_FAILED"));

    backend.setSimulateStreamStartFailure(false);
    r = call(d, "output.startStreaming", "{}");
    EB_CHECK(r["payload"]["active"].as<bool>());
    backend.simulateUnexpectedStreamDrop("RTMP TCP reset");
    r = call(d, "output.getStatus", "{}");
    EB_CHECK(!r["payload"]["streaming"]["active"].as<bool>());
    EB_CHECK_EQ(r["payload"]["streaming"]["lastError"].as<std::string>(), std::string("RTMP TCP reset"));

    // 5. Device detection & telemetry
    r = call(d, "device.list", "{}");
    EB_CHECK(!r.contains("error"));
    EB_CHECK(r["payload"]["osDevices"].size() >= 2);
    EB_CHECK(r["payload"]["obsConfiguredDevices"].size() >= 3);

    r = call(d, "system.getTelemetry", "{}");
    EB_CHECK(!r.contains("error"));
    EB_CHECK(r["payload"]["obsVersion"].is_null());

    EB_TEST_MAIN_END();
}
