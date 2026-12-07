#include <iostream>

int main(int argc, char** argv) {
    for (int index = argc - 1; index >= 1; --index) {
        std::cout << argv[index] << "\n";
    }
    return 0;
}
