// Runs the shared TS/C++ contract fixtures through jsoncons (Draft 2020-12). The TypeScript suite runs
// the exact same manifest through Ajv2020; both must agree on every case.
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include <jsoncons/json.hpp>

#include "contract_validator.hpp"
#include "test_util.hpp"

static std::string readFile(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

int main() {
    const std::filesystem::path fixtures = EB_FIXTURES_DIR;
    eb::ContractValidator validator{std::filesystem::path(EB_SCHEMAS_DIR)};

    const jsoncons::json manifest = jsoncons::json::parse(readFile(fixtures / "manifest.json"));
    int valid = 0, invalid = 0;
    for (const auto& c : manifest["cases"].array_range()) {
        const std::string schema = c["schema"].as<std::string>();
        const std::string file = c["file"].as<std::string>();
        const bool expected = c["valid"].as<bool>();
        const eb::ValidationResult r = validator.validate(schema, readFile(fixtures / file));
        ++ebtest::checks();
        if (r.valid != expected) {
            ++ebtest::failures();
            std::cerr << "MISMATCH " << file << " against " << schema << ": expected "
                      << (expected ? "valid" : "invalid") << ", got " << (r.valid ? "valid" : "invalid");
            for (const auto& e : r.errors) {
                std::cerr << "\n    " << e;
            }
            std::cerr << "\n";
        }
        (expected ? valid : invalid)++;
    }
    std::cout << "fixtures: " << valid << " valid, " << invalid << " invalid\n";
    EB_CHECK(valid >= 12);
    EB_CHECK(invalid >= 18);

    // unknown schema / non-JSON input are reported as invalid, never as valid
    EB_CHECK(!validator.validate("does-not-exist", std::string("{}")).valid);
    EB_CHECK(!validator.validate("ipc-envelope", std::string("not json")).valid);
    EB_TEST_MAIN_END();
}
