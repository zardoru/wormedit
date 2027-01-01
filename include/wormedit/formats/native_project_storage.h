#pragma once

#include <wormedit/core/vocabulary.h>

#include <wormedit/core/diagnostic.h>
#include <wormedit/formats/native_project.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace wormedit {

enum class native_project_storage_diagnostic_code_t {
    invalid_destination,
    serialization_failure,
    validation_failure,
    identity_mismatch,
    checksum_mismatch,
    resource_limit,
    invalid_interval,
    temporary_file_failure,
    write_failure,
    flush_failure,
    read_failure,
    replacement_failure,
    recovery_action_unavailable,
    recovery_candidate_changed,
    recovery_identity_mismatch,
    recovery_target_exists,
    recovery_quarantine_failure,
};

using native_project_storage_diagnostic_t = path_diagnostic_t<
    native_project_storage_diagnostic_code_t,
    native_project_storage_diagnostic_code_t::serialization_failure,
    std::filesystem::path>;

enum class native_project_storage_stage_t {
    serialize,
    preflight_validate,
    create_temporary,
    write_temporary,
    flush_temporary,
    close_temporary,
    reopen_temporary,
    validate_reopened,
    replace_destination,
    sync_destination_directory,
};

// The callback is a narrow fault-injection seam. Returning false makes the
// current operation fail before it runs; production callers leave it empty.
struct native_project_storage_options_t {
    native_project_limits_t codec_limits{};
    std::function<bool(native_project_storage_stage_t, const std::filesystem::path&)> allow_stage;
};

using native_project_storage_outcome_t = diagnosed_t<bool, std::vector<native_project_storage_diagnostic_t>>;

struct native_project_document_version_t {
    song_id_t project_id;
    std::uint64_t revision{};

    auto operator==(const native_project_document_version_t&) const -> bool = default;
};

struct native_project_journal_position_t {
    [[nodiscard]] static auto from(const std::filesystem::path& backup, std::uint64_t initial_sequence = 0)
        -> native_project_journal_position_t;
    std::filesystem::path path;
    std::uint64_t sequence{};
    auto operator==(const native_project_journal_position_t&) const -> bool = default;
};

struct native_project_recovery_metadata_t {
    std::filesystem::path original_source_path;
    std::filesystem::path intended_project_path;
    std::optional<std::uint64_t> last_explicit_save_revision;
    std::chrono::system_clock::time_point utc_write_time{std::chrono::system_clock::now()};
    std::uint64_t session_sequence{};
    std::optional<native_project_journal_position_t> journal_position;
};

struct native_project_recovery_snapshot_t {
    song_document_t song;
    native_project_recovery_metadata_t metadata;
};

using native_project_recovery_parse_outcome_t = diagnosed_t<std::optional<native_project_recovery_snapshot_t>, std::vector<native_project_storage_diagnostic_t>>;

enum class native_project_recovery_candidate_kind_t {
    primary,
    adjacent_backup,
    caller_supplied_entry,
    stale_primary_temporary,
    stale_recovery_temporary,
};

enum class native_project_recovery_candidate_status_t {
    missing,
    valid,
    invalid,
    unreadable,
    resource_limited,
};

enum class native_project_recovery_comparison_t {
    not_comparable,
    no_valid_primary,
    different_project,
    older_revision,
    equal_revision,
    newer_revision,
    journaled_changes,
};


enum class native_project_recovery_quarantine_t {
    retain,
    recommend_quarantine_corrupt,
    recommend_quarantine_superseded_temporary,
};

struct validated_recovery_snapshot_t;

struct native_project_recovery_candidate_t {
    [[nodiscard]] auto journal_precedes(const native_project_recovery_candidate_t&) const -> std::optional<bool>;
    std::filesystem::path path;
    native_project_recovery_candidate_kind_t kind{
        native_project_recovery_candidate_kind_t::caller_supplied_entry};
    native_project_recovery_candidate_status_t status{
        native_project_recovery_candidate_status_t::missing};
    native_project_recovery_comparison_t comparison{
        native_project_recovery_comparison_t::not_comparable};
    std::optional<native_project_document_version_t> version;
    std::optional<native_project_recovery_metadata_t> recovery_metadata;
    bool is_command_journal{};
    std::optional<song_document_t> document;
    // Content identity captured by the bounded scanner and required by action
    // execution. Callers should treat these fields as an opaque scan ticket.
    std::optional<std::uint64_t> scanned_size_bytes;
    std::string scanned_sha256;
    std::vector<native_project_recovery_action_t> available_actions;
    native_project_recovery_quarantine_t quarantine{native_project_recovery_quarantine_t::retain};
    // Only the preferred candidate retains a trusted copy after the UI drops document.
    std::shared_ptr<const validated_recovery_snapshot_t> validated_snapshot;
};

