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

#include "pedalboard_parser.h"
#include "manifest_parser.h"


// ============================================================================
// Constants
// ============================================================================

constexpr size_t MAX_PATH = 4096;

void PedalboardParser::build_plugin_database(const std::string &lv2_dir, const std::string &keys_dir)
{
  plugin_db_.clear();
  plugin_db_map_.clear();

  DIR *dir = opendir(lv2_dir.c_str());
  if (!dir)
    return;

  struct dirent *entry;
  while ((entry = readdir(dir)) != nullptr)
  {
    struct stat st;
    std::string full_path = lv2_dir + "/" + entry->d_name;
    if (stat(full_path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
      continue;
    if (entry->d_name[0] == '.')
      continue;

    std::string manifest_path = full_path + "/manifest.ttl";
    std::vector<std::string> plugins;
    bool has_license_interface = false;

    if (ManifestParser::parse(manifest_path, plugins, has_license_interface))
    {
      for (const auto &plugin_uri : plugins)
      {
        if (plugin_db_map_.find(plugin_uri) != plugin_db_map_.end())
          continue;

        LicenseType license_type = LicenseType::NON_COMMERCIAL;
        if (has_license_interface)
        {
          license_type = check_license(plugin_uri, keys_dir) ? LicenseType::PAID : LicenseType::TRIAL;
        }

        PluginDBEntry db_entry;
        db_entry.uri = plugin_uri;
        db_entry.license_type = license_type;
        plugin_db_.push_back(db_entry);
        plugin_db_map_[plugin_uri] = plugin_db_.size() - 1;
      }
    }
  }
  closedir(dir);
}

size_t PedalboardParser::get_plugin_count() const
{
  return plugin_db_.size();
}

std::vector<const PedalboardInfo_Mini *> PedalboardParser::get_all_pedalboards(const std::string &userDir, const std::string &factoryDir)
{
  std::vector<const PedalboardInfo_Mini *> results;

  if(userDir.length() > 0)
    process_directory(userDir, false, results);

  if(factoryDir.length() > 0)
    process_directory(factoryDir, true, results);

  return results;
}

PluginLicenseType PedalboardParser::check_license(const std::string &plugin_uri, const std::string &keys_dir)
{
  PluginLicenseType license_type = kPluginLicenseNonCommercial;

  if(keys_dir.length() > 0)
  {
    const std::string licensefile(keys_dir + sha1(plugin_uri.c_str()));
    license_type = std::ifstream(licensefile).good() ? kPluginLicensePaid : kPluginLicenseTrial;
  }

  return license_type;
}

void PedalboardParser::process_directory(const std::string &dir, bool is_factory, std::vector<const PedalboardInfo_Mini *> &results)
{
  DIR *dir_ptr = opendir(dir.c_str());
  if (!dir_ptr)
    return;

  struct dirent *entry;
  while ((entry = readdir(dir_ptr)) != nullptr)
  {
    if (entry->d_type != DT_DIR)
      continue;
    if (entry->d_name[0] == '.')
      continue;

    if (strstr(entry->d_name, ".pedalboard"))
    {
      std::string pb_dir = dir + "/" + entry->d_name;
      PedalboardInfo_Mini *info = new PedalboardInfo_Mini();
      if (extract_pedalboard_info(pb_dir, is_factory, *info))
      {
        results.push_back(info);
      }
    }
  }
  closedir(dir_ptr);
}

bool PedalboardParser::extract_pedalboard_info(const std::string &dir, bool is_factory, PedalboardInfo_Mini &out)
{
  // Find main .ttl file
  std::string manifest_path = dir + "/manifest.ttl";
  std::string main_ttl;

  if (access(manifest_path.c_str(), F_OK) == 0)
  {
    std::ifstream f(manifest_path);
    std::string line;
    while (std::getline(f, line))
    {
      if (line.find("rdfs:seeAlso") != std::string::npos)
      {
        size_t start = line.find('<');
        if (start != std::string::npos)
        {
          size_t end = line.find('>', start + 1);
          if (end != std::string::npos)
          {
            main_ttl = dir + "/" + line.substr(start + 1, end - start - 1);
            break;
          }
        }
      }
    }
    f.close();
  }

  if (main_ttl.empty())
  {
    // Fallback: find any .ttl file
    DIR *d = opendir(dir.c_str());
    if (d)
    {
      struct dirent *e;
      while ((e = readdir(d)) != nullptr)
      {
        std::string name = e->d_name;
        if (name.size() > 4 && name.substr(name.size() - 4) == ".ttl" && name != "manifest.ttl")
        {
          main_ttl = dir + "/" + name;
          break;
        }
      }
      closedir(d);
    }
  }

  if (main_ttl.empty())
    return false;

  // Parse the main TTL
  auto result = PedalboardTTLParser::parse(main_ttl);
  if (!result.found_pedalboard)
    return false;

  // Check plugins against database
  bool broken = false;
  bool has_trial = false;

  if (!plugin_db_.empty())
  {
    std::set<std::string> seen;
    for (const auto &plugin_uri : result.plugins)
    {
      if (seen.count(plugin_uri))
        continue;
      seen.insert(plugin_uri);

      bool found = false;
      for (const auto &db_entry : plugin_db_)
      {
        if (db_entry.uri == plugin_uri)
        {
          found = true;
          if (db_entry.license_type == LicenseType::TRIAL)
          {
            has_trial = true;
          }
          break;
        }
      }
      if (!found)
        broken = true;
    }
  }

  // Fill output
  out.broken = broken;
  out.factory = is_factory;
  out.hasTrialPlugins = has_trial;
  out.bundle = strdup(dir.c_str());

  // Build URI
  char resolved[MAX_PATH];
  std::string resolved_path;
  if (realpath(dir.c_str(), resolved))
  {
    resolved_path = "file://" + std::string(resolved) + "/";
  }
  else
  {
    resolved_path = "file://" + dir + "/";
  }

  out.uri = strdup(resolved_path.c_str());
  out.title = strdup(result.title.c_str());
  out.version = result.version;
  out.multiflag = result.multiflag;

  return true;
}
