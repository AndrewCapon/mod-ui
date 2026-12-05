/**
 * Pedalboard TTL Parser
 */

#ifndef PEDALBOARD_TTL_PARSER_H
#define PEDALBOARD_TTL_PARSER_H

#include <string>
#include <vector>

class PedalboardTTLParser {
public:
    struct Result {
        std::string title = "Untitled";
        uint32_t version = 0;
        bool multiflag = false;
        std::vector<std::string> plugins;
        bool found_pedalboard = false;
    };

    static Result parse(const std::string& path);

private:
    static std::string trim_left(const std::string& s);
    static bool starts_with(const std::string& s, const std::string& prefix);
};

#endif // PEDALBOARD_TTL_PARSER_H