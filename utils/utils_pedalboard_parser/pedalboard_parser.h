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
#include "../utils.h"
#include "../sha1/sha1.h"

enum class LicenseType : uint8_t
{
  NON_COMMERCIAL = 0,
  TRIAL = 1,
  PAID = 2
};

// struct PedalboardInfoMini {
//     bool broken = false;
//     bool factory = false;
//     bool has_trial_plugins = false;
//     std::string uri;
//     std::string bundle;
//     std::string title;
//     uint32_t version = 0;
//     bool multiflag = false;
// };

struct PluginDBEntry
{
  std::string uri;
  LicenseType license_type = LicenseType::NON_COMMERCIAL; 
};

class PedalboardParser
{
public:
  void build_plugin_database(const std::string &lv2_dir, const std::string &keys_dir = "");
  size_t get_plugin_count() const;
  std::vector<const PedalboardInfo_Mini *> get_all_pedalboards(const std::string &userDir, const std::string &factoryDir);

private:
  PluginLicenseType check_license(const std::string &plugin_uri, const std::string &keys_dir);
  void process_directory(const std::string &dir, bool is_factory, std::vector<const PedalboardInfo_Mini *> &results);
  bool extract_pedalboard_info(const std::string &dir, bool is_factory, PedalboardInfo_Mini &out);

  inline std::string sha1(const char* const cstring)
  {
      sha1nfo s;
      sha1_init(&s);
      sha1_write(&s, cstring, strlen(cstring));

      char hashdec[HASH_LENGTH*2+1];

      uint8_t* const hashenc = sha1_result(&s);
      for (int i=0; i<HASH_LENGTH; i++) {
          snprintf(hashdec+(i*2), 3, "%02x", hashenc[i]);
      }
      hashdec[HASH_LENGTH*2] = '\0';

      return std::string(hashdec);
  }

  std::vector<PluginDBEntry> plugin_db_;
  std::unordered_map<std::string, size_t> plugin_db_map_;
};

#endif // PEDALBOARD_PARSER_H