#pragma once

#include "ui/nuklear/chrome/chrome.h"

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <string_view>

// The small fields the slicer's settings are made of.
namespace wormedit::ui {

template <std::size_t Capacity>
void edit_setting_text(nk_context* context, std::string& value, nk_plugin_filter filter) {
    std::array<char, Capacity> buffer{};
    const auto shown = std::string_view{value}.substr(0, Capacity - 1);
    std::ranges::copy(shown, buffer.begin());
    nk_edit_string_zero_terminated(context, NK_EDIT_FIELD, buffer.data(), static_cast<int>(buffer.size()), filter);
    if (std::string_view{buffer.data()} != shown) value = buffer.data();
}

inline void render_setting_checkbox(nk_context* context, const char* label, const char* tooltip, bool& value,
                                    bool enabled = true) {
    const chrome::Checkbox box{.label = label, .state = value && enabled ? chrome::CheckState::on : chrome::CheckState::off,
                               .tooltip = tooltip, .enabled = enabled};
    if (box.render(context)) value = !value;
}

template <class Value>
struct setting_choice_t {
    const char* label;
    Value value;
};

// A label and a list, in two cells of the row.
template <class Value>
void render_setting_choice(nk_context* context, const char* label, const char* tooltip,
                           std::span<const setting_choice_t<Value>> choices, Value& value) {
    nk_label(context, label, NK_TEXT_LEFT);
    const auto cell = nk_widget_bounds(context);
    const auto current = std::ranges::find(choices, value, &setting_choice_t<Value>::value);
    const auto selected = current == choices.end() ? 0 : static_cast<int>(current - choices.begin());
    const auto chosen = chrome::safe_combo(context, choices, selected, 24, nk_vec2(cell.w, 260.0f),
                                           &setting_choice_t<Value>::label);
    if (chosen != selected) value = choices[static_cast<std::size_t>(chosen)].value;
    if (nuklear::tooltip::hovered(context, cell)) nuklear::tooltip::text(context, tooltip);
}

} // namespace wormedit::ui
