#include "sandbox/config.hpp"
#include "sandbox/landlock.hpp"
#include "sandbox/namespace.hpp"

#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// Runs inside the new terminal window.
//
//   start_sandbox (parent)            enter namespaces, fork, wait, pass on exit code
//    └─ child, PID 1 in the sandbox   build root + /proc, Landlock, become bash
//
// If any step fails, bash is not started: it never runs partially sandboxed.

namespace {

// Everything the child does. Only returns on failure (on success it becomes bash).
int run_child() {
    // Own filesystem view: kSandboxDir appears as /sandbox, the rest of the
    // host is gone. Leaves us in /sandbox.
    if (!build_root(kSandboxDir)) {
        std::fprintf(stderr, "start_sandbox: namespace setup failed, not starting the shell\n");
        return 1;
    }

    // Second layer, on the new paths.
    if (!apply_landlock(kSandboxMountPoint)) {
        std::fprintf(stderr, "start_sandbox: Landlock failed, not starting the shell\n");
        return 1;
    }

    std::printf("Done\n");
    std::fflush(stdout);   // flush before execl replaces this process

    // Become bash. The namespaces and Landlock stay in force across execl.
    execl("/bin/bash", "bash", static_cast<char*>(nullptr));

    // Only reached if execl failed.
    std::fprintf(stderr, "start_sandbox: execl /bin/bash: %s\n", std::strerror(errno));
    return 127;
}

} // namespace

int main(){

    std::printf("Starting Sandbox...");
    std::fflush(stdout);   // so the child doesn't inherit (and print) a copy of the buffer

    // Home is outside the sandbox, so point ~ and bash history at the sandbox directory.
    const std::string histfile = std::string(kSandboxMountPoint) + "/.bash_history";
    if (setenv("HOME", kSandboxMountPoint, 1) < 0 || setenv("HISTFILE", histfile.c_str(), 1) < 0) {
        std::fprintf(stderr, "\nstart_sandbox: setenv: %s\n", std::strerror(errno));
        return 1;
    }

    if (!enter_namespaces()) {
        std::fprintf(stderr, "start_sandbox: namespace setup failed, not starting the shell\n");
        return 1;
    }

    // The first child after enter_namespaces() is PID 1 in the new PID namespace.
    pid_t pid = fork();
    if (pid < 0) {
        std::fprintf(stderr, "\nstart_sandbox: fork: %s\n", std::strerror(errno));
        return 1;
    }
    if (pid == 0) {
        int code = run_child();
        std::fflush(nullptr);
        _exit(code);
    }

    // Parent: Ctrl+C and Ctrl+\ are for the shell, not for us.
    std::signal(SIGINT, SIG_IGN);
    std::signal(SIGQUIT, SIG_IGN);

    // Wait for the sandbox to finish. When PID 1 (bash) exits, the kernel
    // kills everything else left in the sandbox's PID namespace.
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            std::fprintf(stderr, "start_sandbox: waitpid: %s\n", std::strerror(errno));
            return 1;
        }
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return 1;
}
