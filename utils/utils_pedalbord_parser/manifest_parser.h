/**
 * Turtle Manifest Parser
 */

#ifndef MANIFEST_PARSER_H
#define MANIFEST_PARSER_H

#include <string>
#include <vector>

class ManifestParser {
public:
    static bool parse(const std::string& path,
                      std::vector<std::string>& plugins,
                      bool& has_license_interface);

private:
    static std::string trim_left(const std::string& s);
    static bool starts_with(const std::string& s, const std::string& prefix);
};

#endif // MANIFEST_PARSER_H