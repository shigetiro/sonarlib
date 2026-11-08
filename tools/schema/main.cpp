// sl-schema: a schema, the console layout of a game's structures, into C converters to and from the port's own
// structures (porting-model.md, Data). cmake/SonarTools.cmake's sonar_add_schema runs it in a port's build.
#include "schema.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

void usage() {
    std::fputs("usage: sl-schema SCHEMA -o SOURCE -H HEADER --prefix PREFIX [--include HEADER]...\n"
               "\n"
               "Writes C converters for each structure in SCHEMA: PREFIX_<Name>_from_console,\n"
               "PREFIX_<Name>_to_console and PREFIX_<Name>_update_console in SOURCE, declared in HEADER, which\n"
               "includes each --include header for the port's structures. SOURCE includes HEADER by its file name.\n"
               "Exits 1 with the line of the first error in SCHEMA, writing nothing.\n",
               stderr);
}

bool read_text(const char* path, std::string& out) {
    std::FILE* file = std::fopen(path, "rb");
    if (!file)
        return false;
    char buffer[4096];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof buffer, file)) > 0)
        out.append(buffer, got);
    const bool ok = std::ferror(file) == 0;
    std::fclose(file);
    return ok;
}

bool write_text(const char* path, const std::string& text) {
    std::FILE* file = std::fopen(path, "wb");
    if (!file)
        return false;
    bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    ok = std::fclose(file) == 0 && ok;
    return ok;
}

// A path's last component.
std::string file_name(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

} // namespace

int main(int argc, char** argv) {
    const char* input = nullptr;
    const char* source = nullptr;
    const char* header = nullptr;
    std::string prefix;
    std::vector<std::string> includes;
    for (int i = 1; i < argc; ++i) {
        const bool value = i + 1 < argc;
        if (std::strcmp(argv[i], "-o") == 0 && value)
            source = argv[++i];
        else if (std::strcmp(argv[i], "-H") == 0 && value)
            header = argv[++i];
        else if (std::strcmp(argv[i], "--prefix") == 0 && value)
            prefix = argv[++i];
        else if (std::strcmp(argv[i], "--include") == 0 && value)
            includes.emplace_back(argv[++i]);
        else if (argv[i][0] != '-' && !input)
            input = argv[i];
        else {
            usage();
            return 2;
        }
    }
    if (!input || !source || !header || !sonar::schema::valid_identifier(prefix)) {
        usage();
        return 2;
    }

    std::string text;
    if (!read_text(input, text)) {
        std::fprintf(stderr, "sl-schema: cannot read %s\n", input);
        return 2;
    }
    sonar::schema::Schema schema;
    sonar::schema::Error error;
    if (!sonar::schema::parse(text, schema, error)) {
        std::fprintf(stderr, "%s:%d: %s\n", input, error.line, error.message.c_str());
        return 1;
    }
    const sonar::schema::Output output = sonar::schema::generate(schema, prefix, file_name(header), includes);
    if (!write_text(header, output.header) || !write_text(source, output.source)) {
        std::fprintf(stderr, "sl-schema: cannot write %s or %s\n", header, source);
        return 2;
    }
    return 0;
}
