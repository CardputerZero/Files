#include "models/command.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace files::internal {
namespace {

struct CommandFds {
    int output[2] = {-1, -1};
    ~CommandFds()
    {
        for (int fd : {output[0], output[1]}) {
            if (fd >= 0) {
                close(fd);
            }
        }
    }
};

CommandResult runCommandImpl(const std::vector<std::string>& arguments, const CommandOutput& onOutput,
                             std::chrono::milliseconds timeout)
{
    if (arguments.empty()) {
        return {-1, "Invalid command arguments"};
    }
    CommandFds fds;
#if defined(__linux__)
    const int pipeResult = pipe2(fds.output, O_CLOEXEC);
#else
    const int pipeResult = pipe(fds.output);
#endif
    if (pipeResult < 0 || fcntl(fds.output[0], F_SETFL, O_NONBLOCK) < 0) {
        return {-1, std::strerror(errno)};
    }

    posix_spawn_file_actions_t actions;
    int error = posix_spawn_file_actions_init(&actions);
    if (error) {
        return {-1, std::strerror(error)};
    }
    if (!error) {
        error = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    }
    if (!error) {
        error = posix_spawn_file_actions_adddup2(&actions, fds.output[1], STDERR_FILENO);
    }
    if (!error) {
        error = posix_spawn_file_actions_adddup2(&actions, fds.output[1], STDOUT_FILENO);
    }
    for (int fd : {fds.output[0], fds.output[1]}) {
        if (fd >= 0 && !error) {
            error = posix_spawn_file_actions_addclose(&actions, fd);
        }
    }

    std::vector<char*> argv;
    for (const auto& argument : arguments) {
        argv.push_back(const_cast<char*>(argument.c_str()));
    }
    argv.push_back(nullptr);
    char locale[] = "LC_ALL=C";
    std::vector<char*> env{locale};
    for (char** entry = environ; *entry; ++entry) {
        if (std::strncmp(*entry, "LC_ALL=", 7) != 0) {
            env.push_back(*entry);
        }
    }
    env.push_back(nullptr);

    using Clock         = std::chrono::steady_clock;
    const bool timed    = timeout.count() > 0;
    const auto deadline = Clock::now() + timeout;
    posix_spawnattr_t attributes;
    bool attributesInitialized = false;
    if (!error && timed) {
        error                 = posix_spawnattr_init(&attributes);
        attributesInitialized = error == 0;
        if (!error) {
            error = posix_spawnattr_setpgroup(&attributes, 0);
        }
        if (!error) {
            error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
        }
    }
    pid_t child = -1;
    if (!error) {
        error = posix_spawn(&child, argv.front(), &actions, timed ? &attributes : nullptr, argv.data(), env.data());
    }
    if (attributesInitialized) {
        posix_spawnattr_destroy(&attributes);
    }
    posix_spawn_file_actions_destroy(&actions);
    if (error) {
        return {-1, std::strerror(error)};
    }

    close(fds.output[1]);
    fds.output[1] = -1;

    constexpr size_t outputLimit = 128 * 1024;
    constexpr auto drainLimit    = std::chrono::milliseconds(150);
    constexpr auto termGrace     = std::chrono::seconds(2);
    CommandResult result;
    char buffer[4096];
    bool eof      = false;
    int readError = 0;
    int status    = 0;
    pid_t waited  = 0;
    Clock::time_point drainUntil;
    Clock::time_point killAt;
    while (!eof || waited == 0) {
        const auto now = Clock::now();
        if (waited == 0) {
            const bool killNow  = result.timedOut && now >= killAt;
            const bool sendTerm = timed && !result.timedOut && now >= deadline;
            if (killNow) {
                kill(-child, SIGKILL);
            }
            const int flags = (killNow || (eof && !timed)) ? 0 : WNOHANG;
            do {
                waited = waitpid(child, &status, flags);
            } while (waited < 0 && errno == EINTR);
            if (waited < 0) {
                result.output += "\n" + std::string(std::strerror(errno));
                return result;
            }
            if (waited == child) {
                drainUntil = Clock::now() + drainLimit;
                if (result.timedOut) {
                    kill(-child, SIGKILL);
                }
            } else if (sendTerm) {
                kill(-child, SIGTERM);
                result.timedOut = true;
                killAt          = now + termGrace;
            }
        }
        if (waited == child && (eof || Clock::now() >= drainUntil)) {
            break;
        }
        pollfd output{fds.output[0], POLLIN, 0};
        const int ready = poll(&output, eof ? 0 : 1, 25);
        if (ready < 0 && errno != EINTR) {
            readError = errno;
            eof       = true;
        }
        if (ready <= 0) {
            continue;
        }
        const ssize_t count = read(fds.output[0], buffer, sizeof(buffer));
        if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            continue;
        }
        if (count <= 0) {
            readError = count < 0 ? errno : 0;
            eof       = true;
            continue;
        }
        std::string chunk(buffer, static_cast<size_t>(count));
        if (onOutput) {
            onOutput(chunk);
        }
        result.output += chunk;
        if (result.output.size() > outputLimit) {
            result.output.erase(0, result.output.size() - outputLimit);
            result.outputTruncated = true;
        }
    }
    if (readError) {
        result.output += "\n" + std::string(std::strerror(readError));
    }
    if (result.timedOut) {
        result.exitCode = 124;
    } else if (WIFEXITED(status) && !readError) {
        result.exitCode = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result.exitCode = 128 + WTERMSIG(status);
    }
    return result;
}

}  // namespace

CommandResult runCommand(const std::vector<std::string>& arguments, const CommandOutput& onOutput)
{
    return runCommandImpl(arguments, onOutput, {});
}

CommandResult runTimedCommand(const std::vector<std::string>& arguments, std::chrono::milliseconds timeout,
                              const CommandOutput& onOutput)
{
    if (timeout.count() <= 0) {
        return {-1, "Command timeout must be positive"};
    }
    return runCommandImpl(arguments, onOutput, timeout);
}

}  // namespace files::internal
