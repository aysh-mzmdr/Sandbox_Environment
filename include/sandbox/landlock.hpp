#pragma once

// Restricts this process and everything it later starts (including after
// execve) with Landlock:
//   - /:                             list directories (ls) anywhere
//   - `dir`:                         full access (read, write, create, delete, execute)
//   - /usr, /bin, /lib, /lib64:      read and execute only
//   - /etc, /proc:                   read only
//   - /dev/null, /dev/tty:           read and write
//   - the terminal on fds 0-2:       read and write (so /dev/stdout etc. work)
//   - everything else:               denied
// Call it after setup_namespaces(): the "list anywhere" rule is only safe
// once / is the sandbox's own small root, not the host's.
// Also sets PR_SET_NO_NEW_PRIVS, which Landlock requires without root.
// The restriction cannot be undone. Returns false on any failure, after
// printing which step failed; the caller must then not continue.
bool apply_landlock(const char* dir);
