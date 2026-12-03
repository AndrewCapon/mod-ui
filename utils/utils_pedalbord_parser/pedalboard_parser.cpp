/**
 * Pedalboard Parser - C++ implementation
 * Pure C++ Turtle parser for MOD pedalboard files
 * Replaces lilv-based get_all_pedalboards() function
 *
 * Compile: g++ -std=c++17 -o pedalboard_parser pedalboard_parser.cpp
 * Run: ./pedalboard_parser <user_pedalboards_dir> [factory_dir] [lv2_dir] [keys_dir]
 */

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <set>
#include <memory>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <libgen.h>
#include <sys/types.h>

// ============================================================================
// Constants
// ============================================================================

constexpr size_t MAX_PATH = 4096;

// Plugin license types (matching C++ utils.h)
enum class LicenseType : uint8_t {
    NON_COMMERCIAL = 0,
    TRIAL = 1,
    PAID = 2
};

// ============================================================================
// Data Structures
// ============================================================================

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
    LicenseType license_type = LicenseType::NON_COMMERCIAL;
};

// ============================================================================
// SHA1 Helper (standalone implementation)
// ============================================================================

class SHA1 {
public:
    static std::string hex(const std::string& input) {
        SHA1 hasher;
        hasher.update(input);
        return hasher.final_hex();
    }

    void update(const std::string& input) {
        update(reinterpret_cast<const uint8_t*>(input.data()), input.size());
    }

    void update(const uint8_t* data, size_t len) {
        total_len += len;
        buffer.insert(buffer.end(), data, data + len);
        process_buffer();
    }

    std::string final_hex() {
        // Add padding
        buffer.push_back(0x80);

        // Pad with zeros until 56 bytes mod 64
        while ((buffer.size() % 64) != 56) {
            buffer.push_back(0);
        }

        // Append length in bits as big-endian 64-bit
        uint64_t bit_len = (uint64_t)total_len * 8;
        for (int i = 7; i >= 0; --i) {
            buffer.push_back((total_len * 8 >> (i * 8)) & 0xFF);
        }

        // Process remaining blocks
        process_buffer();

        // Output as hex
        char output[41];
        for (int i = 0; i < 5; ++i) {
            sprintf(output + i * 8, "%08x", state[i]);
        }
        output[40] = '\0';
        return std::string(output);
    }

private:
    static constexpr uint32_t K0 = 0x5a827999;
    static constexpr uint32_t K1 = 0x6ed9eba1;
    static constexpr uint32_t K2 = 0x8f1bbcdc;
    static constexpr uint32_t K3 = 0xca62c1d6;

    static uint32_t rotl(uint32_t x, int n) {
        return (x << n) | (x >> (32 - n));
    }

    void transform(const uint8_t block[64]) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = (block[i*4] << 24) | (block[i*4+1] << 16) | (block[i*4+2] << 8) | block[i*4+3];
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rotl(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
        }

        uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
        static constexpr uint32_t K[4] = {0x5a827999, 0x6ed9eba1, 0x8f1bbcdc, 0xca62c1d6};

        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = K[0]; }
            else if (i < 40) { f = b ^ c ^ d; k = K[1]; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = K[2]; }
            else { f = b ^ c ^ d; k = K[3]; }

            uint32_t temp = rotl(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotl(b, 30);
            b = a;
            a = temp;
        }

        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
    }

    void process_buffer() {
        while (buffer.size() >= 64) {
            transform(buffer.data());
            buffer.erase(buffer.begin(), buffer.begin() + 64);
        }
    }

    uint32_t state[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    std::vector<uint8_t> buffer;
    uint32_t w[80];
    size_t total_len = 0;
};

// ============================================================================
// Turtle Manifest Parser
// ============================================================================

class ManifestParser {
public:
    static bool parse(const std::string& path,
                      std::vector<std::string>& plugins,
                      bool& has_license_interface) {
        std::ifstream file(path);
        if (!file.is_open()) return false;

        std::string line;
        std::string current_subject;
        int line_num = 0;
        bool found_license_interface = false;

        while (std::getline(file, line)) {
            ++line_num;

            // Strip whitespace
            std::string p = trim_left(line);
            if (p.empty() || p[0] == '#') continue;

            // Check for lv2:Plugin OUTSIDE the URI loop
            if (p.find("lv2:Plugin") != std::string::npos) {
                if (!current_subject.empty()) {
                    plugins.push_back(current_subject);
                }
            }

            // Find URIs in line
            size_t pos = 0;
            while ((pos = line.find('<', pos)) != std::string::npos) {
                size_t end = line.find('>', pos + 1);
                if (end == std::string::npos) break;

                std::string uri = line.substr(pos + 1, end - pos - 1);
                pos = end + 1;

                if (starts_with(uri, "http://") || starts_with(uri, "https://") || starts_with(uri, "urn:")) {
                    // Check if URI is at start of line (subject)
                    std::string line_start = line.substr(0, pos);
                    line_start = trim_left(line_start);
                    if (line_start.empty() || line_start[0] == '<') {
                        current_subject = uri;
                    }

                    // Check for modlicense_interface extension
                    if (uri.find("http://moddevices.com/ns/ext/license#interface") != std::string::npos ||
                        uri.find("modlicense_interface") != std::string::npos) {
                        found_license_interface = true;
                    }
                }
            }
        }

        has_license_interface = found_license_interface;
        return true;
    }

private:
    static std::string trim_left(const std::string& s) {
        size_t start = s.find_first_not_of(" \t\r\n");
        return (start == std::string::npos) ? "" : s.substr(start);
    }

