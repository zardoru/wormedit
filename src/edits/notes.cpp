// In VS Code, run Terminal → Run Build Task to check these rules without building the editor.
#include "notes.h"
#include <wormedit/core/document.h>
#include <cstdio> // For looking inside while you work: printf("has_end is %d\n", has_end);

namespace wormedit {

// The brush has hit one note. Draw keeps matching taps. Toggle removes them.
// The editor checks locks and deals with sounds before removing a hold.
paint_result_t paint_over_note(note_kind_t brush, note_kind_t existing, bool has_end,
                               bool same_row, bool drawing) {
    if (existing == note_kind_t::hold && has_end) return paint_result_t::remove;
    if (existing != brush || has_end || !same_row) return paint_result_t::blocked;
    if (drawing) return paint_result_t::keep;
    return paint_result_t::remove;
}

// Which buttons can be used in the note palette?
bool can_place_note(format_family_t format, note_kind_t kind) {
    if (kind == note_kind_t::tap || kind == note_kind_t::hold || kind == note_kind_t::mine)
        return true;

    if (kind == note_kind_t::invisible)
        return format == format_family_t::bms || format == format_family_t::bmson ||
               format == format_family_t::native_project;

    if (kind == note_kind_t::roll || kind == note_kind_t::lift || kind == note_kind_t::fake)
        return format == format_family_t::stepmania || format == format_family_t::native_project;

    return false;
}

// A hold or roll needs a second row. A fake can be short or long.
bool needs_note_end(note_kind_t kind) {
    return kind == note_kind_t::hold || kind == note_kind_t::roll;
}

bool can_have_note_end(note_kind_t kind) {
    return needs_note_end(kind) || kind == note_kind_t::fake;
}

// What gets placed when the player holds a lane key and moves the cursor?
note_kind_t held_note_kind(note_kind_t armed) {
    if (armed == note_kind_t::roll) return note_kind_t::roll;
    if (armed == note_kind_t::fake) return note_kind_t::fake;
    return note_kind_t::hold;
}

static bool is_tap_or_hold(note_kind_t kind) {
    return kind == note_kind_t::tap || kind == note_kind_t::hold;
}

// Which notes can a newly drawn hold cover?
bool can_cover_note(note_kind_t kind) {
    return is_tap_or_hold(kind);
}

bool can_drag_note(note_kind_t kind) {
    return is_tap_or_hold(kind);
}

bool can_resize_note(note_kind_t kind) {
    return is_tap_or_hold(kind);
}

// Dragging the end back onto the start turns a hold into a tap.
note_kind_t resized_note_kind(bool has_end) {
    if (has_end) return note_kind_t::hold;
    return note_kind_t::tap;
}

// This changes one actual note. Returning true tells the editor to record the edit.
bool interaction_detail::resized_note_t::apply_to(note_t& note) const {
    note_kind_t new_kind = resized_note_kind(end_position.has_value());
    if (note.kind == new_kind && note.end == end_position) return false;

    note.kind = new_kind;
    note.end = end_position;
    return true;
}

} // namespace wormedit
