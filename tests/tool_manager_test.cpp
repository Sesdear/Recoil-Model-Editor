#include <gtest/gtest.h>

#include "editor/ToolManager.h"

#include <string>
#include <utility>
#include <vector>

namespace rme {
namespace {

const std::vector<EditorTool>& allTools() {
    static const std::vector<EditorTool> tools = {
        EditorTool::Select, EditorTool::BoxSelect, EditorTool::Move,
        EditorTool::Rotate, EditorTool::Scale,    EditorTool::EditPivot,
    };
    return tools;
}

TEST(ToolManagerTest, InitialState) {
    ToolManager tm;
    EXPECT_EQ(tm.activeTool(), EditorTool::Select);
    EXPECT_EQ(tm.previousTool(), EditorTool::Select);
    EXPECT_TRUE(tm.isActive(EditorTool::Select));
    for (EditorTool tool : allTools()) {
        EXPECT_EQ(tm.isActive(tool), tool == EditorTool::Select);
    }
}

TEST(ToolManagerTest, AllToolTransitions) {
    for (EditorTool from : allTools()) {
        for (EditorTool to : allTools()) {
            ToolManager tm;
            ASSERT_EQ(tm.activeTool(), EditorTool::Select);
            if (from != EditorTool::Select) {
                EXPECT_TRUE(tm.setTool(from));
            }

            std::vector<std::pair<EditorTool, EditorTool>> events;
            tm.addListener([&](EditorTool current, EditorTool previous) {
                events.emplace_back(current, previous);
            });

            if (from == to) {
                const EditorTool previousBefore = tm.previousTool();
                EXPECT_FALSE(tm.setTool(to));
                EXPECT_EQ(tm.activeTool(), from);
                EXPECT_EQ(tm.previousTool(), previousBefore);
                EXPECT_TRUE(events.empty());
            } else {
                EXPECT_TRUE(tm.setTool(to));
                EXPECT_EQ(tm.activeTool(), to);
                EXPECT_EQ(tm.previousTool(), from);
                ASSERT_EQ(events.size(), 1u);
                EXPECT_EQ(events[0].first, to);
                EXPECT_EQ(events[0].second, from);
            }
        }
    }
}

TEST(ToolManagerTest, EditPivotSwitchesToEveryOtherTool) {
    for (EditorTool target : allTools()) {
        if (target == EditorTool::EditPivot) continue;
        ToolManager tm;
        EXPECT_TRUE(tm.setTool(EditorTool::EditPivot));
        EXPECT_EQ(tm.activeTool(), EditorTool::EditPivot);

        int notifications = 0;
        EditorTool seenCurrent = EditorTool::EditPivot;
        EditorTool seenPrevious = EditorTool::EditPivot;
        tm.addListener([&](EditorTool current, EditorTool previous) {
            ++notifications;
            seenCurrent = current;
            seenPrevious = previous;
        });

        EXPECT_TRUE(tm.setTool(target));
        EXPECT_EQ(tm.activeTool(), target);
        EXPECT_EQ(tm.previousTool(), EditorTool::EditPivot);
        EXPECT_EQ(notifications, 1);
        EXPECT_EQ(seenCurrent, target);
        EXPECT_EQ(seenPrevious, EditorTool::EditPivot);
    }
}

TEST(ToolManagerTest, EscapeFromEditPivotReturnsToSelectNotPrevious) {
    ToolManager tm;
    EXPECT_TRUE(tm.setTool(EditorTool::Move));
    EXPECT_TRUE(tm.setTool(EditorTool::EditPivot));
    EXPECT_EQ(tm.previousTool(), EditorTool::Move);

    std::vector<std::pair<EditorTool, EditorTool>> events;
    tm.addListener([&](EditorTool current, EditorTool previous) {
        events.emplace_back(current, previous);
    });

    EXPECT_TRUE(tm.escape());
    EXPECT_EQ(tm.activeTool(), EditorTool::Select);
    EXPECT_EQ(tm.previousTool(), EditorTool::EditPivot);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].first, EditorTool::Select);
    EXPECT_EQ(events[0].second, EditorTool::EditPivot);

