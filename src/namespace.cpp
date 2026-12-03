#include "sandbox/namespace.hpp"
#include "sandbox/config.hpp"

#include <fcntl.h>
#include <sched.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

// Where the new root is assembled before pivot_root. Mounting over /tmp only
// affects our private mount namespace; the real /tmp is untouched.
constexpr const char* kNewRoot = "/tmp";

bool fail(const char* step, const std::string& what) {
    std::fprintf(stderr, "namespace: %s %s: %s\n", step, what.c_str(), std::strerror(errno));
    return false;
}

bool write_file(const char* path, const std::string& content) {
    int fd = ::open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        return fail("open", path);
    }
    ssize_t n = ::write(fd, content.data(), content.size());
    int saved = errno;
    ::close(fd);
    errno = saved;
    if (n != static_cast<ssize_t>(content.size())) {
        return fail("write", path);
    }
    return true;
}

// Mount flags that are already set on the mount at `path`. Inside a user
// namespace, a remount must keep flags such as nosuid/nodev/noexec that the
// host set, or the kernel refuses it (EPERM).
bool current_mount_flags(const std::string& path, unsigned long& flags) {
    struct statvfs sv;
    if (statvfs(path.c_str(), &sv) < 0) {
        return fail("statvfs", path);
    }
    flags = 0;
    if (sv.f_flag & ST_NOSUID)     flags |= MS_NOSUID;
    if (sv.f_flag & ST_NODEV)      flags |= MS_NODEV;
    if (sv.f_flag & ST_NOEXEC)     flags |= MS_NOEXEC;
    if (sv.f_flag & ST_NOATIME)    flags |= MS_NOATIME;
    if (sv.f_flag & ST_NODIRATIME) flags |= MS_NODIRATIME;
    if (sv.f_flag & ST_RELATIME)   flags |= MS_RELATIME;
    return true;
}

bool remount_read_only(const std::string& path) {
    unsigned long flags;
    if (!current_mount_flags(path, flags)) {
        return false;
    }
    if (mount(nullptr, path.c_str(), nullptr, MS_REMOUNT | MS_BIND | MS_RDONLY | flags, nullptr) < 0) {
        return fail("remount read-only", path);
    }
    return true;
}

// Creates every missing parent directory of `path` (like `mkdir -p` on its dirname).
bool make_parents(const std::string& path) {
    for (size_t pos = path.find('/', 1); pos != std::string::npos; pos = path.find('/', pos + 1)) {
        const std::string parent = path.substr(0, pos);
        if (mkdir(parent.c_str(), 0755) < 0 && errno != EEXIST) {
            return fail("mkdir", parent);
        }
    }
    return true;
}

// Bind-mounts host path `src` at `dst` inside the new root. The mount point
// (an empty directory, or an empty file for single files and device nodes) is
// created first, along with its parent directories. Symlinks in `src` are
// followed, so the target's contents appear at `dst`.
// A missing `src` (e.g. /lib64 on some systems) is skipped.
bool bind(const char* src, const char* dst, bool read_only) {
    struct stat st;
    if (stat(src, &st) < 0) {
        if (errno == ENOENT) {
            return true;
        }
        return fail("stat", src);
    }

    const std::string target = std::string(kNewRoot) + dst;
    if (!make_parents(target)) {
        return false;
    }
    if (S_ISDIR(st.st_mode)) {
        if (mkdir(target.c_str(), 0755) < 0 && errno != EEXIST) {
            return fail("mkdir", target);
        }
    } else {
        int fd = ::open(target.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
        if (fd < 0) {
            return fail("create", target);
        }
        ::close(fd);
    }

    if (mount(src, target.c_str(), nullptr, MS_BIND | MS_REC, nullptr) < 0) {
        return fail("bind mount", std::string(src) + " -> " + target);
    }
    return !read_only || remount_read_only(target);
}

} // namespace

bool enter_namespaces(){

    // Read before unshare: afterwards they read as 65534 ("nobody") until mapped.
    const uid_t uid = getuid();
    const gid_t gid = getgid();

    // 1. New user namespace (lets us mount without root), mount namespace
    //    (mounts made from here on are invisible to the rest of the system)
    //    and PID namespace (applies to the children we fork from now on, the
    //    first of which becomes PID 1 in it).
    if (unshare(CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWPID) < 0) {
        return fail("unshare", "user+mount+pid");
    }

    // 2. Map our own uid/gid to themselves, so we are still `nuisance` inside.
    //    setgroups must be denied before gid_map can be written without root.
    if (!write_file("/proc/self/setgroups", "deny") ||
        !write_file("/proc/self/uid_map", std::to_string(uid) + " " + std::to_string(uid) + " 1") ||
        !write_file("/proc/self/gid_map", std::to_string(gid) + " " + std::to_string(gid) + " 1")) {
        return false;
    }

    // 3. Stop mount events from propagating back to the host.
    if (mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr) < 0) {
        return fail("make private", "/");
    }
    return true;
}

