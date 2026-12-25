#include "../support/temporary_directory.h"
#include "sys/project/project_open.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <fstream>
#include <string>

namespace {
struct import_notice_case_t {
    const char* file;
    const char* text;
    const char* notice;
};
} // namespace

TEST_CASE("Opening a chart says what the import added or left out", "[integration][sys][project-open]") {
    const auto item = GENERATE(
        import_notice_case_t{"open.bme", "#PLAYER 1\n#WAV01 a.wav\n#RANDOM 2\n#IF 1\n#00111:01\n#ENDIF\n",
            "Added 1 missing #ENDRANDOM where LR2 and beatoraja end those blocks."},
        import_notice_case_t{"lights.sm", "#BPMS:0=120;\n#NOTES:\nlights-cabinet:\n:\nEasy:\n1:\n0:\n000000\n;\n"
            "#NOTES:\ndance-single:\n:\nHard:\n5:\n0:\n1000\n;\n",
            "Left out 1 lights-cabinet chart: Wormedit has no lanes for this type."});
    const auto directory = wormedit::test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto path = directory->path() / item.file;
    std::ofstream(path, std::ios::binary) << item.text;
    const auto opened = wormedit::sys::open_project_file(path, {}, {}, nullptr, "bme-7k-outside-scratch");
    INFO(opened.error);
    REQUIRE(opened.document);
    CHECK(std::ranges::find(opened.warnings, std::string{item.notice}) != opened.warnings.end());
}
