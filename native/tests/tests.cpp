#include "app_core.h"

#include <windows.h>
#include <winrt/base.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
int passed = 0;
int failed = 0;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::wstring fixture(const wchar_t* name) {
    if (wcscmp(name, L"usage-normal.json") == 0) return LR"({
      "rate_limit": {
        "primary_window": {"used_percent": 12.5, "reset_at": 1784160000, "limit_window_seconds": 18000},
        "secondary_window": {"used_percent": 63.25, "reset_at": 1784764800000, "limit_window_seconds": 604800}
      }
    })";
    if (wcscmp(name, L"usage-primary-weekly.json") == 0) return LR"({
      "rate_limit": {"primary_window": {"used_percent": 54, "limit_window_seconds": 604800, "reset_after_seconds": 489545}}
    })";
    if (wcscmp(name, L"usage-reset-after.json") == 0) return LR"({
      "rate_limit": {"secondary_window": {"used_percent": 120, "limit_window_seconds": 604800, "reset_after_seconds": 3600}}
    })";
    if (wcscmp(name, L"credits-zero.json") == 0) return LR"({"available_count": 0, "credits": []})";
    if (wcscmp(name, L"credits-multiple.json") == 0) return LR"({
      "available_count": 3,
      "credits": [
        {"status":"available","expires_at":"2030-07-18T09:38:00Z"},
        {"status":"used","expires_at":"2030-07-16T09:38:00Z"},
        {"status":"available","expires_at":"2030-07-17T09:38:00Z"}
      ]
    })";
    throw std::runtime_error("unknown fixture");
}

std::chrono::system_clock::time_point unix_seconds(long long seconds) {
    return std::chrono::system_clock::time_point(std::chrono::seconds(seconds));
}

template <typename Test> void run(const char* name, Test test) {
    try { test(); ++passed; std::cout << "[PASS] " << name << '\n'; }
    catch (const std::exception& error) { ++failed; std::cout << "[FAIL] " << name << ": " << error.what() << '\n'; }
}
}

