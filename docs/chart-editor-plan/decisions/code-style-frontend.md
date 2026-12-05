# Code style: frontend boundary (owner, 2026-10-17)

[Back to code style](code-style.md). These rules apply only to code that crosses between the core/`sys` layers and the UI frontend (`src/ui/`, `WormUi*` view and action types). Everything else in the general rules applies here too.

- **The goal is a replaceable frontend, not a C ABI.** The frontend reads view models and emits
  actions; it never reaches core types, the document or history directly, and backend names stay
  out of core (`cmake/check_ui_boundary.cmake`). That seam is what keeps a migration to another
  frontend possible. C layout is not required for it: no consumer outside the C++ build reads the
  `WormUi*` structs, and the planned alternative backends (ImGui, Clay) would be C++ adapters.
- **Boundary types are C++:** `std::span`, `std::string_view`, `enum class`, strong IDs
  and owned containers, in headers that include no backend. They carry only presentation data
  and action payloads, never core document types. The [T-690–T-699 migration](../tasks/frontend-cxx-views.md)
  is complete (2026-10-21): all frontend view/action structs are C++ types, and its four temporary
  ceremony rows and codec naming convention are retired.
- **What may cross:** core *vocabulary* (enums such as `note_kind_t` or `visual_event_kind_t`,
  strong IDs, `rational_t`, and small pure queries over them such as `editor_bga_lane_index`) may be
  used on both sides; reuse it instead of a parallel raw integer. Documents, history, indices and
  editor state may not. Today's frontend follows this in what it uses, but four Nuklear files
  included all of `document.h` or the old `interaction.h` for a few enums until T-670 gave the vocabulary a
  light header, `core/vocabulary.h`.
  The guard follows includes transitively: a value header or `sys` helper that pulls `document.h`,
  a command, history or `interaction_*` header in counts as including it, so move the shared piece
  into vocabulary (or a `src/ui/` header) instead of including the model-side header.
- **Editable views carry identity.** A frontend view of an object the user can select or edit
  carries that object's stable ID. Display numbers and vector positions are presentation, never
  identity; retain the ID through projection and use it in actions and selections.
- **Storage follows its owner.** Views own their variable-length lists and text, or borrow
  spans/text whose producer guarantees the frame lifetime. Keep real input, format and render
  budgets named at their owner; do not reintroduce storage capacities, pointer/count plumbing
  or a frontend frame arena. Sys projection caches and geometry scratch stay in sys.
- **Frame views persist and refill in place** (owner, 2026-10-20). The application owns one root
  frontend view and keeps it across frames; each frame calls `view.refill(context)`, and nested
  producers take their view by reference. Do not build a fresh view per frame with `from` and
  assign it: that throws away every vector's capacity and allocates again each frame. Owned
  containers refilled in place reach zero steady-state allocations without a frame arena, so the
  arena and `frame_span` are not the tool for frontend views (T-272 is superseded by the
  [frontend C++ views lane](../tasks/frontend-cxx-views.md)). `from` stays right for views built
  once, such as a dialog snapshot.
- **Worked example (T-672):** `compose_measure_lane_view_t` in `src/ui/frontend/compose_measure_lane.h`
  is a C++ member of `compose_view_t`; both live in the persistent workspace root. It uses core vocabulary (`bar_line_time_t`, `measure_id_t` from
  `core/vocabulary.h`), owns its list instead of a pointer and count into side storage, and puts
  its query on the type (`view.measure_lane.is_selected(id)`). Sys refills it in place while
  building the view. Owned containers make the enclosing view non-trivially copyable; check that nothing copies it
  per frame.
- **If a non-C++ frontend ever becomes real,** give it its own C or serialized layer outside the
  C++ seam, shaped by that frontend's needs. Do not pre-build one without a consumer.
