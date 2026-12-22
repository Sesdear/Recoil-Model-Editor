#pragma once

#include <functional>
#include <utility>
#include <vector>

namespace rme {

/// Active editor tool. EditPivot is a toggleable transient tool: triggering it
/// again or pressing Escape returns to the previous tool / Select.
enum class EditorTool {
    Select,
    BoxSelect,
    Move,
    Rotate,
    Scale,
    EditPivot,
};

/// Stable lowercase identifier, e.g. "select", "edit_pivot".
const char* editorToolName(EditorTool tool);

/// Human-readable label, e.g. "Select", "Edit Pivot".
const char* editorToolDisplayName(EditorTool tool);

/// GUI-independent single source of truth for the active editor tool.
class ToolManager {
public:
    using Listener = std::function<void(EditorTool current, EditorTool previous)>;

    ToolManager();

    EditorTool activeTool() const noexcept { return active_; }
    EditorTool previousTool() const noexcept { return previous_; }
    bool isActive(EditorTool tool) const noexcept { return active_ == tool; }

    /// Absolute switch: changing to a different tool records the old active
    /// tool as previous and notifies listeners. Returns false if unchanged.
    bool setTool(EditorTool tool);

    /// UI button / hotkey semantics. Triggering EditPivot while it is already
    /// active exits back to the previous non-pivot tool (or Select). Other
    /// tools behave like setTool().
    bool triggerTool(EditorTool tool);

    /// Outside-drag Escape semantics: leave any non-Select tool for Select.
    bool escape();

    /// Convenience for triggerTool(EditorTool::EditPivot).
    bool toggleEditPivot();

    /// Returns a listener id that can be passed to removeListener().
    int addListener(Listener listener);
    void removeListener(int id);

private:
    void notify(EditorTool current, EditorTool previous);

    EditorTool active_ = EditorTool::Select;
    EditorTool previous_ = EditorTool::Select;
    int nextListenerId_ = 1;
    std::vector<std::pair<int, Listener>> listeners_;
};

} // namespace rme