    static bool starts_with(const std::string& s, const std::string& prefix) {
        return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
    }
};

// ============================================================================
// Pedalboard TTL Parser
// ============================================================================

class PedalboardTTLParser {
public:
    struct Result {
        std::string title = "Untitled";
        uint32_t version = 0;
        bool multiflag = false;
        std::vector<std::string> plugins;
        bool found_pedalboard = false;
    };

    static Result parse(const std::string& path) {
        Result result;
        std::ifstream file(path);
        if (!file.is_open()) return result;

        std::string line;
        std::string current_subject;
        bool title_found = false;
        std::vector<std::string> lines;

        // First pass: read all lines
        while (std::getline(file, line)) {
            lines.push_back(line);
        }

        // First pass: extract title, version, multiflag
        for (const auto& l : lines) {
            std::string p = trim_left(l);
            if (p.empty() || p[0] == '#') continue;

            // Extract title
            if (!title_found && (l.find("doap:name") != std::string::npos ||
                                  l.find("rdfs:label") != std::string::npos)) {
                size_t lit_start = l.find('"');
                if (lit_start != std::string::npos) {
                    size_t lit_end = l.find('"', lit_start + 1);
                    if (lit_end != std::string::npos) {
                        result.title = l.substr(lit_start + 1, lit_end - lit_start - 1);
                        title_found = true;
                    }
                }
            }

            // Extract version
            if (l.find("pedal:version") != std::string::npos) {
                size_t num_pos = l.find("pedal:version");
                num_pos += strlen("pedal:version");
                while (num_pos < l.size() && !isdigit(l[num_pos])) num_pos++;
                if (num_pos < l.size() && isdigit(l[num_pos])) {
                    result.version = std::stoul(l.substr(num_pos));
                }
            }

            // Extract multiflag
            if (l.find("pedal:multiflag") != std::string::npos) {
                if (l.find("true") != std::string::npos) result.multiflag = true;
                else if (l.find("false") != std::string::npos) result.multiflag = false;
            }

            // Check for pedalboard types
            if (!result.found_pedalboard &&
                (l.find("pedal:Pedalboard") != std::string::npos ||
                 l.find("ingen:Graph") != std::string::npos)) {
                result.found_pedalboard = true;
            }
        }

        // Second pass: extract plugins
        current_subject.clear();
        for (const auto& l : lines) {
            std::string line = l;
            std::string p = trim_left(line);
            if (p.empty() || p[0] == '#') continue;

            // Check for lv2:Plugin OUTSIDE the URI loop
            if (p.find("lv2:Plugin") != std::string::npos) {
                if (!current_subject.empty()) {
                    result.plugins.push_back(current_subject);
                }
            }

            // Check for pedalboard types on lines without URIs
            if (!result.found_pedalboard &&
                (line.find("pedal:Pedalboard") != std::string::npos ||
                 line.find("ingen:Graph") != std::string::npos)) {
                result.found_pedalboard = true;
            }

            // Find URIs
            size_t pos = 0;
            while ((pos = line.find('<', pos)) != std::string::npos) {
                size_t end = line.find('>', pos + 1);
                if (end == std::string::npos) break;

                std::string uri = line.substr(pos + 1, end - pos - 1);
                pos = end + 1;

                if (starts_with(uri, "http://") || starts_with(uri, "https://") || starts_with(uri, "urn:")) {
                    // Check if URI is subject
                    std::string line_start = line.substr(0, pos);
                    line_start = trim_left(line_start);
                    if (line_start.empty() || line_start[0] == '<') {
                        current_subject = uri;
                    }

                    // Check for lv2:prototype (plugin block)
                    if (line.find("lv2:prototype") != std::string::npos) {
                        result.plugins.push_back(uri);
                    }

                    // Check for pedalboard types
                    if (line.find("pedal:Pedalboard") != std::string::npos ||
                        line.find("ingen:Graph") != std::string::npos) {
                        result.found_pedalboard = true;
                    }
                }
                pos = end + 1;
            }
        }

        return result;
    }

private:
    static std::string trim_left(const std::string& s) {
        size_t start = s.find_first_not_of(" \t\r\n");
        return (start == std::string::npos) ? "" : s.substr(start);
    }

    static bool starts_with(const std::string& s, const std::string& prefix) {
        return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
    }
};

// ============================================================================
// Main Parser Class
// ============================================================================

