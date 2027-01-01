#include "../support/temporary_directory.h"
#include "sys/project/project_open.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

namespace {
struct import_notice_case_t {
    const char* file;
    const char* text;
    const char* notice;
};

void check_unresolved_note(const wormedit::song_document_t& song) {
    REQUIRE(song.charts.size() == 1);
    const auto& measures = song.charts.front().measures;
    REQUIRE(measures.size() == 2);
    const auto& notes = measures[1].notes;
    REQUIRE(notes.size() == 2);
    CHECK(notes[1].provenance.source_spelling == "1[7]");
    CHECK_FALSE(notes[1].sound.has_value());
}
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

TEST_CASE("Opening SM reports the location of an out-of-range keysound",
          "[integration][sys][project-open]") {
    const auto path = std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "stepmania/keysounds.sm";
    const auto opened = wormedit::sys::open_project_file(path);
    INFO(opened.error);
    REQUIRE(opened.document);
    REQUIRE(opened.warnings.size() == 1);
    CHECK(opened.warnings.front() ==
          "Keysound index 7 in measure 2 row 2 is outside #KEYSOUNDS; the note keeps no sound");

    check_unresolved_note(*opened.document);
}

TEST_CASE("Opening SSC groups out-of-range keysound notices",
          "[integration][sys][project-open]") {
    const auto directory = wormedit::test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto path = directory->path() / "keysounds.ssc";
    std::ofstream(path, std::ios::binary) <<
        "#VERSION:0.83;\n#BPMS:0=120;\n#KEYSOUNDS:kick.wav;\n"
        "#NOTEDATA:;\n#STEPSTYPE:dance-single;\n#DIFFICULTY:Hard;\n#METER:5;\n"
        "#NOTES:\n1[7]000\n01[7]00\n001[8]0\n0001[0]\n;\n";
    const auto opened = wormedit::sys::open_project_file(path);
    INFO(opened.error);
    REQUIRE(opened.document);
    REQUIRE(opened.warnings.size() == 1);
    CHECK(opened.warnings.front() ==
          "Keysound index 7 in measure 1 row 1 is outside #KEYSOUNDS; the note keeps no sound. "
          "Total out-of-range keysound indices: 3");
}
