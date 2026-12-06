#!/usr/bin/env python3
"""Require direct boxed-slice includes to match the reviewed consumers."""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
from check_header_fanout import INCLUDE, ROOT, SEARCH_ROOTS, resolve

SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inc", ".inl", ".m", ".mm"}

# One entry per slice. Update its consumers alongside intentional changes.
BOXED_SLICES = {
    "src/ui/frontend/compose_sounds_view.h": {
        "src/sys/compose/views/compose_draw_source_view.cpp",
        "src/sys/compose/views/compose_scene_view.cpp",
        "src/sys/compose/views/compose_view.cpp",
        "src/sys/project/workspace_view.cpp",
        "src/ui/frontend/compose.cpp",
        "src/ui/nuklear/compose/compose_panel.cpp",
        "src/ui/nuklear/compose/compose_sounds_panel.cpp",
        "src/ui/nuklear/compose/compose_state.cpp",
        "src/ui/nuklear/resources/sound_import_dialog.cpp",
        "src/ui/nuklear/resources/sound_slot_batch.cpp",
        "tests/sys/application_frame_projection_tests.cpp",
        "tests/sys/bmson_stem_projection_tests.cpp",
        "tests/sys/compose_move_feedback_tests.cpp",
        "tests/sys/compose_refill_allocation_tests.cpp",
        "tests/sys/frame_projection_arena_tests.cpp",
        "tests/ui/bga_lane_event_harness_tests.cpp",
        "tests/ui/bmson_tab_event_harness_tests.cpp",
        "tests/ui/command_menu_event_harness_tests.cpp",
        "tests/ui/compose_bgm_layer_tests.cpp",
        "tests/ui/dock_layout_event_harness_tests.cpp",
        "tests/ui/dock_select_all_event_harness_tests.cpp",
        "tests/ui/dock_shortcut_event_harness_tests.cpp",
        "tests/ui/gesture_lifecycle_event_harness_tests.cpp",
        "tests/ui/inspector_resource_workflow_tests.cpp",
        "tests/ui/live_resource_table_event_harness_tests.cpp",
        "tests/ui/manual_sound_group_event_harness_tests.cpp",
        "tests/ui/nuklear_event_harness.cpp",
        "tests/ui/nuklear_event_harness_tests.cpp",
        "tests/ui/sound_filter_event_harness_tests.cpp",
        "tests/ui/sound_slot_batch_event_harness_tests.cpp",
        "tests/ui/walkthrough_bms_event_harness_tests.cpp",
    },
    "src/ui/nuklear/compose/compose_sounds_state.h": {
        "src/ui/nuklear/app/frontend.cpp",
        "src/ui/nuklear/app/frontend_compose_bridge.cpp",
        "src/ui/nuklear/app/frontend_modal_input.cpp",
        "src/ui/nuklear/compose/compose_panel.cpp",
        "src/ui/nuklear/compose/compose_sound_picker.cpp",
        "src/ui/nuklear/compose/compose_sounds_panel.cpp",
        "src/ui/nuklear/compose/compose_state.cpp",
        "tests/ui/bmson_tab_event_harness_tests.cpp",
        "tests/ui/command_menu_event_harness_tests.cpp",
        "tests/ui/compose_bgm_layer_tests.cpp",
        "tests/ui/dock_layout_event_harness_tests.cpp",
        "tests/ui/dock_select_all_event_harness_tests.cpp",
        "tests/ui/gesture_lifecycle_event_harness_tests.cpp",
        "tests/ui/inspector_resource_workflow_tests.cpp",
        "tests/ui/live_resource_table_event_harness_tests.cpp",
        "tests/ui/manual_sound_group_event_harness_tests.cpp",
        "tests/ui/nuklear_compose_state_tests.cpp",
        "tests/ui/nuklear_event_harness_tests.cpp",
        "tests/ui/sound_filter_event_harness_tests.cpp",
        "tests/ui/sound_picker_event_harness_tests.cpp",
        "tests/ui/sound_slot_batch_event_harness_tests.cpp",
        "tests/ui/walkthrough_bms_event_harness_tests.cpp",
    },
    "src/ui/frontend/compose_bga_catalog_view.h": {
        "src/sys/compose/views/compose_draw_source_view.cpp",
        "src/sys/compose/views/compose_scene_view.cpp",
        "src/sys/compose/views/compose_view.cpp",
        "src/sys/project/workspace_view.cpp",
        "src/sys/resources/bga_dock_runtime.cpp",
        "src/ui/frontend/compose.cpp",
        "src/ui/nuklear/compose/compose_bga_panel.cpp",
        "src/ui/nuklear/compose/compose_panel.cpp",
        "tests/sys/bga_dock_runtime_tests.cpp",
        "tests/sys/compose_refill_allocation_tests.cpp",
        "tests/ui/bga_advance_workflow_tests.cpp",
        "tests/ui/bga_lane_event_harness_tests.cpp",
        "tests/ui/bga_usage_event_harness_tests.cpp",
        "tests/ui/compose_bgm_layer_tests.cpp",
        "tests/ui/live_resource_table_event_harness_tests.cpp",
        "tests/ui/nuklear_event_harness.cpp",
        "tests/ui/nuklear_event_harness_tests.cpp",
    },
    "src/ui/frontend/compose_semantic_layers_view.h": {
        "src/sys/compose/views/compose_scene_view.cpp",
        "src/sys/compose/views/compose_view.cpp",
        "src/sys/project/workspace_view.cpp",
        "src/ui/frontend/compose.cpp",
        "src/ui/nuklear/compose/compose_area_menu.cpp",
        "src/ui/nuklear/compose/compose_bmson_tab.cpp",
        "src/ui/nuklear/compose/compose_canvas.cpp",
        "src/ui/nuklear/compose/compose_canvas_overlays.cpp",
        "src/ui/nuklear/compose/compose_input_panel.cpp",
        "src/ui/nuklear/compose/compose_keyboard_input.cpp",
        "src/ui/nuklear/compose/compose_layers_panel.cpp",
        "src/ui/nuklear/compose/compose_note_menu.cpp",
        "src/ui/nuklear/compose/compose_object_input.cpp",
        "src/ui/nuklear/compose/compose_panel.cpp",
        "src/ui/nuklear/compose/compose_resources.cpp",
        "src/ui/nuklear/compose/compose_toolbar.cpp",
        "tests/sys/compose_arena_view_tests.cpp",
        "tests/sys/compose_geometry_arena_tests.cpp",
        "tests/sys/compose_move_feedback_tests.cpp",
        "tests/sys/compose_refill_allocation_tests.cpp",
        "tests/ui/compose_bgm_layer_tests.cpp",
        "tests/ui/dock_shortcut_event_harness_tests.cpp",
        "tests/ui/gesture_lifecycle_event_harness_tests.cpp",
        "tests/ui/layers_panel_event_harness_tests.cpp",
        "tests/ui/nuklear_compose_state_tests.cpp",
        "tests/ui/nuklear_event_harness_tests.cpp",
        "tests/ui/popup_menu_event_harness_tests.cpp",
        "tests/ui/selected_sound_layers_menu_tests.cpp",
        "tests/ui/timing_controls_event_harness_tests.cpp",
    },
    "src/ui/frontend/compose_recipe_form_view.h": {
        "src/sys/compose/views/compose_marker_view.cpp",
        "src/sys/project/workspace_view.cpp",
        "src/ui/frontend/compose.cpp",
        "src/ui/nuklear/compose/compose_recipe_form.cpp",
        "tests/sys/application_frame_projection_tests.cpp",
        "tests/sys/compose_area_span_input_tests.cpp",
        "tests/sys/compose_refill_allocation_tests.cpp",
        "tests/ui/nuklear_event_harness_tests.cpp",
        "tests/ui/recipe_text_event_harness_tests.cpp",
    },
    "src/ui/nuklear/compose/compose_bga_catalog_state.h": {
        "src/ui/nuklear/app/frontend_compose_bridge.cpp",
        "src/ui/nuklear/app/frontend_events.cpp",
        "src/ui/nuklear/app/frontend_modal_input.cpp",
        "src/ui/nuklear/chrome/context_menu.cpp",
        "src/ui/nuklear/compose/compose_bga_panel.cpp",
        "src/ui/nuklear/compose/compose_canvas.cpp",
        "src/ui/nuklear/compose/compose_input_panel.cpp",
        "src/ui/nuklear/compose/compose_panel.cpp",
        "src/ui/nuklear/compose/compose_state.cpp",
        "tests/ui/bga_advance_workflow_tests.cpp",
        "tests/ui/bga_usage_event_harness_tests.cpp",
        "tests/ui/compose_bgm_layer_tests.cpp",
        "tests/ui/dock_select_all_event_harness_tests.cpp",
        "tests/ui/live_resource_table_event_harness_tests.cpp",
        "tests/ui/nuklear_compose_state_tests.cpp",
        "tests/ui/nuklear_event_harness_tests.cpp",
    },
    "src/ui/nuklear/compose/compose_layers_state.h": {
        "src/ui/nuklear/app/frontend.cpp",
        "src/ui/nuklear/app/frontend_compose_bridge.cpp",
        "src/ui/nuklear/app/frontend_events.cpp",
        "src/ui/nuklear/app/frontend_modal_input.cpp",
        "src/ui/nuklear/app/frontend_notifications.cpp",
        "src/ui/nuklear/compose/compose_canvas.cpp",
        "src/ui/nuklear/compose/compose_input_panel.cpp",
        "src/ui/nuklear/compose/compose_layers_panel.cpp",
        "src/ui/nuklear/compose/compose_panel.cpp",
        "src/ui/nuklear/compose/compose_resources.cpp",
        "src/ui/nuklear/compose/compose_state.cpp",
        "tests/ui/compose_bgm_layer_tests.cpp",
        "tests/ui/dock_shortcut_event_harness_tests.cpp",
        "tests/ui/layers_panel_event_harness_tests.cpp",
        "tests/ui/nuklear_compose_state_tests.cpp",
        "tests/ui/nuklear_event_harness_tests.cpp",
    },
    "src/sys/app/semantic_layer_state.h": {
        "src/sys/app/application.cpp",
        "src/sys/app/application_command_state.cpp",
        "src/sys/app/application_transport.cpp",
        "src/sys/commands/application_command_dispatch.cpp",
        "src/sys/compose/actions/compose_actions.cpp",
        "src/sys/compose/compose_sound_selection.cpp",
        "src/sys/compose/input/compose_input.cpp",
        "src/sys/compose/views/compose_scene_view.cpp",
        "src/sys/compose/views/compose_view.cpp",
        "tests/sys/application_commands_tests.cpp",
        "tests/sys/compose_action_notification_tests.cpp",
        "tests/sys/compose_arena_view_tests.cpp",
        "tests/sys/compose_bgm_mix_selection_tests.cpp",
        "tests/sys/compose_input_batch_tests.cpp",
        "tests/sys/compose_move_feedback_tests.cpp",
        "tests/sys/compose_notification_tests.cpp",
        "tests/sys/compose_refill_allocation_tests.cpp",
        "tests/sys/compose_session_state_tests.cpp",
        "tests/sys/frame_projection_retention_tests.cpp",
        "tests/ui/nuklear_event_harness_tests.cpp",
    },
}


def direct_users() -> dict[str, set[str]]:
    users: dict[Path, set[str]] = {ROOT / header: set() for header in BOXED_SLICES}
    for base in SEARCH_ROOTS:
        for path in base.rglob("*"):
            if path.suffix not in SOURCE_SUFFIXES or not path.is_file():
                continue
            source = path.read_text(encoding="utf-8", errors="replace")
            for kind, name in INCLUDE.findall(source):
                target = resolve(path, kind, name)
                if target is not None and target in users:
                    users[target].add(path.relative_to(ROOT).as_posix())
    return {header: users[ROOT / header] for header in BOXED_SLICES}


def main() -> int:
    users = direct_users()
    failed = False
    for header, allowed in BOXED_SLICES.items():
        target = ROOT / header
        if not target.is_file():
            print(f"{header}: boxed slice header is missing")
            failed = True
        current = users[header]
        for path in sorted(current - allowed):
            print(f"{path}: includes boxed slice {header}; use a named seam or review this consumer")
            failed = True
        for path in sorted(allowed - current):
            print(f"{path}: no longer includes {header}; remove it from the boxed-slice users")
            failed = True
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
