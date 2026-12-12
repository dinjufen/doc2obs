#pragma once
#include "wire.hpp"
#include <cerrno>
#include <csignal>
#include <filesystem>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include <uuid/uuid.h>

extern char **environ;
namespace fs = std::filesystem;
inline void check(bool ok, const char *reason)
{
    if (!ok)
        throw std::runtime_error(reason);
}
struct Descriptor
{
    int fd = -1;
    Descriptor() = default;
    explicit Descriptor(int value) : fd(value) {}
    Descriptor(const Descriptor &) = delete;
    ~Descriptor() { if (fd >= 0) close(fd); }
};
struct Child
{
    Descriptor channel;
    pid_t pid = -1;
    ~Child()
    {
        if (pid > 0)
        {
            kill(-pid, SIGKILL);
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        }
    }
    void start(const fs::path &exe, std::vector<std::string> args, const fs::path &log)
    {
        int pair[2];
        check(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "socketpair");
        channel.fd = pair[0];
        Descriptor child(pair[1]);
        int enabled = 1;
        check(setsockopt(channel.fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof enabled) == 0, "socket options");
        timeval timeout{1, 0};
        check(setsockopt(channel.fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout) == 0, "send timeout");
        args.insert(args.begin(), exe.string());
        std::vector<char *> argv;
        for (auto &arg : args)
            argv.push_back(arg.data());
        argv.push_back(nullptr);
        posix_spawn_file_actions_t actions;
        posix_spawnattr_t attr;
        check(posix_spawn_file_actions_init(&actions) == 0, "spawn actions");
        int err = posix_spawnattr_init(&attr);
        if (!err)
        {
            err = posix_spawn_file_actions_adddup2(&actions, child.fd, STDIN_FILENO) ||
                  posix_spawn_file_actions_adddup2(&actions, child.fd, STDOUT_FILENO) ||
                  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, log.c_str(), O_WRONLY|O_CREAT|O_APPEND, 0600) ||
                  posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETPGROUP) ||
                  posix_spawnattr_setpgroup(&attr, 0);
            if (!err)
                err = posix_spawn(&pid, exe.c_str(), &actions, &attr, argv.data(), environ);
            posix_spawnattr_destroy(&attr);
        }
        posix_spawn_file_actions_destroy(&actions);
        if (err)
        {
            pid = -1;
            throw std::runtime_error("Cannot launch " + exe.string() + ": " + strerror(err));
        }
    }
};
