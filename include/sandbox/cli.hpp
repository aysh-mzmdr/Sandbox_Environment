#pragma once

// Creates /home/nuisance/sandbox_terminal if it doesn't exist, then opens a
// new terminal window in that directory running the `start_sandbox`.
// Returns false on any failure
bool start_terminal();
