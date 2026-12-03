/**
 * Pedalboard Parser - C implementation
 * Pure C Turtle parser for MOD pedalboard files
 * Replaces lilv-based get_all_pedalboards() function
 *
 * Compile: gcc -o pedalboard_parser pedalboard_parser.c -lssl -lcrypto
 * Run: ./pedalboard_parser <user_pedalboards_dir> [factory_dir] [lv2_dir] [keys_dir]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <libgen.h>
#include <sys/types.h>
#include <stdint.h>

#define MAX_LINE 8192
#define MAX_URI 1024
#define MAX_PLUGINS 8192
#define MAX_PEDALBOARDS 1024
#define MAX_PATH 4096

// Plugin license types (matching C++ utils.h)
#define PLUGIN_LICENSE_NON_COMMERCIAL 0
#define PLUGIN_LICENSE_TRIAL 1
#define PLUGIN_LICENSE_PAID 2

// Pedalboard info structure (matching PedalboardInfo_Mini)
typedef struct {
    bool broken;
    bool factory;
    bool has_trial_plugins;
    char uri[MAX_PATH];
    char bundle[MAX_PATH];
    char title[MAX_LINE];
    unsigned int version;
    bool multiflag;
} PedalboardInfoMini;

// Plugin database entry
typedef struct {
    char uri[MAX_URI];
    int license_type;
} PluginDBEntry;

PluginDBEntry plugin_db[MAX_PLUGINS];
int plugin_db_count = 0;

// Static arrays to avoid stack overflow
static char user_pedalboards[MAX_PEDALBOARDS][MAX_PATH];
static char factory_pedalboards[MAX_PEDALBOARDS][MAX_PATH];
static PedalboardInfoMini results[MAX_PEDALBOARDS * 2];
static char manifest_plugins[MAX_PLUGINS][MAX_URI];
static char pedalboard_plugins[MAX_PLUGINS][MAX_URI];

// Forward declarations
bool parse_manifest(const char* path, char plugins[][MAX_URI], int* count, bool* has_license_interface);
bool parse_pedalboard_ttl(const char* path, char plugins[][MAX_URI], int* count,
                          char* title, unsigned int* version, bool* multiflag);
int sha1_hex(const char* input, char* output);
int build_plugin_database(const char* lv2_dir, const char* keys_dir);
int find_pedalboard_dirs(const char* base, char dirs[][MAX_PATH], int max);
bool extract_pedalboard_info(const char* dir, bool is_factory, PedalboardInfoMini* out);

// ============================================================================
// SHA1 helper (standalone implementation, no OpenSSL needed)
// ============================================================================

// SHA1 constants
#define SHA1_K0 0x5a827999
#define SHA1_K1 0x6ed9eba1
#define SHA1_K2 0x8f1bbcdc
#define SHA1_K3 0xca62c1d6

// Rotate left
static uint32_t sha1_rotl(uint32_t x, int n) {
    return (x << n) | (x >> (32 - n));
}

// SHA1 transformation
static void sha1_transform(uint32_t state[5], const uint8_t block[64]) {
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    uint32_t w[80];

    // Prepare message schedule
    for (int i = 0; i < 16; i++) {
        w[i] = (block[i*4] << 24) | (block[i*4+1] << 16) | (block[i*4+2] << 8) | block[i*4+3];
    }
    for (int i = 16; i < 80; i++) {
        w[i] = sha1_rotl(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
    }

    // Main loop
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) {
            f = (b & c) | (~b & d);
            k = SHA1_K0;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = SHA1_K1;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = SHA1_K2;
        } else {
            f = b ^ c ^ d;
            k = SHA1_K3;
        }

        uint32_t temp = sha1_rotl(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = sha1_rotl(b, 30);
        b = a;
        a = temp;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

// SHA1 hash function
int sha1_hex(const char* input, char* output) {
    uint32_t state[5] = {
        0x67452301,
        0xefcdab89,
        0x98badcfe,
        0x10325476,
        0xc3d2e1f0
    };

    size_t len = strlen(input);
    size_t total_len = len + 1 + 8; // +1 for 0x80, +8 for length
    size_t padded_len = ((total_len + 63) / 64) * 64;

    uint8_t* message = calloc(padded_len, 1);
    if (!message) return -1;

    memcpy(message, input, len);
    message[len] = 0x80;

    // Append length in bits as big-endian 64-bit integer
    uint64_t bit_len = (uint64_t)len * 8;
    message[padded_len - 8] = (bit_len >> 56) & 0xFF;
    message[padded_len - 7] = (bit_len >> 48) & 0xFF;
    message[padded_len - 6] = (bit_len >> 40) & 0xFF;
    message[padded_len - 5] = (bit_len >> 32) & 0xFF;
    message[padded_len - 4] = (bit_len >> 24) & 0xFF;
    message[padded_len - 3] = (bit_len >> 16) & 0xFF;
    message[padded_len - 2] = (bit_len >> 8) & 0xFF;
    message[padded_len - 1] = bit_len & 0xFF;

    // Process each 512-bit block
    for (size_t i = 0; i < padded_len; i += 64) {
        sha1_transform(state, message + i);
    }

    free(message);

    // Output as hex
    for (int i = 0; i < 5; i++) {
        sprintf(output + i * 8, "%08x", state[i]);
    }
    output[40] = '\0';
    return 0;
}

// ============================================================================
// Simple Turtle parser for manifests
// ============================================================================
bool parse_manifest(const char* path, char plugins[][MAX_URI], int* count, bool* has_license_interface) {
    FILE* f = fopen(path, "r");
    if (!f) return false;

    char line[MAX_LINE];
    char current_subject[MAX_URI] = {0};
    int manifest_line_num = 0;
    bool found_license_interface = false;

    while (fgets(line, MAX_LINE, f)) {
        manifest_line_num++;

        // Strip whitespace
        char* p = line;
        while (*p && isspace(*p)) p++;
        if (!*p || *p == '#') continue;

        // Make a copy of the line for parsing
        char line_copy[MAX_LINE];
        strncpy(line_copy, line, MAX_LINE - 1);
        line_copy[MAX_LINE - 1] = '\0';
        char* p2 = line_copy;

        // DEBUG: print every line being processed
        #if DEBUG
            fprintf(stderr, "DEBUG parse_manifest: manifest_line=%d, stripped='%s'\n", manifest_line_num, p);
        #endif
        // Check for lv2:Plugin OUTSIDE the URI loop (some lines like "a lv2:Plugin ;" have no URI)
        if (strstr(p, "lv2:Plugin")) {
            #if DEBUG
                fprintf(stderr, "DEBUG parse_manifest: Found lv2:Plugin, current_subject='%s', p='%s'\n", current_subject, p);
            #endif
            if (current_subject[0]) {
                if (*count < MAX_PLUGINS) {
                    strncpy(plugins[*count], current_subject, MAX_URI - 1);
                    plugins[*count][MAX_URI - 1] = '\0';
                    (*count)++;
                    #if DEBUG
                        fprintf(stderr, "DEBUG parse_manifest: Found plugin %s in %s\n", current_subject, path);
                    #endif
                }
            } else {
                #if DEBUG
                    // DEBUG: check if lv2:Plugin is in line_copy but strstr failed
                    if (strstr(line_copy, "lv2:Plugin")) {
                        fprintf(stderr, "DEBUG parse_manifest: lv2:Plugin in line_copy but not in p! p='%s', line_copy='%s'\n", p, line_copy);
                    }
                #endif 
                }
            }

        // Find URIs in line
        char* uri_start = strchr(p2, '<');
        while (uri_start) {
            char* uri_end = strchr(uri_start + 1, '>');
            if (!uri_end) break;

            *uri_end = '\0';
            char* uri = uri_start + 1;

            if (strncmp(uri, "http://", 7) == 0 ||
                strncmp(uri, "https://", 8) == 0 ||
                strncmp(uri, "urn:", 4) == 0) {

                // Check if URI is at start of line (subject)
                char* line_start = p2;
                while (line_start < uri_start && isspace(*line_start)) line_start++;
                if (line_start == uri_start) {
                    strncpy(current_subject, uri, MAX_URI - 1);
                    current_subject[MAX_URI - 1] = '\0';
                    #if DEBUG
                        fprintf(stderr, "DEBUG parse_manifest: manifest_line=%d, Set current_subject='%s'\n", manifest_line_num, current_subject);
                    #endif
                }

                // Check for modlicense_interface extension
                if (strstr(uri, "http://moddevices.com/ns/ext/license#interface") ||
                    strstr(uri, "modlicense_interface")) {
                    found_license_interface = true;
                    #if DEBUG
                        fprintf(stderr, "DEBUG parse_manifest: Found modlicense_interface for %s\n", current_subject);
                    #endif
                }
            }
            *uri_end = '>';
            uri_start = strchr(uri_end + 1, '<');
        }
    }
    fclose(f);

    if (has_license_interface) {
        *has_license_interface = found_license_interface;
    }
    return true;
}

// ============================================================================
// Parse pedalboard main .ttl file
// ============================================================================
bool parse_pedalboard_ttl(const char* path, char plugins[][MAX_URI], int* count,
                          char* title, unsigned int* version, bool* multiflag) {
    FILE* f = fopen(path, "r");
    if (!f) return false;

    char line[MAX_LINE];
    char current_subject[MAX_URI] = {0};
    bool found_pedalboard = false;
    char base_uri[MAX_PATH] = {0};
    char path_copy[MAX_PATH];

    // Build base_uri from file path
    strncpy(path_copy, path, MAX_PATH - 1);
    char* dir = dirname(path_copy);
    snprintf(base_uri, MAX_PATH, "file://%s/", dir);

    while (fgets(line, MAX_LINE, f)) {
        // Strip leading whitespace
        char* p = line;
        while (*p && isspace(*p)) p++;
        if (!*p || *p == '#') continue;

        // Make a copy for parsing
        char line_copy[MAX_LINE];
        strncpy(line_copy, line, MAX_LINE - 1);
        line_copy[MAX_LINE - 1] = '\0';
        char* p2 = line_copy;

        // Find URIs
        char* uri_start = strchr(p2, '<');
        while (uri_start) {
            char* uri_end = strchr(uri_start + 1, '>');
            if (!uri_end) break;

            *uri_end = '\0';
            char* uri = uri_start + 1;

            if (strncmp(uri, "http://", 7) == 0 ||
                strncmp(uri, "https://", 8) == 0 ||
                strncmp(uri, "urn:", 4) == 0) {

                // Check if URI is subject (at start of line)
                char* line_start = p2;
                while (line_start < uri_start && isspace(*line_start)) line_start++;
                if (line_start == uri_start) {
                    strncpy(current_subject, uri, MAX_URI - 1);
                    current_subject[MAX_URI - 1] = '\0';
                }

                // Check for lv2:prototype (plugin block)
                if (strstr(p, "lv2:prototype")) {
                    if (*count < MAX_PLUGINS) {
                        strncpy(plugins[*count], uri, MAX_URI - 1);
                        plugins[*count][MAX_URI - 1] = '\0';
                        (*count)++;
                        #if DEBUG
                            fprintf(stderr, "DEBUG parse: Found plugin prototype: %s\n", uri);
                        #endif
                    }
                }

                // Check for pedalboard types
                // The pedalboard info may be on a blank node (indented) or a URI subject
                if (strstr(p, "pedal:Pedalboard") || strstr(p, "ingen:Graph")) {
                    found_pedalboard = true;
                }

                // Extract title (doap:name or rdfs:label)
                if (strstr(p, "doap:name") || strstr(p, "rdfs:label")) {
                    // Find the literal after the predicate
                    char* literal = strstr(line_copy, "\"");
                    if (literal) {
                        literal++;
                        char* end = strchr(literal, '"');
                        if (end) {
                            *end = '\0';
                            strncpy(title, literal, MAX_LINE - 1);
                            title[MAX_LINE - 1] = '\0';
                        }
                    }
                }

                // Extract version
                if (strstr(p, "pedal:version")) {
                    char* num = strstr(line_copy, "pedal:version");
                    while (*num && !isdigit(*num)) num++;
                    if (isdigit(*num)) {
                        *version = atoi(num);
                    }
                }

                // Extract multiflag
                if (strstr(p, "pedal:multiflag")) {
                    if (strstr(line_copy, "true")) *multiflag = true;
                    else if (strstr(line_copy, "false")) *multiflag = false;
                }
            }
            *uri_end = '>';
            uri_start = strchr(uri_end + 1, '<');
        }

        // Also check for pedalboard types on lines without URIs (blank nodes)
        if (!found_pedalboard && (strstr(p, "pedal:Pedalboard") || strstr(p, "ingen:Graph"))) {
            found_pedalboard = true;
        }

        // Extract title on lines without URIs
        if (title[0] == '\0' || strcmp(title, "Untitled") == 0) {
            if (strstr(p, "doap:name") || strstr(p, "rdfs:label")) {
                char* literal = strstr(line_copy, "\"");
                if (literal) {
                    literal++;
                    char* end = strchr(literal, '"');
                    if (end) {
                        *end = '\0';
                        strncpy(title, literal, MAX_LINE - 1);
                        title[MAX_LINE - 1] = '\0';
                    }
                }
            }
            if (strstr(p, "pedal:version")) {
                char* num = strstr(line_copy, "pedal:version");
                while (*num && !isdigit(*num)) num++;
                if (isdigit(*num)) {
                    *version = atoi(num);
                }
            }
        }

        // Always check for version on any line
        if (strstr(p, "pedal:version")) {
            char* num = strstr(line_copy, "pedal:version");
            while (*num && !isdigit(*num)) num++;
            if (isdigit(*num)) {
                *version = atoi(num);
            }
        }

        // Always check for multiflag on any line
        if (strstr(p, "pedal:multiflag")) {
            if (strstr(line_copy, "true")) *multiflag = true;
            else if (strstr(line_copy, "false")) *multiflag = false;
        }
    }
    fclose(f);
    #if DEBUG
        fprintf(stderr, "DEBUG: parse_pedalboard_ttl(%s) -> found_pedalboard=%d, title='%s', version=%u, multiflag=%d, plugin_count=%d\n",
              path, found_pedalboard, title, *version, *multiflag, *count);
    #endif
    return found_pedalboard;
}

// ============================================================================
// Build plugin database from LV2 directories
// ============================================================================
int build_plugin_database(const char* lv2_dir, const char* keys_dir) {
    DIR* dir = opendir(lv2_dir);
    if (!dir) return 0;

    struct dirent* entry;
    char manifest_path[MAX_PATH];
    int plugin_count;
    char sha1[41];

    while ((entry = readdir(dir)) != NULL) {
        // Check if it's a directory (DT_DIR might not be available on all systems)
        struct stat st;
        char full_path[MAX_PATH];
        snprintf(full_path, MAX_PATH, "%s/%s", lv2_dir, entry->d_name);
        if (stat(full_path, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        if (entry->d_name[0] == '.') continue;

        snprintf(manifest_path, MAX_PATH, "%s/%s/manifest.ttl", lv2_dir, entry->d_name);

        plugin_count = 0;
        bool has_license_interface = false;
        if (parse_manifest(manifest_path, manifest_plugins, &plugin_count, &has_license_interface)) {
            #if DEBUG
                fprintf(stderr, "DEBUG: Found %d plugins in %s (has_license_interface=%d)\n", plugin_count, entry->d_name, has_license_interface);
            #endif
            for (int i = 0; i < plugin_count; i++) {
                // Check if already in database
                bool exists = false;
                for (int j = 0; j < plugin_db_count; j++) {
                    if (strcmp(plugin_db[j].uri, manifest_plugins[i]) == 0) {
                        exists = true;
                        break;
                    }
                }
                if (exists) continue;

                // Check license - match C++ logic:
                // - If plugin has modlicense_interface extension:
                //   - If license file exists -> PAID
                //   - If no license file -> TRIAL
                // - If plugin does NOT have modlicense_interface -> NON_COMMERCIAL
                int license_type = PLUGIN_LICENSE_NON_COMMERCIAL;

                if (has_license_interface) {
                    if (keys_dir) {
                        char key_path[MAX_PATH];
                        sha1_hex(manifest_plugins[i], sha1);
                        snprintf(key_path, MAX_PATH, "%s/%s", keys_dir, sha1);
                        if (access(key_path, F_OK) == 0) {
                            license_type = PLUGIN_LICENSE_PAID;
                        } else {
                            license_type = PLUGIN_LICENSE_TRIAL;
                        }
                    } else {
                        license_type = PLUGIN_LICENSE_TRIAL;
                    }
                }

                if (plugin_db_count < MAX_PLUGINS) {
                    strncpy(plugin_db[plugin_db_count].uri, manifest_plugins[i], MAX_URI - 1);
                    plugin_db[plugin_db_count].license_type = license_type;
                    plugin_db_count++;
                }
            }
        }
    }
    closedir(dir);
    return plugin_db_count;
}

// ============================================================================
// Find pedalboard directories
// ============================================================================
int find_pedalboard_dirs(const char* base, char dirs[][MAX_PATH], int max) {
    DIR* dir = opendir(base);
    if (!dir) return 0;

    struct dirent* entry;
    int count = 0;

    while ((entry = readdir(dir)) != NULL && count < max) {
        if (entry->d_type != DT_DIR) continue;
        if (entry->d_name[0] == '.') continue;

        if (strstr(entry->d_name, ".pedalboard")) {
            snprintf(dirs[count], MAX_PATH, "%s/%s", base, entry->d_name);
            count++;
        }
    }
    closedir(dir);
    return count;
}

// ============================================================================
// Extract pedalboard info
// ============================================================================
bool extract_pedalboard_info(const char* dir, bool is_factory, PedalboardInfoMini* out) {
    // Find main .ttl file (check manifest.ttl first)
    char manifest_path[MAX_PATH];
    char main_ttl[MAX_PATH];
    int plugin_count = 0;

    snprintf(manifest_path, MAX_PATH, "%s/manifest.ttl", dir);

    if (access(manifest_path, F_OK) == 0) {
        // Parse manifest to find seeAlso
        FILE* f = fopen(manifest_path, "r");
        if (f) {
            char line[MAX_LINE];
            while (fgets(line, MAX_LINE, f)) {
                if (strstr(line, "rdfs:seeAlso")) {
                    // Make a copy for parsing
                    char line_copy[MAX_LINE];
                    strncpy(line_copy, line, MAX_LINE - 1);
                    line_copy[MAX_LINE - 1] = '\0';

                    char* start = strchr(line_copy, '<');
                    if (start) {
                        char* end = strchr(start + 1, '>');
                        if (end) {
                            *end = '\0';
                            snprintf(main_ttl, MAX_PATH, "%s/%s", dir, start + 1);
                            break;
                        }
                    }
                }
            }
            fclose(f);
        }
    }

    // Fallback: find any .ttl file
    if (main_ttl[0] == '\0') {
        DIR* d = opendir(dir);
        if (d) {
            struct dirent* e;
            while ((e = readdir(d)) != NULL) {
                if (strstr(e->d_name, ".ttl") && strcmp(e->d_name, "manifest.ttl") != 0) {
                    snprintf(main_ttl, MAX_PATH, "%s/%s", dir, e->d_name);
                    break;
                }
            }
            closedir(d);
        }
    }

    if (main_ttl[0] == '\0') return false;

    // Parse the main TTL
    char title[MAX_LINE] = "Untitled";
    unsigned int version = 0;
    bool multiflag = false;

    if (!parse_pedalboard_ttl(main_ttl, pedalboard_plugins, &plugin_count, title, &version, &multiflag)) {
        return false;
    }

    // Check plugins against database
    bool broken = false;
    bool has_trial = false;

    if (plugin_db_count > 0) {
        #if DEBUG
            fprintf(stderr, "DEBUG: plugin_db_count=%d, plugin_count=%d\n", plugin_db_count, plugin_count);
        #endif
        for (int i = 0; i < plugin_count; i++) {
            // Deduplicate
            bool seen = false;
            for (int j = 0; j < i; j++) {
                if (strcmp(pedalboard_plugins[i], pedalboard_plugins[j]) == 0) {
                    seen = true;
                    break;
                }
            }
            if (seen) continue;

            bool found = false;
            for (int j = 0; j < plugin_db_count; j++) {
                if (strcmp(plugin_db[j].uri, pedalboard_plugins[i]) == 0) {
                    found = true;
                    if (plugin_db[j].license_type == PLUGIN_LICENSE_TRIAL) {
                        has_trial = true;
                    }
                    break;
                }
            }
            if (!found) {
                broken = true;
            }
            // DEBUG
            #if DEBUG
                fprintf(stderr, "DEBUG: Plugin %s: found=%d, license_type=%d, plugin_db_count=%d\n",
                    pedalboard_plugins[i], found, found ? plugin_db[0].license_type : -1, plugin_db_count);
            #endif
        }
    }

    // Fill output
    memset(out, 0, sizeof(PedalboardInfoMini));
    out->broken = broken;
    out->factory = is_factory;
    out->has_trial_plugins = has_trial;
    snprintf(out->bundle, MAX_PATH, "%s", dir);

    // Build URI safely to avoid format-truncation warning
    // We need: "file://" + path + "/" + '\0' = 7 + path_len + 1 + 1 = path_len + 9 bytes
    // So max path_len = MAX_PATH - 9
    const size_t URI_PREFIX_LEN = 7;  // "file://"
    const size_t URI_SUFFIX_LEN = 1;  // "/"
    const size_t MAX_URI_PATH_LEN = MAX_PATH - URI_PREFIX_LEN - URI_SUFFIX_LEN - 1;

    char resolved_path[MAX_PATH];
    const char* path_to_use = dir;
    if (realpath(dir, resolved_path)) {
        path_to_use = resolved_path;
    }

    // Copy prefix
    memcpy(out->uri, "file://", URI_PREFIX_LEN);
    // Copy path with truncation if needed
    size_t path_len = strlen(path_to_use);
    size_t copy_len = path_len > MAX_URI_PATH_LEN ? MAX_URI_PATH_LEN : path_len;
    memcpy(out->uri + URI_PREFIX_LEN, path_to_use, copy_len);
    // Add suffix and null terminator
    out->uri[URI_PREFIX_LEN + copy_len] = '/';
    out->uri[URI_PREFIX_LEN + copy_len + 1] = '\0';

    strncpy(out->title, title, MAX_LINE - 1);
    out->version = version;
    out->multiflag = multiflag;

    return true;
}

// ============================================================================
// Main
// ============================================================================
int main(int argc, char* argv[]) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <user_pedalboards_dir> [factory_dir] [lv2_dir] [keys_dir]\n", argv[0]);
        return 1;
    }

    char user_dir[MAX_PATH];
    char factory_dir[MAX_PATH] = "";
    char lv2_dir[MAX_PATH] = "";
    char keys_dir[MAX_PATH] = "";

    strncpy(user_dir, argv[1], MAX_PATH - 1);
    if (argc > 2) strncpy(factory_dir, argv[2], MAX_PATH - 1);
    if (argc > 3) strncpy(lv2_dir, argv[3], MAX_PATH - 1);
    if (argc > 4) strncpy(keys_dir, argv[4], MAX_PATH - 1);

    // Build plugin database if LV2 dir provided
    if (lv2_dir[0]) {
        printf("Building plugin database from %s...\n", lv2_dir);
        build_plugin_database(lv2_dir, keys_dir[0] ? keys_dir : NULL);
        printf("Found %d plugins\n", plugin_db_count);
    }

    // Find pedalboards
    int user_count = find_pedalboard_dirs(user_dir, user_pedalboards, MAX_PEDALBOARDS);
    int factory_count = 0;

    if (factory_dir[0]) {
        factory_count = find_pedalboard_dirs(factory_dir, factory_pedalboards, MAX_PEDALBOARDS);
    }

    printf("Found %d user pedalboards, %d factory pedalboards\n", user_count, factory_count);

    int result_count = 0;

    // Process user pedalboards
    for (int i = 0; i < user_count; i++) {
        PedalboardInfoMini info;
        if (extract_pedalboard_info(user_pedalboards[i], false, &info)) {
            results[result_count++] = info;
        }
    }

    // Process factory pedalboards
    for (int i = 0; i < factory_count; i++) {
        PedalboardInfoMini info;
        if (extract_pedalboard_info(factory_pedalboards[i], true, &info)) {
            results[result_count++] = info;
        }
    }

    // Output results
    printf("Total: %d pedalboards\n", result_count);
    for (int i = 0; i < result_count; i++) {
        PedalboardInfoMini* p = &results[i];
        printf("Title: %s\n", p->title);
        printf("  URI: %s\n", p->uri);
        printf("  Bundle: %s\n", p->bundle);
        printf("  Version: %u\n", p->version);
        printf("  Multiflag: %s\n", p->multiflag ? "true" : "false");
        printf("  Factory: %s\n", p->factory ? "true" : "false");
        printf("  Broken: %s\n", p->broken ? "true" : "false");
        printf("  Has Trial Plugins: %s\n", p->has_trial_plugins ? "true" : "false");
        printf("\n");
    }

    return 0;
}