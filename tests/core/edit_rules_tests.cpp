#include "edits/notes.h"
#include <wormedit/core/document.h>
#include <wormedit/core/lane_order.h>
#include <wormedit/core/timing_lane_catalog.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <source_location>
#include <string>
#include <string_view>
#include <thread>

using namespace wormedit;

namespace {
void expect_move(const char* id, const char* before, const char* expected);

// Copy a line. Use the ID from src/edits/move_notes.cpp.
// Each letter is one note, read from left to right. A dot is an empty key.
void check_examples() {
    expect_move("rotate-left",  "ABCD", "BCDA");
    expect_move("rotate-right", "ABCD", "DABC");
    expect_move("rotate-left",  "A..", "..A");
    expect_move("rotate-right", "..A", "A..");
}

int checks_passed = 0;

// Name what is about to run, so a crash or an endless loop leaves its name on screen.
void announce(const char* name) {
    std::printf("Checking %s\n", name);
    std::fflush(stdout);
}

void stop_endless_loops() {
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(10));
        std::fprintf(stderr, "\nStill busy after 10 seconds with the last check named above.\n"
                             "Look for a loop that never ends.\n");
        std::_Exit(1);
    }).detach();
}

void expect(bool passed, const char* message,
            std::source_location where = std::source_location::current()) {
    if (passed) {
        ++checks_passed;
        return;
    }
    std::fprintf(stderr, "\nFailed: %s\n"
                         "Look in src/edits. If you meant to change this, update the check at %s:%u.\n",
                 message, where.file_name(), static_cast<unsigned>(where.line()));
    std::exit(1);
}

void check_notes() {
    announce("note rules");
    using enum note_kind_t;
    expect(held_note_kind(tap) == hold, "Dragging a tap out should make a hold");
    expect(held_note_kind(roll) == roll, "A roll should stay a roll");
    expect(held_note_kind(fake) == fake, "A long fake should stay fake");
    expect(resized_note_kind(false) == tap, "Shortening a hold to zero should make a tap");
    expect(resized_note_kind(true) == hold, "Extending a tap should make a hold");
    expect(!needs_note_end(fake) && can_have_note_end(fake), "Fakes can be short or long");
    expect(needs_note_end(roll) && needs_note_end(hold), "Rolls and holds need a tail");
    expect(!can_have_note_end(mine), "Mines cannot have a tail");
    expect(can_place_note(format_family_t::stepmania, lift), "StepMania has lifts");
    expect(!can_place_note(format_family_t::bms, lift), "BMS has no lifts");
    expect(paint_over_note(tap, tap, false, true, true) == paint_result_t::keep, "Draw keeps a tap");
    expect(paint_over_note(tap, tap, false, true, false) == paint_result_t::remove, "Toggle erases a tap");
    expect(paint_over_note(tap, mine, false, true, true) == paint_result_t::blocked, "Draw protects a mine");
    expect(paint_over_note(tap, hold, true, false, true) == paint_result_t::remove, "Draw removes a hold");
}

void check_resize() {
    announce("resizing a note");
    note_t note;
    note.label = "Kick";
    interaction_detail::resized_note_t change;
    change.end_position = local_position_t{measure_id_t{1}, 30};
    expect(change.apply_to(note), "Dragging a tap should change it");
    expect(note.kind == note_kind_t::hold && note.end == change.end_position, "The hold needs its new end");
    expect(!change.apply_to(note), "Repeating the edit should skip Undo");
    change.end_position.reset();
    expect(change.apply_to(note), "Removing the tail should change the hold");
    expect(note.kind == note_kind_t::tap && !note.end, "Removing the tail makes a tap");
    expect(note.label == "Kick", "Resizing should preserve the label");
}

std::string check_move(const lane_move_t& move, std::string_view before) {
    expect(!before.empty() && before.size() <= 48, "Use 1 to 48 keys in your example");
    const int count = static_cast<int>(before.size());
    std::string after(count, '.');
    int source[48]{};
    for (int key = 0; key < count; ++key) {
        const int target = move.destination(key, count);
        if (target < 0 || target >= count) {
            std::fprintf(stderr, "\nWith %d keys, %s moves key %d to %d. Use a key from 0 to %d.\n",
                         count, move.title, key, target, count - 1);
            std::exit(1);
        }
        if (source[target]) {
            std::fprintf(stderr, "\nWith %d keys, %s sends both key %d and key %d to key %d. One note would be lost.\n",
                         count, move.title, source[target] - 1, key, target);
            std::exit(1);
        }
        source[target] = key + 1;
        after[target] = before[key];
        ++checks_passed;
    }
    return after;
}

const lane_move_t& find_move(const char* id) {
    for (const auto& move : lane_moves())
        if (move.id == id) return move;
    std::fprintf(stderr, "\nMissing '%s'. Check the ID and menu row in src/edits/move_notes.cpp.\n", id);
    std::exit(1);
}

void expect_move(const char* id, const char* before, const char* expected) {
    const auto& move = find_move(id);
    const auto actual = check_move(move, before);
    if (actual != expected) {
        std::fprintf(stderr, "\n%s changed %s to %s. Expected %s. Check src/edits/move_notes.cpp.\n",
                     move.title, before, actual.c_str(), expected);
        std::exit(1);
    }
    ++checks_passed;
}

void check_moves() {
    const auto moves = lane_moves();
    expect(!moves.empty(), "Add a menu row in src/edits/move_notes.cpp");
    for (const auto& move : moves) {
        expect(!move.id.empty() && move.title && *move.title, "Give the move an ID and button text");
        for (const auto& other : moves)
            if (&move != &other) expect(move.id != other.id, "Two moves share the same ID in src/edits/move_notes.cpp");
        announce(move.title);
        const auto after = check_move(move, "ABCD");
        std::printf("    ABCD -> %s\n", after.c_str());
        std::fflush(stdout);
        for (int count = 1; count <= 48; ++count)
            check_move(move, std::string(count, '.'));
    }
    announce("your examples");
    check_examples();
}
} // namespace

int main() {
    stop_endless_loops();
    check_notes();
    check_resize();
    check_moves();
    announce("timing lanes");
    for (const auto& lane : timing_lanes) {
        expect(!lane.label.empty() && !lane.short_label.empty(), "A timing lane needs both labels");
        expect(timing_lane_for_selection(lane.selection_kind) == lane.kind, "Wrong timing lane selected");
        expect(selection_kind_for_timing_lane(lane.kind) == lane.selection_kind, "Wrong timing object selected");
    }
    std::printf("\nAll %d checks passed.\n", checks_passed);
}
