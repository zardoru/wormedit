#pragma once
#include <wormedit/audio/preview_bridge.h>
#include <cstdint>
#include <span>
#include <variant>
#include <vector>
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include <wormedit/audio/preview_session.h>
#include <wormedit/audio/source_registry.h>
#endif
namespace wormedit::audio { class preview_session_t; class decoded_source_registry_t; }
namespace wormedit::sys {

struct metronome_settings_t {
    bool enabled{}, available{};
    std::uint8_t volume{100}, count_in{};
    std::uint8_t accent_volume{100};
    auto operator==(const metronome_settings_t&) const -> bool = default;
};

class metronome_t {
  public:
    [[nodiscard]] auto bindings() const -> std::span<const audio::preview_metronome_source_binding_t> {
        return source_bindings_;
    }
    [[nodiscard]] auto count_in_measures() const noexcept -> std::uint8_t { return count_in_; }
    [[nodiscard]] auto settings() const -> metronome_settings_t {
        const auto live = monitoring();
        return {.enabled = live.enabled, .available = available_, .volume = live.volume,
                .count_in = count_in_, .accent_volume = live.accent_volume};
    }
    void set_available(bool available) noexcept { available_ = available; }

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    void register_into(audio::decoded_source_registry_t&, std::uint64_t generation);
    void attach_session(audio::preview_session_t& target, bool output_available) {
        const auto previous = monitoring();
        target.set_metronome_enabled(previous.enabled);
        static_cast<void>(target.set_metronome_volume(previous.volume));
        static_cast<void>(target.set_metronome_accent_volume(previous.accent_volume));
        monitoring_ = &target;
        set_available(output_available && !bindings().empty());
    }
#endif

    [[nodiscard]] auto set_enabled(bool enabled) -> bool {
        if (!available_) return false;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
        if (const auto target = session()) {
            target->set_metronome_enabled(enabled);
            return true;
        }
#endif
        std::get<monitoring_t>(monitoring_).enabled = enabled;
        return true;
    }
    [[nodiscard]] auto set_volume(std::uint8_t volume) -> bool {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
        if (const auto target = session())
            return target->set_metronome_volume(volume);
#endif
        if (volume > 100) return false;
        std::get<monitoring_t>(monitoring_).volume = volume;
        return true;
    }
    [[nodiscard]] auto set_count_in(std::uint8_t measures) -> bool {
        if (measures > maximum_count_in_measures) return false;
        count_in_ = measures;
        return true;
    }
    [[nodiscard]] auto set_accent_volume(std::uint8_t volume) -> bool {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
        if (const auto target = session())
            return target->set_metronome_accent_volume(volume);
#endif
        if (volume > 100) return false;
        std::get<monitoring_t>(monitoring_).accent_volume = volume;
        return true;
    }

  private:
    struct monitoring_t {
        bool enabled{};
        std::uint8_t volume{100};
        std::uint8_t accent_volume{100};
    };

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    [[nodiscard]] auto session() const -> audio::preview_session_t* {
        const auto target = std::get_if<audio::preview_session_t*>(&monitoring_);
        return target ? *target : nullptr;
    }
#endif
    [[nodiscard]] auto monitoring() const -> monitoring_t {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
        if (const auto target = session())
            return {target->is_metronome_enabled(), target->metronome_volume(),
                    target->metronome_accent_volume()};
#endif
        return std::get<monitoring_t>(monitoring_);
    }

    // Before an output is attached, this owns the requested monitoring values.
    // Once attached, settings read the values used by the mixer directly.
    std::variant<monitoring_t, audio::preview_session_t*> monitoring_{monitoring_t{}};
    std::vector<audio::preview_metronome_source_binding_t> source_bindings_;
    bool available_{};
    std::uint8_t count_in_{};
};

} // namespace wormedit::sys
