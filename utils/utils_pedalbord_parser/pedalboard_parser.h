/**
 * Main Pedalboard Parser Class
 */

#ifndef PEDALBOARD_PARSER_H
#define PEDALBOARD_PARSER_H

#include <string>
#include <vector>
#include <unordered_map>
#include <set>
#include "pedalboard_ttl_parser.h"

enum class LicenseType : uint8_t {
    NON_COMMERCIAL = 0,
    TRIAL = 1,
    PAID = 2
};

struct PedalboardInfoMini {
    bool broken = false;
    bool factory = false;
    bool has_trial_plugins = false;
    std::string uri;
    std::string bundle;
    std::string title;
    uint32_t version = 0;
    bool multiflag = false;
};

struct PluginDBEntry {
    std::string uri;
    uint8_t license_type = 0; // 0=NON_COMMERCIAL, 1=TRIAL, 2=PAID
};

class PedalboardParser {
public:
    void build_plugin_database(const std::string& lv2_dir, const std::string& keys_dir = "");
    size_t get_plugin_count() const;
    std::vector<PedalboardInfoMini> get_all_pedalboards(const std::string& user_dir,
                                                         const std::string& factory_dir = "");

private:
    bool check_license(const std::string& plugin_uri);
    void process_directory(const std::string& dir, bool is_factory,
                           std::vector<PedalboardInfoMini>& results);
    bool extract_pedalboard_info(const std::string& dir, bool is_factory,
                                 PedalboardInfoMini& out);

    std::vector<PluginDBEntry> plugin_db_;
    std::unordered_map<std::string, size_t> plugin_db_map_;
};

#endif // PEDALBOARD_PARSER_H