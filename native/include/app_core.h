#pragma once

#include <chrono>
#include <functional>
#include <optional>
#include <string>

namespace quota {

struct AuthInfo {
    std::wstring access_token;
    std::wstring account_id;
    std::wstring plan_type = L"Unknown plan";
};

struct Settings {
    int schema_version = 1;
    std::wstring theme = L"System";
    std::wstring ui_variant = L"Second";
    bool auto_collapse = true;
    bool topmost = true;
    int refresh_interval_seconds = 60;
    std::optional<int> window_left;
    std::optional<int> window_top;
};

struct RateLimitWindow {
    std::optional<double> used_percent;
    std::optional<std::chrono::system_clock::time_point> reset_at;
    std::optional<long long> reset_after_seconds;
    std::optional<long long> limit_window_seconds;
};

enum class Status { loading, normal, refreshing, offline, not_logged_in, auth_expired, parse_error };

struct QuotaInfo {
    std::wstring plan_type = L"Unknown plan";
    double weekly_used_percent = 0;
    bool has_weekly_usage = false;
    std::optional<std::chrono::system_clock::time_point> weekly_reset_at;
    int available_reset_credits = 0;
    std::optional<std::chrono::system_clock::time_point> nearest_credit_expiry;
    Status status = Status::loading;
    std::wstring status_message = L"正在读取额度";
    std::optional<RateLimitWindow> primary_window;
    std::optional<RateLimitWindow> secondary_window;

    double weekly_remaining_percent() const;
};

enum class RefreshPart { combined, usage, reset_credits };

struct RefreshResult {
    QuotaInfo data;
    bool usage_succeeded = false;
    bool reset_credits_succeeded = false;
    RefreshPart part = RefreshPart::combined;
    bool is_final = true;
};

std::wstring auth_path();
std::optional<AuthInfo> load_auth();
std::wstring settings_path();
Settings load_settings(const std::wstring& path = L"");
bool save_settings(const Settings& settings, const std::wstring& path = L"");
bool system_uses_dark_theme();
std::wstring next_theme(const std::wstring& current, bool resolved_dark);

QuotaInfo parse_usage_json(const std::wstring& json, std::chrono::system_clock::time_point now);
QuotaInfo parse_reset_credits_json(const std::wstring& json, std::chrono::system_clock::time_point now);
void merge_refresh_result(QuotaInfo& current, const RefreshResult& result);
using RefreshProgressCallback = std::function<void(RefreshResult)>;
RefreshResult refresh_quota(const AuthInfo& auth, const RefreshProgressCallback& progress = {});
RefreshResult refresh_usage(const AuthInfo& auth);
RefreshResult refresh_reset_credits(const AuthInfo& auth);

bool startup_enabled();
bool set_startup_enabled(bool enabled, const std::wstring& executable_path);

std::wstring utf8_to_wide(const std::string& text);
std::string wide_to_utf8(const std::wstring& text);

}  // namespace quota
