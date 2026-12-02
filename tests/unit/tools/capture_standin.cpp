// SPDX-License-Identifier: GPL-3.0-or-later
// A stand-in for Dolphin in sl-capture's test (capture_test.cpp). It takes Dolphin's command line, prints a version
// for --version, and plays the file -e names as a script of MemoryWatcher fields and frame dumps, one command a line:
//     send [<location>=<hex>;...]  one field's datagram, as MemoryWatcher sends it (an empty one when bare)
//     fields <n>                   n empty fields
//     dump <n>                     writes Dump/Frames/framedump_<n>.png (its text "dump <n>")
//     quiet_ms <ms>                waits ms; a SIGINT before its end is an error
//     await_sigint                 waits up to 10 s for SIGINT; none is an error
//     hang                         waits until killed
//     read_pipe <ms>               waits ms, then appends what <user>/Pipes/pad holds and "--" to
//     <user>/standin_pipe.txt exit <status>                exits
// It writes its arguments to <user>/standin_args.txt, appends "run" to $SL_STANDIN_RUNS when set, opens
// <user>/Pipes/pad when it is there, as Dolphin's Pipes controller does, and on exit writes <user>/standin.txt:
// "sigint <count>" and its errors, a line each.
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

std::atomic<int> sigints{0};

extern "C" void on_sigint(int) { sigints.fetch_add(1); }

std::string user, errors;
int pipe_fd = -1;

// Appends what the pipe holds, and "--", to <user>/standin_pipe.txt.
void read_pipe() {
    std::string text;
    char buffer[4096];
    ssize_t got = 0;
    while (pipe_fd >= 0 && (got = read(pipe_fd, buffer, sizeof buffer)) > 0)
        text.append(buffer, static_cast<size_t>(got));
    std::ofstream out(user + "/standin_pipe.txt", std::ios::app);
    out << text << "--\n";
}

[[noreturn]] void finish(int status) {
    std::ofstream out(user + "/standin.txt", std::ios::trunc);
    out << "sigint " << sigints.load() << "\n" << errors;
    out.close();
    std::exit(status);
}

void send_field(int fd, const sockaddr_un& address, const std::string& body) {
    // MemoryWatcher's datagram: "<location>\n<hex>\n" for each changed value, and a NUL.
    std::string message;
    size_t start = 0;
    while (start < body.size()) {
        size_t end = body.find(';', start);
        if (end == std::string::npos)
            end = body.size();
        const std::string pair = body.substr(start, end - start);
        start = end + 1;
        const size_t equals = pair.rfind('=');
        if (equals == std::string::npos) {
            errors += "bad send '" + pair + "'\n";
            continue;
        }
        message += pair.substr(0, equals) + "\n" + pair.substr(equals + 1) + "\n";
    }
    if (sendto(fd, message.c_str(), message.size() + 1, 0, reinterpret_cast<const sockaddr*>(&address),
               sizeof address) < 0)
        errors += std::string("sendto: ") + std::strerror(errno) + "\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--version") == 0) {
        const char* version = std::getenv("SL_STANDIN_VERSION");
        std::printf("Dolphin stand-in %s\n", version ? version : "1");
        return 0;
    }
    std::string script_path, args;
    for (int i = 1; i < argc; ++i) {
        args += std::string(argv[i]) + "\n";
        if (std::strcmp(argv[i], "-u") == 0 && i + 1 < argc)
            user = argv[i + 1];
        if (std::strcmp(argv[i], "-e") == 0 && i + 1 < argc)
            script_path = argv[i + 1];
    }
    if (user.empty() || script_path.empty()) {
        std::fprintf(stderr, "stand-in: needs -u and -e\n");
        return 3;
    }
    std::signal(SIGINT, on_sigint);
    if (const char* runs = std::getenv("SL_STANDIN_RUNS")) {
        std::ofstream out(runs, std::ios::app);
        out << "run\n";
    }
    {
        std::ofstream out(user + "/standin_args.txt", std::ios::trunc);
        out << args;
    }

    if (std::filesystem::exists(user + "/Pipes/pad"))
        pipe_fd = open((user + "/Pipes/pad").c_str(), O_RDONLY | O_NONBLOCK);

    const int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const std::string socket_path = user + "/MemoryWatcher/MemoryWatcher";
    std::strncpy(address.sun_path, socket_path.c_str(), sizeof address.sun_path - 1);

    std::ifstream script(script_path);
    std::string line;
    while (std::getline(script, line)) {
        const size_t space = line.find(' ');
        const std::string command = line.substr(0, space);
        const std::string rest = space == std::string::npos ? std::string() : line.substr(space + 1);
        if (command.empty() || command[0] == '#') {
            continue;
        } else if (command == "send") {
            send_field(fd, address, rest);
        } else if (command == "fields") {
            for (int n = std::atoi(rest.c_str()); n > 0; --n)
                send_field(fd, address, "");
        } else if (command == "dump") {
            const std::string dir = user + "/Dump/Frames";
            std::filesystem::create_directories(dir);
            std::ofstream out(dir + "/framedump_" + rest + ".png", std::ios::trunc);
            out << "dump " << rest << "\n";
        } else if (command == "quiet_ms") {
            std::this_thread::sleep_for(std::chrono::milliseconds(std::atoi(rest.c_str())));
            if (sigints.load() != 0)
                errors += "SIGINT before '" + line + "'\n";
        } else if (command == "await_sigint") {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (sigints.load() == 0 && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            if (sigints.load() == 0)
                errors += "no SIGINT\n";
        } else if (command == "read_pipe") {
            std::this_thread::sleep_for(std::chrono::milliseconds(std::atoi(rest.c_str())));
            read_pipe();
        } else if (command == "hang") {
            for (;;)
                pause();
        } else if (command == "exit") {
            finish(std::atoi(rest.c_str()));
        } else {
            errors += "unknown command '" + line + "'\n";
        }
    }
    finish(0);
}
