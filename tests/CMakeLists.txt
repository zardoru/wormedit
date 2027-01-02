# Windows binaries run under Wine see the host filesystem through the Z: drive, so compile-time
# host paths need that prefix to be absolute for them.
set(WORMEDIT_TEST_PATH_PREFIX "")
if(CMAKE_CROSSCOMPILING AND WIN32 AND CMAKE_CROSSCOMPILING_EMULATOR MATCHES "wine")
    set(WORMEDIT_TEST_PATH_PREFIX "Z:")
endif()

include(Catch)

# Only this file sees the checkout path, so ccache can still share the other test objects.
add_library(wormedit_test_source_root STATIC source_root.cpp)
target_compile_definitions(wormedit_test_source_root
    PRIVATE WORMEDIT_TEST_SOURCE_ROOT="${WORMEDIT_TEST_PATH_PREFIX}${CMAKE_SOURCE_DIR}")
target_compile_features(wormedit_test_source_root PRIVATE cxx_std_23)

# Applies to every target in this directory; the libraries under test keep their optimization.
if(WORMEDIT_UNOPTIMIZED_TESTS AND NOT MSVC)
    add_compile_options(-O0)
endif()

find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
add_test(NAME tooling.complexity
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_complexity_tests.py")
set_tests_properties(tooling.complexity PROPERTIES LABELS "unit;tooling")
add_test(NAME tooling.raw-buttons
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_raw_buttons.py")
set_tests_properties(tooling.raw-buttons PROPERTIES LABELS "unit;tooling")
add_test(NAME tooling.raw-popups
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_raw_popups.py")
set_tests_properties(tooling.raw-popups PROPERTIES LABELS "unit;tooling")
add_test(NAME tooling.targeted-action-triple
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_targeted_action_triple.py")
set_tests_properties(tooling.targeted-action-triple PROPERTIES LABELS "unit;tooling")
add_test(NAME tooling.workspace-action-members
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_workspace_action_members.py")
set_tests_properties(tooling.workspace-action-members PROPERTIES LABELS "unit;tooling")
add_test(NAME tooling.workspace-action-users
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_workspace_action_users.py")
set_tests_properties(tooling.workspace-action-users PROPERTIES LABELS "unit;tooling")
add_test(NAME tooling.boxed-slice-users
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_boxed_slice_users.py")
set_tests_properties(tooling.boxed-slice-users PROPERTIES LABELS "unit;tooling")
add_test(NAME tooling.raw-scroll-groups
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_raw_scroll_groups.py")
set_tests_properties(tooling.raw-scroll-groups PROPERTIES LABELS "unit;tooling")
add_test(NAME tooling.header-fanout
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_header_fanout.py")
set_tests_properties(tooling.header-fanout PROPERTIES LABELS "unit;tooling")
add_test(NAME tooling.test-file-size
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_test_file_size.py")
set_tests_properties(tooling.test-file-size PROPERTIES LABELS "unit;tooling")
add_test(NAME tooling.plain-edits
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_plain_edits.py")
set_tests_properties(tooling.plain-edits PROPERTIES LABELS "unit;tooling")
if(NOT CMAKE_CROSSCOMPILING)
    add_test(NAME tooling.check-edits
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_edits_tests.py")
    set_tests_properties(tooling.check-edits PROPERTIES LABELS "unit;tooling" TIMEOUT 300 PROCESSORS 4
        ENVIRONMENT "CXX=${CMAKE_CXX_COMPILER};CXXFLAGS=${CMAKE_CXX_FLAGS}")
endif()

if(UNIX)
    add_executable(wormedit_crash_backtrace_tests
        sys/crash_backtrace_tests.cpp
        ../src/sys/app/crash_backtrace.cpp
    )
    target_include_directories(wormedit_crash_backtrace_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
    set_target_properties(wormedit_crash_backtrace_tests PROPERTIES ENABLE_EXPORTS ON)
    add_test(NAME crash-backtrace COMMAND wormedit_crash_backtrace_tests)
    set_tests_properties(crash-backtrace PROPERTIES LABELS "integration;sys" TIMEOUT 15)
endif()

add_executable(wormedit_core_tests
    core/async_job_tests.cpp
    core/wide_int_tests.cpp
    core/lane_occupancy_tests.cpp
    ../src/common/static_interval_index.cpp
    sys/bga_lane_workflow_tests.cpp
    sys/stem_window_tests.cpp
    sys/document_edit_feedback_tests.cpp
    ../src/sys/compose/views/compose_resource_presenter.cpp
    ../src/sys/compose/actions/compose_area_actions.cpp
    ../src/sys/compose/recipe_range_drag.cpp
    ../src/sys/compose/actions/compose_quantize.cpp
    ../src/sys/commands/document_edit_feedback.cpp
    ../src/sys/compose/actions/compose_action_outcome.cpp
    ../src/sys/compose/actions/compose_audition_requests.cpp
    ../src/sys/commands/application_commands.cpp
    ../src/sys/project/project_view.cpp
    ../src/sys/project/output_group_export.cpp
    ../src/sys/audio/tap_timing_runtime.cpp
    ../src/sys/audio/transport_player_actions.cpp
    ../src/sys/compose/input/compose_minimap_navigation.cpp
    ../src/sys/bookmarks/bookmark_commands.cpp
    ../src/sys/compose/input/compose_navigation.cpp
    ../src/sys/bookmarks/bookmark_rename_commands.cpp
    ../src/sys/bookmarks/bookmark_chooser_view.cpp
    ../src/sys/compose/input/compose_playhead_skip.cpp
    ../src/sys/compose/compose_bgm_bar.cpp
    ../src/sys/resources/bms_catalog_bindings.cpp
        ../src/sys/resources/sound_list_view.cpp
    ../src/sys/resources/sound_picker_view.cpp
    ../src/sys/compose/actions/compose_measure_commands.cpp
    ../src/sys/compose/actions/compose_note_to_bgm.cpp
    ../src/sys/compose/actions/compose_selection_transform.cpp
    ../src/sys/compose/compose_label_search.cpp
    ../src/sys/compose/compose_sound_selection.cpp
    ../src/sys/compose/compose_dead_spans.cpp
    ../src/sys/compose/compose_kiai_spans.cpp
    ../src/sys/compose/compose_sv_graph.cpp
    ../src/sys/compose/views/compose_recipe_areas.cpp
    ../src/sys/compose/views/compose_timing_readout.cpp
    ../src/sys/compose/compose_speed_spans.cpp
    ../src/sys/compose/views/recipe_form.cpp
    ../src/sys/compose/recipe_evaluation_runtime.cpp
    ../src/sys/compose/generator_runtime.cpp
    ../src/sys/compose/actions/compose_quantize_preview.cpp
    ../src/sys/app/application_defaults.cpp
    ../src/sys/app/application_command_state.cpp
    ../src/sys/project/recovery_notification_feedback.cpp
    sys/recovery_notification_tests.cpp
    ../src/sys/project/project_open.cpp
    ../src/sys/project/chart_import_session.cpp
    ../src/sys/project/project_save_paths.cpp
    core/audio_offset_editor_tests.cpp
    core/audio_fixture_inventory_tests.cpp
    core/autosave_loop_tests.cpp
    core/bms_program_tests.cpp
    core/bms_program_projection_tests.cpp
    core/bms_program_authoring_tests.cpp
    core/bms_program_authoring_view_tests.cpp
    core/bms_program_edit_tests.cpp
    core/bms_program_evaluations_tests.cpp
    core/bms_program_edit_reference_tests.cpp
    core/snap_cycle_tests.cpp
    core/bms_note_transfer_tests.cpp
    core/bmson_sound_channel_editor_tests.cpp
    core/bmson_sound_channel_editor_assignment_tests.cpp
    core/bmson_sound_channel_editor_packed_tests.cpp
    core/bmson_sound_channel_editor_stem_tests.cpp
    core/bmson_stem_cut_tests.cpp
    core/note_to_bgm_tests.cpp
    core/bmson_lane_mode_tests.cpp
    core/bmson_packed_move_tests.cpp
    core/bms_bgm_move_tests.cpp
    core/bmson_slice_reset_tests.cpp
    core/timing_reposition_tests.cpp
    core/bpm_editor_tests.cpp
    core/bga_preview_tests.cpp
    core/chart_compare_tests.cpp
    core/natural_order_tests.cpp
    core/command_tests.cpp
    core/command_journal_tests.cpp
    core/proposal_tests.cpp
    core/compose_resource_presenter_tests.cpp
    core/command_registry_tests.cpp
    ../src/sys/audio/audio_offset_actions.cpp
    sys/application_commands_tests.cpp
    sys/application_commands_area_fixture.cpp
    sys/application_commands_area_tests.cpp
    sys/application_commands_export_tests.cpp
    sys/application_commands_layer_membership_tests.cpp
    sys/application_commands_transport_mapping_tests.cpp
    sys/application_commands_transport_tests.cpp
    sys/application_transport_tests.cpp
    sys/shortcut_rows_tests.cpp
    ../src/sys/commands/shortcut_rows.cpp
    sys/compose_bookmark_commands_tests.cpp
    sys/bookmark_rename_commands_tests.cpp
    sys/compose_playhead_skip_tests.cpp
    sys/compose_bgm_bar_tests.cpp
    sys/workspace_navigation_tests.cpp
    sys/sound_list_projection_tests.cpp
    sys/bga_list_projection_tests.cpp
    ../src/sys/resources/bga_list_view.cpp
    sys/compose_measure_commands_tests.cpp
    sys/selected_sound_layers_tests.cpp
    sys/sound_selection_tests.cpp
    sys/compose_selection_transform_tests.cpp
    sys/compose_label_search_tests.cpp
    sys/compose_dead_spans_tests.cpp
    sys/compose_scroll_geometry_tests.cpp
    sys/compose_kiai_spans_tests.cpp
    sys/compose_sv_graph_tests.cpp
    sys/compose_recipe_areas_tests.cpp
    sys/compose_timing_readout_tests.cpp
    sys/compose_speed_spans_tests.cpp
    sys/compose_clipboard_selection_tests.cpp
    sys/recipe_form_tests.cpp
    sys/generator_runtime_tests.cpp
    sys/compose_quantize_preview_tests.cpp
    sys/project_view_tests.cpp
    sys/tap_timing_runtime_tests.cpp
    sys/application_defaults_tests.cpp
    sys/import_notice_tests.cpp
    sys/project_open_tests.cpp
    sys/project_transition_tests.cpp
    sys/project_session_tests.cpp
    ../src/sys/app/project_session.cpp
    ../src/sys/app/project_transition.cpp
    sys/project_save_paths_tests.cpp
    core/document_tests.cpp
    core/chart_indices_tests.cpp
    core/keyed_cache_tests.cpp
    core/indirect_tests.cpp
    core/indirect_owner_fixture.cpp
    core/editor_navigation_input_tests.cpp
    core/editor_scene_tests.cpp
    core/editor_scene_bga_tests.cpp
    core/editor_scene_move_tests.cpp
    core/editor_scene_preview_tests.cpp
    core/editor_scene_window_tests.cpp
    core/editor_scene_bgm_layers_tests.cpp
    core/bms_profile_detection_tests.cpp
    core/fixture_inventory_tests.cpp
    core/format_field_schema_tests.cpp
    core/grid_tests.cpp
    core/snap_tests.cpp
    core/span_manipulation_tests.cpp
    core/active_gesture_tests.cpp
    core/interaction_edit_commit_tests.cpp
    core/interaction_bgm_move_tests.cpp
    core/interaction_cursor_tests.cpp
    core/interaction_deletion_tests.cpp
    core/interaction_hit_testing_tests.cpp
    core/interaction_holds_tests.cpp
    core/interaction_move_tests.cpp
    core/interaction_paint_tests.cpp
    core/interaction_playback_tests.cpp
    core/interaction_selection_tests.cpp
    core/interaction_tests.cpp
    core/interaction_virtual_canvas_tests.cpp
    core/interaction_hover_tooltip_tests.cpp
    core/note_move_snap_tests.cpp
    core/measure_resize_carry_tests.cpp
    core/interaction_lane_key_sound_tests.cpp
    core/cursor_write_guard_tests.cpp
    core/chart_clipboard_tests.cpp
    core/lane_profile_tests.cpp
    core/lane_transform_tests.cpp
    core/time_shift_tests.cpp
    core/marker_editor_tests.cpp
    core/export_cut_editor_tests.cpp
    core/export_cut_axis_tests.cpp
    core/export_cut_transform_tests.cpp
    core/export_cut_scoped_tests.cpp
    core/marker_navigation_tests.cpp
    core/timing_links_tests.cpp
    core/metadata_inheritance_tests.cpp
    core/metadata_editor_tests.cpp
    core/chart_editor_tests.cpp
    core/chart_import_tests.cpp
    core/lane_layout_editor_tests.cpp
    core/measure_editor_tests.cpp
    core/measure_tests.cpp
    core/result_tests.cpp
    core/sound_slice_rules_tests.cpp
    core/audio_slicer_tests.cpp
    core/sound_import_tests.cpp
    core/note_label_editor_tests.cpp
    core/hitsound_editor_tests.cpp
    core/atomic_file_storage_tests.cpp
    core/pause_warp_editor_tests.cpp
    core/player_preview_tests.cpp
    core/storyboard_preview_tests.cpp
    core/quantize_tests.cpp
    core/rational_tests.cpp
    core/recovery_controller_tests.cpp
    core/chart_object_ids_tests.cpp
    core/bgm_columns_tests.cpp
    core/lane_profile_switch_tests.cpp
    core/lane_migration_tests.cpp
    core/channel_map_editor_tests.cpp
    core/resource_assignment_tests.cpp
    core/resource_assignment_bms_slots_tests.cpp
    core/resource_assignment_catalog_tests.cpp
    core/resource_assignment_import_tests.cpp
    core/resource_assignment_layers_tests.cpp
    core/resource_assignment_strokes_tests.cpp
    core/resource_path_rejection_tests.cpp
    core/resource_file_copy_tests.cpp
    core/scroll_speed_editor_tests.cpp
    core/semantic_layer_editor_tests.cpp
    core/sound_cuts_tests.cpp
    core/midi_phrase_tests.cpp
    core/sound_pieces_tests.cpp
    core/sound_groups_tests.cpp
    core/sound_group_proposal_tests.cpp
    core/preferences_tests.cpp
    core/release_version_tests.cpp
    core/update_check_tests.cpp
    core/first_run_tests.cpp
    core/ui_layout_preferences_tests.cpp
    core/project_settings_tests.cpp
    core/lane_keys_tests.cpp
    core/shortcut_profile_storage_tests.cpp
    core/shortcut_profile_startup_tests.cpp
    core/arena_tests.cpp
    core/notifications_tests.cpp
    core/storyboard_tests.cpp
    core/sv_recipe_tests.cpp
    core/sv_recipe_editing_tests.cpp
    core/sv_recipe_script_tests.cpp
    core/sv_recipe_impulse_tests.cpp
    core/generator_tests.cpp
    core/startup_session_tests.cpp
    core/task_graph_tests.cpp
    core/tap_tempo_tests.cpp
    core/tap_timing_apply_tests.cpp
    sys/tap_timing_apply_tests.cpp
    sys/timing_settings_tests.cpp
    core/timing_tests.cpp
    core/timing_preview_schedule_tests.cpp
    core/timing_speed_tests.cpp
    core/timing_fractional_row_tests.cpp
    core/beat_fit_overflow_tests.cpp
    core/timing_negative_bpm_tests.cpp
    core/timing_passage_tests.cpp
    ui/compose_timing_region_tests.cpp
    core/timing_discontinuity_tests.cpp
    core/timing_anchor_editor_tests.cpp
    core/timing_lane_controller_tests.cpp
    core/viewport_input_tests.cpp
    core/scrub_tracker_tests.cpp
    core/virtual_canvas_tests.cpp
    core/video_preview_tests.cpp
    core/visual_layout_tests.cpp
    core/bmson_layer_defaults_tests.cpp
    core/workspace_tests.cpp
    core/sv_recipe_sampling_tests.cpp
    core/sv_recipe_repeat_tests.cpp
    core/sv_recipe_after_end_tests.cpp
    core/bpm_speed_tests.cpp
    formats/bms_encoding_guess_tests.cpp
    formats/bms_player_tolerance_tests.cpp
    formats/bms_scope_closing_tests.cpp
    formats/bms_tests.cpp
    formats/bms_program_import_tests.cpp
    formats/bms_clipboard_tests.cpp
    formats/bms_writer_tests.cpp
    formats/bms_writer_bgm_tests.cpp
    formats/bms_writer_branch_tests.cpp
    formats/bms_writer_profile_tests.cpp
    formats/bms_writer_timing_tests.cpp
    formats/bms_writer_resource_tests.cpp
    formats/bms_program_writer_tests.cpp
    formats/bms_program_migration_tests.cpp
    formats/bmson_tests.cpp
    formats/bmson_writer_tests.cpp
    formats/conversion_tests.cpp
    core/relative_path_tests.cpp
    formats/chart_resource_reader_tests.cpp
    formats/conversion_target_diagnostics_tests.cpp
    formats/slice_spans_tests.cpp
    formats/conversion_publication_tests.cpp
    formats/conversion_loss_matrix_tests.cpp
    formats/native_record_text_tests.cpp
    formats/native_project_tests.cpp
    formats/native_project_bgm_tests.cpp
    formats/native_project_migration_tests.cpp
    formats/native_project_delta_tests.cpp
    formats/native_project_impulse_tests.cpp
    formats/native_project_generator_tests.cpp
    formats/native_project_lua_recipe_tests.cpp
    formats/native_project_storage_tests.cpp
    formats/osu_mania_tests.cpp
    formats/osu_mania_layout_tests.cpp
    formats/osu_mania_sample_tests.cpp
    formats/osu_mania_storyboard_tests.cpp
    formats/osu_mania_timing_tests.cpp
    formats/osu_mania_writer_tests.cpp
    formats/osu_row_volumes_tests.cpp
    formats/osu_difficulty_tests.cpp
    formats/osu_keysounded_export_tests.cpp
    formats/editor_marker_export_tests.cpp
    formats/osu_mania_version_tests.cpp
    formats/osu_mania_sv_reset_tests.cpp
    formats/osu_mania_short_red_line_tests.cpp
    formats/stepmania_import_tests.cpp
    formats/stepmania_tests.cpp
    formats/stepmania_background_tests.cpp
    formats/stepmania_keysound_tests.cpp
    formats/song_preview_tests.cpp
    formats/native_project_export_cut_tests.cpp
    formats/fixture_validation_tests.cpp
)
target_include_directories(wormedit_core_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_compile_definitions(wormedit_core_tests
    PRIVATE WORMEDIT_FIXTURE_DIR="${WORMEDIT_TEST_PATH_PREFIX}${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
)
if(Iconv_FOUND)
    target_compile_definitions(wormedit_core_tests PRIVATE WORMEDIT_TEST_HAS_ICONV=1)
endif()
target_sources(wormedit_core_tests PRIVATE sys/update_checker_tests.cpp)
target_link_libraries(wormedit_core_tests
    PRIVATE
        wormedit_test_source_root
        wormedit_updates
        wormedit::persistence
        wormedit::core
        Catch2::Catch2WithMain
        nlohmann_json::nlohmann_json
)

# Catch expands list-valued PROPERTIES; repeat scalar LABELS/ENVIRONMENT properties
# so CTest appends each value without shifting subsequent property names.
wormedit_precompile_headers(wormedit_core_tests core tests)
catch_discover_tests(wormedit_core_tests
    TEST_PREFIX "core."
    PROPERTIES LABELS unit LABELS core
    DISCOVERY_MODE PRE_TEST
)

# Built by the gate, but deliberately not discovered by CTest. Opt in with [.benchmark].
add_executable(wormedit_command_journal_benchmarks core/command_journal_benchmarks.cpp)
target_link_libraries(wormedit_command_journal_benchmarks
    PRIVATE wormedit::persistence wormedit::core Catch2::Catch2WithMain nlohmann_json::nlohmann_json)


# Manual filesystem-backed Release benchmark; accepts a disposable imported BMS copy.
add_executable(wormedit_bms_edit_benchmark EXCLUDE_FROM_ALL
    core/bms_edit_benchmark.cpp
    ../src/sys/project/project_open.cpp)
target_include_directories(wormedit_bms_edit_benchmark PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(wormedit_bms_edit_benchmark PRIVATE wormedit::persistence wormedit::core)

if(WORMEDIT_ENABLE_AUDIO_DECODER)
    # Intentionally not discovered by CTest: opt in with [.performance] in Release.
    add_executable(wormedit_performance_tests core/performance_budget_tests.cpp core/large_project_tests.cpp)
    target_link_libraries(wormedit_performance_tests
        PRIVATE wormedit::audio_decoder wormedit::persistence Catch2::Catch2WithMain)

    add_executable(wormedit_audio_tests
        ../src/sys/commands/document_edit_feedback.cpp
        ../src/sys/audio/preview_audio_export.cpp
        ../src/sys/audio/chart_audio_mix.cpp
        ../src/sys/audio/chart_audio_export.cpp
        ../src/sys/audio/audio_slicer_runtime.cpp
        ../src/sys/resources/bms_catalog_bindings.cpp
        ../src/sys/project/output_group_export.cpp
        ../src/sys/audio/midi_part.cpp
        ../src/sys/audio/midi_slicing.cpp
        ../src/sys/audio/sound_cut_actions.cpp
        ../src/sys/project/project_open.cpp
        ../src/sys/project/project_save_paths.cpp
        ../src/sys/app/application_defaults.cpp
        ../src/sys/audio/audio_project_import.cpp
        ../src/sys/audio/audio_source_registration.cpp
        ../src/sys/audio/project_audio_sources.cpp
        ../src/sys/audio/metronome.cpp
        core/audio_audition_bridge_tests.cpp
        core/audio_audition_pump_tests.cpp
        core/audio_audition_resolver_tests.cpp
        core/audio_audition_session_tests.cpp
        core/audio_object_audition_tests.cpp
        core/audio_block_cache_tests.cpp
        core/audio_decoder_tests.cpp
        sys/audio_project_import_tests.cpp
        sys/audio_source_registration_tests.cpp
        sys/imported_song_length_tests.cpp
        core/audio_preview_bridge_tests.cpp
        core/audio_export_cut_bridge_tests.cpp
        sys/export_cut_preview_tests.cpp
        ../src/sys/audio/export_cut_preview.cpp
        core/audio_preview_pump_tests.cpp
        core/audio_playhead_snapshot_tests.cpp
        audio/presentation_clock_tests.cpp
        core/audio_preview_session_tests.cpp
        core/audio_resident_samples_tests.cpp
        core/audio_playback_rate_tests.cpp
        core/audio_time_stretch_tests.cpp
        core/audio_scrub_reader_tests.cpp
        core/audio_preview_repro_tests.cpp
        core/audio_source_registry_tests.cpp
        core/audio_transport_tests.cpp
        core/audio_waveform_tests.cpp
        core/audio_onset_tests.cpp
        core/audio_offline_mix_tests.cpp
        core/audio_hitsound_resolver_tests.cpp
        core/audio_ogg_encoder_tests.cpp
        core/audio_preview_export_tests.cpp
        core/audio_chart_export_tests.cpp
        core/audio_waveform_viewport_tests.cpp
        sys/audio_slicer_runtime_tests.cpp
        sys/midi_slicing_tests.cpp
        sys/slice_model_tests.cpp
        sys/audio_part_tests.cpp
        sys/chart_only_export_tests.cpp
        sys/osu_export_tests.cpp
        core/audio_slice_content_tests.cpp
        core/audio_slice_render_tests.cpp
        formats/slice_span_render_tests.cpp
        audio/export_cut_audio_tests.cpp
        core/audio_aligned_waveform_tests.cpp
        core/audio_export_cut_waveform_tests.cpp
        core/audio_waveform_job_tests.cpp
    )
    target_compile_definitions(wormedit_audio_tests
        PRIVATE WORMEDIT_FIXTURE_DIR="${WORMEDIT_TEST_PATH_PREFIX}${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
                WORMEDIT_HAS_AUDIO_DECODER=1
    )
    target_include_directories(wormedit_audio_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(wormedit_audio_tests
        PRIVATE
            wormedit::audio_decoder
            wormedit::persistence
            Catch2::Catch2WithMain
    )
    if(TARGET wormedit::scripting)
        target_link_libraries(wormedit_audio_tests PRIVATE wormedit::scripting)
    endif()
    if(WORMEDIT_ENABLE_FFMPEG AND TARGET PkgConfig::WORMEDIT_FFMPEG)
        target_link_libraries(wormedit_audio_tests PRIVATE PkgConfig::WORMEDIT_FFMPEG)
        target_compile_definitions(wormedit_audio_tests PRIVATE WORMEDIT_HAS_FFMPEG=1)

        # Exercise the tolerant capability branch even on FFmpeg-equipped development hosts.
        add_executable(wormedit_audio_project_import_no_ffmpeg_tests
            ../src/sys/audio/audio_project_import.cpp
            sys/audio_project_import_tests.cpp)
        target_include_directories(wormedit_audio_project_import_no_ffmpeg_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
        target_compile_definitions(wormedit_audio_project_import_no_ffmpeg_tests PRIVATE
            WORMEDIT_FIXTURE_DIR="${WORMEDIT_TEST_PATH_PREFIX}${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
            WORMEDIT_HAS_AUDIO_DECODER=1)
        target_link_libraries(wormedit_audio_project_import_no_ffmpeg_tests PRIVATE
            wormedit::audio_decoder Catch2::Catch2WithMain)
        catch_discover_tests(wormedit_audio_project_import_no_ffmpeg_tests
            TEST_PREFIX "audio-no-ffmpeg."
            PROPERTIES LABELS unit LABELS audio
            DISCOVERY_MODE PRE_TEST)
    endif()
    wormedit_precompile_headers(wormedit_audio_tests audio tests)
    wormedit_use_utf8_code_page(wormedit_audio_tests)
    catch_discover_tests(wormedit_audio_tests
        TEST_PREFIX "audio."
        PROPERTIES LABELS unit LABELS audio
        DISCOVERY_MODE PRE_TEST
    )

    if(WORMEDIT_BUILD_APP AND TARGET SDL3::SDL3)
        add_executable(wormedit_sdl_audio_tests
            sys/audio_transport_notification_tests.cpp
            sys/audition_notification_tests.cpp
            ../src/sys/compose/actions/compose_audition_requests.cpp
            ../src/sys/audio/audio_source_registration.cpp
            ../src/sys/audio/project_audio_sources.cpp
        ../src/sys/audio/metronome.cpp
            ../src/sys/audio/audio_transport_frame.cpp
            sys/sdl_audition_output_tests.cpp
            sys/sdl_preview_output_tests.cpp
            sys/sdl_preview_output_chart_preview_tests.cpp
            sys/sdl_preview_output_fixture.cpp
            sys/sdl_preview_output_loop_tests.cpp
            sys/sdl_preview_output_pitch_tests.cpp
            sys/sdl_preview_output_playhead_tests.cpp
            sys/sdl_preview_output_refill_tests.cpp
            sys/sdl_preview_output_seek_tests.cpp
            sys/sdl_preview_hold_tests.cpp
            ../src/sys/audio/scrub_controller.cpp
            sys/audio_options_runtime_tests.cpp
            ../src/sys/audio/audio_options_runtime.cpp
            ../src/sys/audio/sdl_scrub_output.cpp
            ../src/sys/audio/chart_preview_state.cpp
            ../src/sys/audio/export_cut_preview.cpp
            ../src/sys/app/frame_timing.cpp
            ../src/sys/audio/sdl_audition_output.cpp
            ../src/sys/audio/sdl_preview_output.cpp
        )
        target_compile_definitions(wormedit_sdl_audio_tests
            PRIVATE WORMEDIT_HAS_AUDIO_DECODER=1 WORMEDIT_HAS_PROJECT_AUDIO_OUTPUTS=1 WORMEDIT_FIXTURE_DIR="${WORMEDIT_TEST_PATH_PREFIX}${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        )
        target_include_directories(wormedit_sdl_audio_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
        target_link_libraries(wormedit_sdl_audio_tests
            PRIVATE
                wormedit::audio_decoder
                SDL3::SDL3
                Catch2::Catch2WithMain
        )
        catch_discover_tests(wormedit_sdl_audio_tests
            TEST_PREFIX "sdl-audio."
            PROPERTIES LABELS integration LABELS audio LABELS sdl TIMEOUT 30
            DISCOVERY_MODE PRE_TEST
        )
    endif()
endif()

if(WORMEDIT_ENABLE_IMAGE_DECODER)
    add_executable(wormedit_visual_tests
        visual/image_decoder_tests.cpp
        visual/image_job_tests.cpp
    )
    target_link_libraries(wormedit_visual_tests
        PRIVATE
            wormedit::visual_decoder
            Catch2::Catch2WithMain
    )
    catch_discover_tests(wormedit_visual_tests
        TEST_PREFIX "visual."
        PROPERTIES LABELS unit LABELS visual
        DISCOVERY_MODE PRE_TEST
    )
endif()

if(TARGET wormedit_video_decoder)
    add_executable(wormedit_video_tests
        visual/video_decoder_tests.cpp
        visual/video_job_tests.cpp
    )
    target_compile_definitions(wormedit_video_tests
        PRIVATE WORMEDIT_FIXTURE_DIR="${WORMEDIT_TEST_PATH_PREFIX}${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    )
    target_link_libraries(wormedit_video_tests
        PRIVATE
            wormedit::video_decoder
            Catch2::Catch2WithMain
    )
    catch_discover_tests(wormedit_video_tests
        TEST_PREFIX "video."
        PROPERTIES LABELS unit LABELS visual LABELS video
        DISCOVERY_MODE PRE_TEST
    )
endif()

if(TARGET wormedit_video_decoder AND TARGET wormedit_visual_decoder)
    add_executable(wormedit_player_preview_delivery_tests
        sys/player_preview_presenter_tests.cpp
        ../src/sys/audio/player_preview_presenter.cpp
    )
    target_compile_definitions(wormedit_player_preview_delivery_tests PRIVATE
        WORMEDIT_FIXTURE_DIR="${WORMEDIT_TEST_PATH_PREFIX}${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        WORMEDIT_HAS_IMAGE_DECODER=1
        WORMEDIT_HAS_VIDEO_DECODER=1
    )
    target_include_directories(wormedit_player_preview_delivery_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
    )
    target_link_libraries(wormedit_player_preview_delivery_tests PRIVATE
        wormedit::visual_decoder
        wormedit::video_decoder
        Catch2::Catch2WithMain
    )
    catch_discover_tests(wormedit_player_preview_delivery_tests
        TEST_PREFIX "player-preview-delivery."
        PROPERTIES LABELS integration LABELS visual LABELS video
        DISCOVERY_MODE PRE_TEST
    )
endif()

add_executable(wormedit_player_preview_status_tests
    sys/player_preview_status_tests.cpp
    ../src/sys/audio/player_preview_presenter.cpp
)
target_include_directories(wormedit_player_preview_status_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
)
target_link_libraries(wormedit_player_preview_status_tests PRIVATE
    wormedit::core
    Catch2::Catch2WithMain
)
catch_discover_tests(wormedit_player_preview_status_tests
    TEST_PREFIX "player-preview-status."
    PROPERTIES LABELS unit LABELS sys
    DISCOVERY_MODE PRE_TEST
)

if(WORMEDIT_BUILD_APP AND TARGET SDL3::SDL3)
    add_executable(wormedit_display_health_tests sys/display_health_tests.cpp
        ../src/sys/app/display_health.cpp)
    target_include_directories(wormedit_display_health_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(wormedit_display_health_tests PRIVATE SDL3::SDL3 Catch2::Catch2WithMain)
    catch_discover_tests(wormedit_display_health_tests TEST_PREFIX "display-health." ADD_TAGS_AS_LABELS)
    add_executable(wormedit_options_state_tests
        ui/nuklear_options_state_tests.cpp
        sys/shortcut_editor_tests.cpp
        ../src/sys/preferences/external_player.cpp
        ../src/sys/preferences/shortcut_editor.cpp
        ../src/sys/preferences/options_runtime.cpp
        ../src/sys/preferences/preferences_runtime.cpp
        ../src/sys/commands/platform_shortcut_profile.cpp
        ../src/sys/commands/shortcut_rows.cpp
    )
    target_include_directories(wormedit_options_state_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(wormedit_options_state_tests PRIVATE
        wormedit::core wormedit_ui_views SDL3::SDL3 nlohmann_json::nlohmann_json Catch2::Catch2WithMain)
    catch_discover_tests(wormedit_options_state_tests
        TEST_PREFIX "frontend-state."
        PROPERTIES LABELS unit LABELS options
        DISCOVERY_MODE PRE_TEST)

    add_executable(wormedit_external_player_tests
        sys/external_player_tests.cpp
        ../src/sys/preferences/external_player.cpp
    )
    target_include_directories(wormedit_external_player_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
    )
    target_link_libraries(wormedit_external_player_tests PRIVATE
        wormedit::core SDL3::SDL3 Catch2::Catch2WithMain
    )
    catch_discover_tests(wormedit_external_player_tests
        TEST_PREFIX "external_player."
        PROPERTIES LABELS integration LABELS external_player
        DISCOVERY_MODE PRE_TEST
    )

    if(WORMEDIT_ENABLE_AUDIO_DECODER)
        add_executable(wormedit_osu_test_play_tests
            sys/osu_test_play_tests.cpp
            ../src/sys/project/osu_program.cpp
            ../src/sys/project/osu_test_archive.cpp
            ../src/sys/project/osu_test_play.cpp
            ../src/sys/project/output_group_export.cpp
        )
        target_include_directories(wormedit_osu_test_play_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
        target_compile_definitions(wormedit_osu_test_play_tests PRIVATE WORMEDIT_HAS_AUDIO_DECODER=1)
        target_link_libraries(wormedit_osu_test_play_tests PRIVATE
            wormedit::core wormedit::audio_decoder wormedit::miniz SDL3::SDL3 Catch2::Catch2WithMain)
        wormedit_use_utf8_code_page(wormedit_osu_test_play_tests)
        catch_discover_tests(wormedit_osu_test_play_tests
            TEST_PREFIX "osu-test-play."
            PROPERTIES LABELS integration LABELS sys
            DISCOVERY_MODE PRE_TEST)
    endif()

    add_executable(wormedit_frontend_state_tests
        ui/theme_tests.cpp
        ui/nuklear_audio_state_tests.cpp
        ui/arrow_glyph_tests.cpp
        ui/compose_bookmark_label_tests.cpp
        ui/popup_lifecycle_tests.cpp
        ui/content_margin_tests.cpp
        ui/nuklear_compose_state_tests.cpp
        ui/nuklear_pinch_tests.cpp
        ui/nuklear_metadata_state_tests.cpp
        ui/nuklear_setup_state_tests.cpp
        ui/sound_import_state_tests.cpp
        ui/keysound_list_state_tests.cpp
        ui/measure_resize_tests.cpp
        ui/nuklear_timing_state_tests.cpp
        ui/nuklear_meter_state_tests.cpp
    )
    target_include_directories(wormedit_frontend_state_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/include")
    target_link_libraries(wormedit_frontend_state_tests
        PRIVATE
            wormedit_test_source_root
            wormedit::core
            wormedit::ui_frontend wormedit_ui_nuklear_state wormedit_ui_arrow_glyph
            nlohmann_json::nlohmann_json
            SDL3::SDL3
            Catch2::Catch2WithMain
    )
    catch_discover_tests(wormedit_frontend_state_tests
        TEST_PREFIX "frontend-state."
        PROPERTIES LABELS unit LABELS frontend
        DISCOVERY_MODE PRE_TEST
    )

    add_executable(wormedit_nuklear_popup_combo_tests
        ui/nuklear_popup_combo_tests.cpp
        ../src/ui/nuklear/chrome/components.cpp
    )
    target_include_directories(wormedit_nuklear_popup_combo_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/include")
    target_link_libraries(wormedit_nuklear_popup_combo_tests PRIVATE
        wormedit::core wormedit::ui_frontend wormedit_ui_nuklear_tooltip wormedit_ui_arrow_glyph nlohmann_json::nlohmann_json Catch2::Catch2WithMain)
    catch_discover_tests(wormedit_nuklear_popup_combo_tests
        TEST_PREFIX "frontend-state."
        PROPERTIES LABELS unit LABELS frontend LABELS architecture
        DISCOVERY_MODE PRE_TEST)

    # Allocation interposition belongs to the Debug application, never these tests.
    add_library(wormedit_renderer_test_timing STATIC ../src/sys/app/frame_timing.cpp)
    target_include_directories(wormedit_renderer_test_timing PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/include")
    target_link_libraries(wormedit_renderer_test_timing PRIVATE
        wormedit::ui_frontend SDL3::SDL3 Catch2::Catch2WithMain)

    add_executable(wormedit_nuklear_sdl_backend_tests
        ui/nuklear_sdl_backend_tests.cpp
        ui/sdl_region_frame_tests.cpp
        ui/lucide_icons_tests.cpp
        ui/pixel_shapes_tests.cpp
    )
    target_include_directories(wormedit_nuklear_sdl_backend_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/include")
    target_link_libraries(wormedit_nuklear_sdl_backend_tests PRIVATE
        wormedit::ui_frontend wormedit_ui_sdl_backend wormedit_renderer_test_timing SDL3::SDL3 Catch2::Catch2WithMain)
    catch_discover_tests(wormedit_nuklear_sdl_backend_tests
        TEST_PREFIX "nuklear-sdl-backend."
        PROPERTIES LABELS unit LABELS frontend LABELS rendering
            ENVIRONMENT SDL_VIDEODRIVER=dummy ENVIRONMENT SDL_AUDIODRIVER=dummy
        DISCOVERY_MODE PRE_TEST)

    add_executable(wormedit_field_renderer_tests
        ui/field_renderer_tests.cpp
        ui/field_motion_tests.cpp
        ui/field_envelope_tests.cpp
        ui/step_curve_tests.cpp
        ui/field_tile_cache_tests.cpp
    )
    target_include_directories(wormedit_field_renderer_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/include")
    target_link_libraries(wormedit_field_renderer_tests PRIVATE
        wormedit::ui_frontend wormedit_ui_sdl_backend wormedit_ui_arrow_glyph wormedit_renderer_test_timing SDL3::SDL3 Catch2::Catch2WithMain)
    catch_discover_tests(wormedit_field_renderer_tests
        TEST_PREFIX "field-renderer."
        PROPERTIES LABELS unit LABELS frontend LABELS rendering
            ENVIRONMENT SDL_VIDEODRIVER=dummy ENVIRONMENT SDL_AUDIODRIVER=dummy
        DISCOVERY_MODE PRE_TEST)

    add_executable(wormedit_sdl_region_cache_tests
        ui/sdl_region_cache_tests.cpp
    )
    target_include_directories(wormedit_sdl_region_cache_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/include")
    target_link_libraries(wormedit_sdl_region_cache_tests PRIVATE
        wormedit::ui_frontend wormedit_ui_region_cache SDL3::SDL3 Catch2::Catch2WithMain)
    catch_discover_tests(wormedit_sdl_region_cache_tests
        TEST_PREFIX "sdl-region-cache."
        PROPERTIES LABELS unit LABELS frontend LABELS rendering
            ENVIRONMENT SDL_VIDEODRIVER=dummy ENVIRONMENT SDL_AUDIODRIVER=dummy
        DISCOVERY_MODE PRE_TEST)

    add_executable(wormedit_sdl_command_mesh_tests
        ui/sdl_command_mesh_tests.cpp
    )
    target_include_directories(wormedit_sdl_command_mesh_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/include")
    target_link_libraries(wormedit_sdl_command_mesh_tests PRIVATE
        wormedit::ui_frontend wormedit_ui_command_mesh SDL3::SDL3 Catch2::Catch2WithMain)
    catch_discover_tests(wormedit_sdl_command_mesh_tests
        TEST_PREFIX "sdl-command-mesh."
        PROPERTIES LABELS unit LABELS frontend LABELS rendering
        DISCOVERY_MODE PRE_TEST)

    add_executable(wormedit_player_preview_texture_tests
        ui/nuklear_player_preview_texture_tests.cpp
        ../src/ui/nuklear/chrome/components.cpp
    )
    target_include_directories(wormedit_player_preview_texture_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/include"
    )
    target_link_libraries(wormedit_player_preview_texture_tests
        PRIVATE
            wormedit::core
            wormedit::ui_frontend wormedit_ui_player_preview
            wormedit_ui_nuklear_tooltip wormedit_ui_arrow_glyph nlohmann_json::nlohmann_json
            SDL3::SDL3
            Catch2::Catch2WithMain
    )
    catch_discover_tests(wormedit_player_preview_texture_tests
        TEST_PREFIX "player-preview-texture."
        PROPERTIES LABELS integration LABELS frontend LABELS visual
        DISCOVERY_MODE PRE_TEST
    )
endif()

if(WORMEDIT_ENABLE_LUA)
    add_executable(wormedit_lua_tests
        lua/lua_runtime_tests.cpp
        lua/lua_sandbox_tests.cpp
        lua/lua_curve_tests.cpp
        lua/sv_curve_preset_tests.cpp
        lua/lua_document_api_tests.cpp
        lua/lua_project_tests.cpp
        lua/chart_lua_tests.cpp
        lua/lua_generator_tests.cpp
        lua/lua_timing_passage_tests.cpp
        lua/lua_manual_tutorial_tests.cpp
    )
    target_include_directories(wormedit_lua_tests PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(wormedit_lua_tests
        PRIVATE
            nlohmann_json::nlohmann_json
            Lua::Lua
            wormedit::scripting
            Catch2::Catch2WithMain
    )
    target_compile_definitions(wormedit_lua_tests PRIVATE
        WORMEDIT_LUA_EXAMPLE_DIR="${WORMEDIT_TEST_PATH_PREFIX}${CMAKE_SOURCE_DIR}/docs/lua-api/examples"
        WORMEDIT_MANUAL_TUTORIAL_DIR="${WORMEDIT_TEST_PATH_PREFIX}${CMAKE_SOURCE_DIR}/docs/manual/fixtures/tutorial")
    catch_discover_tests(wormedit_lua_tests
        TEST_PREFIX "lua."
        PROPERTIES LABELS lua TIMEOUT 10
        DISCOVERY_MODE PRE_TEST
    )
endif()

if((WORMEDIT_BUILD_APP OR WORMEDIT_BUILD_EVENT_HARNESS) AND TARGET SDL3::SDL3)
    add_executable(wormedit_frontend_event_harness_tests
        sys/application_lifetime_tests.cpp
        sys/frame_wake_tests.cpp
        ../src/sys/app/application_lifetime.cpp
        ../src/sys/app/application_startup.cpp
        ../src/sys/app/platform_recovery.cpp
        ../src/sys/audio/audio.cpp
        ../src/sys/app/window.cpp
        ../src/sys/audio/preview_audio_export.cpp
        ../src/sys/audio/chart_audio_mix.cpp
        ../src/sys/audio/chart_audio_export.cpp
        ../src/sys/project/output_group_export.cpp
        ui/compose_stem_lane_render_tests.cpp
        ui/compose_scroll_scope_tests.cpp
        ui/nuklear_event_harness.cpp
        ui/compose_event_fixture.cpp
        ui/nuklear_dialogs_event_harness_tests.cpp
        ui/nuklear_drawing_event_harness_tests.cpp
        ui/nuklear_event_harness_tests.cpp
        ui/nuklear_event_steps.cpp
        ui/nuklear_lane_keys_event_harness_tests.cpp
        ui/nuklear_measures_event_harness_tests.cpp
        ui/nuklear_menus_event_harness_tests.cpp
        ui/nuklear_navigation_event_harness_tests.cpp
        ui/nuklear_placement_event_harness_tests.cpp
        ui/nuklear_playback_event_harness_tests.cpp
        ui/nuklear_project_event_harness_tests.cpp
        ui/nuklear_quantize_event_harness_tests.cpp
        ui/nuklear_recipes_event_harness_tests.cpp
        ui/nuklear_resources_event_harness_tests.cpp
        ui/nuklear_sound_slots_event_harness_tests.cpp
        ui/nuklear_timing_event_harness_tests.cpp
        ui/layers_panel_event_harness_tests.cpp
        ui/bms_program_event_harness_tests.cpp
        ui/walkthrough_bms_event_harness_tests.cpp
        ui/player_preview_occlusion_event_harness_tests.cpp
        ../src/sys/resources/sound_import_staging.cpp
        ../src/sys/app/application_timing_stage.cpp
        ../src/sys/timing/timing_edit_runtime.cpp
        ui/widget_lookup_event_harness_tests.cpp
        ui/generator_event_harness_tests.cpp
        ../src/sys/resources/resource_drop_router.cpp
        ../src/sys/resources/sound_drop_transaction.cpp
        ui/gesture_lifecycle_event_harness_tests.cpp
        ui/tag_grips_event_harness_tests.cpp
        ui/command_menu_event_harness_tests.cpp
        ui/navigation_release_event_harness_tests.cpp
        ui/selected_sound_layers_menu_tests.cpp
        ui/font_atlas_tests.cpp
        ui/nuklear_tooltip_tests.cpp
        ui/context_menu_tests.cpp
        ui/dialog_tests.cpp
        ui/components_tests.cpp
        ui/hidden_notification_history_event_harness_tests.cpp
        ui/notification_hit_region_event_harness_tests.cpp
        sys/global_drop_notification_tests.cpp
        sys/workspace_selection_actions_tests.cpp
        ui/timing_anchoring_event_harness_tests.cpp
        ui/timing_settings_tests.cpp
        ui/tap_timing_panel_event_harness_tests.cpp
        ui/compose_beat_fit_tests.cpp
        ui/compose_measure_resize_tests.cpp
        ui/sound_source_copy_event_harness_tests.cpp
        ui/sound_slot_batch_event_harness_tests.cpp
        ui/compose_hover_timing_event_harness_tests.cpp
        ui/minimap_center_event_harness_tests.cpp
        ui/manual_sound_group_event_harness_tests.cpp
        ui/sound_filter_event_harness_tests.cpp
        ui/dock_select_all_event_harness_tests.cpp
        ui/note_label_inline_event_harness_tests.cpp
        ui/bmson_tab_event_harness_tests.cpp
        ui/bmson_lane_mode_event_harness_tests.cpp
        ui/quantize_report_event_harness_tests.cpp
        ui/keep_pitch_event_harness_tests.cpp
        ui/markers_event_harness_tests.cpp
        ui/export_cut_event_harness_tests.cpp
        ui/presentation_event_harness_tests.cpp
        ui/export_cut_drag_event_harness_tests.cpp
        ui/bookmark_chooser_event_harness_tests.cpp
        ui/dock_shortcut_event_harness_tests.cpp
        ui/export_leftover_event_harness_tests.cpp
        ui/dock_layout_event_harness_tests.cpp
        ui/measure_length_event_harness_tests.cpp
        ui/recipe_text_event_harness_tests.cpp
        ui/snap_grid_event_harness_tests.cpp
        ui/lane_keys_event_harness_tests.cpp
        ui/close_confirmation_saving_event_harness_tests.cpp
        ../src/sys/app/project_transition.cpp
        ../src/sys/preferences/lane_keys_runtime.cpp
        ui/sound_picker_event_harness_tests.cpp
        ui/bookmark_rename_event_harness_tests.cpp
        ui/popup_menu_event_harness_tests.cpp
        ui/project_chart_actions_event_harness_tests.cpp
        ui/osu_export_settings_event_harness_tests.cpp
        ui/export_target_menu_event_harness_tests.cpp
        ui/audio_options_event_harness_tests.cpp
        ui/display_options_event_harness_tests.cpp
        ui/input_options_event_harness_tests.cpp
        ui/project_settings_event_harness_tests.cpp
        ui/timing_links_event_harness_tests.cpp
        ui/metadata_inheritance_event_harness_tests.cpp
        ui/menu_bar_event_harness_tests.cpp
        ui/updates_event_harness_tests.cpp
        ../src/sys/commands/menu_command_view.cpp
        ui/compose_bgm_layer_tests.cpp
        ui/sound_usage_event_harness_tests.cpp
        ui/bga_usage_event_harness_tests.cpp
        sys/sound_drop_transaction_tests.cpp
        ../src/sys/resources/sound_drop_transaction.cpp
        ui/resource_paint_event_harness_tests.cpp
        ui/bga_advance_workflow_tests.cpp
        ui/bga_lane_event_harness_tests.cpp
        ui/bga_lane_event_harness_bgm_tests.cpp
        ui/bga_lane_event_harness_fixture.cpp
        ui/bga_lane_event_harness_profile_tests.cpp
        ui/bga_lane_event_harness_stem_resize_tests.cpp
        ui/bga_lane_event_harness_stem_tests.cpp
        ui/bgm_drag_event_harness_tests.cpp
        ui/timing_controls_event_harness_tests.cpp
        ui/playback_status_event_harness_tests.cpp
        ui/live_resource_table_event_harness_tests.cpp
        ui/audio_cut_editor_event_harness_tests.cpp
        ui/audio_sounds_workflow_event_harness_tests.cpp
        ui/audio_sounds_dock_event_harness_tests.cpp
        ui/hitsound_palette_event_harness_tests.cpp
        ui/compose_status_event_harness_tests.cpp
        ui/preview_audio_export_event_harness_tests.cpp
        ui/walkthrough_osu-stepmania_event_harness_tests.cpp
        ../src/sys/compose/actions/compose_actions.cpp
        ../src/sys/compose/actions/compose_resource_actions.cpp
        ../src/sys/compose/actions/compose_marker_actions.cpp
        ../src/sys/compose/actions/compose_bookmark_actions.cpp
        ../src/sys/compose/actions/compose_export_cut_actions.cpp
        ../src/sys/compose/actions/compose_measure_actions.cpp
        ../src/sys/compose/actions/compose_recipe_actions.cpp
        ../src/sys/compose/actions/compose_generator_actions.cpp
        ../src/sys/compose/generator_runtime.cpp
        ../src/sys/compose/recipe_evaluation_runtime.cpp
        ../src/sys/compose/actions/compose_transform_actions.cpp
        ../src/sys/compose/actions/compose_bga_actions.cpp
        ui/inspector_resource_workflow_tests.cpp
        ../src/sys/project/workspace_view.cpp
        ${WORMEDIT_UI_FRONTEND_VARIANT_SOURCES}
        "${CMAKE_SOURCE_DIR}/src/sys/app/frame_timing.cpp")
    wormedit_shared_sys_sources(wormedit_frontend_event_harness_tests event_harness)
    target_include_directories(wormedit_frontend_event_harness_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/include" "${CMAKE_SOURCE_DIR}/src"
        "${CMAKE_SOURCE_DIR}/src/vendor" "${CMAKE_BINARY_DIR}/generated")
    target_compile_definitions(wormedit_frontend_event_harness_tests PRIVATE
        WORMEDIT_TEST_ICON_WIDGETS=1
        WORMEDIT_SOURCE_ROOT="${WORMEDIT_TEST_PATH_PREFIX}${CMAKE_SOURCE_DIR}")
    target_link_libraries(wormedit_frontend_event_harness_tests PRIVATE
        wormedit_test_source_root wormedit::core wormedit::persistence wormedit::ui_frontend wormedit_ui_frontend_common SDL3::SDL3
        nlohmann_json::nlohmann_json Catch2::Catch2WithMain)
    if(WORMEDIT_ENABLE_IMAGE_DECODER)
        target_link_libraries(wormedit_frontend_event_harness_tests PRIVATE
            wormedit::visual_decoder)
        target_compile_definitions(wormedit_frontend_event_harness_tests PRIVATE
            WORMEDIT_HAS_IMAGE_DECODER=1)
    endif()
    if(TARGET wormedit_video_decoder)
        target_link_libraries(wormedit_frontend_event_harness_tests PRIVATE
            wormedit::video_decoder)
        target_compile_definitions(wormedit_frontend_event_harness_tests PRIVATE
            WORMEDIT_HAS_VIDEO_DECODER=1)
    endif()
    if(WORMEDIT_ENABLE_AUDIO_DECODER)
        target_link_libraries(wormedit_frontend_event_harness_tests PRIVATE
            wormedit::audio_decoder)
        target_compile_definitions(wormedit_frontend_event_harness_tests PRIVATE
            WORMEDIT_HAS_AUDIO_DECODER=1)
    endif()
    wormedit_precompile_headers(wormedit_frontend_event_harness_tests frontend tests)
    catch_discover_tests(wormedit_frontend_event_harness_tests
        TEST_PREFIX "frontend-state."
        ADD_TAGS_AS_LABELS
        PROPERTIES TIMEOUT 30 DISCOVERY_MODE PRE_TEST)
endif()

if(WORMEDIT_BUILD_APP AND TARGET SDL3::SDL3)
    if(TARGET wormedit_visual_decoder)
        add_executable(wormedit_bga_actions_tests sys/bga_actions_tests.cpp
            sys/bga_dock_runtime_tests.cpp ../src/sys/resources/bga_dock_runtime.cpp
            ../src/sys/resources/bga_usage_view.cpp
            ../src/sys/app/frame_timing.cpp
            ../src/sys/commands/document_edit_feedback.cpp
            ../src/sys/compose/actions/compose_action_outcome.cpp
            ../src/sys/compose/actions/compose_audition_requests.cpp
            ../src/sys/compose/actions/compose_bga_actions.cpp ../src/sys/resources/bga_list_view.cpp
            ../src/sys/resources/bms_catalog_bindings.cpp)
        target_include_directories(wormedit_bga_actions_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
        target_compile_definitions(wormedit_bga_actions_tests PRIVATE WORMEDIT_HAS_IMAGE_DECODER=1
            $<$<CONFIG:Debug>:WORMEDIT_FRAME_ALLOCATION_HOOK=1>)
        target_link_libraries(wormedit_bga_actions_tests PRIVATE
            wormedit::core wormedit::visual_decoder wormedit_ui_views SDL3::SDL3 Catch2::Catch2WithMain)
        catch_discover_tests(wormedit_bga_actions_tests TEST_PREFIX "bga-actions.")
    endif()

    add_executable(wormedit_frame_timing_tests
        ../src/sys/audio/tap_clock.cpp
        sys/tap_clock_tests.cpp
        sys/audio_offset_actions_tests.cpp
        ../src/sys/app/application_frame_view.cpp
        ../src/sys/audio/tap_timing_runtime.cpp
        ../src/sys/compose/views/compose_waveform_overlays.cpp
        ../src/sys/project/workspace_frame_view.cpp
        ../src/sys/audio/player_preview_presenter.cpp
        sys/compare_view_tests.cpp
        ../src/sys/project/compare_view.cpp
        ../src/sys/resources/bga_dock_runtime.cpp
        ../src/sys/resources/bga_usage_view.cpp
        ../src/sys/resources/bga_list_view.cpp
        ../src/ui/nuklear/chrome/components.cpp
        sys/bga_lane_projection_tests.cpp
        sys/compose_hover_timing_tests.cpp
        sys/timing_lane_ui_tests.cpp
        ../src/sys/app/application_timing_stage.cpp
        sys/frame_timing_hooks.cpp
        sys/frame_timing_phase_tests.cpp
        sys/compose_quantize_ghost_tests.cpp
        sys/frame_projection_retention_tests.cpp
        sys/compose_waveform_projection_tests.cpp
        sys/bmson_stem_projection_tests.cpp
        sys/compose_paste_offset_tests.cpp
        sys/compose_area_span_input_tests.cpp
        sys/compose_overview_tests.cpp
        sys/compose_geometry_arena_tests.cpp
        sys/compose_arena_view_tests.cpp
        sys/compose_input_batch_tests.cpp
        sys/compose_paint_lane_key_tests.cpp
        sys/workspace_cache_inspector_tests.cpp
        sys/compose_move_feedback_tests.cpp
        sys/compose_session_state_tests.cpp
        sys/compose_bgm_mix_selection_tests.cpp
        sys/shared_arithmetic_tests.cpp
        sys/bmson_proposal_tests.cpp
        sys/compose_hit_test_tests.cpp
        sys/compose_refill_allocation_tests.cpp
        sys/export_cut_projection_tests.cpp
        sys/application_frame_projection_tests.cpp
        sys/presentation_latency_tests.cpp
        sys/transport_status_tests.cpp
        sys/compose_notification_tests.cpp
        ui/nuklear_notification_state_tests.cpp
        ui/nuklear_notification_panel_tests.cpp
        sys/notification_history_runtime_tests.cpp
        ../src/sys/app/frame_timing.cpp
        ../src/sys/project/workspace_view.cpp
        sys/sound_usage_projection_tests.cpp
        sys/bookmark_chooser_projection_tests.cpp
        sys/sound_usage_actions_tests.cpp
        sys/bga_usage_view_tests.cpp
        sys/bga_usage_actions_tests.cpp
        ../src/sys/resources/bga_usage_actions.cpp
        ../src/sys/resources/sound_usage_actions.cpp
        # The Compose dispatcher and its actions; the projection tests call them in every build.
        ../src/sys/compose/actions/compose_actions.cpp
        ../src/sys/compose/actions/compose_resource_actions.cpp
        ../src/sys/compose/actions/compose_marker_actions.cpp
        ../src/sys/compose/actions/compose_bookmark_actions.cpp
        ../src/sys/compose/actions/compose_export_cut_actions.cpp
        ../src/sys/compose/actions/compose_measure_actions.cpp
        ../src/sys/compose/actions/compose_recipe_actions.cpp
        ../src/sys/compose/actions/compose_generator_actions.cpp
        ../src/sys/compose/generator_runtime.cpp
        ../src/sys/compose/recipe_evaluation_runtime.cpp
        ../src/sys/compose/actions/compose_transform_actions.cpp
        ../src/sys/compose/actions/compose_bga_actions.cpp
        ../src/sys/project/output_group_export.cpp
        sys/compose_action_notification_fixture.cpp
    )
    wormedit_shared_sys_sources(wormedit_frame_timing_tests frame_timing)
    target_include_directories(wormedit_frame_timing_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_BINARY_DIR}/generated")
    target_link_libraries(wormedit_frame_timing_tests PRIVATE
        wormedit_test_source_root wormedit::ui_frontend wormedit_ui_notifications wormedit_ui_arrow_glyph wormedit_ui_interval_index
        nlohmann_json::nlohmann_json
        wormedit::core wormedit::persistence SDL3::SDL3 Catch2::Catch2WithMain)
    if(TARGET wormedit_audio_decoder)
        target_sources(wormedit_frame_timing_tests PRIVATE
            sys/compose_action_notification_tests.cpp
            sys/compose_action_notification_bga_tests.cpp
            sys/compose_action_notification_drawing_tests.cpp
            sys/compose_action_notification_editing_tests.cpp
            sys/compose_action_notification_export_tests.cpp
            sys/compose_action_notification_lane_profile_tests.cpp
            sys/compose_action_notification_navigation_tests.cpp
            sys/compose_action_notification_quantize_tests.cpp
            sys/compose_action_notification_song_range_tests.cpp
            sys/compose_action_notification_sound_tests.cpp
            sys/compose_output_export_admission_tests.cpp
            ../src/sys/audio/preview_audio_export.cpp
            ../src/sys/audio/chart_audio_mix.cpp
            ../src/sys/audio/chart_audio_export.cpp
            sys/minimap_center_tests.cpp
            sys/compose_beat_fit_tests.cpp
            sys/compose_onset_snap_tests.cpp
            sys/application_commands_area_fixture.cpp
            sys/application_commands_export_tests.cpp
            sys/application_commands_layer_dispatch_tests.cpp
            sys/application_commands_native_edit_tests.cpp
            sys/application_commands_notification_tests.cpp
            sys/application_commands_quantize_tests.cpp
            sys/application_commands_routing_tests.cpp
            sys/application_commands_selection_tests.cpp
            sys/application_commands_sound_import_tests.cpp
            sys/application_commands_timing_fixture.cpp
            sys/application_commands_timing_tests.cpp
            sys/application_commands_tools_tests.cpp
            sys/application_commands_transport_mapping_tests.cpp
            sys/application_project_reset_tests.cpp
            sys/command_input_tests.cpp
            ../src/sys/commands/command_input.cpp
            ../src/sys/commands/menu_command_view.cpp
            ../src/sys/commands/project_commands.cpp
            sys/project_lifecycle_tests.cpp
            ../src/sys/app/project_lifecycle.cpp
            ../src/sys/app/project_session.cpp
            ../src/sys/app/project_transition.cpp
            ../src/sys/audio/audio_project_import.cpp
            ../src/sys/project/osu_program.cpp
            ../src/sys/project/osu_test_archive.cpp
            ../src/sys/project/osu_test_play.cpp
            ../src/sys/project/project_open.cpp
            ../src/sys/project/recovery_notification_feedback.cpp
            sys/manual_sound_group_command_tests.cpp
            sys/sound_properties_actions_tests.cpp
            sys/audio_slices_sound_list_tests.cpp
            sys/audio_waveform_projection_tests.cpp
            sys/compose_audio_analysis_tests.cpp
            sys/compose_onset_analysis_tests.cpp
            ../src/sys/audio/compose_audio_analysis.cpp
            ../src/sys/audio/compose_spectrogram.cpp
            ../src/sys/audio/compose_onset_analysis.cpp
            ../src/sys/audio/stft_power.cpp
            sys/bmson_projection_cache_tests.cpp
            ../src/sys/audio/waveform_view.cpp
            ../src/sys/audio/waveform_analysis_runtime.cpp
            sys/audio_notification_tests.cpp
            ../src/sys/audio/bmson_waveform_view.cpp)
        target_compile_definitions(wormedit_frame_timing_tests PRIVATE WORMEDIT_HAS_AUDIO_DECODER=1
            WORMEDIT_FIXTURE_DIR="${WORMEDIT_TEST_PATH_PREFIX}${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
        target_link_libraries(wormedit_frame_timing_tests PRIVATE wormedit::audio_decoder
            wormedit::miniz wormedit::pocketfft)
    endif()
    target_compile_definitions(wormedit_frame_timing_tests PRIVATE
        WORMEDIT_TEST_APPLICATION_COMMAND_DISPATCH_ONLY=1)
    wormedit_precompile_headers(wormedit_frame_timing_tests sys tests)
    catch_discover_tests(wormedit_frame_timing_tests TEST_PREFIX "frame-timing."
        PROPERTIES LABELS unit LABELS sys LABELS performance DISCOVERY_MODE PRE_TEST)
endif()

if(WORMEDIT_BUILD_APP AND TARGET SDL3::SDL3)
    add_executable(wormedit_frame_projection_arena_tests
        sys/frame_projection_arena_tests.cpp
        sys/frame_projection_arena_catalog_tests.cpp
        sys/frame_projection_arena_compose_tests.cpp
        sys/frame_projection_arena_metadata_tests.cpp
        sys/resource_notification_tests.cpp
        ../src/sys/audio/preview_audio_export.cpp
        ../src/sys/audio/chart_audio_mix.cpp
        ../src/sys/audio/chart_audio_export.cpp
        ../src/sys/project/output_group_export.cpp
        sys/metadata_notification_tests.cpp
        ../src/sys/app/frame_timing.cpp
        ../src/sys/project/workspace_view.cpp
        ../src/sys/compose/generator_runtime.cpp)
    wormedit_shared_sys_sources(wormedit_frame_projection_arena_tests frame_projection_arena)
    target_include_directories(wormedit_frame_projection_arena_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_BINARY_DIR}/generated")
    target_compile_definitions(wormedit_frame_projection_arena_tests PRIVATE
        $<$<CONFIG:Debug>:WORMEDIT_FRAME_ALLOCATION_HOOK=1>)
    target_link_libraries(wormedit_frame_projection_arena_tests PRIVATE
        wormedit_test_source_root wormedit::core wormedit_ui_views SDL3::SDL3 Catch2::Catch2WithMain)
    if(WORMEDIT_ENABLE_AUDIO_DECODER)
        target_link_libraries(wormedit_frame_projection_arena_tests PRIVATE
            wormedit::audio_decoder)
        target_compile_definitions(wormedit_frame_projection_arena_tests PRIVATE
            WORMEDIT_HAS_AUDIO_DECODER=1)
    endif()
    # Projection tests use drop-state storage, not its desktop event dispatcher.
    # Discard that unreferenced handler rather than substituting frontend behavior.
    if(MSVC)
        target_compile_options(wormedit_frame_projection_arena_tests PRIVATE /Gy)
        target_link_options(wormedit_frame_projection_arena_tests PRIVATE /OPT:REF)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(wormedit_frame_projection_arena_tests PRIVATE
            -ffunction-sections -fdata-sections)
        if(APPLE)
            target_link_options(wormedit_frame_projection_arena_tests PRIVATE -Wl,-dead_strip)
        else()
            target_link_options(wormedit_frame_projection_arena_tests PRIVATE -Wl,--gc-sections)
        endif()
    endif()
    wormedit_precompile_headers(wormedit_frame_projection_arena_tests sys tests)
    catch_discover_tests(wormedit_frame_projection_arena_tests TEST_PREFIX "frame-arena."
        PROPERTIES LABELS unit LABELS sys LABELS performance DISCOVERY_MODE PRE_TEST)
endif()

add_executable(wormedit_compose_mode_tests ui/compose_mode_tests.cpp)
target_include_directories(wormedit_compose_mode_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(wormedit_compose_mode_tests PRIVATE Catch2::Catch2WithMain)
catch_discover_tests(wormedit_compose_mode_tests
    TEST_PREFIX "frontend-state."
    PROPERTIES LABELS unit LABELS compose_mode
    DISCOVERY_MODE PRE_TEST)

add_executable(wormedit_convert_tests tools/wormedit_convert_tests.cpp)
target_compile_definitions(wormedit_convert_tests
    PRIVATE
        WORMEDIT_FIXTURE_DIR="${WORMEDIT_TEST_PATH_PREFIX}${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        WORMEDIT_CONVERT_EXE="$<TARGET_FILE:wormedit-convert>"
)
target_include_directories(wormedit_convert_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(wormedit_convert_tests
    PRIVATE
        wormedit::core
        Catch2::Catch2WithMain
        nlohmann_json::nlohmann_json
)
add_dependencies(wormedit_convert_tests wormedit-convert)
if(TARGET wormedit::audio_decoder)
    target_compile_definitions(wormedit_convert_tests PRIVATE WORMEDIT_HAS_AUDIO_DECODER=1)
endif()
catch_discover_tests(wormedit_convert_tests
    TEST_PREFIX "wormedit_convert."
    PROPERTIES LABELS unit LABELS tools
    DISCOVERY_MODE PRE_TEST
)

# Pure pacing policy has no SDL, core, or Catch dependencies.
add_executable(wormedit_frame_pacing_tests
    sys/frame_pacing_tests.cpp
    ../src/sys/app/frame_pacing.cpp)
target_include_directories(wormedit_frame_pacing_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
add_test(NAME frame-pacing COMMAND wormedit_frame_pacing_tests)
set_tests_properties(frame-pacing PROPERTIES LABELS "unit;sys")

add_executable(wormedit_frame_cadence_tests
    sys/frame_cadence_tests.cpp
    ../src/sys/app/frame_cadence.cpp)
target_include_directories(wormedit_frame_cadence_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
add_test(NAME frame-cadence COMMAND wormedit_frame_cadence_tests)

add_executable(wormedit_frame_pace_tests
    sys/frame_pace_tests.cpp
    ../src/sys/app/frame_pace.cpp)
target_include_directories(wormedit_frame_pace_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
add_test(NAME frame-pace COMMAND wormedit_frame_pace_tests)
set_tests_properties(frame-cadence PROPERTIES LABELS "unit;sys")

# Frame demand merging and wait budgets are header-only and SDL-free.
add_executable(wormedit_frame_demand_tests sys/frame_demand_tests.cpp)
target_include_directories(wormedit_frame_demand_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
add_test(NAME frame-demand COMMAND wormedit_frame_demand_tests)
set_tests_properties(frame-demand PROPERTIES LABELS "unit;sys")

add_executable(wormedit_edit_rules_tests core/edit_rules_tests.cpp)
target_include_directories(wormedit_edit_rules_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(wormedit_edit_rules_tests PRIVATE wormedit::core)
add_test(NAME core.edit-rules COMMAND wormedit_edit_rules_tests)
set_tests_properties(core.edit-rules PROPERTIES LABELS "unit;core")

# Text caret blink phase is header-only and SDL-free.
add_executable(wormedit_caret_blink_tests sys/caret_blink_tests.cpp)
target_include_directories(wormedit_caret_blink_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
add_test(NAME caret-blink COMMAND wormedit_caret_blink_tests)
set_tests_properties(caret-blink PROPERTIES LABELS "unit;sys")

if(APPLE AND WORMEDIT_BUILD_APP)
    add_executable(wormedit_macos_menu_tests sys/macos_menu_tests.mm ../src/sys/app/macos_menu.mm)
    set_target_properties(wormedit_macos_menu_tests PROPERTIES OBJCXX_STANDARD 23 OBJCXX_STANDARD_REQUIRED ON)
    target_compile_options(wormedit_macos_menu_tests PRIVATE -fobjc-arc)
    target_include_directories(wormedit_macos_menu_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(wormedit_macos_menu_tests PRIVATE wormedit::core SDL3::SDL3 Catch2::Catch2WithMain "-framework AppKit")
    catch_discover_tests(wormedit_macos_menu_tests TEST_PREFIX "macos-menu.")
endif()

# Label after Catch discovery so its existing labels and properties are preserved.
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/slow_tests.cmake")

# Compile the actual unavailable owner even when the application has audio enabled.
add_executable(wormedit_audition_unavailable_tests
    sys/audition_unavailable_tests.cpp
    ../src/sys/compose/actions/compose_audition_requests.cpp
)
target_include_directories(wormedit_audition_unavailable_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(wormedit_audition_unavailable_tests PRIVATE
    wormedit::core Catch2::Catch2WithMain)
catch_discover_tests(wormedit_audition_unavailable_tests
    TEST_PREFIX "audition-unavailable."
    PROPERTIES LABELS unit LABELS sys DISCOVERY_MODE PRE_TEST)

# Script sessions are owned by application workers and the converter, never core.
if(WORMEDIT_ENABLE_LUA)
    foreach(consumer IN ITEMS wormedit_core_tests wormedit_frontend_event_harness_tests
            wormedit_frame_timing_tests wormedit_frame_projection_arena_tests)
        if(TARGET ${consumer})
            target_link_libraries(${consumer} PRIVATE wormedit::scripting)
        endif()
    endforeach()
endif()

# Generator runtime parses durable JSON parameters on its worker.
foreach(consumer IN ITEMS wormedit_frontend_event_harness_tests wormedit_frame_timing_tests
        wormedit_frame_projection_arena_tests)
    if(TARGET ${consumer})
        target_link_libraries(${consumer} PRIVATE nlohmann_json::nlohmann_json)
    endif()
endforeach()
