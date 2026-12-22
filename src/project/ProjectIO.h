#pragma once

#include "core/Model.h"
#include "core/Result.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rme::project {

inline constexpr uint32_t kProjectFormatVersion = 1;

/// .rmodel is a ZIP container with manifest.json and embedded texture assets.
Result<std::vector<uint8_t>> serializeProject(const Model& model);
Result<Model> deserializeProject(const uint8_t* data, size_t size);
Result<Model> deserializeProject(const std::vector<uint8_t>& bytes);

/// Atomic save (temp file + rename). Status carries warnings/errors.
Status saveProjectFile(const Model& model, const std::string& path);
Result<Model> loadProjectFile(const std::string& path);

struct RecoveryInfo {
    std::string autosavePath;
    std::string originalProjectPath;
    std::string timestamp; // ISO-8601 UTC
    std::string modelName;
};

/// Crash-recovery autosave storage in a directory chosen by the application
/// (e.g. QStandardPaths::AppDataLocation + "/autosave").
class RecoveryStore {
public:
    explicit RecoveryStore(std::string directory);

    Status writeAutosave(const Model& model, const std::string& originalProjectPath);
    std::optional<RecoveryInfo> recoveryInfo() const;
    Result<Model> loadRecovery() const;
    bool clearRecovery() const;
    const std::string& directory() const noexcept { return directory_; }

private:
    std::string autosavePath() const;
    std::string metaPath() const;
    std::string directory_;
};

/// Persistent recent-projects list (JSON). All methods are safe when the
/// backing file is missing or malformed.
class RecentProjects {
public:
    explicit RecentProjects(std::string filePath = {});

    const std::vector<std::string>& entries() const noexcept { return entries_; }
    void reload();
    bool add(const std::string& path, size_t maxEntries = 12);
    bool remove(const std::string& path);
    bool clear();
    bool save() const;

private:
    std::string filePath_;
    std::vector<std::string> entries_;
};

} // namespace rme::project
