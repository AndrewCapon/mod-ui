#include "pedalboard_parser.h"
#include <iostream>
#include <string>

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "Usage: " << argv[0] << " <user_pedalboards_dir> [factory_dir] [lv2_dir] [keys_dir]\n";
        return 1;
    }
 
    std::string user_dir = argv[1];
    std::string factory_dir = argc > 2 ? argv[2] : "";
    std::string lv2_dir = argc > 3 ? argv[3] : "";
    std::string keys_dir = argc > 4 ? argv[4] : "";

    PedalboardParser parser;

    if (!lv2_dir.empty()) {
        std::cout << "Building plugin database from " << lv2_dir << "...\n";
        parser.build_plugin_database(lv2_dir, keys_dir);
        std::cout << "Found " << parser.get_plugin_count() << " plugins\n";
    }

    auto pedalboards = parser.get_all_pedalboards(user_dir, factory_dir);

    std::cout << "Total: " << pedalboards.size() << " pedalboards\n";
    for (const auto& pb : pedalboards) {
        std::cout << "Title: " << pb.title << "\n";
        std::cout << "  URI: " << pb.uri << "\n";
        std::cout << "  Bundle: " << pb.bundle << "\n";
        std::cout << "  Version: " << pb.version << "\n";
        std::cout << "  Multiflag: " << (pb.multiflag ? "true" : "false") << "\n";
        std::cout << "  Factory: " << (pb.factory ? "true" : "false") << "\n";
        std::cout << "  Broken: " << (pb.broken ? "true" : "false") << "\n";
        std::cout << "  Has Trial Plugins: " << (pb.has_trial_plugins ? "true" : "false") << "\n";
        std::cout << "\n";
    }

    return 0;
}