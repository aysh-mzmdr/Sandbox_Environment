#include "sandbox/landlock.hpp"

#include <fcntl.h>
#include <linux/landlock.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

// glibc has no wrappers for the Landlock syscalls, so they are called
// through syscall() directly.

namespace {

// Closes the file descriptor when it goes out of scope.
class UniqueFd {
public:
    explicit UniqueFd(int fd) : fd_(fd) {}
    ~UniqueFd() { if (fd_ >= 0) ::close(fd_); }
    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;
    int get() const { return fd_; }
private:
    int fd_;
};

int landlock_create_ruleset(const landlock_ruleset_attr* attr, size_t size, uint32_t flags) {
    return static_cast<int>(syscall(SYS_landlock_create_ruleset, attr, size, flags));
}

int landlock_add_rule(int ruleset_fd, landlock_rule_type type, const void* attr, uint32_t flags) {
    return static_cast<int>(syscall(SYS_landlock_add_rule, ruleset_fd, type, attr, flags));
}

int landlock_restrict_self(int ruleset_fd, uint32_t flags) {
    return static_cast<int>(syscall(SYS_landlock_restrict_self, ruleset_fd, flags));
}

// Every filesystem right this kernel's Landlock ABI version knows about.
// All of them are "handled", meaning denied unless a rule allows them.
uint64_t handled_fs_rights(int abi) {
    uint64_t rights = (LANDLOCK_ACCESS_FS_MAKE_SYM << 1) - 1;  // ABI 1: EXECUTE .. MAKE_SYM
    if (abi >= 2) rights |= LANDLOCK_ACCESS_FS_REFER;
    if (abi >= 3) rights |= LANDLOCK_ACCESS_FS_TRUNCATE;
    if (abi >= 5) rights |= LANDLOCK_ACCESS_FS_IOCTL_DEV;
    return rights;
}

// Allows `rights` on `path` and everything beneath it.
// A missing path is skipped (e.g. /lib64 on some systems); any other error fails.
bool allow_path(int ruleset_fd, const char* path, uint64_t rights) {
    UniqueFd fd(::open(path, O_PATH | O_CLOEXEC));
    if (fd.get() < 0) {
        if (errno == ENOENT) {
            return true;
        }
        std::fprintf(stderr, "landlock: open %s: %s\n", path, std::strerror(errno));
        return false;
    }

    landlock_path_beneath_attr rule{};
    rule.allowed_access = rights;
    rule.parent_fd = fd.get();
    if (landlock_add_rule(ruleset_fd, LANDLOCK_RULE_PATH_BENEATH, &rule, 0) < 0) {
        std::fprintf(stderr, "landlock: add rule for %s: %s\n", path, std::strerror(errno));
        return false;
    }
    return true;
}

} // namespace

bool apply_landlock(const char* dir){

    // Ask the kernel which Landlock ABI version it supports.
    int abi = landlock_create_ruleset(nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION);
    if (abi < 1) {
        std::fprintf(stderr, "landlock: not available in this kernel: %s\n", std::strerror(errno));
        return false;
    }

    const uint64_t handled = handled_fs_rights(abi);

    landlock_ruleset_attr ruleset_attr{};
    ruleset_attr.handled_access_fs = handled;
    UniqueFd ruleset(landlock_create_ruleset(&ruleset_attr, sizeof(ruleset_attr), 0));
    if (ruleset.get() < 0) {
        std::fprintf(stderr, "landlock: create ruleset: %s\n", std::strerror(errno));
        return false;
    }

    // Rights that apply to files (as opposed to directories).
    const uint64_t read_exec = handled & (LANDLOCK_ACCESS_FS_EXECUTE |
                                          LANDLOCK_ACCESS_FS_READ_FILE |
                                          LANDLOCK_ACCESS_FS_READ_DIR);
    const uint64_t read_only = handled & (LANDLOCK_ACCESS_FS_READ_FILE |
                                          LANDLOCK_ACCESS_FS_READ_DIR);
    const uint64_t read_write_dev = handled & (LANDLOCK_ACCESS_FS_READ_FILE |
                                               LANDLOCK_ACCESS_FS_WRITE_FILE |
                                               LANDLOCK_ACCESS_FS_TRUNCATE |
                                               LANDLOCK_ACCESS_FS_IOCTL_DEV);

    const uint64_t list_dir = handled & LANDLOCK_ACCESS_FS_READ_DIR;

    struct Rule { const char* path; uint64_t rights; };
    const Rule rules[] = {
        {"/",         list_dir},        // `ls` anywhere: only safe after pivot_root, see header
        {dir,         handled},         // the sandbox directory: everything
        {"/usr",      read_exec},       // programs and libraries
        {"/bin",      read_exec},
        {"/lib",      read_exec},
        {"/lib64",    read_exec},       // the dynamic loader
        {"/etc",      read_only},       // bash startup files, locale, user names
        {"/proc",     read_only},       // the sandbox's own /proc: ps, top, /dev/fd
        {"/dev/null", read_write_dev},  // `cmd > /dev/null`
        {"/dev/tty",  read_write_dev},  // programs that talk to the terminal directly (less, vim)
    };
    for (const Rule& r : rules) {
        if (!allow_path(ruleset.get(), r.path, r.rights)) {
            return false;
        }
    }

    // The terminal we were started on (e.g. /dev/pts/6) is not inside the
    // sandbox's filesystem, so reopening it through /dev/stdout or /dev/fd/N
    // would be denied. Rules belong to the file itself, so opening it through
    // /proc/self/fd/N covers every path that leads to it. Only terminals:
    // an inherited pipe needs no rule, and an inherited regular file should
    // stay usable through its open descriptor only.
    for (int fd = 0; fd <= 2; ++fd) {
        if (isatty(fd)) {
            const std::string path = "/proc/self/fd/" + std::to_string(fd);
            if (!allow_path(ruleset.get(), path.c_str(), read_write_dev)) {
                return false;
            }
        }
    }

    // Required before restrict_self when not root. Also means nothing started
    // from the sandbox can gain privileges (setuid programs such as sudo).
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0) {
        std::fprintf(stderr, "landlock: prctl(PR_SET_NO_NEW_PRIVS): %s\n", std::strerror(errno));
        return false;
    }

    if (landlock_restrict_self(ruleset.get(), 0) < 0) {
        std::fprintf(stderr, "landlock: restrict_self: %s\n", std::strerror(errno));
        return false;
    }

    return true;
}