    // Already in Select: no change, no notification.
    EXPECT_FALSE(tm.escape());
    EXPECT_EQ(tm.activeTool(), EditorTool::Select);
    EXPECT_EQ(events.size(), 1u);
}

TEST(ToolManagerTest, EscapeFromNonSelectToolsReturnsToSelect) {
    for (EditorTool tool : allTools()) {
        if (tool == EditorTool::Select) continue;
        ToolManager tm;
        ASSERT_TRUE(tm.setTool(tool));
        int count = 0;
        tm.addListener([&](EditorTool, EditorTool) { ++count; });

        EXPECT_TRUE(tm.escape());
        EXPECT_EQ(tm.activeTool(), EditorTool::Select);
        EXPECT_EQ(tm.previousTool(), tool);
        EXPECT_EQ(count, 1);
        EXPECT_FALSE(tm.escape());
        EXPECT_EQ(count, 1);
    }
}

TEST(ToolManagerTest, RepeatedTriggerEditPivotFromMoveReturnsToMove) {
    ToolManager tm;
    EXPECT_TRUE(tm.setTool(EditorTool::Move));

    std::vector<EditorTool> sequence;
    tm.addListener([&](EditorTool current, EditorTool) { sequence.push_back(current); });

    EXPECT_TRUE(tm.triggerTool(EditorTool::EditPivot));
    EXPECT_EQ(tm.activeTool(), EditorTool::EditPivot);
    EXPECT_EQ(tm.previousTool(), EditorTool::Move);

    EXPECT_TRUE(tm.triggerTool(EditorTool::EditPivot));
    EXPECT_EQ(tm.activeTool(), EditorTool::Move);
    EXPECT_EQ(tm.previousTool(), EditorTool::EditPivot);

    ASSERT_EQ(sequence.size(), 2u);
    EXPECT_EQ(sequence[0], EditorTool::EditPivot);
    EXPECT_EQ(sequence[1], EditorTool::Move);
}

TEST(ToolManagerTest, RepeatedTriggerEditPivotFromSelectReturnsToSelect) {
    ToolManager tm;
    EXPECT_TRUE(tm.toggleEditPivot());
    EXPECT_EQ(tm.activeTool(), EditorTool::EditPivot);
    EXPECT_EQ(tm.previousTool(), EditorTool::Select);

    EXPECT_TRUE(tm.toggleEditPivot());
    EXPECT_EQ(tm.activeTool(), EditorTool::Select);
    EXPECT_EQ(tm.previousTool(), EditorTool::EditPivot);

    // Third trigger enters EditPivot again from Select.
    EXPECT_TRUE(tm.toggleEditPivot());
    EXPECT_EQ(tm.activeTool(), EditorTool::EditPivot);
    EXPECT_EQ(tm.previousTool(), EditorTool::Select);
}

TEST(ToolManagerTest, DirectSwitchFromEditPivotUpdatesPrevious) {
    ToolManager tm;
    EXPECT_TRUE(tm.setTool(EditorTool::Move));
    EXPECT_TRUE(tm.setTool(EditorTool::EditPivot));

    // Explicit tool switch while EditPivot is active: previous becomes EditPivot.
    EXPECT_TRUE(tm.setTool(EditorTool::Move));
    EXPECT_EQ(tm.activeTool(), EditorTool::Move);
    EXPECT_EQ(tm.previousTool(), EditorTool::EditPivot);

    // Next trigger of EditPivot records Move as previous.
    EXPECT_TRUE(tm.triggerTool(EditorTool::EditPivot));
    EXPECT_EQ(tm.activeTool(), EditorTool::EditPivot);
    EXPECT_EQ(tm.previousTool(), EditorTool::Move);

    // Triggering again goes back to Move.
    EXPECT_TRUE(tm.triggerTool(EditorTool::EditPivot));
    EXPECT_EQ(tm.activeTool(), EditorTool::Move);
    EXPECT_EQ(tm.previousTool(), EditorTool::EditPivot);
}

