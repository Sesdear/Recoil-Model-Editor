#pragma once

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace rme::cli {

enum class OptionValueMode {
    Flag,
    Required,
    OptionalNumeric,
};

struct OptionSpec {
    /// Canonical long option name without leading dashes (e.g. "scale").
    std::string name;
    /// Extra long names without dashes, or short tokens with their dash (e.g. "-p").
    std::vector<std::string> aliases;
    OptionValueMode mode = OptionValueMode::Flag;
    /// Number of values consumed for Required options (1 or 2).
    int arity = 1;
};

OptionSpec flagOption(std::string name, std::vector<std::string> aliases = {});
OptionSpec valueOption(std::string name, int arity = 1, std::vector<std::string> aliases = {});
OptionSpec optionalNumberOption(std::string name, std::vector<std::string> aliases = {});

class ParsedOptions {
public:
    bool has(const std::string& name) const;
    const std::vector<std::string>& values(const std::string& name) const;
    const std::vector<std::string>& positionals() const noexcept { return positionals_; }

private:
    friend bool parseOptions(const std::vector<std::string>&, size_t, const std::vector<OptionSpec>&,
                             ParsedOptions&, std::string&);

    std::set<std::string> present_;
    std::map<std::string, std::vector<std::string>> values_;
    std::vector<std::string> positionals_;
};

/// Parses tokens[start..] using specs. Options may appear in any order and both
/// "--opt value" and "--opt=value" are accepted. Positional arguments are
/// collected in order; "--" ends option parsing.
bool parseOptions(const std::vector<std::string>& tokens, size_t start,
                  const std::vector<OptionSpec>& specs, ParsedOptions& out, std::string& error);

} // namespace rme::cli
