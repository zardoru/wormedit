// In VS Code, run Terminal → Run Build Task to check every move in this file.
#include <wormedit/core/lane_order.h>
#include <cstdio> // For looking inside while you work: printf("key %d of %d\n", key, count);

namespace wormedit {

// Return the key a note should move to. Four keys are numbered 0, 1, 2, 3.
// Each side is handled separately. Scratch and pedal lanes stay put.
int rotate_left(int key, int count) {
    if (key == 0) return count - 1;
    return key - 1;
}

int rotate_right(int key, int count) {
    if (key == count - 1) return 0;
    return key + 1;
}

// To add a button in Compose → Inspector → Transform, write a function above, then add
// one row below with a unique ID, button text and function name.
// Save and run the check. Look for your button's name and where the notes A B C D went.
// Copy a line in check_examples() in tests/core/edit_rules_tests.cpp to test it.
lane_moves_t lane_moves() {
    static const lane_move_messages_t rotation{
        "Selection rotated.", "Rotation moved no notes.", "The layout has no lanes to rotate."};
    static const lane_move_t moves[] = {
        {"rotate-left", "Rotate lanes left", rotate_left, rotation},
        {"rotate-right", "Rotate lanes right", rotate_right, rotation},
    };
    return moves;
}

} // namespace wormedit
