#include "sandbox/config.hpp"

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

// Directory containing the running executable, read from /proc/self/exe.
// Returns "" on failure.
std::string self_dir() {
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n < 0) {
        std::fprintf(stderr, "sandbox: readlink /proc/self/exe: %s\n", std::strerror(errno));
        return "";
    }
    buf[n] = '\0';
    std::string path(buf);
    return path.substr(0, path.rfind('/'));
}

} // namespace

bool start_terminal(){

    const char* dir = kSandboxDir;

    // Create the directory. EEXIST is fine: it was already there.
    if (mkdir(dir, 0755) < 0 && errno != EEXIST) {
        std::fprintf(stderr, "sandbox: mkdir %s: %s\n", dir, std::strerror(errno));
        return false;
    }

    // If something exists at that path, make sure it's a directory.
    struct stat st;
    if (stat(dir, &st) < 0 || !S_ISDIR(st.st_mode)) {
        std::fprintf(stderr, "sandbox: %s is not a directory\n", dir);
        return false;
    }

    // `start_sandbox` is built next to this executable.
    std::string exe_dir = self_dir();
    if (exe_dir.empty()) {
        return false;
    }
    std::string start_sandbox = exe_dir + "/start_sandbox";
    if (access(start_sandbox.c_str(), X_OK) < 0) {
        std::fprintf(stderr, "sandbox: %s: %s\n", start_sandbox.c_str(), std::strerror(errno));
        return false;
    }

    // Same WSL distro as this process, so the new window sees the same files.
    const char* distro = std::getenv("WSL_DISTRO_NAME");
    if (distro == nullptr) {
        std::fprintf(stderr, "sandbox: WSL_DISTRO_NAME is not set (not running under WSL?)\n");
        return false;
    }

    // Open a new Windows Terminal window running:
    //   wsl.exe -d <distro> --cd <dir> -e <start_sandbox>
    pid_t pid = fork();
    if (pid < 0) {
        std::fprintf(stderr, "sandbox: fork: %s\n", std::strerror(errno));
        return false;
    }
    if (pid == 0) {
        execlp("wt.exe", "wt.exe", "-w", "new",
               "wsl.exe", "-d", distro, "--cd", dir, "-e", start_sandbox.c_str(),
               static_cast<char*>(nullptr));
        std::fprintf(stderr, "sandbox: execlp wt.exe: %s\n", std::strerror(errno));
        _exit(127);
    }

    // wt.exe hands the window off to Windows Terminal and exits right away.
    int status;
    if (waitpid(pid, &status, 0) < 0) {
        std::fprintf(stderr, "sandbox: waitpid wt.exe: %s\n", std::strerror(errno));
        return false;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        std::fprintf(stderr, "sandbox: wt.exe failed (status %d)\n", status);
        return false;
    }

    return true;
}
