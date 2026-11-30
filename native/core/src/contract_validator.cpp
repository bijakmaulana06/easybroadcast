#include "contract_validator.hpp"

#include <fstream>
#include <sstream>
#include <stdexcept>

namespace eb {

namespace js = jsoncons::jsonschema;

ContractValidator::ContractValidator(const std::filesystem::path& schemasDir) {
    std::error_code ec;
    if (!std::filesystem::is_directory(schemasDir, ec)) {
        throw std::runtime_error("schemas directory not found: " + schemasDir.string());
    }
    js::evaluation_options options;
    options.default_version(js::schema_version::draft202012()).require_format_validation(true);

    for (const auto& entry : std::filesystem::directory_iterator(schemasDir)) {
        const std::string file = entry.path().filename().string();
        const std::string suffix = ".schema.json";
        if (file.size() <= suffix.size() || file.compare(file.size() - suffix.size(), suffix.size(), suffix) != 0) {
            continue;
        }
        const std::string name = file.substr(0, file.size() - suffix.size());
        std::ifstream in(entry.path(), std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        try {
            jsoncons::json doc = jsoncons::json::parse(ss.str());
            schemas_[name] = std::make_unique<Schema>(js::make_json_schema(std::move(doc), options));
        } catch (const std::exception& e) {
            throw std::runtime_error("failed to compile schema '" + file + "': " + e.what());
        }
    }
    if (schemas_.empty()) {
        throw std::runtime_error("no *.schema.json files in " + schemasDir.string());
    }
}

bool ContractValidator::has(const std::string& name) const { return schemas_.count(name) != 0; }

ValidationResult ContractValidator::validate(const std::string& name, const std::string& json) const {
    ValidationResult r;
    try {
        jsoncons::json instance = jsoncons::json::parse(json);
        return validate(name, instance);
    } catch (const std::exception& e) {
        r.errors.push_back(std::string("parse error: ") + e.what());
        return r;
    }
}

ValidationResult ContractValidator::validate(const std::string& name, const jsoncons::json& instance) const {
    ValidationResult r;
    const auto it = schemas_.find(name);
    if (it == schemas_.end()) {
        r.errors.push_back("unknown schema: " + name);
        return r;
    }
    try {
        it->second->validate(instance, [&](const js::validation_message& m) -> js::walk_state {
            r.errors.push_back(m.instance_location().string() + " " + m.message());
            return js::walk_state::advance;
        });
    } catch (const std::exception& e) {
        r.errors.push_back(std::string("validation error: ") + e.what());
        return r;
    }
    r.valid = r.errors.empty();
    return r;
}

}  // namespace eb