class PedalboardParser {
public:
    void build_plugin_database(const std::string& lv2_dir, const std::string& keys_dir = "") {
        plugin_db_.clear();
        plugin_db_map_.clear();

        DIR* dir = opendir(lv2_dir.c_str());
        if (!dir) return;

        struct dirent* entry;
        while ((entry = readdir(dir)) != nullptr) {
            struct stat st;
            std::string full_path = lv2_dir + "/" + entry->d_name;
            if (stat(full_path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            if (entry->d_name[0] == '.') continue;

            std::string manifest_path = full_path + "/manifest.ttl";
            std::vector<std::string> plugins;
            bool has_license_interface = false;

            if (ManifestParser::parse(manifest_path, plugins, has_license_interface)) {
                for (const auto& plugin_uri : plugins) {
                    if (plugin_db_map_.find(plugin_uri) != plugin_db_map_.end()) continue;

                    LicenseType license_type = LicenseType::NON_COMMERCIAL;
                    if (has_license_interface) {
                        license_type = check_license(plugin_uri) ? LicenseType::PAID : LicenseType::TRIAL;
                    }

                    PluginDBEntry entry;
                    entry.uri = plugin_uri;
                    entry.license_type = license_type;
                    plugin_db_.push_back(entry);
                    plugin_db_map_[plugin_uri] = plugin_db_.size() - 1;
                }
            }
        }
        closedir(dir);
    }

    size_t get_plugin_count() const {
        return plugin_db_.size();
    }

    std::vector<PedalboardInfoMini> get_all_pedalboards(const std::string& user_dir,
                                                        const std::string& factory_dir = "") {
        std::vector<PedalboardInfoMini> results;

        process_directory(user_dir, false, results);

        if (!factory_dir.empty()) {
            process_directory(factory_dir, true, results);
        }

        return results;
    }

private:
    bool check_license(const std::string& plugin_uri) {
        // Simplified - would need keys_dir to be stored
        return false;
    }

    void process_directory(const std::string& dir, bool is_factory,
                           std::vector<PedalboardInfoMini>& results) {
        DIR* dir_ptr = opendir(dir.c_str());
        if (!dir_ptr) return;

        struct dirent* entry;
        while ((entry = readdir(dir_ptr)) != nullptr) {
            if (entry->d_type != DT_DIR) continue;
            if (entry->d_name[0] == '.') continue;

            if (strstr(entry->d_name, ".pedalboard")) {
                std::string pb_dir = dir + "/" + entry->d_name;
                PedalboardInfoMini info;
                if (extract_pedalboard_info(pb_dir, is_factory, info)) {
                    results.push_back(info);
                }
            }
        }
        closedir(dir_ptr);
    }

    bool extract_pedalboard_info(const std::string& dir, bool is_factory,
                                 PedalboardInfoMini& out) {
        // Find main .ttl file
        std::string manifest_path = dir + "/manifest.ttl";
        std::string main_ttl;

        if (access(manifest_path.c_str(), F_OK) == 0) {
            std::ifstream f(manifest_path);
            std::string line;
            while (std::getline(f, line)) {
                if (line.find("rdfs:seeAlso") != std::string::npos) {
                    size_t start = line.find('<');
                    if (start != std::string::npos) {
                        size_t end = line.find('>', start + 1);
                        if (end != std::string::npos) {
                            main_ttl = dir + "/" + line.substr(start + 1, end - start - 1);
                            break;
                        }
                    }
                }
            }
            f.close();
        }

        if (main_ttl.empty()) {
            // Fallback: find any .ttl file
            DIR* d = opendir(dir.c_str());
            if (d) {
                struct dirent* e;
                while ((e = readdir(d)) != nullptr) {
                    std::string name = e->d_name;
                    if (name.size() > 4 && name.substr(name.size() - 4) == ".ttl" && name != "manifest.ttl") {
                        main_ttl = dir + "/" + name;
                        break;
                    }
                }
                closedir(d);
            }
        }

        if (main_ttl.empty()) return false;

        // Parse the main TTL
        auto result = PedalboardTTLParser::parse(main_ttl);
        if (!result.found_pedalboard) return false;

        // Check plugins against database
        bool broken = false;
        bool has_trial = false;

        if (!plugin_db_.empty()) {
            std::set<std::string> seen;
            for (const auto& plugin_uri : result.plugins) {
                if (seen.count(plugin_uri)) continue;
                seen.insert(plugin_uri);

                bool found = false;
                for (const auto& db_entry : plugin_db_) {
                    if (db_entry.uri == plugin_uri) {
                        found = true;
                        if (db_entry.license_type == LicenseType::TRIAL) {
                            has_trial = true;
                        }
                        break;
                    }
                }
                if (!found) broken = true;
            }
        }

        // Fill output
        out.broken = broken;
        out.factory = false;
        out.has_trial_plugins = has_trial;
        out.bundle = dir;

        // Build URI
        char resolved[MAX_PATH];
        if (realpath(dir.c_str(), resolved)) {
            out.uri = "file://" + std::string(resolved) + "/";
        } else {
            out.uri = "file://" + dir + "/";
        }

        out.title = result.title;
        out.version = result.version;
        out.multiflag = result.multiflag;

        return true;
    }

    std::vector<PluginDBEntry> plugin_db_;
    std::unordered_map<std::string, size_t> plugin_db_map_;
};

// ============================================================================
// Main
// ============================================================================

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