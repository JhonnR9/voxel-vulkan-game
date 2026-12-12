#include "editor_app.h"
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    bool self_test = false;
    std::string json_override;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--self-test") {
            self_test = true;
        } else if (arg == "--json" && i + 1 < argc) {
            json_override = argv[++i];
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: biome_editor [--json <path/to/biome_registry.json>] [--self-test]\n";
            return 0;
        }
    }

    if (self_test) {
        return editor::BiomeEditorApp::run_self_test(json_override);
    }

    editor::BiomeEditorApp app;
    return app.run(json_override);
}
