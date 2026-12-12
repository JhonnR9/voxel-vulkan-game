#include "studio_app.h"
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--self-test") {
            return studio::StudioApp::run_self_test();
        }
        if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: voxel_engine_studio [--self-test]\n";
            return 0;
        }
    }

    studio::StudioApp app;
    return app.run();
}
