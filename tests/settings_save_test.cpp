#include "secret_state.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

namespace fs = std::filesystem;

#define CHECK(expression) do { if (!(expression)) { \
    std::cerr << "Line " << __LINE__ << ": " #expression "\n"; return 1; \
} } while (false)

std::string ReadBytes(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

int main() {
    const auto dir = fs::temp_directory_path() /
        (L"wpx_保存测试_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()));
    CHECK(fs::create_directory(dir));
    const auto file = dir / L"settings.json";
    const auto path = wpx::WideToUtf8(file.wstring());
    auto& state = wpx::SecretState::Instance();
    CHECK(wpx::SettingsConfig{}.hide_disk_usage_when_hidden);
    // Legacy settings keep the existing storage behavior, independently of notification preferences.
    std::ofstream(file) << R"({"mute_notifications_when_hidden":false})";
    state.LoadConfig(path);
    CHECK(state.SetSecretFriends({"wxid_test", "备注", "备注", ""}));
    auto cfg = state.GetSettingsSnapshot();
    CHECK(cfg.secret_friends.size() == 2);
    CHECK(cfg.hide_disk_usage_when_hidden && !cfg.mute_notifications_when_hidden);
    cfg.hide_disk_usage_when_hidden = false;
    cfg.mute_notifications_when_hidden = true;
    cfg.hotkey.key = "B";
    CHECK(state.UpdateSettings(cfg));
    const auto original = ReadBytes(file);
    const auto revision = state.GetRevision();
    CHECK(!original.empty());
    CHECK(wpx::SettingsConfig::LoadFromFile(path).secret_friends == cfg.secret_friends);
    CHECK(wpx::SettingsConfig::LoadFromFile(path).hotkey.key == "B");
    CHECK(!wpx::SettingsConfig::LoadFromFile(path).hide_disk_usage_when_hidden);
    CHECK(wpx::SettingsConfig::LoadFromFile(path).mute_notifications_when_hidden);

    // An existing reader that denies deletion must prevent both kinds of
    // update, without publishing either candidate to the running application.
    HANDLE reader = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(reader != INVALID_HANDLE_VALUE);
    cfg.hotkey.key = "C";
    cfg.hide_disk_usage_when_hidden = true;
    const bool friends_saved = state.SetSecretFriends({"different"});
    const bool options_saved = state.UpdateSettings(cfg);
    CloseHandle(reader);
    CHECK(!friends_saved && !options_saved);
    CHECK(state.GetRevision() == revision && state.GetHotkeyConfig().key == "B");
    CHECK(!state.GetSettingsSnapshot().hide_disk_usage_when_hidden);
    CHECK(state.GetSettingsSnapshot().secret_friends == cfg.secret_friends);
    CHECK(ReadBytes(file) == original);
    CHECK(std::distance(fs::directory_iterator(dir), fs::directory_iterator{}) == 1);

    // Invalid UTF-8 must fail before opening the destination.
    CHECK(!state.SetSecretFriends({std::string(1, static_cast<char>(0xFF))}));
    CHECK(state.GetRevision() == revision && ReadBytes(file) == original);
    CHECK(state.UpdateSettings(cfg));
    CHECK(state.SetSecretFriends({}));
    CHECK(state.GetRevision() == revision + 2);
    CHECK(wpx::SettingsConfig::LoadFromFile(path).hotkey.key == "C");
    CHECK(wpx::SettingsConfig::LoadFromFile(path).hide_disk_usage_when_hidden);
    CHECK(wpx::SettingsConfig::LoadFromFile(path).secret_friends.empty());

    state.LoadConfig(wpx::WideToUtf8((dir / L"missing" / L"settings.json").wstring()));
    CHECK(!state.SetSecretFriends({"test"}) && !state.HasSecretFriends());
    CHECK(fs::remove(file));
    CHECK(fs::remove(dir));
    return 0;
}