int main() {
    winrt::init_apartment();
    run("usage normal", [] {
        auto result = quota::parse_usage_json(fixture(L"usage-normal.json"), unix_seconds(1784160000));
        require(result.has_weekly_usage, "weekly usage missing");
        require(std::abs(result.weekly_used_percent - 63.25) < 0.001, "weekly percent");
        require(result.primary_window && result.primary_window->used_percent && std::abs(*result.primary_window->used_percent - 12.5) < 0.001, "primary window");
    });
    run("primary weekly", [] {
        auto result = quota::parse_usage_json(fixture(L"usage-primary-weekly.json"), unix_seconds(1786492800));
        require(result.has_weekly_usage && std::abs(result.weekly_used_percent - 54) < 0.001, "primary weekly selection");
    });
    run("remaining clamp", [] {
        quota::QuotaInfo info; info.weekly_used_percent = 120; require(info.weekly_remaining_percent() == 0, "lower clamp");
        info.weekly_used_percent = -10; require(info.weekly_remaining_percent() == 100, "upper clamp");
    });
    run("reset after", [] {
        auto now = unix_seconds(1784160000);
        auto result = quota::parse_usage_json(fixture(L"usage-reset-after.json"), now);
        require(result.weekly_reset_at && *result.weekly_reset_at == now + std::chrono::hours(1), "relative reset");
    });
    run("missing weekly", [] {
        auto result = quota::parse_usage_json(L"{\"rate_limit\":{\"primary_window\":{\"used_percent\":44}}}", std::chrono::system_clock::now());
        require(!result.has_weekly_usage && result.primary_window.has_value(), "missing weekly behavior");
    });
    run("credits zero", [] {
        auto result = quota::parse_reset_credits_json(fixture(L"credits-zero.json"), std::chrono::system_clock::now());
        require(result.available_reset_credits == 0 && !result.nearest_credit_expiry, "zero credits");
    });
    run("credits multiple", [] {
        auto result = quota::parse_reset_credits_json(fixture(L"credits-multiple.json"), unix_seconds(1784160000));
        require(result.available_reset_credits == 3 && result.nearest_credit_expiry.has_value(), "multiple credits");
    });
    run("failed refresh preserves history", [] {
        quota::QuotaInfo current; current.weekly_used_percent = 61; current.available_reset_credits = 2;
        quota::RefreshResult failed; failed.data.status = quota::Status::offline;
        quota::merge_refresh_result(current, failed);
        require(current.weekly_used_percent == 61 && current.available_reset_credits == 2, "history cleared");
    });
    run("settings compatibility", [] {
        auto path = (std::filesystem::temp_directory_path() / L"CodexQuotaCard-native-settings.json").wstring();
        { std::ofstream stream{std::filesystem::path(path)}; stream << "{\"theme\":\"Dark\",\"unknownFutureField\":42}"; }
        auto settings = quota::load_settings(path);
        require(settings.theme == L"Dark" && settings.ui_variant == L"Second" && settings.auto_collapse && settings.refresh_interval_seconds == 60 && settings.topmost, "legacy settings");
        std::filesystem::remove(path);
    });
    run("ui variant settings", [] {
        auto path = (std::filesystem::temp_directory_path() / L"CodexQuotaCard-native-ui-variant.json").wstring();
        { std::ofstream stream{std::filesystem::path(path)}; stream << "{\"uiVariant\":\"Classic\"}"; }
        auto settings = quota::load_settings(path);
        require(settings.ui_variant == L"Classic", "ui variant");
        std::filesystem::remove(path);
    });
    run("auto collapse settings", [] {
        auto path = (std::filesystem::temp_directory_path() / L"CodexQuotaCard-native-auto-collapse.json").wstring();
        { std::ofstream stream{std::filesystem::path(path)}; stream << "{\"autoCollapse\":false}"; }
        auto settings = quota::load_settings(path);
        require(!settings.auto_collapse, "auto collapse read");
        require(quota::save_settings(settings, path), "auto collapse write");
        auto saved = quota::load_settings(path);
        require(!saved.auto_collapse, "auto collapse round trip");
        std::filesystem::remove(path);
    });
    run("broken settings backup", [] {
        auto path = (std::filesystem::temp_directory_path() / L"CodexQuotaCard-native-broken.json").wstring();
        { std::ofstream stream{std::filesystem::path(path)}; stream << "{ broken"; }
        auto settings = quota::load_settings(path);
        require(settings.theme == L"System" && std::filesystem::exists(path + L".broken"), "broken backup");
        std::filesystem::remove(path); std::filesystem::remove(path + L".broken");
    });
    run("nested jwt plan", [] {
        auto directory = std::filesystem::temp_directory_path() / L"CodexQuotaCard-native-auth";
        std::filesystem::create_directories(directory);
        const std::string payload = "eyJhdXRoIjp7ImNoYXRncHRfcGxhbl90eXBlIjoiUFJPIn19";
        { std::ofstream stream{directory / L"auth.json"}; stream << "{\"tokens\":{\"access_token\":\"fixture\",\"id_token\":\"e30." << payload << ".sig\"}}"; }
        wchar_t previous[32768]{}; DWORD count = GetEnvironmentVariableW(L"CODEX_HOME", previous, static_cast<DWORD>(std::size(previous)));
        SetEnvironmentVariableW(L"CODEX_HOME", directory.c_str());
        auto auth = quota::load_auth();
        if (count) SetEnvironmentVariableW(L"CODEX_HOME", previous); else SetEnvironmentVariableW(L"CODEX_HOME", nullptr);
        require(auth && auth->plan_type == L"Pro", "recursive plan lookup");
        std::filesystem::remove_all(directory);
    });

    std::cout << "Passed: " << passed << ", failed: " << failed << '\n';
    return failed == 0 ? 0 : 1;
}
