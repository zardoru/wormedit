#pragma once

#include <wormedit/nuklear_config.h>
#include <filesystem>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <unordered_map>
#include <vector>

namespace wormedit::ui::nuklear {
// Stable handle: queued text commands and the notification context survive atlas rebakes.
class editor_font_t {
  public:
    static constexpr std::size_t glyph_limit = 4096;
    void initialize(nk_context* context, const std::filesystem::path& directory);
    // Bakes characters the frame's queued Nuklear text needs, before that text is submitted.
    void refresh(nk_context* context, nk_context* overlay = nullptr);
    // Bakes characters that were drawn as a box. Canvas text asks for its glyphs while the frame is
    // still being built and keeps the atlas texture, so call this only once the frame is submitted.
    void adopt_drawn(nk_context* context);
    // Pixels per logical point. Metrics stay in points; only the atlas raster density changes, at
    // the next refresh() or adopt_drawn().
    [[nodiscard]] auto set_raster_scale(float scale) -> bool;
    void reset();
    void observe(std::string_view text);
    [[nodiscard]] auto handle() const -> const nk_user_font* { return &handle_; }
    [[nodiscard]] auto display_handle() const -> const nk_user_font* { return &display_handle_; }
    // Latin-only title face at metrics::font_title, baked separately so it stays sharp.
    [[nodiscard]] auto title_handle() const -> const nk_user_font* { return &title_handle_; }
    // The body font at metrics::font_small. Latin has its own raster; the rest shrinks the body's.
    [[nodiscard]] auto small_handle() const -> const nk_user_font* { return &small_handle_; }
    [[nodiscard]] auto glyph(nk_rune codepoint) const -> const nk_font_glyph*;
    [[nodiscard]] auto glyph_count() const -> std::size_t { return codepoints_.size(); }
    [[nodiscard]] auto supported(nk_rune codepoint) const -> bool;
    [[nodiscard]] auto limited() const -> bool { return limited_; }
    // Bounds-checked OpenType format-12 cmap discovery, shared with asset regressions.
    static auto coverage(std::span<const unsigned char> bytes)
        -> std::vector<std::pair<nk_rune, nk_rune>>;

  private:
    struct sized_glyph_t {
        const nk_font_glyph* baked;
        float scale; // atlas pixels to points
    };
    [[nodiscard]] auto sized_glyph(nk_rune rune, float height) const -> sized_glyph_t;
    static auto width(nk_handle self, float height, const char* text, int length) -> float;
    static void query(nk_handle self, float height, nk_user_font_glyph* glyph,
                      nk_rune codepoint, nk_rune next);
    void discover(nk_context* context);
    void observe(nk_rune rune);
    void rebuild(nk_context* context);
    void warn(const char* reason);
    nk_user_font handle_{};
    nk_user_font display_handle_{};
    nk_user_font small_handle_{};
    nk_user_font title_handle_{};
    nk_font* baked_{};
    nk_font* small_{};
    std::filesystem::path directory_;
    std::vector<unsigned char> fallback_data_;
    std::vector<std::pair<nk_rune, nk_rune>> coverage_;
    std::set<nk_rune> codepoints_;
    std::set<nk_rune> missing_; // asked for by query() since the last adopt_drawn()
    std::vector<nk_rune> ranges_;
    std::unordered_map<nk_rune, const nk_font_glyph*> glyphs_;
    bool dirty_{};
    bool warned_{};
    bool limited_{};
    float raster_scale_{1}, requested_raster_scale_{1};
};
}
