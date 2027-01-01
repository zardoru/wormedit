#include "sys/resources/bga_dock_runtime.h"
#include "ui/frontend/compose.h"
#include "ui/frontend/compose_bga_catalog_view.h"
#include "sys/resources/bga_usage_view.h"
#include "sys/app/thread_priority.h"
#if defined(WORMEDIT_HAS_IMAGE_DECODER)
#include <wormedit/visual/image_job.h>
#include <wormedit/visual/visual_asset.h>
#endif
#include <algorithm>
#include <wormedit/core/command.h>
#include <wormedit/core/workspace.h>
#include <wormedit/core/keyed_cache.h>
#include <unordered_map>
#include <unordered_set>
#include "ui/frontend/compose_bga_catalog_view.h"
namespace wormedit::sys {
namespace {
struct bga_catalog_source_t {
    document_session_binding_t binding;
    const chart_document_t* chart{};
    std::size_t first_row{}, row_limit{};
    bool sort_by_id{}, ids_available{};
    resource_use_filter_t use_filter{};
    auto operator==(const bga_catalog_source_t&) const -> bool = default;
};
struct bga_catalog_query_t {
    bga_catalog_source_t source;
    const std::filesystem::path& base;
    std::string_view search;
};
struct bga_catalog_key_t {
    bga_catalog_source_t source;
    std::filesystem::path base;
    std::string search;
    auto operator==(const bga_catalog_key_t&) const -> bool = default;
    auto operator==(const bga_catalog_query_t& query) const -> bool {
        return source == query.source &&
               base == query.base &&
               search == query.search;
    }
    void assign(const bga_catalog_query_t& query) {
        source = query.source;
        base = query.base;
        search = query.search;
    }
    [[nodiscard]] static auto from(const bga_catalog_query_t& query) -> bga_catalog_key_t {
        bga_catalog_key_t key;
        key.assign(query);
        return key;
    }
};
struct bga_usage_key_t {
    document_session_binding_t binding;
    resource_id_t resource;
    auto operator==(const bga_usage_key_t&) const -> bool = default;
};

struct thumbnail_t {
    asset_id_t asset;
    std::filesystem::path path;
    std::vector<std::uint8_t> pixels;
    std::uint32_t width{}, height{};
    std::uint64_t content{};
    // The catalog key includes document identity/revision, project session and asset base.
    std::size_t catalog_build{};
};
#if defined(WORMEDIT_HAS_IMAGE_DECODER)
auto make_thumbnail(const visual::rgba_image_t& source, std::uint64_t content) -> thumbnail_t {
    const auto scale = 32.0 / std::max(source.width, source.height);
    thumbnail_t result{.asset = source.asset, .path = source.path,
        .width = std::max(1U, static_cast<unsigned>(source.width * scale)),
        .height = std::max(1U, static_cast<unsigned>(source.height * scale)), .content = content};
    result.pixels.resize(static_cast<std::size_t>(result.width) * result.height * 4);
    for (std::uint32_t y = 0; y < result.height; ++y)
        for (std::uint32_t x = 0; x < result.width; ++x) {
            const auto from = (static_cast<std::size_t>(y) * source.height / result.height * source.width +
                static_cast<std::size_t>(x) * source.width / result.width) * 4;
            const auto to = (static_cast<std::size_t>(y) * result.width + x) * 4;
            std::copy_n(source.pixels.data() + from, 4, result.pixels.data() + to);
        }
    return result;
}
#endif
}
struct bga_dock_runtime_t::state_t {
    keyed_cache_t<bga_catalog_key_t,
        bga_list_view_t> catalog;
    const bga_list_view_t* list{};
    keyed_cache_t<bga_usage_key_t,
                  ui::bga_usage_view_t> usage;
    void build_usage_view(const song_document_t& document, const ui::bga_dock_request_t& request,
                          ui::compose_bga_catalog_view_t& view, std::uint64_t generation) {
        if (!request.visible || !request.find_uses_open || request.selected_project != document.id) {
            view.usage = {};
            return;
        }
        view.usage = usage.get_or_build(
            bga_usage_key_t{document_session_binding_t::from(document, generation), request.selected_resource},
            [&] { return bga_usage_view_t::from(document, request.selected_resource); });
    }
    std::uint64_t session_generation{};
    std::string search;
    song_id_t project;
    std::uint64_t revision{}, next_content{1};
    std::unordered_map<std::uint64_t, thumbnail_t> thumbnails;
    std::unordered_set<std::uint64_t> failed;
#if defined(WORMEDIT_HAS_IMAGE_DECODER)
    visual::image_cache_t cache{128U * 1024U * 1024U, 32};
    task_scheduler_t scheduler{1, 2, background_scheduler_options()};
    visual::image_job_t job{cache, scheduler, 4};
    void build_image_requests(const song_document_t&, const std::filesystem::path&,
                               std::vector<visual::resolved_visual_asset_t>&);
#endif
    void update_images(const song_document_t&, const std::filesystem::path&);
};
#if defined(WORMEDIT_HAS_IMAGE_DECODER)
void bga_dock_runtime_t::state_t::build_image_requests(const song_document_t& document,
    const std::filesystem::path& base, std::vector<visual::resolved_visual_asset_t>& request) {
    for (const auto& row : list->rows) {
        if (row.video || row.missing || failed.contains(row.resource.value)) continue;
        const auto cached = thumbnails.find(row.resource.value);
        if (cached != thumbnails.end() && cached->second.catalog_build == catalog.build_count()) continue;
        const auto source = visual::resolved_visual_asset_t::from(document, row.resource, base);
        if (!source) { failed.insert(row.resource.value); continue; }
        if (cached != thumbnails.end() && cached->second.asset == source->asset &&
            cached->second.path == source->path) {
            cached->second.catalog_build = catalog.build_count();
            continue;
        }
        thumbnails.erase(row.resource.value);
        request.push_back(*source);
        if (request.size() == 4) break;
    }
}
#endif
void bga_dock_runtime_t::state_t::update_images(const song_document_t& document,
                                              const std::filesystem::path& base) {
#if defined(WORMEDIT_HAS_IMAGE_DECODER)
    if (auto completion = job.poll(); completion && *completion &&
        completion->value().identity.project == document.id && completion->value().identity.document_revision == document.revision) {
        for (const auto& item : completion->value().payload->items) {
            if (item) {
                if (thumbnails.size() >= 512) thumbnails.erase(thumbnails.begin());
                thumbnails[item->context.resource.value] = make_thumbnail(*item->payload, next_content++);
            }
            else failed.insert(item.error().context.resource.value);
        }
    }
    std::vector<visual::resolved_visual_asset_t> request;
    build_image_requests(document, base, request);
    if (!job.is_busy() && !request.empty()) (void)job.request(document.id, document.revision, request);
#else
    (void)document; (void)base;
#endif
}
bga_dock_runtime_t::bga_dock_runtime_t() : state_(std::make_unique<state_t>()) {}
bga_dock_runtime_t::~bga_dock_runtime_t() = default;
void bga_dock_runtime_t::build_view(const document_history_t& history, const workspace_controller_t& workspace,
    const std::filesystem::path& base, ui::bga_dock_request_t request,
    ui::compose_bga_catalog_view_t& view, std::uint64_t session_generation) {
    request.visible = request.visible && workspace.active_tab == workspace_tab_t::compose;
    const auto* chart = workspace.selected_chart ? history.read_chart(*workspace.selected_chart) : nullptr;
    request.ids_available = chart != nullptr && chart->source_family == format_family_t::bms;
    project(history.document, base, request, view, session_generation, chart);
}

void bga_dock_runtime_t::project(const song_document_t& document, const std::filesystem::path& base,
    const wormedit::ui::bga_dock_request_t& request, wormedit::ui::compose_bga_catalog_view_t& view,
    std::uint64_t session_generation, const chart_document_t* chart) {
    auto& state = *state_;
    state.build_usage_view(document, request, view, session_generation);
    if (state.project != document.id || state.session_generation != session_generation) {
        state.thumbnails.clear(); state.failed.clear(); state.project = document.id;
        state.session_generation = session_generation;
#if defined(WORMEDIT_HAS_IMAGE_DECODER)
        state.job.cancel(); state.cache.clear();
#endif
    }
    if (state.revision != document.revision) { state.failed.clear(); state.revision = document.revision; }
    if (!request.visible) {
        view.rows.clear(); view.matching_ids.clear();
        view.all_resource_ids.clear(); view.advance_ids.clear();
        return;
    }
    state.search = request.search;
    state.list = &state.catalog.get_or_build(
        bga_catalog_query_t{
            .source = {
                .binding = document_session_binding_t::from(document, session_generation),
                .chart = chart,
                .first_row = request.first_row,
                .row_limit = request.row_limit,
                .sort_by_id = request.sort_by_id,
                .ids_available = request.ids_available,
                .use_filter = request.use_filter,
            },
            .base = base,
            .search = request.search,
        }, [&] {
            return bga_list_view_t::from(document, {state.search, request.first_row,
                std::min<std::size_t>(64, request.row_limit),
                request.sort_by_id ? dock_sort_t::bms_id : dock_sort_t::natural_name,
                request.ids_available, request.use_filter}, chart);
        });
    state.update_images(document, base);
    view.matching_ids.clear(); view.all_resource_ids.clear(); view.advance_ids.clear();
    view.rows.resize(state.list->rows.size());
    for (const auto id : state.list->matching_ids) view.matching_ids.push_back(id.value);
    for (const auto id : state.list->all_resource_ids) view.all_resource_ids.push_back(id.value);
    for (const auto id : state.list->advance_ids) view.advance_ids.push_back(id.value);
    for (std::size_t index = 0; index < state.list->rows.size(); ++index) {
        const auto& source = state.list->rows[index];
        auto& row = view.rows[index];
        row.resource_id = source.resource;
        row.slot = source.slot;
        row.name = source.name;
        row.use_count = source.use_count;
        row.missing = source.missing;
        row.video = source.video;
        row.source_path = source.source_path;
        row.image_content_id = 0;
        row.image_width = row.image_height = 0;
        row.rgba_pixels = {};
        const auto image = state.thumbnails.find(source.resource.value);
        if (image != state.thumbnails.end()) {
            row.image_content_id = image->second.content;
            row.image_width = image->second.width; row.image_height = image->second.height;
            row.rgba_pixels = image->second.pixels;
        }
    }
    view.search = state.search.c_str();
    view.first_row = state.list->first_row; view.total_matching = state.list->total_matching;
    view.ids_available = request.ids_available;
    view.ids_used = state.list->bms_capacity.used;
    view.ids_total = state.list->bms_capacity.total;
    view.largest_free_run = state.list->bms_capacity.largest_free_run;
}
}
