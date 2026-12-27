#include "sys/app/frame_motion_log.h"

#include <cstdio>
#include <cstdlib>
#include <memory>

namespace wormedit::sys {
namespace {

struct file_closer_t {
    void operator()(std::FILE* file) const noexcept { std::fclose(file); }
};

// Buffered by stdio, so a line costs a format and no write of its own.
auto motion_log_file() -> std::FILE* {
    static const std::unique_ptr<std::FILE, file_closer_t> file{[]() -> std::FILE* {
        const auto* path = std::getenv("WORMEDIT_FRAME_MOTION_LOG");
        if (!path || !*path) return nullptr;
        auto* output = std::fopen(path, "w");
        if (output)
            std::fputs("frame_start_ns,expected_presentation_ns,presented_ns,report_time_ns,"
                       "report_frame,rendered_frame,playhead_frame,playhead_row,scroll_pixels,drawn,presented\n", output);
        return output;
    }()};
    return file.get();
}

} // namespace

auto is_frame_motion_logged() -> bool { return motion_log_file() != nullptr; }

void log_frame_motion(const frame_motion_sample_t& sample) {
    auto* output = motion_log_file();
    if (!output) return;
    const auto wide = [](std::uint64_t value) { return static_cast<unsigned long long>(value); };
    std::fprintf(output, "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%.6f,%.6f,%d,%d\n", wide(sample.frame_start_ns),
                 wide(sample.expected_presentation_ns), wide(sample.presented_ns),
                 wide(sample.report.report_time_ns), wide(sample.report.unwrapped_frame),
                 wide(sample.report.rendered_frame), wide(sample.playhead_frame), sample.playhead_row,
                 sample.viewport_scroll_pixels, sample.drawn, sample.presented);
}

} // namespace wormedit::sys