struct native_project_recovery_scan_request_t {
    // An empty path scans only the caller-supplied entries.
    std::filesystem::path primary_path;
    std::vector<std::filesystem::path> caller_supplied_entries;
    // Dedicated application recovery roots. Immediate child regular files are
    // discovered under the same candidate and directory-entry bounds as all
    // other scan inputs; nested directories and symbolic links are ignored.
    std::vector<std::filesystem::path> caller_supplied_directories;
    bool discover_stale_temporaries{true};
    // A session open already read the primary with progress and cancellation.
    // Borrow those exact bytes for validation and the scan ticket.
    std::optional<std::string_view> primary_bytes;
    std::stop_token stop;
};

inline constexpr std::size_t maximum_native_recovery_scan_bytes = 3584U * 1024U * 1024U;

struct native_project_recovery_scan_options_t {
    native_project_limits_t codec_limits{};
    std::size_t maximum_candidates{32};
    std::size_t maximum_candidate_file_bytes{maximum_native_recovery_scan_bytes};
    std::size_t maximum_total_bytes{maximum_native_recovery_scan_bytes};
    std::size_t maximum_diagnostics{maximum_reported_diagnostics};
};

struct native_project_recovery_scan_payload_t {
    std::vector<native_project_recovery_candidate_t> candidates;
    std::optional<std::size_t> preferred_recovery_candidate{};
};
using native_project_recovery_scan_outcome_t = diagnosed_t<native_project_recovery_scan_payload_t, std::vector<native_project_storage_diagnostic_t>>;

// Uses the documented adjacent name `<project-filename>.bak`.
[[nodiscard]] auto native_project_adjacent_backup_path(const std::filesystem::path& primary)
    -> std::filesystem::path;

// Atomically publish the native project JSON after a semantic re-open check.
// Serialization and preflight validation finish before a temporary is created.
// For both atomic publishers below, a directory-sync failure after replacement
// is reported as a warning with value=true; rolling back that replacement
// is not reliable.
[[nodiscard]] auto create_native_project_file(const std::filesystem::path& destination,
                                                 const song_document_t& song,
                                                 native_project_storage_options_t options = {})
    -> native_project_storage_outcome_t;

// Atomically publish a checksummed recovery envelope containing a complete
// native-project payload. The destination (including an untitled-session
// recovery path) is always supplied by the caller.
[[nodiscard]] auto create_native_project_recovery_file(
    const std::filesystem::path& destination, const song_document_t& song,
    native_project_recovery_metadata_t metadata, native_project_storage_options_t options = {})
    -> native_project_storage_outcome_t;

// Publishes small caller-owned bytes (for example a session crash marker) through the same
// temporary, flush, reopen, and rename path. The reopened file must equal `bytes` exactly; an
// existing destination is replaced.
[[nodiscard]] auto create_native_bytes_file(const std::filesystem::path& destination,
                                               std::string_view bytes,
                                               native_project_storage_options_t options = {})
    -> native_project_storage_outcome_t;

// Decode and validate an envelope independently of filesystem scanning. The
// payload checksum, native schema, project ID, and revision must all agree.
[[nodiscard]] auto parse_native_project_recovery_snapshot(std::string_view bytes,
                                                          native_project_limits_t limits = {})
    -> native_project_recovery_parse_outcome_t;

// Shared SHA-256 content identity used by recovery envelopes, scan tickets and journals.
[[nodiscard]] auto native_project_content_checksum(std::string_view bytes) -> std::string;

// Single-writer append. Expected size prevents appending after an unknown or
// torn write. Complete file and directory flushes precede acknowledgement.
[[nodiscard]] auto append_native_bytes_file(const std::filesystem::path&, std::string_view,
    std::uint64_t expected_size, std::size_t maximum_bytes) -> result_t<void, std::string>;

// Validate each supplied artifact independently. The scanner recognizes the
// adjacent `.bak`, caller-owned untitled recovery entries, immediate regular
// files in dedicated caller-owned recovery directories, and same-directory
// `.wormedit-tmp-*` generations from interrupted primary or recovery writes. It
// reports quarantine recommendations but never moves or deletes files.
[[nodiscard]] auto
scan_native_project_recovery_candidates(const native_project_recovery_scan_request_t& request,
                                        native_project_recovery_scan_options_t options = {})
    -> native_project_recovery_scan_outcome_t;

