#include "manifest_parser.h"
#include <fstream>
#include <string>
#include <vector>

std::string ManifestParser::trim_left(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    return (start == std::string::npos) ? "" : s.substr(start);
}

bool ManifestParser::starts_with(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool ManifestParser::parse(const std::string& path,
                           std::vector<std::string>& plugins,
                           bool& has_license_interface) {
    std::ifstream file(path);
    if (!file.is_open()) return false;

    std::string line;
    std::string current_subject;
    bool found_license_interface = false;

    while (std::getline(file, line)) {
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

        has_license_interface = found_license_interface;
        return true;
    }