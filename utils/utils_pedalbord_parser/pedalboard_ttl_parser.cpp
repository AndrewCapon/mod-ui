#include "pedalboard_ttl_parser.h"
#include <fstream>
#include <string>
#include <vector>
#include <cstring>
#include <cctype>

std::string PedalboardTTLParser::trim_left(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    return (start == std::string::npos) ? "" : s.substr(start);
}

bool PedalboardTTLParser::starts_with(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

PedalboardTTLParser::Result PedalboardTTLParser::parse(const std::string& path) {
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
    std::string current_subject;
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

std::string PedalboardTTLParser::trim_left(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    return (start == std::string::npos) ? "" : s.substr(start);
}

bool PedalboardTTLParser::starts_with(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}