enum class native_project_recovery_action_stage_t {
    before_revalidate,
    before_mutation,
    after_quarantine_move,
    before_save_as_publish,
};

// A recover-into-session request must state what the caller currently has
// loaded. Set is_set=true with no version for an empty session, or provide the
// exact current project ID/revision. This prevents a recovery result from
// silently replacing a session that changed after the scanner ran.
struct native_project_recovery_session_expectation_t {
    bool is_set{};
    std::optional<native_project_document_version_t> version;
};

struct native_project_recovery_action_options_t {
    native_project_limits_t codec_limits{};
    std::size_t maximum_candidate_file_bytes{maximum_native_recovery_scan_bytes};
    native_project_recovery_session_expectation_t expected_session;
    std::filesystem::path save_as_destination;
    // Narrow fault-injection seam. Returning false prevents the named stage.
    std::function<bool(native_project_recovery_action_stage_t, const std::filesystem::path&)>
        allow_stage;
};

struct native_project_recovery_action_payload_t {
    bool applied{};
    std::optional<song_document_t> document{};
    std::optional<native_project_document_version_t> version{};
    std::optional<std::filesystem::path> quarantined_path{};
};
using native_project_recovery_action_outcome_t = diagnosed_t<native_project_recovery_action_payload_t, std::vector<native_project_storage_diagnostic_t>>;

// Revalidate a candidate against its scan ticket before returning a read-only
// or session-recovery document. Save-as uses create-only publication. Discard
// and quarantine are recoverable same-directory moves of only the scanned
// artifact; no action writes the primary implicitly.
// Borrows immutable captured tickets for this synchronous filesystem operation.
[[nodiscard]] auto perform_native_project_recovery_action(
    std::span<const native_project_recovery_candidate_t> candidates, std::size_t candidate_index,
    native_project_recovery_action_t action, native_project_recovery_action_options_t options = {})
    -> native_project_recovery_action_outcome_t;

enum class native_project_autosave_status_t {
    not_due,
    published,
    failed,
};

struct native_project_autosave_payload_t {
    native_project_autosave_status_t status{native_project_autosave_status_t::not_due};
    std::uint64_t revision{};
    std::uint64_t session_sequence{};
    auto operator==(const native_project_autosave_payload_t&) const -> bool = default;
};
using native_project_autosave_outcome_t = diagnosed_t<native_project_autosave_payload_t, std::vector<native_project_storage_diagnostic_t>>;

// A session-clocked, headless coordinator. It writes at most once for a given
// project revision and only when dirty and due. Recovery destinations and the
// original import path are caller-owned; no platform recovery directory is
// selected here.
class native_project_autosave_coordinator_t {
  public:
    using clock_t = std::chrono::steady_clock;

    explicit native_project_autosave_coordinator_t(
        clock_t::time_point session_started_at,
        std::optional<native_project_document_version_t> last_explicit_save = {},
        std::chrono::steady_clock::duration interval = std::chrono::minutes{5},
        std::uint64_t initial_session_sequence = 0);

    [[nodiscard]] auto set_interval(clock_t::duration interval) noexcept -> bool;
    void mark_explicit_save(native_project_document_version_t saved_version) noexcept;
    void request_checkpoint() noexcept { checkpoint_requested_ = true; }

    [[nodiscard]] auto is_due(const song_document_t& song, clock_t::time_point now) const noexcept
        -> bool;

    [[nodiscard]] auto create_autosave(const song_document_t& song, clock_t::time_point now,
                                      const std::filesystem::path& caller_supplied_backup_path,
                                      std::filesystem::path original_source_path = {},
                                      std::filesystem::path intended_project_path = {},
                                      native_project_storage_options_t options = {},
                                      std::optional<native_project_journal_position_t> journal_position = {})
        -> native_project_autosave_outcome_t;


    [[nodiscard]] auto session_sequence() const noexcept -> std::uint64_t;

  private:
    clock_t::time_point last_successful_autosave_at_;
    std::chrono::steady_clock::duration interval_;
    std::optional<native_project_document_version_t> last_explicit_save_;
    std::optional<native_project_document_version_t> last_autosaved_;
    std::uint64_t session_sequence_{};
    bool interval_valid_{};
    bool checkpoint_requested_{};
};

} // namespace wormedit
