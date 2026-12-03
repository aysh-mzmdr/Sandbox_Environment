#pragma once

// Two halves, because a new PID namespace only applies to child processes:
//
//   parent:  enter_namespaces()  then fork()
//   child:   build_root(dir)     (it is PID 1 in the new PID namespace)
//
// Both return false on any failure, after printing which step failed; the
// caller must then not continue.

// Moves this process into new user, mount and PID namespaces. The user and
// group IDs stay the same inside. No root needed. Only children forked
// afterwards are in the new PID namespace.
bool enter_namespaces();

// Call in the forked child. Replaces its view of the filesystem with:
//
//   /                       empty in-memory filesystem (tmpfs), read-only
//   /sandbox                host_dir, read-write
//   /usr /bin /lib /lib64   the real ones, read-only
//   /etc                    an allowlist of the real files, read-only (see
//                           namespace.cpp); shadow, sudoers etc. don't exist
//   /proc                   a fresh one: only the sandbox's own processes
//   /dev/null, /dev/tty     the real devices
//   /dev/fd, /dev/std{in,out,err}   links into /proc/self/fd
//
// Nothing else from the host exists afterwards (no /home, /tmp, /mnt/c).
// On success the working directory is /sandbox.
bool build_root(const char* host_dir);
