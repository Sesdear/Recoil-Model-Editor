#include "editor/ToolManager.h"

#include <algorithm>
#include <utility>

namespace rme {

const char* editorToolName(EditorTool tool) {
    switch (tool) {
        case EditorTool::Select: return "select";
        case EditorTool::BoxSelect: return "box_select";
        case EditorTool::Move: return "move";
        case EditorTool::Rotate: return "rotate";
        case EditorTool::Scale: return "scale";
        case EditorTool::EditPivot: return "edit_pivot";
    }
    return "select";
}

const char* editorToolDisplayName(EditorTool tool) {
    switch (tool) {
        case EditorTool::Select: return "Select";
        case EditorTool::BoxSelect: return "Box Select";
        case EditorTool::Move: return "Move";
        case EditorTool::Rotate: return "Rotate";
        case EditorTool::Scale: return "Scale";
        case EditorTool::EditPivot: return "Edit Pivot";
    }
    return "Select";
}

ToolManager::ToolManager() = default;

bool ToolManager::setTool(EditorTool tool) {
    if (tool == active_) return false;
    const EditorTool previous = active_;
    active_ = tool;
    previous_ = previous;
    notify(active_, previous_);
    return true;
}

bool ToolManager::triggerTool(EditorTool tool) {
    if (tool == EditorTool::EditPivot && active_ == EditorTool::EditPivot) {
        const EditorTool target = (previous_ == EditorTool::EditPivot) ? EditorTool::Select : previous_;
        return setTool(target);
    }
    return setTool(tool);
}

bool ToolManager::escape() {
    if (active_ == EditorTool::Select) return false;
    return setTool(EditorTool::Select);
}

bool ToolManager::toggleEditPivot() {
    return triggerTool(EditorTool::EditPivot);
}

int ToolManager::addListener(Listener listener) {
    const int id = nextListenerId_++;
    listeners_.emplace_back(id, std::move(listener));
    return id;
}

void ToolManager::removeListener(int id) {
    listeners_.erase(std::remove_if(listeners_.begin(), listeners_.end(),
                                    [id](const auto& entry) { return entry.first == id; }),
                     listeners_.end());
}

void ToolManager::notify(EditorTool current, EditorTool previous) {
    // Snapshot ids so listeners may add/remove listeners during notification.
    // Each callback is copied out before invocation so a listener that removes
    // itself does not destroy the function object while it is executing.
    std::vector<int> ids;
    ids.reserve(listeners_.size());
    for (const auto& entry : listeners_) ids.push_back(entry.first);

    for (const int id : ids) {
        Listener fn;
        bool alive = false;
        for (const auto& entry : listeners_) {
            if (entry.first == id) {
                fn = entry.second;
                alive = true;
                break;
            }
        }
        if (alive && fn) fn(current, previous);
    }
}

} // namespace rme
