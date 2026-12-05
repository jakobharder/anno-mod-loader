// Offline transport fixture: exercise the public CLI without depending on GitHub.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    const auto* folder = std::getenv("ANNOMOD_TEST_REGISTRY");
    if (!folder || argc < 2) return 22;
    const std::string url = argv[argc - 1];
    const auto game = url.find("/1800/") != std::string::npos ? "1800" : "117";
    const auto root = std::filesystem::u8path(folder);
    std::ofstream(root / "requests", std::ios::app) << url << '\n';
    std::ifstream file(root / (std::string(game) + ".md"), std::ios::binary);
    if (!file) { std::cerr << "fixture download failed"; return 22; }
    std::cout << file.rdbuf();
}
