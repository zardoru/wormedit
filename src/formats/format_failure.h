#pragma once

#include <utility>

namespace wormedit::format_detail {

// The one exception a codec throws to abandon a parse or write. It carries the error diagnostic
// the codec boundary appends to its outcome; it never escapes a public codec function.
template <class Diagnostic> struct format_failure_t {
    Diagnostic diagnostic;
};

template <class Diagnostic> [[noreturn]] void throw_format_failure(Diagnostic diagnostic) {
    throw format_failure_t<Diagnostic>{std::move(diagnostic)};
}

} // namespace wormedit::format_detail
