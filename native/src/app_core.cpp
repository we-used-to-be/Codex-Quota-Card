#include "app_core.h"

#include <windows.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/base.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>

namespace quota {
namespace {

using namespace winrt::Windows::Data::Json;
using Clock = std::chrono::system_clock;
constexpr long long kUnixToFileTimeSeconds = 11644473600LL;
constexpr long long kTicksPerSecond = 10000000LL;

std::wstring read_text(const std::wstring& path) {
    std::ifstream stream(std::filesystem::path(path), std::ios::binary);
    if (!stream) return L"";
    return utf8_to_wide(std::string(std::istreambuf_iterator<char>(stream), {}));
}

bool write_text(const std::wstring& path, const std::string& value) {
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
    std::ofstream stream(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!stream) return false;
    stream.write(value.data(), static_cast<std::streamsize>(value.size()));
    return stream.good();
}

std::optional<JsonObject> object_value(const JsonObject& object, const wchar_t* name) {
    try {
        if (!object.HasKey(name)) return std::nullopt;
        auto value = object.GetNamedValue(name);
        if (value.ValueType() != JsonValueType::Object) return std::nullopt;
        return value.GetObject();
    } catch (...) { return std::nullopt; }
}

std::optional<std::wstring> string_value(const JsonObject& object, const wchar_t* name) {
    try {
        if (!object.HasKey(name)) return std::nullopt;
        auto value = object.GetNamedValue(name);
        if (value.ValueType() == JsonValueType::String) return std::wstring(value.GetString());
    } catch (...) {}
    return std::nullopt;
}

std::optional<double> number_value(const JsonObject& object, const wchar_t* name) {
    try {
        if (!object.HasKey(name)) return std::nullopt;
        auto value = object.GetNamedValue(name);
        if (value.ValueType() == JsonValueType::Number) return value.GetNumber();
        if (value.ValueType() == JsonValueType::String) return std::stod(std::wstring(value.GetString()));
    } catch (...) {}
    return std::nullopt;
}

std::optional<long long> integer_value(const JsonObject& object, const wchar_t* name) {
    auto value = number_value(object, name);
    if (!value) return std::nullopt;
    return static_cast<long long>(*value);
}

bool bool_value(const JsonObject& object, const wchar_t* name, bool fallback) {
    try {
        if (!object.HasKey(name)) return fallback;
        auto value = object.GetNamedValue(name);
        if (value.ValueType() == JsonValueType::Boolean) return value.GetBoolean();
        if (value.ValueType() == JsonValueType::String) {
            auto text = std::wstring(value.GetString());
            if (_wcsicmp(text.c_str(), L"true") == 0) return true;
            if (_wcsicmp(text.c_str(), L"false") == 0) return false;
        }
    } catch (...) {}
    return fallback;
}

Clock::time_point from_unix_milliseconds(long long value) {
    return Clock::time_point(std::chrono::milliseconds(value));
}

std::optional<Clock::time_point> parse_iso_time(const std::wstring& text) {
    SYSTEMTIME system_time{};
    int milliseconds = 0;
    int matched = swscanf_s(text.c_str(), L"%hu-%hu-%huT%hu:%hu:%hu.%dZ",
        &system_time.wYear, &system_time.wMonth, &system_time.wDay,
        &system_time.wHour, &system_time.wMinute, &system_time.wSecond, &milliseconds);
    if (matched < 6) {
        system_time = {};
        matched = swscanf_s(text.c_str(), L"%hu-%hu-%huT%hu:%hu:%huZ",
            &system_time.wYear, &system_time.wMonth, &system_time.wDay,
            &system_time.wHour, &system_time.wMinute, &system_time.wSecond);
        milliseconds = 0;
    }
    if (matched < 6) return std::nullopt;
    system_time.wMilliseconds = static_cast<WORD>(std::clamp(milliseconds, 0, 999));
    FILETIME file_time{};
    if (!SystemTimeToFileTime(&system_time, &file_time)) return std::nullopt;
    ULARGE_INTEGER ticks{};
    ticks.LowPart = file_time.dwLowDateTime;
    ticks.HighPart = file_time.dwHighDateTime;
    const long long unix_ticks = static_cast<long long>(ticks.QuadPart) - kUnixToFileTimeSeconds * kTicksPerSecond;
    return Clock::time_point(std::chrono::duration_cast<Clock::duration>(std::chrono::nanoseconds(unix_ticks * 100)));
}

std::optional<Clock::time_point> parse_time_value(const IJsonValue& value, std::optional<long long> reset_after, Clock::time_point now) {
    try {
        if (value) {
            if (value.ValueType() == JsonValueType::Number) {
                auto raw = static_cast<long long>(value.GetNumber());
                return from_unix_milliseconds(raw > 100000000000LL ? raw : raw * 1000);
            }
            if (value.ValueType() == JsonValueType::String) {
                auto text = std::wstring(value.GetString());
                try {
                    size_t consumed = 0;
                    auto raw = std::stoll(text, &consumed);
                    if (consumed == text.size()) return from_unix_milliseconds(raw > 100000000000LL ? raw : raw * 1000);
                } catch (...) {}
                if (auto parsed = parse_iso_time(text)) return parsed;
            }
        }
    } catch (...) {}
    if (reset_after) return now + std::chrono::seconds(*reset_after);
    return std::nullopt;
}

RateLimitWindow parse_window(const JsonObject& value, Clock::time_point now) {
    RateLimitWindow result;
    result.used_percent = number_value(value, L"used_percent");
    result.reset_after_seconds = integer_value(value, L"reset_after_seconds");
    result.limit_window_seconds = integer_value(value, L"limit_window_seconds");
    IJsonValue reset_value{nullptr};
    try { if (value.HasKey(L"reset_at")) reset_value = value.GetNamedValue(L"reset_at"); } catch (...) {}
    result.reset_at = parse_time_value(reset_value, result.reset_after_seconds, now);
    return result;
}

const RateLimitWindow* select_weekly(const std::optional<RateLimitWindow>& primary, const std::optional<RateLimitWindow>& secondary) {
    constexpr long long threshold = 6LL * 24 * 60 * 60;
    const RateLimitWindow* longest = nullptr;
    for (const auto* candidate : {primary ? &*primary : nullptr, secondary ? &*secondary : nullptr}) {
        if (!candidate || !candidate->used_percent || !candidate->limit_window_seconds || *candidate->limit_window_seconds < threshold) continue;
        if (!longest || *candidate->limit_window_seconds > *longest->limit_window_seconds) longest = candidate;
    }
    if (longest) return longest;
    return secondary && secondary->used_percent ? &*secondary : nullptr;
}

std::wstring normalize_plan(std::wstring value) {
    if (value.empty()) return L"Unknown plan";
    std::transform(value.begin(), value.end(), value.begin(), towlower);
    value[0] = towupper(value[0]);
    return value;
}

std::optional<std::wstring> find_string_recursive(const IJsonValue& value, const wchar_t* name) {
    if (!value) return std::nullopt;
    try {
        if (value.ValueType() == JsonValueType::Object) {
            auto object = value.GetObject();
            if (auto direct = string_value(object, name)) return direct;
            for (const auto& entry : object) {
                if (auto nested = find_string_recursive(entry.Value(), name)) return nested;
            }
        } else if (value.ValueType() == JsonValueType::Array) {
            for (const auto& item : value.GetArray()) {
                if (auto nested = find_string_recursive(item, name)) return nested;
            }
        }
    } catch (...) {}
    return std::nullopt;
}

std::wstring read_plan_from_jwt(const std::wstring& jwt) {
    const auto first = jwt.find(L'.');
    const auto second = first == std::wstring::npos ? std::wstring::npos : jwt.find(L'.', first + 1);
    if (first == std::wstring::npos || second == std::wstring::npos) return L"Unknown plan";
    auto payload = jwt.substr(first + 1, second - first - 1);
    std::replace(payload.begin(), payload.end(), L'-', L'+');
    std::replace(payload.begin(), payload.end(), L'_', L'/');
    while (payload.size() % 4) payload.push_back(L'=');
    DWORD size = 0;
    if (!CryptStringToBinaryW(payload.c_str(), 0, CRYPT_STRING_BASE64, nullptr, &size, nullptr, nullptr)) return L"Unknown plan";
    std::vector<unsigned char> bytes(size);
    if (!CryptStringToBinaryW(payload.c_str(), 0, CRYPT_STRING_BASE64, bytes.data(), &size, nullptr, nullptr)) return L"Unknown plan";
    try {
        auto object = JsonObject::Parse(utf8_to_wide(std::string(reinterpret_cast<char*>(bytes.data()), size)));
        return normalize_plan(find_string_recursive(object, L"chatgpt_plan_type").value_or(L""));
    } catch (...) { return L"Unknown plan"; }
}

struct HttpResult { DWORD status = 0; std::wstring body; bool transport_ok = false; };

HttpResult http_get(const wchar_t* path, const AuthInfo& auth) {
    HttpResult result;
    HINTERNET session = WinHttpOpen(L"CodexQuotaCard/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!session) return result;
    WinHttpSetTimeouts(session, 15000, 15000, 15000, 15000);
    HINTERNET connection = WinHttpConnect(session, L"chatgpt.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", path, nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (request) {
        std::wstring headers = L"Authorization: Bearer " + auth.access_token
            + L"\r\nOpenAI-Beta: codex-1\r\noriginator: Codex Desktop\r\nAccept: application/json\r\n";
        if (!auth.account_id.empty()) headers += L"ChatGPT-Account-ID: " + auth.account_id + L"\r\n";
        if (WinHttpAddRequestHeaders(request, headers.c_str(), -1, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE)
            && WinHttpSendRequest(request, nullptr, 0, nullptr, 0, 0, 0)
            && WinHttpReceiveResponse(request, nullptr)) {
            DWORD size = sizeof(result.status);
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &result.status, &size, nullptr);
            std::string bytes;
            DWORD available = 0;
            while (WinHttpQueryDataAvailable(request, &available) && available) {
                const auto offset = bytes.size();
                bytes.resize(offset + available);
                DWORD read = 0;
                if (!WinHttpReadData(request, bytes.data() + offset, available, &read)) break;
                bytes.resize(offset + read);
            }
            result.body = utf8_to_wide(bytes);
            result.transport_ok = true;
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return result;
}

Status http_failure_status(const HttpResult& response) {
    if (response.status == 401 || response.status == 403) return Status::auth_expired;
    return Status::offline;
}

std::wstring status_message(Status status) {
    if (status == Status::auth_expired) return L"登录状态已过期，请重新登录 Codex";
    if (status == Status::parse_error) return L"额度数据格式暂不兼容";
    return L"暂时无法刷新";
}

}  // namespace

std::wstring utf8_to_wide(const std::string& text) {
    if (text.empty()) return L"";
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (!count) return L"";
    std::wstring result(count, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), result.data(), count);
    return result;
}

std::string wide_to_utf8(const std::wstring& text) {
    if (text.empty()) return "";
    const int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string result(count, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), count, nullptr, nullptr);
    return result;
}

double QuotaInfo::weekly_remaining_percent() const { return std::clamp(100.0 - weekly_used_percent, 0.0, 100.0); }

std::wstring auth_path() {
    wchar_t buffer[32768]{};
    DWORD count = GetEnvironmentVariableW(L"CODEX_HOME", buffer, static_cast<DWORD>(std::size(buffer)));
    std::filesystem::path root;
    if (count && count < std::size(buffer)) root = buffer;
    else {
        count = GetEnvironmentVariableW(L"USERPROFILE", buffer, static_cast<DWORD>(std::size(buffer)));
        if (!count || count >= std::size(buffer)) return L"";
        root = std::filesystem::path(buffer) / L".codex";
    }
    return (root / L"auth.json").wstring();
}

std::optional<AuthInfo> load_auth() {
    auto json = read_text(auth_path());
    if (json.empty()) return std::nullopt;
    try {
        auto root = JsonObject::Parse(json);
        auto tokens = object_value(root, L"tokens");
        if (!tokens) return std::nullopt;
        auto access = string_value(*tokens, L"access_token").value_or(L"");
        if (access.empty()) return std::nullopt;
        AuthInfo auth;
        auth.access_token = std::move(access);
        auth.account_id = string_value(*tokens, L"account_id").value_or(L"");
        auth.plan_type = read_plan_from_jwt(string_value(*tokens, L"id_token").value_or(L""));
        return auth;
    } catch (...) { return std::nullopt; }
}

std::wstring settings_path() {
    wchar_t buffer[32768]{};
    DWORD count = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, static_cast<DWORD>(std::size(buffer)));
    if (!count || count >= std::size(buffer)) return L"settings.json";
    return (std::filesystem::path(buffer) / L"CodexQuotaCard" / L"settings.json").wstring();
}

Settings load_settings(const std::wstring& requested_path) {
    Settings settings;
    const auto path = requested_path.empty() ? settings_path() : requested_path;
    auto json = read_text(path);
    if (json.empty()) return settings;
    try {
        auto root = JsonObject::Parse(json);
        settings.schema_version = static_cast<int>(integer_value(root, L"schemaVersion").value_or(1));
        auto theme = string_value(root, L"theme").value_or(L"System");
        settings.theme = (_wcsicmp(theme.c_str(), L"Light") == 0) ? L"Light" : (_wcsicmp(theme.c_str(), L"Dark") == 0 ? L"Dark" : L"System");
        auto ui_variant = string_value(root, L"uiVariant").value_or(L"Second");
        settings.ui_variant = _wcsicmp(ui_variant.c_str(), L"Classic") == 0 ? L"Classic" : L"Second";
        settings.auto_collapse = bool_value(root, L"autoCollapse", true);
        settings.topmost = bool_value(root, L"topmost", true);
        settings.refresh_interval_seconds = std::clamp(static_cast<int>(integer_value(root, L"refreshIntervalSeconds").value_or(60)), 30, 3600);
        if (auto value = integer_value(root, L"windowLeft")) settings.window_left = static_cast<int>(*value);
        if (auto value = integer_value(root, L"windowTop")) settings.window_top = static_cast<int>(*value);
    } catch (...) {
        std::error_code error;
        std::filesystem::copy_file(path, path + L".broken", std::filesystem::copy_options::overwrite_existing, error);
    }
    return settings;
}

bool save_settings(const Settings& settings, const std::wstring& requested_path) {
    const auto path = requested_path.empty() ? settings_path() : requested_path;
    std::ostringstream json;
    json << "{\"schemaVersion\":1,\"theme\":\"" << wide_to_utf8(settings.theme)
         << "\",\"uiVariant\":\"" << wide_to_utf8(settings.ui_variant == L"Classic" ? L"Classic" : L"Second")
         << "\",\"autoCollapse\":" << (settings.auto_collapse ? "true" : "false")
         << ",\"topmost\":" << (settings.topmost ? "true" : "false")
         << ",\"refreshIntervalSeconds\":" << std::clamp(settings.refresh_interval_seconds, 30, 3600);
    if (settings.window_left) json << ",\"windowLeft\":" << *settings.window_left;
    if (settings.window_top) json << ",\"windowTop\":" << *settings.window_top;
    json << "}";
    return write_text(path, json.str());
}

bool system_uses_dark_theme() {
    DWORD value = 1, size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS && value == 0;
}

std::wstring next_theme(const std::wstring&, bool resolved_dark) { return resolved_dark ? L"Light" : L"Dark"; }

QuotaInfo parse_usage_json(const std::wstring& json, Clock::time_point now) {
    auto root = JsonObject::Parse(json);
    QuotaInfo result;
    auto rate_limit = object_value(root, L"rate_limit");
    if (rate_limit) {
        if (auto primary = object_value(*rate_limit, L"primary_window")) result.primary_window = parse_window(*primary, now);
        if (auto secondary = object_value(*rate_limit, L"secondary_window")) result.secondary_window = parse_window(*secondary, now);
    }
    const auto weekly = select_weekly(result.primary_window, result.secondary_window);
    result.has_weekly_usage = weekly && weekly->used_percent.has_value();
    result.weekly_used_percent = result.has_weekly_usage ? std::clamp(*weekly->used_percent, 0.0, 100.0) : 0;
    if (weekly) result.weekly_reset_at = weekly->reset_at;
    return result;
}

QuotaInfo parse_reset_credits_json(const std::wstring& json, Clock::time_point now) {
    auto root = JsonObject::Parse(json);
    QuotaInfo result;
    result.available_reset_credits = std::max(0, static_cast<int>(integer_value(root, L"available_count").value_or(0)));
    if (root.HasKey(L"credits")) {
        auto value = root.GetNamedValue(L"credits");
        if (value.ValueType() == JsonValueType::Array) {
            for (const auto& item : value.GetArray()) {
                if (item.ValueType() != JsonValueType::Object) continue;
                auto object = item.GetObject();
                auto status = string_value(object, L"status").value_or(L"");
                auto expiry_text = string_value(object, L"expires_at").value_or(L"");
                auto expiry = parse_iso_time(expiry_text);
                if (_wcsicmp(status.c_str(), L"available") == 0 && expiry && *expiry > now
                    && (!result.nearest_credit_expiry || *expiry < *result.nearest_credit_expiry)) result.nearest_credit_expiry = expiry;
            }
        }
    }
    return result;
}

void merge_refresh_result(QuotaInfo& current, const RefreshResult& result) {
    current.plan_type = result.data.plan_type;
    if (result.usage_succeeded) {
        current.primary_window = result.data.primary_window;
        current.secondary_window = result.data.secondary_window;
        current.weekly_used_percent = result.data.weekly_used_percent;
        current.weekly_reset_at = result.data.weekly_reset_at;
        current.has_weekly_usage = result.data.has_weekly_usage;
    }
    if (result.reset_credits_succeeded) {
        current.available_reset_credits = result.data.available_reset_credits;
        current.nearest_credit_expiry = result.data.nearest_credit_expiry;
    }
    current.status = result.data.status;
    current.status_message = result.data.status_message;
}

namespace {

RefreshResult refresh_usage_part(const AuthInfo& auth) {
    RefreshResult result;
    result.part = RefreshPart::usage;
    result.data.plan_type = auth.plan_type.empty() ? L"Unknown plan" : auth.plan_type;
    Status failure = Status::offline;
    auto response = http_get(L"/backend-api/wham/usage", auth);
    if (response.transport_ok && response.status >= 200 && response.status < 300) {
        try {
            auto usage = parse_usage_json(response.body, Clock::now());
            result.data.primary_window = usage.primary_window;
            result.data.secondary_window = usage.secondary_window;
            result.data.weekly_used_percent = usage.weekly_used_percent;
            result.data.weekly_reset_at = usage.weekly_reset_at;
            result.data.has_weekly_usage = usage.has_weekly_usage;
            result.usage_succeeded = usage.has_weekly_usage;
            if (!usage.has_weekly_usage) failure = Status::parse_error;
        } catch (...) { failure = Status::parse_error; }
    } else failure = http_failure_status(response);
    result.data.status = result.usage_succeeded ? Status::normal : failure;
    result.data.status_message = result.usage_succeeded ? L"额度已更新" : status_message(failure);
    return result;
}

RefreshResult refresh_reset_credits_part(const AuthInfo& auth) {
    RefreshResult result;
    result.part = RefreshPart::reset_credits;
    result.data.plan_type = auth.plan_type.empty() ? L"Unknown plan" : auth.plan_type;
    Status failure = Status::offline;
    auto response = http_get(L"/backend-api/wham/rate-limit-reset-credits", auth);
    if (response.transport_ok && response.status >= 200 && response.status < 300) {
        try {
            auto credits = parse_reset_credits_json(response.body, Clock::now());
            result.data.available_reset_credits = credits.available_reset_credits;
            result.data.nearest_credit_expiry = credits.nearest_credit_expiry;
            result.reset_credits_succeeded = true;
        } catch (...) { failure = Status::parse_error; }
    } else failure = http_failure_status(response);
    result.data.status = result.reset_credits_succeeded ? Status::normal : failure;
    result.data.status_message = result.reset_credits_succeeded ? L"额度已更新" : status_message(failure);
    return result;
}

}  // namespace

RefreshResult refresh_quota(const AuthInfo& auth, const RefreshProgressCallback& progress) {
    RefreshResult usage_result;
    RefreshResult credits_result;
    std::thread usage_thread([&] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        usage_result = refresh_usage_part(auth);
        if (progress) {
            auto partial = usage_result;
            partial.is_final = false;
            progress(std::move(partial));
        }
    });
    std::thread credits_thread([&] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        credits_result = refresh_reset_credits_part(auth);
        if (progress) {
            auto partial = credits_result;
            partial.is_final = false;
            progress(std::move(partial));
        }
    });
    usage_thread.join();
    credits_thread.join();

    RefreshResult result;
    result.data.plan_type = auth.plan_type.empty() ? L"Unknown plan" : auth.plan_type;
    merge_refresh_result(result.data, usage_result);
    merge_refresh_result(result.data, credits_result);
    result.usage_succeeded = usage_result.usage_succeeded;
    result.reset_credits_succeeded = credits_result.reset_credits_succeeded;

    Status failure = Status::offline;
    for (const auto* part : {&usage_result, &credits_result}) {
        if (part->data.status == Status::auth_expired) failure = Status::auth_expired;
        else if (part->data.status == Status::parse_error && failure != Status::auth_expired) failure = Status::parse_error;
    }
    if (result.usage_succeeded && result.reset_credits_succeeded) {
        result.data.status = Status::normal;
        result.data.status_message = L"额度已更新";
    } else {
        result.data.status = failure;
        result.data.status_message = status_message(failure);
    }
    return result;
}

RefreshResult refresh_usage(const AuthInfo& auth) { return refresh_usage_part(auth); }

RefreshResult refresh_reset_credits(const AuthInfo& auth) { return refresh_reset_credits_part(auth); }

bool startup_enabled() {
    wchar_t value[32768]{};
    DWORD size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        L"CodexQuotaCard", RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS;
}

bool set_startup_enabled(bool enabled, const std::wstring& executable_path) {
    HKEY key{};
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0,
        KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    const auto value = L"\"" + executable_path + L"\"";
    const auto result = enabled
        ? RegSetValueExW(key, L"CodexQuotaCard", 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)))
        : RegDeleteValueW(key, L"CodexQuotaCard");
    RegCloseKey(key);
    return result == ERROR_SUCCESS || (!enabled && result == ERROR_FILE_NOT_FOUND);
}

}  // namespace quota
