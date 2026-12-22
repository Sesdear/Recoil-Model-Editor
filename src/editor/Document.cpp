#include "editor/Document.h"

#include <algorithm>
#include <utility>

namespace rme {

namespace {
constexpr size_t kMaxUndoDepth = 200;
}

Document::Document(Model initial) : model_(std::move(initial)) {}

void Document::pushUndo(Model before, std::string label) {
    undo_.push_back({std::move(label), std::move(before)});
    if (undo_.size() > kMaxUndoDepth) {
        undo_.erase(undo_.begin());
    }
    redo_.clear();
}

void Document::load(Model model, std::string projectPath) {
    model_ = std::move(model);
    projectPath_ = std::move(projectPath);
    undo_.clear();
    redo_.clear();
    dirty_ = false;
    ++revision_;
    notify();
}

bool Document::replaceModel(Model model, std::string label) {
    return modify(std::move(label), [&](Model& m) {
        m = std::move(model);
        return true;
    });
}

bool Document::undo() {
    if (undo_.empty()) return false;
    UndoEntry entry = std::move(undo_.back());
    undo_.pop_back();
    redo_.push_back({entry.label, model_});
    model_ = std::move(entry.before);
    ++revision_;
    dirty_ = true;
    notify();
    return true;
}

bool Document::redo() {
    if (redo_.empty()) return false;
    UndoEntry entry = std::move(redo_.back());
    redo_.pop_back();
    undo_.push_back({entry.label, model_});
    model_ = std::move(entry.before);
    ++revision_;
    dirty_ = true;
    notify();
    return true;
}

std::string Document::undoLabel() const {
    return undo_.empty() ? std::string() : undo_.back().label;
}

std::string Document::redoLabel() const {
    return redo_.empty() ? std::string() : redo_.back().label;
}

void Document::clearHistory() {
    undo_.clear();
    redo_.clear();
}

int Document::addListener(Listener listener) {
    const int id = nextListenerId_++;
    listeners_.emplace_back(id, std::move(listener));
    return id;
}

void Document::removeListener(int id) {
    listeners_.erase(std::remove_if(listeners_.begin(), listeners_.end(),
                                    [id](const auto& p) { return p.first == id; }),
                     listeners_.end());
}

void Document::notify() {
    // Copy ids first: listeners may add/remove listeners while running.
    const auto listeners = listeners_;
    for (const auto& [id, fn] : listeners) {
        (void)id;
        if (fn) fn();
    }
}

} // namespace rme
