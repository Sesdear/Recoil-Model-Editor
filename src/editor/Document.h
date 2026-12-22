#pragma once

#include "core/Model.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace rme {

/// GUI-independent editable document with snapshot-based undo/redo.
/// Any mutation should go through modify() so it becomes undoable.
class Document {
public:
    explicit Document(Model initial = Model::makeDefault());

    const Model& model() const noexcept { return model_; }

    /// Applies fn to the model. If fn returns false or throws, the snapshot is
    /// restored and nothing is recorded. fn must return true only when it
    /// actually changed the model.
    template <typename Fn>
    bool modify(std::string label, Fn&& fn) {
        Model before = model_;
        bool changed = false;
        try {
            changed = fn(model_);
        } catch (...) {
            model_ = std::move(before);
            throw;
        }
        if (!changed) {
            model_ = std::move(before);
            return false;
        }
        pushUndo(std::move(before), std::move(label));
        ++revision_;
        dirty_ = true;
        notify();
        return true;
    }

    /// Replaces the whole model and clears history (open/new project).
    void load(Model model, std::string projectPath = {});
    /// Replaces model state as one undoable change (e.g. optimize, import).
    bool replaceModel(Model model, std::string label);

    bool canUndo() const noexcept { return !undo_.empty(); }
    bool canRedo() const noexcept { return !redo_.empty(); }
    bool undo();
    bool redo();
    std::string undoLabel() const;
    std::string redoLabel() const;
    void clearHistory();

    uint64_t revision() const noexcept { return revision_; }
    bool dirty() const noexcept { return dirty_; }
    void markSaved() noexcept { dirty_ = false; }
    void markDirty(bool dirty = true) noexcept { dirty_ = dirty; }
    const std::string& projectPath() const noexcept { return projectPath_; }
    void setProjectPath(std::string path) { projectPath_ = std::move(path); }

    using Listener = std::function<void()>;
    /// Returns a listener id that can be passed to removeListener().
    int addListener(Listener listener);
    void removeListener(int id);

    size_t undoDepth() const noexcept { return undo_.size(); }
    size_t redoDepth() const noexcept { return redo_.size(); }

private:
    struct UndoEntry {
        std::string label;
        Model before;
    };
    void pushUndo(Model before, std::string label);
    void notify();

    Model model_;
    std::vector<UndoEntry> undo_;
    std::vector<UndoEntry> redo_;
    std::string projectPath_;
    bool dirty_ = false;
    uint64_t revision_ = 0;
    int nextListenerId_ = 1;
    std::vector<std::pair<int, Listener>> listeners_;
};

} // namespace rme