TEST(ToolManagerTest, RepeatedSwitchingSequence) {
    ToolManager tm;
    std::vector<EditorTool> events;
    tm.addListener([&](EditorTool current, EditorTool) { events.push_back(current); });

    EXPECT_TRUE(tm.setTool(EditorTool::Move));
    EXPECT_FALSE(tm.setTool(EditorTool::Move)); // no-op
    EXPECT_TRUE(tm.setTool(EditorTool::Rotate));
    EXPECT_TRUE(tm.triggerTool(EditorTool::EditPivot)); // Rotate -> EditPivot
    EXPECT_TRUE(tm.triggerTool(EditorTool::EditPivot)); // EditPivot -> Rotate
    EXPECT_TRUE(tm.setTool(EditorTool::EditPivot));    // Rotate -> EditPivot
    EXPECT_TRUE(tm.setTool(EditorTool::Scale));        // EditPivot -> Scale
    EXPECT_TRUE(tm.triggerTool(EditorTool::EditPivot)); // Scale -> EditPivot
    EXPECT_TRUE(tm.escape());                          // EditPivot -> Select
    EXPECT_TRUE(tm.setTool(EditorTool::BoxSelect));
    EXPECT_FALSE(tm.setTool(EditorTool::BoxSelect));

    const std::vector<EditorTool> expected = {
        EditorTool::Move,      EditorTool::Rotate,   EditorTool::EditPivot,
        EditorTool::Rotate,    EditorTool::EditPivot, EditorTool::Scale,
        EditorTool::EditPivot, EditorTool::Select,   EditorTool::BoxSelect,
    };
    EXPECT_EQ(events, expected);
    EXPECT_EQ(tm.activeTool(), EditorTool::BoxSelect);
    EXPECT_EQ(tm.previousTool(), EditorTool::Select);
}

TEST(ToolManagerTest, TriggerNonPivotToolBehavesLikeSetTool) {
    ToolManager tm;
    EXPECT_TRUE(tm.triggerTool(EditorTool::Scale));
    EXPECT_EQ(tm.activeTool(), EditorTool::Scale);
    EXPECT_EQ(tm.previousTool(), EditorTool::Select);
    EXPECT_FALSE(tm.triggerTool(EditorTool::Scale));
    EXPECT_EQ(tm.activeTool(), EditorTool::Scale);
    EXPECT_EQ(tm.previousTool(), EditorTool::Select);
}

TEST(ToolManagerTest, ListenerCountsAndNoDuplicateNotifications) {
    ToolManager tm;
    int callsA = 0;
    int callsB = 0;
    EditorTool lastCurrent = EditorTool::Rotate;
    EditorTool lastPrevious = EditorTool::Rotate;
    tm.addListener([&](EditorTool current, EditorTool previous) {
        ++callsA;
        lastCurrent = current;
        lastPrevious = previous;
    });
    tm.addListener([&](EditorTool, EditorTool) { ++callsB; });

    EXPECT_FALSE(tm.setTool(EditorTool::Select));
    EXPECT_EQ(callsA, 0);
    EXPECT_EQ(callsB, 0);

    EXPECT_TRUE(tm.setTool(EditorTool::Move));
    EXPECT_EQ(callsA, 1);
    EXPECT_EQ(callsB, 1);
    EXPECT_EQ(lastCurrent, EditorTool::Move);
    EXPECT_EQ(lastPrevious, EditorTool::Select);

    EXPECT_FALSE(tm.setTool(EditorTool::Move));
    EXPECT_EQ(callsA, 1);
    EXPECT_EQ(callsB, 1);

    EXPECT_TRUE(tm.setTool(EditorTool::EditPivot));
    EXPECT_EQ(callsA, 2);
    EXPECT_EQ(callsB, 2);
    EXPECT_EQ(lastCurrent, EditorTool::EditPivot);
    EXPECT_EQ(lastPrevious, EditorTool::Move);

    EXPECT_TRUE(tm.triggerTool(EditorTool::EditPivot));
    EXPECT_EQ(callsA, 3);
    EXPECT_EQ(callsB, 3);
    EXPECT_EQ(lastCurrent, EditorTool::Move);
    EXPECT_EQ(lastPrevious, EditorTool::EditPivot);
}