bool build_root(const char* host_dir){

    // 4. Empty in-memory filesystem that becomes the new /.
    if (mount("tmpfs", kNewRoot, "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755,size=1m") < 0) {
        return fail("mount tmpfs", kNewRoot);
    }

    // 5. Bring in only what the shell needs.
    struct Bind { const char* src; const char* dst; bool read_only; };
    const Bind binds[] = {
        {host_dir,    kSandboxMountPoint, false},
        {"/usr",      "/usr",             true},
        {"/bin",      "/bin",             true},
        {"/lib",      "/lib",             true},
        {"/lib64",    "/lib64",           true},
        {"/dev/null", "/dev/null",        false},
        {"/dev/tty",  "/dev/tty",         false},
    };
    for (const Bind& b : binds) {
        if (!bind(b.src, b.dst, b.read_only)) {
            return false;
        }
    }

    // /etc is not brought in whole: only the files below appear, read-only.
    // Everything else, including shadow, gshadow, sudoers, ssh/ and
    // security/, does not exist inside the sandbox.
    const char* etc_allowlist[] = {
        // users and groups (names only; password hashes are in shadow)
        "/etc/passwd", "/etc/group", "/etc/nsswitch.conf",
        // dynamic loader: where to find shared libraries
        "/etc/ld.so.cache", "/etc/ld.so.conf", "/etc/ld.so.conf.d",
        // shell startup and line editing
        "/etc/bash.bashrc", "/etc/profile", "/etc/inputrc", "/etc/environment", "/etc/shells",
        // time, locale, system identity
        "/etc/localtime", "/etc/locale.conf", "/etc/hostname", "/etc/os-release",
        "/etc/lsb-release", "/etc/debian_version",
        // name resolution
        "/etc/hosts", "/etc/host.conf", "/etc/resolv.conf",
        // /usr/bin/{vi,vim,awk,pager,editor,which,...} are symlinks into here
        "/etc/alternatives",
        // terminal descriptions, editor settings, file types, TLS root certificates
        "/etc/terminfo", "/etc/vim", "/etc/nanorc", "/etc/mime.types", "/etc/magic",
        "/etc/ssl/certs",
    };
    for (const char* path : etc_allowlist) {
        if (!bind(path, path, true)) {
            return false;
        }
    }

    // 6. A fresh /proc for our PID namespace: it lists only the sandbox's own
    //    processes. It has to be mounted while the host's /proc is still
    //    visible (before pivot_root): the kernel only lets a user namespace
    //    mount proc if it can already see a full one.
    const std::string proc = std::string(kNewRoot) + "/proc";
    if (mkdir(proc.c_str(), 0555) < 0) {
        return fail("mkdir", proc);
    }
    if (mount("proc", proc.c_str(), "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr) < 0) {
        return fail("mount proc", proc);
    }

    // /dev/fd, /dev/stdin, /dev/stdout, /dev/stderr: the usual links into /proc.
    struct Link { const char* target; const char* name; };
    const Link links[] = {
        {"/proc/self/fd",   "/dev/fd"},
        {"/proc/self/fd/0", "/dev/stdin"},
        {"/proc/self/fd/1", "/dev/stdout"},
        {"/proc/self/fd/2", "/dev/stderr"},
    };
    for (const Link& l : links) {
        const std::string path = std::string(kNewRoot) + l.name;
        if (symlink(l.target, path.c_str()) < 0) {
            return fail("symlink", path);
        }
    }

    // 7. Make / itself read-only, so nothing can be created next to /sandbox.
    if (!remount_read_only(kNewRoot)) {
        return false;
    }

    // 8. Switch root. pivot_root(".", ".") stacks the old root on top of the
    //    new one; unmounting "." then removes the old root, leaving the new one.
    if (chdir(kNewRoot) < 0) {
        return fail("chdir", kNewRoot);
    }
    if (syscall(SYS_pivot_root, ".", ".") < 0) {
        return fail("pivot_root", kNewRoot);
    }
    if (umount2(".", MNT_DETACH) < 0) {
        return fail("unmount", "old root");
    }

    if (chdir(kSandboxMountPoint) < 0) {
        return fail("chdir", kSandboxMountPoint);
    }
    return true;
}
