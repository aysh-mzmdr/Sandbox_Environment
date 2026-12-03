#include "sandbox/cli.hpp"
#include <iostream>

int main(){

    if (!start_terminal()) {
        std::cerr << "sandbox: could not start terminal\n";
        return 1;
    }
    std::cout << "sandbox: terminal started\n";

    return 0;
}
