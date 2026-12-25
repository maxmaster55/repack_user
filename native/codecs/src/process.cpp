#include "process.h"

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>

extern char** environ;

namespace {

constexpr size_t PIPE_CHUNK = 1 << 20;

[[noreturn]] void fail(const std::string& what, int code) {
    throw Error(what + ": " + std::system_category().message(code));
}

struct Fd {
    int fd = -1;
    Fd() = default;
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    ~Fd() { reset(); }
    void reset() {
        if (fd >= 0) close(fd);
        fd = -1;
    }
};

// Close-on-exec matters: a child that inherited another child's pipe would keep it from ending.
struct Pipe {
    Fd read, write;
    Pipe() {
        int fds[2];
        if (pipe2(fds, O_CLOEXEC)) fail("pipe", errno);
        read.fd = fds[0];
        write.fd = fds[1];
    }
};

struct Child {
    pid_t pid = -1;
    ~Child() {
        if (pid > 0) {
            kill(pid, SIGKILL);
            wait();
        }
    }
    int wait() {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        pid = -1;
        return status;
    }
};

// Last lines of stderr, for the error message
class Log {
public:
    void add(const char* data, size_t size) {
        text_.append(data, size);
        for (size_t end; (end = text_.find_first_of("\r\n")) != std::string::npos; text_.erase(0, end + 1))
            if (end && !text_.starts_with("progress ")) kept_ += "\n  " + text_.substr(0, end);
        if (text_.size() > LIMIT) text_.erase(0, text_.size() - LIMIT);
        if (kept_.size() > LIMIT) kept_.erase(0, kept_.size() - LIMIT);
    }
    std::string text() const { return text_.empty() ? kept_ : kept_ + "\n  " + text_; }

private:
    static constexpr size_t LIMIT = 4096;
    std::string text_, kept_;
};

void spawn(const std::vector<std::string>& command, const char* dir, Child& child, int in, int out, int err) {
    std::vector<char*> argv;
    for (const std::string& arg : command) argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);

    // main() ignores SIGPIPE; the command should get the default
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    sigset_t defaults;
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    posix_spawnattr_setsigdefault(&attr, &defaults);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in, 0);
    posix_spawn_file_actions_adddup2(&actions, out, 1);
    posix_spawn_file_actions_adddup2(&actions, err, 2);
    if (dir) posix_spawn_file_actions_addchdir_np(&actions, dir);
    int code = posix_spawnp(&child.pid, argv[0], &actions, &attr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    if (code) {
        child.pid = -1;
        fail("cannot run " + command[0], code);
    }
}

// Without `out`, the command's stdout is treated like its stderr.
void run(const std::vector<std::string>& command, const char* dir, const Byte* data, size_t size, Writer* out,
         const std::atomic<bool>& cancel) {
    Pipe to, from, errors;
    Child child;
    spawn(command, dir, child, to.read.fd, out ? from.write.fd : errors.write.fd, errors.write.fd);
    to.read.reset();
    from.write.reset();
    errors.write.reset();
    fcntl(to.write.fd, F_SETFL, O_NONBLOCK);
    fcntl(to.write.fd, F_SETPIPE_SZ, PIPE_CHUNK);    // best effort, only for speed
    fcntl(from.read.fd, F_SETPIPE_SZ, PIPE_CHUNK);

    Buffer chunk(PIPE_CHUNK);
    Log log;
    if (size == 0) to.write.reset();
    // Read until both outputs close; poll() ignores the descriptors that are already closed (-1)
    while (from.read.fd >= 0 || errors.read.fd >= 0) {
        pollfd fds[3] = {{to.write.fd, POLLOUT, 0}, {from.read.fd, POLLIN, 0}, {errors.read.fd, POLLIN, 0}};
        if (poll(fds, 3, 500) < 0 && errno != EINTR) fail("poll", errno);
        if (cancel) throw Error("cancelled");
        if (fds[0].revents) {
            ssize_t n = write(to.write.fd, data, size);
            if (n > 0) data += n, size -= n;
            // A command may stop reading early; its exit code tells whether that is an error
            if (size == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) to.write.reset();
        }
        if (fds[1].revents) {
            ssize_t n = read(from.read.fd, chunk.data(), chunk.size());
            if (n > 0) out->write(chunk.data(), n);
            else if (n == 0 || errno != EINTR) from.read.reset();
        }
        if (fds[2].revents) {
            char text[4096];
            ssize_t n = read(errors.read.fd, text, sizeof text);
            if (n > 0) log.add(text, n);
            else if (n == 0 || errno != EINTR) errors.read.reset();
        }
    }
    int status = child.wait();
    if (WIFSIGNALED(status)) throw Error(command[0] + " was killed by signal " + std::to_string(WTERMSIG(status)) + log.text());
    if (WEXITSTATUS(status)) throw Error(command[0] + " failed with code " + std::to_string(WEXITSTATUS(status)) + log.text());
}

}  // namespace

void run_filter(const std::vector<std::string>& command, const Byte* data, size_t size, Writer& out,
                const std::atomic<bool>& cancel) {
    run(command, nullptr, data, size, &out, cancel);
}

void run_command(const std::vector<std::string>& command, const std::string& dir) {
    run(command, dir.c_str(), nullptr, 0, nullptr, false);
}
