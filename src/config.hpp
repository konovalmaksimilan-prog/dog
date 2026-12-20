#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace cfg {

enum class BindMode : int { Always = 0, Hold = 1, Toggle = 2 };

struct Bind {
    int key = 0; // virtual-key code, 0 = unbound
    int mode = static_cast<int>(BindMode::Always);
    bool toggled = false; // runtime state of Toggle binds, not saved
};

struct Feature {
    bool enabled = false;
    Bind bind{};
    bool live = false; // runtime: enabled AND its bind is currently satisfied. Refreshed by update_binds().
};

// A colour as the menu edits it (0..255 per channel). Kept because the menu skin's picker speaks this type.
struct Rgba {
    int r = 255, g = 255, b = 255, a = 255;
};

struct Settings {
    bool master = true;
    int menu_key = 0x2D; // VK_INSERT
    int unload_key = 0;  // 0 = menu button only

    Feature bhop; // subtick bunnyhop (features/bhop_core.hpp); hold jump

    int menu_color = 0; // accent preset (ui::skin)
    int menu_scale = 100; // percent, 100 ... 200

    bool paranoid = true; // after an exception, sit the bhop out for a while
};

Settings& get();

void set_path(const char* path);
void load();
bool save();
void reset_defaults();
bool autosave(uint64_t now_ms);

// No extra blobs in this cut (the aim tab's vesta JSON used to live here). The array stays so the loader can skip a
// line it does not know rather than treating it as a setting.
inline constexpr int kExtraCount = 0;
inline constexpr const char* const kExtraNames[] = {nullptr};

void set_extra(const char* name, const std::string& value);
std::string extra(const char* name);
unsigned extras_generation();

void set_config_root(const char* folder);
void init_configs();
[[nodiscard]] std::vector<std::string> configs();
[[nodiscard]] const std::string& current_config();
[[nodiscard]] bool valid_config_name(const std::string& name);
enum class ConfigResult { Ok, BadName, Exists, Missing, Failed };
ConfigResult create_config(const std::string& name);
ConfigResult save_config(const std::string& name);
ConfigResult load_config(const std::string& name);
ConfigResult rename_config(const std::string& from, const std::string& to);
ConfigResult delete_config(const std::string& name);

[[nodiscard]] std::string export_code();
enum class ImportStatus { Ok, Empty, NotACode, OldCode, Damaged, SaveFailed };
struct ImportResult {
    ImportStatus status = ImportStatus::NotACode;
    std::string name;
    int applied = 0;
    int unknown = 0;
};
ImportResult import_code(const std::string& text);
ImportResult import_as_config(const std::string& text);
struct CodeEntryForTests {
    std::string key;
    int kind;
    int64_t value;
};
[[nodiscard]] std::string encode_code_for_tests(const std::string& name, const std::vector<CodeEntryForTests>& entries, int version = 3);
[[nodiscard]] bool code_ids_unique();

void update_binds();

bool get_setting(const std::string& name, double& out);
bool set_setting(const std::string& name, double value);
int setting_kind(const std::string& name);
std::vector<std::string> setting_names();

inline bool active(const Feature& f) { return f.live; }

} // namespace cfg
