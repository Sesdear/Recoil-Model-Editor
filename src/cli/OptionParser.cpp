#include "cli/OptionParser.h"

#include <algorithm>
#include <utility>

namespace rme::cli {

OptionSpec flagOption(std::string name, std::vector<std::string> aliases) {
    OptionSpec spec;
    spec.name = std::move(name);
    spec.aliases = std::move(aliases);
    spec.mode = OptionValueMode::Flag;
    spec.arity = 0;
    return spec;
}

OptionSpec valueOption(std::string name, int arity, std::vector<std::string> aliases) {
    OptionSpec spec;
    spec.name = std::move(name);
    spec.aliases = std::move(aliases);
    spec.mode = OptionValueMode::Required;
    spec.arity = arity < 1 ? 1 : arity;
    return spec;
}

OptionSpec optionalNumberOption(std::string name, std::vector<std::string> aliases) {
    OptionSpec spec;
    spec.name = std::move(name);
    spec.aliases = std::move(aliases);
    spec.mode = OptionValueMode::OptionalNumeric;
    spec.arity = 1;
    return spec;
}

bool ParsedOptions::has(const std::string& name) const {
    return present_.find(name) != present_.end();
}

const std::vector<std::string>& ParsedOptions::values(const std::string& name) const {
    static const std::vector<std::string> empty;
    const auto it = values_.find(name);
    return it == values_.end() ? empty : it->second;
}

namespace {

bool isDigits(const std::string& text) {
    if (text.empty()) return false;
    return std::all_of(text.begin(), text.end(), [](unsigned char c) { return c >= '0' && c <= '9'; });
}

bool looksLikeLongOption(const std::string& token) {
    return token.size() > 2 && token[0] == '-' && token[1] == '-';
}

const OptionSpec* findLongSpec(const std::vector<OptionSpec>& specs, const std::string& name) {
    for (const auto& spec : specs) {
        if (spec.name == name) return &spec;
        for (const auto& alias : spec.aliases) {
            if (!alias.empty() && alias[0] != '-' && alias == name) return &spec;
        }
    }
    return nullptr;
}

const OptionSpec* findShortSpec(const std::vector<OptionSpec>& specs, const std::string& token) {
    for (const auto& spec : specs) {
        for (const auto& alias : spec.aliases) {
            if (!alias.empty() && alias[0] == '-' && alias == token) return &spec;
        }
    }
    return nullptr;
}

std::string missingValueMessage(const OptionSpec& spec) {
    if (spec.arity <= 1) return "Option '--" + spec.name + "' requires a value";
    return "Option '--" + spec.name + "' requires " + std::to_string(spec.arity) + " values";
}

} // namespace

bool parseOptions(const std::vector<std::string>& tokens, size_t start,
                  const std::vector<OptionSpec>& specs, ParsedOptions& out, std::string& error) {
    out = ParsedOptions{};
    error.clear();
    size_t i = start;
    while (i < tokens.size()) {
        const std::string& token = tokens[i];
        if (token == "--") {
            ++i;
            while (i < tokens.size()) out.positionals_.push_back(tokens[i++]);
            break;
        }
        if (looksLikeLongOption(token)) {
            std::string body = token.substr(2);
            std::string inlineValue;
            bool hasInline = false;
            const size_t eq = body.find('=');
            if (eq != std::string::npos) {
                inlineValue = body.substr(eq + 1);
                body = body.substr(0, eq);
                hasInline = true;
            }
            const OptionSpec* spec = findLongSpec(specs, body);
            if (!spec) {
                error = "Unknown option '--" + body + "'";
                return false;
            }
            const std::string display = "--" + spec->name;
            if (spec->mode == OptionValueMode::Flag) {
                if (hasInline) {
                    error = "Option '" + display + "' does not take a value";
                    return false;
                }
                out.present_.insert(spec->name);
                out.values_.erase(spec->name);
                ++i;
                continue;
            }
            std::vector<std::string> values;
            if (spec->mode == OptionValueMode::OptionalNumeric) {
                if (hasInline) {
                    values.push_back(inlineValue);
                } else if (i + 1 < tokens.size() && isDigits(tokens[i + 1])) {
                    values.push_back(tokens[i + 1]);
                    ++i;
                }
                out.present_.insert(spec->name);
                out.values_[spec->name] = std::move(values);
                ++i;
                continue;
            }
            int remaining = spec->arity;
            if (hasInline) {
                values.push_back(inlineValue);
                --remaining;
            }
            while (remaining > 0) {
                if (i + 1 >= tokens.size()) {
                    error = missingValueMessage(*spec);
                    return false;
                }
                const std::string& next = tokens[i + 1];
                if (looksLikeLongOption(next) || next == "--") {
                    error = missingValueMessage(*spec);
                    return false;
                }
                values.push_back(next);
                ++i;
                --remaining;
            }
            out.present_.insert(spec->name);
            out.values_[spec->name] = std::move(values);
            ++i;
            continue;
        }
        if (token.size() > 1 && token[0] == '-') {
            std::string body = token;
            std::string inlineValue;
            bool hasInline = false;
            const size_t eq = body.find('=');
            if (eq != std::string::npos) {
                inlineValue = body.substr(eq + 1);
                body = body.substr(0, eq);
                hasInline = true;
            }
            const OptionSpec* spec = findShortSpec(specs, body);
            if (!spec) {
                error = "Unknown option '" + body + "'";
                return false;
            }
            const std::string display = "--" + spec->name;
            if (spec->mode == OptionValueMode::Flag) {
                if (hasInline) {
                    error = "Option '" + body + "' does not take a value";
                    return false;
                }
                out.present_.insert(spec->name);
                out.values_.erase(spec->name);
                ++i;
                continue;
            }
            std::vector<std::string> values;
            if (hasInline) values.push_back(inlineValue);
            int remaining = spec->arity - static_cast<int>(values.size());
            while (remaining > 0) {
                if (i + 1 >= tokens.size()) {
                    error = missingValueMessage(*spec);
                    return false;
                }
                const std::string& next = tokens[i + 1];
                if (looksLikeLongOption(next) || next == "--") {
                    error = missingValueMessage(*spec);
                    return false;
                }
                values.push_back(next);
                ++i;
                --remaining;
            }
            out.present_.insert(spec->name);
            out.values_[spec->name] = std::move(values);
            ++i;
            continue;
        }
        out.positionals_.push_back(token);
        ++i;
    }
    return true;
}

} // namespace rme::cli
