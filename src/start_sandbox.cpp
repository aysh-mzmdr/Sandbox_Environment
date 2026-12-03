#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

// Runs inside the new terminal window, already in /home/nuisance/sandbox_terminal.
int main(){

    std::printf("Starting Sandbox...Done\n");
    std::fflush(stdout);   // flush before execl replaces this process

    // Become bash so the window stays open in this directory.
    execl("/bin/bash", "bash", static_cast<char*>(nullptr));

    // Only reached if execl failed.
    std::fprintf(stderr, "start_sandbox: execl /bin/bash: %s\n", std::strerror(errno));
    return 127;
}
