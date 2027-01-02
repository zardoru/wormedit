// Output group export. Both the core and frame-timing test programs run these.

#include "sys/app/application_defaults.h"
#include "sys/project/output_group_export.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

using namespace wormedit::sys;

namespace {
void check_export_policy(bool value) { REQUIRE(value); }

} // namespace

TEST_CASE("New project StepMania policy reaches preview conversion and publication",
          "[unit][sys][output-groups][workflow-blockers]") {
    using namespace wormedit;
    const bool legacy = GENERATE(false, true);
    auto document = make_initial_document(song_id_t{1}, "osu-mania-4k");
    check_export_policy(document.has_value());
    auto& chart = document->charts.front();
    const auto measure = chart.measures.front().id;
    chart.warps.push_back({.id = object_id_t{900},
        .span = {.begin = {measure, 240}, .end = {measure, 480}}});
    stepmania_export_policy_t policy{
        .file_profile = stepmania_profile_t::ssc,
        .timing_syntax = legacy ? stepmania_timing_syntax_t::legacy_negative_stop
                                : stepmania_timing_syntax_t::native_warps,
        .implementation_profile = legacy ? stepmania_implementation_profile_t::unspecified
                                         : stepmania_implementation_profile_t::etterna_0_75_1};
    auto group = document->output_groups.back();
    group.relative_output_path = "exports/song.ssc";
    group.stepmania = policy;
    const auto plan = output_group_export_plan_t::from(*document, group);
    check_export_policy(plan.request.stepmania->timing_syntax == policy.timing_syntax);
    check_export_policy(plan.request.stepmania->implementation_profile == policy.implementation_profile);
    const auto converted = convert_document(*document, plan.request);
    check_export_policy(static_cast<bool>(converted));
    const auto& bytes = converted.outputs.front().bytes;
    check_export_policy((bytes.find("#WARPS:") != std::string::npos) == !legacy);
    const auto root = std::filesystem::temp_directory_path() / "wormedit-stepmania-policy";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    const auto exported = run_output_group_export(
        {.document = *document, .plan = plan, .asset_base = root}, {});
    INFO(exported.message);
    check_export_policy(exported.published);
    {
        // Closed before remove_all below: Windows cannot delete an open file.
        std::ifstream input{root / group.relative_output_path, std::ios::binary};
        const std::string written{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
        check_export_policy(written == bytes);
    }
    group.relative_output_path = "rejected/song.sm";
    policy.file_profile = stepmania_profile_t::sm;
    policy.implementation_profile = stepmania_implementation_profile_t::etterna_0_75_1;
    group.stepmania = policy;
    const auto refused =
        run_output_group_export({.document = *document,
                                 .plan = output_group_export_plan_t::from(*document, group),
                                 .asset_base = root},
                                {});
    check_export_policy(!refused.published);
    check_export_policy(!std::filesystem::exists(root / "rejected"));
    std::filesystem::remove_all(root);
}

#if defined(WORMEDIT_HAS_AUDIO_DECODER)

namespace {
struct osu_skin_sample_export_t {
    std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("wormedit-osu-skin-samples-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    wormedit::song_document_t document;
    wormedit::output_group_t group;
    osu_skin_sample_export_t() {
        using namespace wormedit;
        auto initial = sys::make_initial_document(song_id_t{1}, "osu-mania-4k");
        REQUIRE(initial);
        document = std::move(*initial);
        std::filesystem::create_directories(root / "assets");
        group = {.name = "osu", .family = format_family_t::osu_mania, .charts = {document.charts.front().id},
                 .relative_output_path = "exports", .existing_files = existing_files_policy_t::replace};
    }
    ~osu_skin_sample_export_t() {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }
    void add_sound(std::uint64_t id, const std::filesystem::path& path, std::string_view bytes) {
        using namespace wormedit;
        std::ofstream(root / path, std::ios::binary) << bytes;
        document.audio_assets.push_back({.id = asset_id_t{9000 + id}, .source_path = path});
        document.resources.push_back({.id = resource_id_t{9000 + id}, .name = path.filename().string(),
            .asset = asset_id_t{9000 + id}, .roles = {resource_role_t::sample}});
    }
    [[nodiscard]] auto run() const -> wormedit::sys::output_group_export_task_result_t {
        using namespace wormedit::sys;
        return run_output_group_export({.document = document,
            .plan = output_group_export_plan_t::from(document, group), .asset_base = root}, {});
    }
};

} // namespace

TEST_CASE("osu export copies project sounds named like skin samples beside the chart",
          "[unit][sys][output-groups][hitsound]") {
    osu_skin_sample_export_t project;
    project.add_sound(1, "assets/Soft-HitClap2.wav", "clap");
    project.add_sound(2, "assets/tone.wav", "tone");
    const auto exported = project.run();
    INFO(exported.message);
    REQUIRE(exported.published);
    std::ifstream copied{project.root / "exports/soft-hitclap2.wav", std::ios::binary};
    CHECK(std::string{std::istreambuf_iterator<char>{copied}, std::istreambuf_iterator<char>{}} == "clap");
    CHECK(std::filesystem::exists(project.root / "exports/assets/tone.wav"));
    CHECK_FALSE(std::filesystem::exists(project.root / "exports/assets/Soft-HitClap2.wav"));
}

TEST_CASE("osu export refuses two sounds that share one skin sample name",
          "[unit][sys][output-groups][hitsound]") {
    osu_skin_sample_export_t project;
    std::filesystem::create_directories(project.root / "other");
    project.add_sound(1, "assets/soft-hitclap.wav", "first");
    project.add_sound(2, "other/Soft-HitClap.wav", "second");
    const auto exported = project.run();
    CHECK_FALSE(exported.published);
    CHECK(exported.message.find("soft-hitclap.wav") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(project.root / "exports"));
}

#endif
