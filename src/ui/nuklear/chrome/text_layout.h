#pragma once
#include "wormedit/nuklear_config.h"
#include <string>
#include <string_view>
#include <vector>

namespace wormedit::ui::chrome {
inline auto text_width(const nk_user_font* font, std::string_view text) -> float {
    return font->width(font->userdata, font->height, text.data(), static_cast<int>(text.size()));
}

enum class text_wrap_policy_t { dialog_words, tooltip_lines };
[[nodiscard]] auto wrap_text(const nk_user_font* font, std::string_view text, float width,
                             text_wrap_policy_t policy = text_wrap_policy_t::dialog_words)
    -> std::vector<std::string>;
} // namespace wormedit::ui::chrome
