#pragma once
// Stand-in for Lootline's ConfigManager. The skin-applying code only asks it where its data folder is (stattrak.json,
// glove_log.txt): <root>\inventory (C:\doliprane_cs2\inventory), the parent of the "configs" folder returned here.
#include <filesystem>

#include <Windows.h>

#include <json.hpp> // the skin changer's files read nlohmann::json through this header (third_party/json)

namespace internal_config
{
    // The folder that holds "inventory". inv::set_folder() changes it (tests use a scratch folder).
    inline std::filesystem::path g_root = std::filesystem::path(L"C:\\doliprane_cs2");

    class ConfigManager
    {
    public:
        static std::filesystem::path GetConfigDirectory()
        {
            const std::filesystem::path folder = g_root / L"inventory" / L"configs";
            std::error_code ec;
            std::filesystem::create_directories(folder, ec);
            return folder;
        }
    };
}