TEST(ToolManagerTest, RemoveListenerStopsNotifications) {
    ToolManager tm;
    int calls = 0;
    const int id = tm.addListener([&](EditorTool, EditorTool) { ++calls; });
    EXPECT_TRUE(tm.setTool(EditorTool::Move));
    EXPECT_EQ(calls, 1);
    tm.removeListener(id);
    EXPECT_TRUE(tm.setTool(EditorTool::Rotate));
    EXPECT_EQ(calls, 1);
    tm.removeListener(id); // removing twice is harmless
}

TEST(ToolManagerTest, RemovingAnotherListenerDuringNotificationIsSafe) {
    ToolManager tm;
    int firstCalls = 0;
    int secondCalls = 0;
    int thirdCalls = 0;
    int secondId = 0;
    std::vector<EditorTool> firstSeen;
    tm.addListener([&](EditorTool current, EditorTool) {
        ++firstCalls;
        firstSeen.push_back(current);
        tm.removeListener(secondId);
    });
    secondId = tm.addListener([&](EditorTool, EditorTool) { ++secondCalls; });
    tm.addListener([&](EditorTool, EditorTool) { ++thirdCalls; });

    EXPECT_TRUE(tm.setTool(EditorTool::Move));
    EXPECT_EQ(firstCalls, 1);
    EXPECT_EQ(secondCalls, 0);
    EXPECT_EQ(thirdCalls, 1);

    EXPECT_TRUE(tm.setTool(EditorTool::Rotate));
    EXPECT_EQ(firstCalls, 2);
    EXPECT_EQ(secondCalls, 0);
    EXPECT_EQ(thirdCalls, 2);
    ASSERT_EQ(firstSeen.size(), 2u);
    EXPECT_EQ(firstSeen[0], EditorTool::Move);
    EXPECT_EQ(firstSeen[1], EditorTool::Rotate);
}

TEST(ToolManagerTest, SelfRemovingListenerDuringNotificationIsSafe) {
    ToolManager tm;
    int calls = 0;
    int id = 0;
    id = tm.addListener([&](EditorTool, EditorTool) {
        ++calls;
        tm.removeListener(id);
    });

    EXPECT_TRUE(tm.setTool(EditorTool::Move));
    EXPECT_EQ(calls, 1);
    EXPECT_TRUE(tm.setTool(EditorTool::Rotate));
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(tm.activeTool(), EditorTool::Rotate);
}

TEST(ToolManagerTest, ListenerAddedDuringNotificationNotCalledForCurrentEvent) {
    ToolManager tm;
    int existingCalls = 0;
    int lateCalls = 0;
    tm.addListener([&](EditorTool, EditorTool) {
        ++existingCalls;
        tm.addListener([&](EditorTool, EditorTool) { ++lateCalls; });
    });

    EXPECT_TRUE(tm.setTool(EditorTool::Move));
    EXPECT_EQ(existingCalls, 1);
    EXPECT_EQ(lateCalls, 0);

    EXPECT_TRUE(tm.setTool(EditorTool::Rotate));
    EXPECT_EQ(existingCalls, 2);
    EXPECT_GE(lateCalls, 1);
}

TEST(ToolManagerTest, Names) {
    const std::vector<std::pair<EditorTool, std::pair<std::string, std::string>>> expected = {
        {EditorTool::Select, {"select", "Select"}},
        {EditorTool::BoxSelect, {"box_select", "Box Select"}},
        {EditorTool::Move, {"move", "Move"}},
        {EditorTool::Rotate, {"rotate", "Rotate"}},
        {EditorTool::Scale, {"scale", "Scale"}},
        {EditorTool::EditPivot, {"edit_pivot", "Edit Pivot"}},
    };
    for (const auto& [tool, names] : expected) {
        EXPECT_STREQ(editorToolName(tool), names.first.c_str());
        EXPECT_STREQ(editorToolDisplayName(tool), names.second.c_str());
    }
}

} // namespace
} // namespace rme
