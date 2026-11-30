#pragma once
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <jsoncons/json.hpp>
#include <jsoncons_ext/jsonschema/jsonschema.hpp>

namespace eb {

struct ValidationResult {
    bool valid = false;
    std::vector<std::string> errors;
};

/// JSON Schema Draft 2020-12 validation (jsoncons) over every `*.schema.json` in a directory.
class ContractValidator {
public:
    /// Throws std::runtime_error when the directory is missing/empty or a schema fails to compile.
    explicit ContractValidator(const std::filesystem::path& schemasDir);

    bool has(const std::string& name) const;

    /// Parses `json` strictly (any parse error -> invalid) then validates.
    ValidationResult validate(const std::string& name, const std::string& json) const;
    ValidationResult validate(const std::string& name, const jsoncons::json& instance) const;

private:
    using Schema = jsoncons::jsonschema::json_schema<jsoncons::json>;
    std::map<std::string, std::unique_ptr<Schema>> schemas_;
};

}  // namespace eb
