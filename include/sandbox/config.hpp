#pragma once

// The directory the sandboxed terminal starts in, and the only place it can write.
inline constexpr const char* kSandboxDir = "/home/nuisance/sandbox_terminal";

// Where kSandboxDir appears inside the sandbox's own filesystem view.
inline constexpr const char* kSandboxMountPoint = "/sandbox";
