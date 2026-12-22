#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace rme {

enum class Severity { Info, Warning, Error };

struct Diagnostic {
    Severity severity = Severity::Info;
    std::string message;

    static Diagnostic info(std::string m) { return {Severity::Info, std::move(m)}; }
    static Diagnostic warning(std::string m) { return {Severity::Warning, std::move(m)}; }
    static Diagnostic error(std::string m) { return {Severity::Error, std::move(m)}; }
};

template <typename T>
struct Result {
    std::optional<T> value;
    std::vector<Diagnostic> diagnostics;

    bool ok() const noexcept { return value.has_value(); }
    explicit operator bool() const noexcept { return ok(); }

    T& operator*() { return *value; }
    const T& operator*() const { return *value; }
    T* operator->() { return &*value; }
    const T* operator->() const { return &*value; }

    static Result success(T v, std::vector<Diagnostic> diags = {}) {
        Result r;
        r.value.emplace(std::move(v));
        r.diagnostics = std::move(diags);
        return r;
    }

    static Result failure(std::string message, std::vector<Diagnostic> diags = {}) {
        Result r;
        diags.push_back(Diagnostic::error(std::move(message)));
        r.diagnostics = std::move(diags);
        return r;
    }
};


/// Status for operations that do not return a value.
struct Status {
    std::vector<Diagnostic> diagnostics;
    bool success = false;

    bool ok() const noexcept { return success; }
    explicit operator bool() const noexcept { return success; }

    static Status successStatus(std::vector<Diagnostic> diags = {}) {
        Status s;
        s.success = true;
        s.diagnostics = std::move(diags);
        return s;
    }
    static Status failure(std::string message, std::vector<Diagnostic> diags = {}) {
        Status s;
        diags.push_back(Diagnostic::error(std::move(message)));
        s.diagnostics = std::move(diags);
        return s;
    }
};

template <typename T>
Result<T> fail(std::string message) {
    return Result<T>::failure(std::move(message));
}

} // namespace rme
