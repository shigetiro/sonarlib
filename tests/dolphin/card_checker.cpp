// SPDX-License-Identifier: GPL-3.0-or-later
// The Dolphin checker: Dolphin's own card code, linked from a build of its tag 2609
// (tests/dolphin/CMakeLists.txt), run on the card images and save files sonarlib writes. It links nothing of
// sonarlib, and builds in C++23 as Dolphin does, without sonarlib's warnings.
//
//   card_checker check <image>                            Open's validity issues, then each slot's file name
//   card_checker make <image> <mbits> <gci | -slot>...    Create, the imports and removes in order, then Save
//   card_checker export <image> <folder>                  ExportFile of each slot, as GenerateFilename and ".gci"
//   card_checker convert <file> <gci | gcs | sav> <out>   ReadSavefile, then WriteSavefile
//
// Exits 0 when done, 1 when Dolphin's code finds an issue, refuses or fails, and 2 for a usage error.
#include "Core/HW/GCMemcard/GCMemcard.h"
#include "Core/HW/GCMemcard/GCMemcardUtils.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <variant>

namespace {

using Memcard::GCMemcard;
using Memcard::GCMemcardValidityIssues;

// GCMemcardValidityIssues in its order.
constexpr const char* issue_names[] = {"FAILED_TO_OPEN",       "IO_ERROR",
                                       "INVALID_CARD_SIZE",    "INVALID_CHECKSUM",
                                       "MISMATCHED_CARD_SIZE", "FREE_BLOCK_MISMATCH",
                                       "DIR_BAT_INCONSISTENT", "DATA_IN_UNUSED_AREA"};
static_assert(std::size(issue_names) == static_cast<size_t>(GCMemcardValidityIssues::COUNT));

// make's card: a fixed flash id, so a fixed serial, and a fixed format time, 2001-01-01 00:00 in the console's
// ticks at 40.5 MHz.
constexpr CardFlashId flash_id{};
constexpr u64 format_time = 31622400ull * 40500000ull;

int usage() {
    std::fputs("usage: card_checker check <image>\n"
               "       card_checker make <image> <mbits> <gci | -slot>...\n"
               "       card_checker export <image> <folder>\n"
               "       card_checker convert <file> <gci | gcs | sav> <out>\n",
               stderr);
    return 2;
}

int fail(const std::string& what, const char* reason) {
    std::fprintf(stderr, "card_checker: %s: %s\n", what.c_str(), reason);
    return 1;
}

// A whole decimal number up to max, or nothing.
std::optional<unsigned long> number(const char* text, unsigned long max) {
    char* end = nullptr;
    const unsigned long value = std::strtoul(text, &end, 10);
    if (end == text || *end != '\0' || text[0] == '-' || value > max)
        return std::nullopt;
    return value;
}

// The name Dolphin gives a slot's file when it writes it into a folder.
std::string file_name(const Memcard::DEntry& entry) { return Memcard::GenerateFilename(entry) + ".gci"; }

// Open, with each validity issue it found printed as "issue: <name>" when `report`.
std::optional<GCMemcard> open(const std::string& path, bool report, bool* issues) {
    auto [code, card] = GCMemcard::Open(path);
    *issues = false;
    for (size_t i = 0; i < std::size(issue_names); ++i) {
        if (code.Test(static_cast<GCMemcardValidityIssues>(i))) {
            *issues = true;
            if (report)
                std::printf("issue: %s\n", issue_names[i]);
        }
    }
    return std::move(card);
}

int check(const std::string& path) {
    bool issues = false;
    const std::optional<GCMemcard> card = open(path, true, &issues);
    if (!card)
        return fail(path, "Open refused it");
    for (u8 n = 0; n < card->GetNumFiles(); ++n) {
        const u8 slot = card->GetFileIndex(n);
        const std::optional<Memcard::DEntry> entry = card->GetDEntry(slot);
        if (!entry)
            return fail(path, "a slot's entry cannot be read");
        std::printf("slot %u: %s\n", static_cast<unsigned>(slot), file_name(*entry).c_str());
    }
    return issues ? 1 : 0;
}

const char* import_error(Memcard::GCMemcardImportFileRetVal result) {
    switch (result) {
    case Memcard::GCMemcardImportFileRetVal::NOMEMCARD: return "ImportFile: NOMEMCARD";
    case Memcard::GCMemcardImportFileRetVal::OUTOFDIRENTRIES: return "ImportFile: OUTOFDIRENTRIES";
    case Memcard::GCMemcardImportFileRetVal::OUTOFBLOCKS: return "ImportFile: OUTOFBLOCKS";
    case Memcard::GCMemcardImportFileRetVal::TITLEPRESENT: return "ImportFile: TITLEPRESENT";
    default: return "ImportFile failed";
    }
}

int make(const std::string& path, const char* mbits_text, char** steps, int step_count) {
    const std::optional<unsigned long> mbits = number(mbits_text, 128);
    if (!mbits)
        return usage();
    std::optional<GCMemcard> card =
        GCMemcard::Create(path, flash_id, static_cast<u16>(*mbits), false, 0, 0, format_time);
    if (!card)
        return fail(path, "Create failed");
    for (int i = 0; i < step_count; ++i) {
        const std::string step = steps[i];
        if (step[0] == '-') {
            const std::optional<unsigned long> slot = number(step.c_str() + 1, Memcard::DIRLEN - 1);
            if (!slot)
                return usage();
            if (card->RemoveFile(static_cast<u8>(*slot)) != Memcard::GCMemcardRemoveFileRetVal::SUCCESS)
                return fail(step, "RemoveFile failed");
            continue;
        }
        const auto read = Memcard::ReadSavefile(step);
        if (!std::holds_alternative<Memcard::Savefile>(read))
            return fail(step, "ReadSavefile failed");
        const Memcard::GCMemcardImportFileRetVal result = card->ImportFile(std::get<Memcard::Savefile>(read));
        if (result != Memcard::GCMemcardImportFileRetVal::SUCCESS)
            return fail(step, import_error(result));
    }
    if (!card->Save())
        return fail(path, "Save failed");
    return 0;
}

int export_files(const std::string& path, const std::string& folder) {
    bool issues = false;
    const std::optional<GCMemcard> card = open(path, false, &issues);
    if (!card)
        return fail(path, "Open refused it");
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error)
        return fail(folder, "the folder cannot be made");
    for (u8 n = 0; n < card->GetNumFiles(); ++n) {
        const u8 slot = card->GetFileIndex(n);
        const std::optional<Memcard::Savefile> file = card->ExportFile(slot);
        if (!file)
            return fail(path, "ExportFile failed");
        const std::string out = (std::filesystem::path(folder) / file_name(file->dir_entry)).string();
        if (!Memcard::WriteSavefile(out, *file, Memcard::SavefileFormat::GCI))
            return fail(out, "WriteSavefile failed");
        std::printf("slot %u: %s\n", static_cast<unsigned>(slot), out.c_str());
    }
    return 0;
}

int convert(const std::string& path, const std::string& format_name, const std::string& out) {
    Memcard::SavefileFormat format;
    if (format_name == "gci")
        format = Memcard::SavefileFormat::GCI;
    else if (format_name == "gcs")
        format = Memcard::SavefileFormat::GCS;
    else if (format_name == "sav")
        format = Memcard::SavefileFormat::SAV;
    else
        return usage();
    const auto read = Memcard::ReadSavefile(path);
    if (!std::holds_alternative<Memcard::Savefile>(read))
        return fail(path, "ReadSavefile failed");
    if (!Memcard::WriteSavefile(out, std::get<Memcard::Savefile>(read), format))
        return fail(out, "WriteSavefile failed");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3)
        return usage();
    const std::string command = argv[1];
    if (command == "check" && argc == 3)
        return check(argv[2]);
    if (command == "make" && argc >= 4)
        return make(argv[2], argv[3], argv + 4, argc - 4);
    if (command == "export" && argc == 4)
        return export_files(argv[2], argv[3]);
    if (command == "convert" && argc == 5)
        return convert(argv[2], argv[3], argv[4]);
    return usage();
}
