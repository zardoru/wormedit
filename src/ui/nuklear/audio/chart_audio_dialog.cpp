#include "ui/nuklear/audio/preview_audio_dialog.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/ui_metrics.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <span>

namespace wormedit::ui {
namespace {
constexpr std::array mp3_bitrate_labels{"Auto (source bitrate, up to 192 kbps)", "32 kbps", "40 kbps", "48 kbps",
    "56 kbps", "64 kbps", "80 kbps", "96 kbps", "112 kbps", "128 kbps", "160 kbps", "192 kbps", "224 kbps",
    "256 kbps", "320 kbps"};
static_assert(mp3_bitrate_labels.size() == mp3_bitrates_kbps.size() + 1);

auto is_codec_extension(const std::filesystem::path& extension) -> bool {
    return std::ranges::any_of(export_audio_codecs, [&](const auto& entry) {
        return extension == export_audio_settings_t{.codec = entry.codec}.extension();
    });
}

auto bitrate_index(std::uint32_t kbps) -> int {
    const auto found = std::ranges::find(mp3_bitrates_kbps, kbps);
    return found == mp3_bitrates_kbps.end() ? 0 : static_cast<int>(found - mp3_bitrates_kbps.begin()) + 1;
}
} // namespace

void chart_audio_dialog_t::begin(const wormedit::ui::compose_view_t& view) {
    const auto codecs = view.chart_audio_codecs;
    *this = {};
    open = true;
    draft = {.project = view.project_id.value, .chart = view.chart_id.value, .revision = view.document_revision};
    // Prefer lossless output; fall back to the first available encoder.
    if (!codecs.is_available(draft.encoding.codec))
        for (const auto& entry : export_audio_codecs)
            if (codecs.is_available(entry.codec)) { draft.encoding.codec = entry.codec; break; }
    std::snprintf(filename.data(), filename.size(), "chart_audio%s", draft.encoding.extension().data());
}

void chart_audio_dialog_t::select_codec(export_audio_codec_t codec) {
    if (codec == draft.encoding.codec) return;
    draft.encoding.codec = codec;
    auto path = std::filesystem::path{filename.data()};
    if (!is_codec_extension(path.extension())) return;
    path.replace_extension(draft.encoding.extension());
    std::snprintf(filename.data(), filename.size(), "%s", path.string().c_str());
}

void chart_audio_dialog_t::render_encoding(nk_context* context, const chart_audio_codecs_view_t& codecs) {
    std::array<export_audio_codec_entry_t, export_audio_codecs.size()> offered{};
    std::size_t count{};
    int selected{};
    for (const auto& entry : export_audio_codecs) {
        if (!codecs.is_available(entry.codec)) continue;
        if (entry.codec == draft.encoding.codec) selected = static_cast<int>(count);
        offered[count++] = entry;
    }
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    nk_label(context, "Format", NK_TEXT_LEFT);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
    const auto choice = chrome::safe_combo(context, std::span<const export_audio_codec_entry_t>{offered}.first(count),
        selected, static_cast<int>(wormedit::ui::metrics::control_default), nk_vec2(320, 200),
        [](const export_audio_codec_entry_t& entry) { return entry.label; });
    select_codec(offered[static_cast<std::size_t>(choice)].codec);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
    if (draft.encoding.codec == export_audio_codec_t::ogg) {
        nk_property_float(context, "Vorbis quality", -0.1F, &draft.encoding.ogg_quality, 1.0F, 0.1F, 0.01F);
    } else if (draft.encoding.codec == export_audio_codec_t::mp3) {
        const auto index = chrome::safe_combo(context, mp3_bitrate_labels.data(), static_cast<int>(mp3_bitrate_labels.size()),
            bitrate_index(draft.encoding.mp3_bitrate_kbps), static_cast<int>(wormedit::ui::metrics::control_default),
            nk_vec2(320, 300));
        draft.encoding.mp3_bitrate_kbps = index == 0 ? 0 : mp3_bitrates_kbps[static_cast<std::size_t>(index - 1)];
    } else {
        nk_label(context, "Lossless 32-bit float; loud mixes keep peaks above 0 dBFS.", NK_TEXT_LEFT);
    }
}

void chart_audio_dialog_t::render(nk_context* context, const wormedit::ui::compose_view_t& view,
                                  std::optional<chart_audio_export_action_t>& export_request) {
    // A request from another tab waits for the Compose chart it renders.
    if (open_requested && view.project_id.value != 0 && view.chart_id.value != 0) begin(view);
    if (!open) return;
    if (draft.project != view.project_id.value || draft.chart != view.chart_id.value || draft.revision != view.document_revision) {
        open = false;
        return;
    }
    const auto& codecs = view.chart_audio_codecs;
    const bool any_codec = std::ranges::any_of(export_audio_codecs, [&](const auto& entry) { return codecs.is_available(entry.codec); });
    if (chrome::dialog_begin(dialog, context, "Export chart audio", "Export chart audio",
        {.width = 600, .enter_confirms = false})) {
        nk_layout_row_dynamic(context, 36, 1);
        nk_label_wrap(context, "Renders the whole chart as autoplay, BGM and every note's keysound, from the start "
            "until the last sound ends. Export cuts are applied.");
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        nk_label(context, "Output filename (relative to the project folder)", NK_TEXT_LEFT);
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
        chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD, filename.data(), filename.size(), nk_filter_default);
        if (any_codec) render_encoding(context, codecs);
        else {
            nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
            nk_label(context, "This build has no audio encoder.", NK_TEXT_LEFT);
        }
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        chrome::checkbox_label(context, "Replace an existing file", &replace_existing);
        chrome::dialog_footer_begin(dialog, context, 2);
        (void)chrome::dialog_button(dialog, context, "Cancel", chrome::DialogButtonRole::secondary);
        (void)chrome::dialog_button(dialog, context, "Export", chrome::DialogButtonRole::primary,
                                    any_codec && filename[0] != '\0');
    }
    switch (chrome::dialog_end(dialog, context)) {
    case chrome::DialogResult::primary:
        draft.filename = filename.data();
        draft.replace_existing = replace_existing != 0;
        export_request = draft;
        open = false;
        break;
    case chrome::DialogResult::cancel:
    case chrome::DialogResult::secondary: open = false; break;
    default: break;
    }
}
}
