#include "app_core.h"

#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <winrt/base.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <ctime>
#include <format>
#include <memory>
#include <mutex>
#include <thread>

using namespace Gdiplus;
using namespace std::chrono_literals;

namespace {

constexpr wchar_t kClassName[] = L"CodexQuotaCard.Native";
constexpr wchar_t kMutexName[] = L"Local\\CodexQuotaCard.SingleInstance";
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kRefreshDone = WM_APP + 2;
constexpr UINT_PTR kSecondTimer = 1;
constexpr UINT_PTR kRefreshTimer = 2;
constexpr UINT_PTR kRefreshAnimationTimer = 3;
constexpr UINT_PTR kResetCreditsTimer = 4;
constexpr UINT kResetCreditsIntervalSeconds = 30 * 60;
constexpr int kLogicalWidth = 336;
constexpr int kLogicalHeight = 181;
constexpr int kPlusLogicalWidth = 272;
constexpr int kPlusLogicalHeight = 248;
constexpr int kCompactLogicalWidth = 64;
constexpr int kCompactLogicalHeight = 48;
constexpr int kCornerDiameter = 32;
constexpr int kPlusCornerDiameter = 48;
constexpr int kCompactCornerDiameter = 16;
constexpr int kButtonSize = 28;
constexpr int kButtonTop = 12;
constexpr int kButtonStart = 205;
constexpr int kPlusButtonTop = 26;
constexpr int kPlusButtonStart = 158;
constexpr DWORD kDwmWindowCornerPreference = 33;
constexpr DWORD kDwmBorderColor = 34;
constexpr int kDwmRoundCorners = 2;
constexpr UINT_PTR kCollapseTimer = 5;
constexpr UINT kCollapseDelayMilliseconds = 2000;
enum Command { cmd_toggle = 1001, cmd_refresh, cmd_theme, cmd_ui, cmd_auto_collapse, cmd_topmost, cmd_startup, cmd_exit };

struct Palette {
    Color window;
    Color border;
    Color primary;
    Color secondary;
    Color icon;
    Color hover;
    Color progress_track;
    Color progress_fill;
    Color badge;
    Color control;
    Color status;
};

struct AppState {
    HWND window{};
    HINSTANCE instance{};
    HANDLE mutex{};
    ULONG_PTR gdiplus_token{};
    UINT dpi = 96;
    quota::Settings settings;
    quota::QuotaInfo quota;
    bool dark = false;
    bool dwm_rounded = false;
    bool compact = false;
    bool moving = false;
    bool context_menu_open = false;
    bool refreshing = false;
    bool manual_refresh_pending = false;
    bool explicit_exit = false;
    float refresh_angle = 0;
    int hover_button = -1;
    int pressed_button = -1;
    NOTIFYICONDATAW tray{};
    HICON icon{};
};

AppState app;

int dip(int value) { return MulDiv(value, static_cast<int>(app.dpi), 96); }

bool is_plus_plan() { return _wcsicmp(app.quota.plan_type.c_str(), L"Plus") == 0; }
bool is_plus_layout() { return is_plus_plan() && _wcsicmp(app.settings.ui_variant.c_str(), L"Second") == 0; }
int full_card_logical_width() { return is_plus_layout() ? kPlusLogicalWidth : kLogicalWidth; }
int full_card_logical_height() { return is_plus_layout() ? kPlusLogicalHeight : kLogicalHeight; }
int full_card_corner_diameter() { return is_plus_layout() ? kPlusCornerDiameter : kCornerDiameter; }
int card_logical_width() { return app.compact ? kCompactLogicalWidth : full_card_logical_width(); }
int card_logical_height() { return app.compact ? kCompactLogicalHeight : full_card_logical_height(); }
int card_corner_diameter() { return app.compact ? kCompactCornerDiameter : full_card_corner_diameter(); }
int card_button_count() { return app.compact ? 0 : (is_plus_layout() ? 3 : 4); }

HICON create_app_icon() {
    Bitmap bitmap(32, 32, PixelFormat32bppARGB);
    Graphics graphics(&bitmap);
    graphics.SetSmoothingMode(SmoothingModeAntiAlias);
    SolidBrush background(Color(255, 28, 30, 36));
    Pen mark(Color(255, 255, 255, 255), 3.0f);
    mark.SetStartCap(LineCapRound); mark.SetEndCap(LineCapRound);
    graphics.FillEllipse(&background, 1, 1, 30, 30);
    graphics.DrawArc(&mark, 8, 7, 17, 18, 55, 250);
    HICON icon{};
    bitmap.GetHICON(&icon);
    return icon;
}

void apply_window_corners(HWND window) {
    const bool custom_rounding = is_plus_layout();
    const int preference = custom_rounding ? 1 : kDwmRoundCorners;
    const HRESULT corner_result = DwmSetWindowAttribute(window, kDwmWindowCornerPreference, &preference, sizeof(preference));
    if (!custom_rounding && SUCCEEDED(corner_result)) {
        app.dwm_rounded = true;
        SetWindowRgn(window, nullptr, TRUE);
        return;
    }
    app.dwm_rounded = false;
    HRGN region = CreateRoundRectRgn(0, 0, dip(card_logical_width()), dip(card_logical_height()), dip(card_corner_diameter()), dip(card_corner_diameter()));
    SetWindowRgn(window, region, TRUE);
}

Palette palette() {
    if (is_plus_layout()) {
        if (app.dark) return {Color(255, 30, 38, 48), Color(255, 55, 68, 82), Color(255, 241, 245, 249),
            Color(255, 177, 190, 203), Color(255, 226, 234, 241), Color(255, 46, 58, 70), Color(255, 57, 71, 85),
            Color(255, 124, 171, 235), Color(255, 42, 54, 67), Color(255, 54, 67, 80), Color(255, 112, 229, 158)};
        return {Color(255, 229, 240, 247), Color(255, 214, 228, 239), Color(255, 25, 32, 40),
            Color(255, 103, 117, 130), Color(255, 25, 32, 40), Color(255, 218, 232, 242), Color(255, 218, 230, 239),
            Color(255, 128, 177, 235), Color(255, 222, 236, 245), Color(255, 246, 251, 255), Color(255, 103, 226, 153)};
    }
    if (app.dark) return {Color(255, 28, 30, 36), Color(255, 58, 61, 72), Color(255, 238, 239, 244),
        Color(255, 163, 168, 180), Color(255, 217, 220, 227), Color(255, 45, 48, 58), Color(255, 58, 61, 72),
        Color(255, 123, 135, 255), Color(255, 45, 48, 58), Color(255, 45, 48, 58), Color(255, 92, 214, 140)};
    return {Color(255, 253, 253, 254), Color(255, 221, 224, 231), Color(255, 28, 30, 35),
        Color(255, 100, 105, 117), Color(255, 48, 52, 59), Color(255, 238, 240, 246), Color(255, 230, 232, 238),
        Color(255, 92, 104, 240), Color(255, 238, 240, 246), Color(255, 238, 240, 246), Color(255, 55, 190, 116)};
}

void rounded_rect(Graphics& graphics, Brush& brush, Pen* pen, RectF rect, float radius) {
    GraphicsPath path;
    const float diameter = radius * 2;
    path.AddArc(rect.X, rect.Y, diameter, diameter, 180, 90);
    path.AddArc(rect.GetRight() - diameter, rect.Y, diameter, diameter, 270, 90);
    path.AddArc(rect.GetRight() - diameter, rect.GetBottom() - diameter, diameter, diameter, 0, 90);
    path.AddArc(rect.X, rect.GetBottom() - diameter, diameter, diameter, 90, 90);
    path.CloseFigure();
    graphics.FillPath(&brush, &path);
    if (pen) graphics.DrawPath(pen, &path);
}

void text(Graphics& graphics, const std::wstring& value, float size, int style, Color color, RectF rect, StringAlignment alignment = StringAlignmentNear) {
    FontFamily family(L"Microsoft YaHei UI");
    Font font(&family, size * app.dpi / 96.0f, style, UnitPixel);
    SolidBrush brush(color);
    StringFormat format;
    format.SetAlignment(alignment);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    graphics.DrawString(value.c_str(), -1, &font, rect, &format, &brush);
}

Rect button_rect(int index) {
    const int start = is_plus_layout() ? kPlusButtonStart : kButtonStart;
    const int top = is_plus_layout() ? kPlusButtonTop : kButtonTop;
    return Rect(dip(start + index * 30), dip(top), dip(kButtonSize), dip(kButtonSize));
}

void draw_icon(Graphics& graphics, int index, Rect rect, Color color) {
    Pen pen(color, std::max(1.2f, 1.5f * app.dpi / 96.0f));
    pen.SetStartCap(LineCapRound); pen.SetEndCap(LineCapRound); pen.SetLineJoin(LineJoinRound);
    const float cx = rect.X + rect.Width / 2.0f, cy = rect.Y + rect.Height / 2.0f;
    if (index == 0) {
        if (is_plus_layout()) {
            SolidBrush status(color);
            graphics.FillEllipse(&status, cx - static_cast<float>(dip(4)), cy - static_cast<float>(dip(4)), static_cast<float>(dip(8)), static_cast<float>(dip(8)));
            return;
        }
        if (app.dark) {
            graphics.DrawEllipse(&pen, cx - static_cast<float>(dip(3)), cy - static_cast<float>(dip(3)), static_cast<float>(dip(6)), static_cast<float>(dip(6)));
            for (int angle = 0; angle < 360; angle += 45) {
                const double r = angle * 3.1415926535 / 180;
                graphics.DrawLine(&pen, static_cast<float>(cx + std::cos(r) * dip(6)), static_cast<float>(cy + std::sin(r) * dip(6)), static_cast<float>(cx + std::cos(r) * dip(8)), static_cast<float>(cy + std::sin(r) * dip(8)));
            }
        } else {
            GraphicsPath crescent;
            crescent.StartFigure();
            crescent.AddBezier(
                PointF(cx + dip(1.5f), cy - dip(6.5f)), PointF(cx - dip(5.5f), cy - dip(6.0f)),
                PointF(cx - dip(7.0f), cy + dip(4.5f)), PointF(cx + dip(1.0f), cy + dip(6.5f)));
            crescent.AddBezier(
                PointF(cx + dip(1.0f), cy + dip(6.5f)), PointF(cx - dip(2.0f), cy + dip(3.5f)),
                PointF(cx - dip(1.5f), cy - dip(2.5f)), PointF(cx + dip(1.5f), cy - dip(6.5f)));
            crescent.CloseFigure();
            Pen moon_pen(color, std::max(1.0f, 1.25f * app.dpi / 96.0f));
            moon_pen.SetLineJoin(LineJoinRound);
            graphics.DrawPath(&moon_pen, &crescent);
        }
    } else if (index == 1) {
        GraphicsState state = graphics.Save();
        graphics.TranslateTransform(cx, cy);
        graphics.RotateTransform(app.refresh_angle);
        graphics.TranslateTransform(-cx, -cy);
        Pen refresh_pen(color, std::max(1.0f, 1.2f * app.dpi / 96.0f));
        refresh_pen.SetStartCap(LineCapRound); refresh_pen.SetEndCap(LineCapRound); refresh_pen.SetLineJoin(LineJoinRound);
        graphics.DrawArc(&refresh_pen, cx - static_cast<float>(dip(7)), cy - static_cast<float>(dip(7)), static_cast<float>(dip(14)), static_cast<float>(dip(14)), 30.0f, 300.0f);
        PointF points[] = {{cx + dip(4), cy - dip(7)}, {cx + dip(7), cy - dip(3)}, {cx + dip(3), cy - dip(2)}};
        graphics.DrawLines(&refresh_pen, points, 3);
        graphics.Restore(state);
    } else if (index == 2) {
        PointF points[] = {{cx-dip(3),cy-dip(7)},{cx+dip(3),cy-dip(7)},{cx+dip(2),cy-dip(2)},{cx+dip(6),cy+dip(2)},
            {cx+dip(6),cy+dip(3)},{cx+dip(1),cy+dip(3)},{cx,cy+dip(8)},{cx-dip(1),cy+dip(3)},{cx-dip(6),cy+dip(3)},{cx-dip(6),cy+dip(2)},{cx-dip(2),cy-dip(2)},{cx-dip(3),cy-dip(7)}};
        if (app.settings.topmost) {
            SolidBrush pin_fill(color);
            graphics.FillPolygon(&pin_fill, points, static_cast<int>(std::size(points)));
        } else {
            graphics.DrawLines(&pen, points, static_cast<int>(std::size(points)));
        }
    } else {
        graphics.DrawLine(&pen, cx-dip(5),cy-dip(5),cx+dip(5),cy+dip(5));
        graphics.DrawLine(&pen, cx+dip(5),cy-dip(5),cx-dip(5),cy+dip(5));
    }
}

std::wstring countdown_for(std::chrono::system_clock::time_point reset_at) {
    auto remaining = std::chrono::duration_cast<std::chrono::seconds>(reset_at - std::chrono::system_clock::now()).count();
    if (remaining <= 1) return L"即将重置";
    const auto days = remaining / 86400;
    const auto hours = (remaining % 86400) / 3600;
    const auto minutes = (remaining % 3600) / 60;
    const auto seconds = remaining % 60;
    if (days >= 1) return std::format(L"{}天 {}小时后重置", days, hours);
    if (hours >= 1) return std::format(L"{}小时 {}分钟后重置", hours, minutes);
    if (minutes >= 1) return std::format(L"{}分钟 {}秒后重置", minutes, seconds);
    return std::format(L"{}秒后重置", seconds);
}

std::wstring short_date(std::chrono::system_clock::time_point value) {
    const auto raw = std::chrono::system_clock::to_time_t(value);
    tm local{};
    localtime_s(&local, &raw);
    return std::format(L"{}/{}", local.tm_mon + 1, local.tm_mday);
}

std::wstring short_date_time(std::chrono::system_clock::time_point value) {
    const auto raw = std::chrono::system_clock::to_time_t(value);
    tm local{};
    localtime_s(&local, &raw);
    return std::format(L"{}/{} {:02}:{:02}", local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min);
}

std::wstring countdown_text() {
    if (!app.quota.weekly_reset_at) return L"重置时间未知";
    return countdown_for(*app.quota.weekly_reset_at);
}

std::wstring plus_reset_text() {
    if (!app.quota.primary_window || !app.quota.primary_window->reset_at) return L"重置时间未知";
    return countdown_for(*app.quota.primary_window->reset_at) + L" · " + short_date_time(*app.quota.primary_window->reset_at);
}

std::optional<double> compact_remaining_percent() {
    if (is_plus_plan() && app.quota.primary_window && app.quota.primary_window->used_percent) {
        return std::clamp(100.0 - *app.quota.primary_window->used_percent, 0.0, 100.0);
    }
    if (!is_plus_plan() && app.quota.has_weekly_usage) {
        return app.quota.weekly_remaining_percent();
    }
    return std::nullopt;
}

void paint(HWND window) {
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(window, &ps);
    RECT client{}; GetClientRect(window, &client);
    HDC memory = CreateCompatibleDC(dc);
    HBITMAP bitmap = CreateCompatibleBitmap(dc, client.right, client.bottom);
    auto old = SelectObject(memory, bitmap);
    Graphics graphics(memory);
    graphics.SetSmoothingMode(SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    graphics.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    const bool is_plus = is_plus_plan();
    const bool second_ui = is_plus_layout();
    auto colors = palette();
    SolidBrush background(colors.window), hover(colors.hover), track(colors.progress_track), fill(colors.progress_fill), badge(colors.badge);
    graphics.Clear(colors.window);
    auto finish_paint = [&] {
        BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
        SelectObject(memory, old); DeleteObject(bitmap); DeleteDC(memory);
        EndPaint(window, &ps);
    };

    if (app.compact) {
        if (!app.dwm_rounded) {
            const float border_width = 1.0f;
            const float border_inset = border_width / 2.0f;
            Pen border(colors.border, border_width);
            rounded_rect(graphics, background, &border,
                RectF(border_inset, border_inset, client.right - border_width, client.bottom - border_width),
                static_cast<float>(dip(card_corner_diameter()) / 2.0f) - border_inset);
        }
        const auto remaining = compact_remaining_percent();
        const std::wstring value = remaining ? std::format(L"{:.0f}", *remaining) : L"--";
        text(graphics, value, 24, FontStyleBold, colors.primary,
            RectF(dip(3), dip(2), client.right - dip(6), client.bottom - dip(4)), StringAlignmentCenter);
        finish_paint();
        return;
    }

    if (!app.dwm_rounded && !second_ui) {
        const float border_width = 1.0f;
        const float border_inset = border_width / 2.0f;
        Pen border(colors.border, border_width);
        rounded_rect(graphics, background, &border,
            RectF(border_inset, border_inset, client.right - border_width, client.bottom - border_width),
            static_cast<float>(dip(card_corner_diameter()) / 2.0f) - border_inset);
    }

    if (second_ui) {
        text(graphics, L"CODEX · PLUS", 13, FontStyleBold, colors.primary, RectF(dip(28), dip(23), dip(160), dip(24)));
        text(graphics, L"5小时剩余", 12, FontStyleRegular, colors.secondary, RectF(dip(28), dip(48), dip(120), dip(22)));

        const Color status_color = app.refreshing ? Color(255, 236, 184, 78)
            : app.quota.status == quota::Status::normal ? colors.status : Color(255, 157, 173, 185);
        for (int i = 0; i < 3; ++i) {
            auto rect = button_rect(i);
            const bool pinned = i == 2 && app.settings.topmost;
            SolidBrush control(pinned ? Color(255, 105, 157, 222) : colors.control);
            graphics.FillEllipse(&control, static_cast<float>(rect.X), static_cast<float>(rect.Y), static_cast<float>(rect.Width), static_cast<float>(rect.Height));
            if (app.hover_button == i || app.pressed_button == i) {
                SolidBrush active_hover(colors.hover);
                graphics.FillEllipse(&active_hover, static_cast<float>(rect.X), static_cast<float>(rect.Y), static_cast<float>(rect.Width), static_cast<float>(rect.Height));
            }
            const Color icon_color = i == 0 ? status_color : (pinned ? Color(255, 255, 255, 255) : colors.icon);
            draw_icon(graphics, i, rect, icon_color);
        }

        const bool has_five_hour_usage = app.quota.primary_window && app.quota.primary_window->used_percent.has_value();
        const double five_hour_remaining = has_five_hour_usage
            ? std::clamp(100.0 - *app.quota.primary_window->used_percent, 0.0, 100.0) : 0.0;
        const std::wstring five_hour_number = has_five_hour_usage ? std::format(L"{:.0f}", five_hour_remaining) : L"--";
        text(graphics, five_hour_number, 52, FontStyleRegular, colors.primary, RectF(dip(28), dip(73), dip(110), dip(70)));
        text(graphics, L"%", 15, FontStyleBold, colors.primary, RectF(dip(98), dip(98), dip(28), dip(28)));
        rounded_rect(graphics, track, nullptr, RectF(dip(28.0f), dip(146.0f), dip(216.0f), dip(7.0f)), dip(4));
        if (has_five_hour_usage) rounded_rect(graphics, fill, nullptr, RectF(dip(28.0f), dip(146.0f), static_cast<float>(dip(216) * five_hour_remaining / 100.0), dip(7.0f)), dip(4));
        text(graphics, plus_reset_text(), 10, FontStyleRegular, colors.secondary, RectF(dip(28), dip(159), dip(216), dip(20)));

        const std::wstring weekly_label = app.quota.weekly_reset_at
            ? std::wstring(L"本周剩余 · 至 ") + short_date(*app.quota.weekly_reset_at) : L"本周剩余 · 日期未知";
        text(graphics, weekly_label, 12, FontStyleRegular, colors.secondary, RectF(dip(28), dip(183), dip(150), dip(22)));
        const std::wstring weekly_percentage = app.quota.has_weekly_usage
            ? std::format(L"{:.0f}%", app.quota.weekly_remaining_percent()) : L"--%";
        text(graphics, weekly_percentage, 24, FontStyleRegular, colors.primary, RectF(dip(176), dip(178), dip(68), dip(39)), StringAlignmentFar);

        const auto credit = std::format(L"{}张重置卡", app.quota.available_reset_credits);
        text(graphics, credit, 12, FontStyleRegular, colors.primary, RectF(dip(28), dip(215), dip(120), dip(23)));
    } else {
        text(graphics, L"Codex", 15, FontStyleBold, colors.primary, RectF(dip(17), dip(13), dip(150), dip(22)));
        text(graphics, app.quota.plan_type, 11, FontStyleRegular, colors.secondary, RectF(dip(17), dip(32), dip(160), dip(18)));
        for (int i = 0; i < 4; ++i) {
            auto rect = button_rect(i);
            if (app.hover_button == i || app.pressed_button == i) rounded_rect(graphics, hover, nullptr, RectF(static_cast<float>(rect.X), static_cast<float>(rect.Y), static_cast<float>(rect.Width), static_cast<float>(rect.Height)), dip(7));
            draw_icon(graphics, i, rect, colors.icon);
        }
        if (is_plus) {
            const bool has_five_hour_usage = app.quota.primary_window && app.quota.primary_window->used_percent.has_value();
            const double five_hour_remaining = has_five_hour_usage
                ? std::clamp(100.0 - *app.quota.primary_window->used_percent, 0.0, 100.0) : 0.0;
            text(graphics, L"5小时剩余", 12, FontStyleRegular, colors.secondary, RectF(dip(17), dip(66), dip(120), dip(35)));
            const std::wstring five_hour_percentage = has_five_hour_usage
                ? std::format(L"{:.0f}%", five_hour_remaining) : L"--%";
            text(graphics, five_hour_percentage, 29, FontStyleBold, colors.primary, RectF(dip(170), dip(59), dip(149), dip(42)), StringAlignmentFar);
            rounded_rect(graphics, track, nullptr, RectF(dip(17.0f), dip(107.0f), dip(302.0f), dip(8.0f)), dip(4));
            if (has_five_hour_usage) rounded_rect(graphics, fill, nullptr, RectF(dip(17.0f), dip(107.0f), static_cast<float>(dip(302) * five_hour_remaining / 100.0), dip(8.0f)), dip(4));
            const std::wstring weekly_percentage = app.quota.has_weekly_usage
                ? std::format(L"本周剩余 {:.0f}%", app.quota.weekly_remaining_percent()) : L"本周剩余 --%";
            text(graphics, weekly_percentage, 11, FontStyleRegular, colors.secondary, RectF(dip(17), dip(119), dip(216), dip(18)));
        } else {
            text(graphics, L"本周剩余", 12, FontStyleRegular, colors.secondary, RectF(dip(17), dip(66), dip(120), dip(35)));
            const std::wstring percentage = app.quota.has_weekly_usage
                ? std::format(L"{:.0f}%", app.quota.weekly_remaining_percent()) : L"--%";
            text(graphics, percentage, 29, FontStyleBold, colors.primary, RectF(dip(170), dip(59), dip(149), dip(42)), StringAlignmentFar);
            rounded_rect(graphics, track, nullptr, RectF(dip(17.0f), dip(107.0f), dip(302.0f), dip(8.0f)), dip(4));
            if (app.quota.has_weekly_usage) rounded_rect(graphics, fill, nullptr, RectF(dip(17.0f), dip(107.0f), static_cast<float>(dip(302) * app.quota.weekly_remaining_percent() / 100.0), dip(8.0f)), dip(4));
        }
        auto credit = std::format(L"重置卡 {}", app.quota.available_reset_credits);
        const float badge_width = dip(76.0f);
        rounded_rect(graphics, badge, nullptr, RectF(dip(243.0f), dip(139.0f), badge_width, dip(25.0f)), dip(7));
        text(graphics, credit, 11, FontStyleBold, colors.primary, RectF(dip(247.0f), dip(139.0f), dip(68.0f), dip(25.0f)), StringAlignmentCenter);
        text(graphics, countdown_text(), 12, FontStyleRegular, colors.primary, RectF(dip(17.0f), dip(137.0f), dip(216.0f), dip(28.0f)));
    }

    finish_paint();
}

void apply_theme() {
    app.dark = _wcsicmp(app.settings.theme.c_str(), L"Dark") == 0
        || (_wcsicmp(app.settings.theme.c_str(), L"System") == 0 && quota::system_uses_dark_theme());
    BOOL dark = app.dark;
    DwmSetWindowAttribute(app.window, 20, &dark, sizeof(dark));
    auto colors = palette();
    const COLORREF border_color = is_plus_layout() ? static_cast<COLORREF>(0xFFFFFFFE)
        : RGB(colors.border.GetRed(), colors.border.GetGreen(), colors.border.GetBlue());
    DwmSetWindowAttribute(app.window, kDwmBorderColor, &border_color, sizeof(border_color));
    InvalidateRect(app.window, nullptr, FALSE);
}

void set_topmost(bool enabled) {
    app.settings.topmost = enabled;
    SetWindowPos(app.window, enabled ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    quota::save_settings(app.settings);
    InvalidateRect(app.window, nullptr, FALSE);
}

void save_position() {
    RECT rect{}; if (!GetWindowRect(app.window, &rect)) return;
    app.settings.window_left = rect.left; app.settings.window_top = rect.top;
    quota::save_settings(app.settings);
}

void resize_for_layout();

bool cursor_in_window() {
    POINT point{};
    RECT rect{};
    return GetCursorPos(&point) && GetWindowRect(app.window, &rect) && PtInRect(&rect, point);
}

void cancel_collapse_timer() { KillTimer(app.window, kCollapseTimer); }

void schedule_collapse() {
    if (!app.settings.auto_collapse || app.compact || app.moving || app.context_menu_open || cursor_in_window()) return;
    SetTimer(app.window, kCollapseTimer, kCollapseDelayMilliseconds, nullptr);
}

void expand_card() {
    cancel_collapse_timer();
    if (!app.compact) return;
    app.compact = false;
    resize_for_layout();
    apply_window_corners(app.window);
    if (app.refreshing) SetTimer(app.window, kRefreshAnimationTimer, 40, nullptr);
    InvalidateRect(app.window, nullptr, FALSE);
}

void collapse_card() {
    cancel_collapse_timer();
    if (app.compact) return;
    KillTimer(app.window, kRefreshAnimationTimer);
    app.compact = true;
    resize_for_layout();
    apply_window_corners(app.window);
    InvalidateRect(app.window, nullptr, FALSE);
}

void set_auto_collapse(bool enabled) {
    app.settings.auto_collapse = enabled;
    quota::save_settings(app.settings);
    if (!enabled) {
        cancel_collapse_timer();
        expand_card();
    } else {
        schedule_collapse();
    }
}

void toggle_visibility() {
    if (IsWindowVisible(app.window)) { save_position(); ShowWindow(app.window, SW_HIDE); }
    else {
        if (app.settings.auto_collapse) collapse_card();
        ShowWindow(app.window, SW_SHOWNOACTIVATE); SetForegroundWindow(app.window);
    }
}

void post_refresh_result(quota::RefreshResult result) {
    auto payload = std::make_unique<quota::RefreshResult>(std::move(result));
    PostMessageW(app.window, kRefreshDone, 0, reinterpret_cast<LPARAM>(payload.release()));
}

void start_refresh(quota::RefreshPart part) {
    app.refresh_angle = 0;
    if (!app.compact) SetTimer(app.window, kRefreshAnimationTimer, 40, nullptr);
    InvalidateRect(app.window, nullptr, FALSE);
    app.refreshing = true;
    app.quota.status = quota::Status::refreshing;
    app.quota.status_message = L"正在刷新";
    std::thread([part] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        auto auth = quota::load_auth();
        if (!auth) {
            quota::RefreshResult result;
            result.data.status = quota::Status::not_logged_in;
            result.data.status_message = L"未登录 Codex";
            post_refresh_result(std::move(result));
        } else if (part == quota::RefreshPart::combined) {
            auto result = quota::refresh_quota(*auth, [](quota::RefreshResult partial) {
                post_refresh_result(std::move(partial));
            });
            post_refresh_result(std::move(result));
        } else if (part == quota::RefreshPart::usage) {
            post_refresh_result(quota::refresh_usage(*auth));
        } else {
            post_refresh_result(quota::refresh_reset_credits(*auth));
        }
    }).detach();
}

void begin_refresh() {
    if (app.refreshing) {
        app.manual_refresh_pending = true;
        return;
    }
    start_refresh(quota::RefreshPart::combined);
}

void begin_auto_refresh(quota::RefreshPart part) {
    if (app.refreshing) return;
    start_refresh(part);
}

HMENU create_menu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, cmd_toggle, IsWindowVisible(app.window) ? L"隐藏" : L"显示");
    AppendMenuW(menu, MF_STRING, cmd_refresh, L"刷新额度");
    AppendMenuW(menu, MF_STRING, cmd_theme, app.dark ? L"切换到浅色主题" : L"切换到深色主题");
    AppendMenuW(menu, MF_STRING | (is_plus_plan() ? 0 : MF_GRAYED), cmd_ui,
        is_plus_plan() ? (is_plus_layout() ? L"切换到旧版 UI" : L"切换到第二套 UI") : L"UI 切换（仅 Plus）");
    AppendMenuW(menu, MF_STRING | (app.settings.auto_collapse ? MF_CHECKED : 0), cmd_auto_collapse, L"自动收起（移出 2 秒）");
    AppendMenuW(menu, MF_STRING | (app.settings.topmost ? MF_CHECKED : 0), cmd_topmost, L"固定在最上层");
    AppendMenuW(menu, MF_STRING | (quota::startup_enabled() ? MF_CHECKED : 0), cmd_startup, L"开机启动");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, cmd_exit, L"退出");
    return menu;
}

void execute_command(UINT command) {
    if (command == cmd_toggle) toggle_visibility();
    else if (command == cmd_refresh) begin_refresh();
    else if (command == cmd_theme) {
        app.settings.theme = quota::next_theme(app.settings.theme, app.dark); quota::save_settings(app.settings); apply_theme();
    } else if (command == cmd_ui && is_plus_plan()) {
        app.settings.ui_variant = is_plus_layout() ? L"Classic" : L"Second";
        quota::save_settings(app.settings);
        resize_for_layout();
        apply_theme();
    } else if (command == cmd_auto_collapse) {
        set_auto_collapse(!app.settings.auto_collapse);
    } else if (command == cmd_topmost) set_topmost(!app.settings.topmost);
    else if (command == cmd_startup) {
        wchar_t path[MAX_PATH]{}; GetModuleFileNameW(nullptr, path, MAX_PATH);
        quota::set_startup_enabled(!quota::startup_enabled(), path);
    } else if (command == cmd_exit) {
        app.explicit_exit = true; save_position(); DestroyWindow(app.window);
    }
}

void show_context_menu() {
    cancel_collapse_timer();
    app.context_menu_open = true;
    auto menu = create_menu();
    POINT point{}; GetCursorPos(&point); SetForegroundWindow(app.window);
    auto command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, app.window, nullptr);
    DestroyMenu(menu);
    app.context_menu_open = false;
    if (command) execute_command(command);
    schedule_collapse();
}

int hit_button(POINT point) {
    for (int i = 0; i < card_button_count(); ++i) { auto rect = button_rect(i); if (rect.Contains(point.x, point.y)) return i; }
    return -1;
}

void constrain_to_work_area(RECT& rect) {
    HMONITOR monitor = MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)}; GetMonitorInfoW(monitor, &info);
    const int width = rect.right - rect.left, height = rect.bottom - rect.top;
    rect.left = std::clamp(rect.left, info.rcWork.left, info.rcWork.right - width);
    rect.top = std::clamp(rect.top, info.rcWork.top, info.rcWork.bottom - height);
    rect.right = rect.left + width; rect.bottom = rect.top + height;
}

void resize_for_layout() {
    RECT current{};
    if (!GetWindowRect(app.window, &current)) return;
    const int width = dip(card_logical_width()), height = dip(card_logical_height());
    if (current.right - current.left == width && current.bottom - current.top == height) return;
    HMONITOR monitor = MonitorFromRect(&current, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return;
    const bool keep_left = current.left - info.rcWork.left <= info.rcWork.right - current.right;
    const bool keep_top = current.top - info.rcWork.top <= info.rcWork.bottom - current.bottom;
    RECT next{
        keep_left ? current.left : current.right - width,
        keep_top ? current.top : current.bottom - height,
        0, 0};
    next.right = next.left + width;
    next.bottom = next.top + height;
    constrain_to_work_area(next);
    SetWindowPos(app.window, nullptr, next.left, next.top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    apply_window_corners(app.window);
}

void snap_to_nearest_corner_if_outside() {
    RECT rect{}; if (!GetWindowRect(app.window, &rect)) return;
    HMONITOR monitor = MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)}; if (!GetMonitorInfoW(monitor, &info)) return;
    if (rect.left >= info.rcWork.left && rect.top >= info.rcWork.top
        && rect.right <= info.rcWork.right && rect.bottom <= info.rcWork.bottom) return;

    const int width = rect.right - rect.left, height = rect.bottom - rect.top;
    const int center_x = rect.left + width / 2, center_y = rect.top + height / 2;
    const int work_center_x = info.rcWork.left + (info.rcWork.right - info.rcWork.left) / 2;
    const int work_center_y = info.rcWork.top + (info.rcWork.bottom - info.rcWork.top) / 2;
    const int left = center_x < work_center_x ? info.rcWork.left : info.rcWork.right - width;
    const int top = center_y < work_center_y ? info.rcWork.top : info.rcWork.bottom - height;
    SetWindowPos(app.window, nullptr, left, top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_CREATE: {
        app.window = window;
        app.dpi = GetDpiForWindow(window);
        apply_window_corners(window);
        apply_theme(); set_topmost(app.settings.topmost);
        app.icon = create_app_icon();
        app.tray.cbSize = sizeof(app.tray); app.tray.hWnd = window; app.tray.uID = 1;
        app.tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP; app.tray.uCallbackMessage = kTrayMessage; app.tray.hIcon = app.icon;
        wcscpy_s(app.tray.szTip, L"CodexQuotaCard"); Shell_NotifyIconW(NIM_ADD, &app.tray);
        SetTimer(window, kSecondTimer, 1000, nullptr);
        SetTimer(window, kRefreshTimer, app.settings.refresh_interval_seconds * 1000, nullptr);
        SetTimer(window, kResetCreditsTimer, kResetCreditsIntervalSeconds * 1000, nullptr);
        app.compact = app.settings.auto_collapse;
        resize_for_layout();
        begin_refresh(); return 0;
    }
    case WM_PAINT: paint(window); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_NCHITTEST: {
        auto result = DefWindowProcW(window, message, wparam, lparam);
        if (app.compact) {
            expand_card();
            return HTCAPTION;
        }
        if (result == HTCLIENT) {
            POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)}; ScreenToClient(window, &point);
            if (point.y < dip(58) && hit_button(point) < 0) return HTCAPTION;
        }
        return result;
    }
    case WM_MOUSEMOVE: {
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        if (app.compact) expand_card();
        cancel_collapse_timer();
        int hover = hit_button(point);
        if (hover != app.hover_button) { app.hover_button = hover; InvalidateRect(window, nullptr, FALSE); }
        TRACKMOUSEEVENT event{sizeof(event), TME_LEAVE, window, 0}; TrackMouseEvent(&event); return 0;
    }
    case WM_MOUSELEAVE:
        app.hover_button = -1; InvalidateRect(window, nullptr, FALSE); schedule_collapse(); return 0;
    case WM_NCMOUSEMOVE: {
        if (app.compact) expand_card();
        cancel_collapse_timer();
        TRACKMOUSEEVENT event{sizeof(event), TME_NONCLIENT | TME_LEAVE, window, 0}; TrackMouseEvent(&event);
        return 0;
    }
    case WM_NCMOUSELEAVE:
        schedule_collapse(); return 0;
    case WM_ENTERSIZEMOVE:
        app.moving = true; cancel_collapse_timer(); return 0;
    case WM_EXITSIZEMOVE:
        app.moving = false; snap_to_nearest_corner_if_outside(); save_position(); schedule_collapse(); return 0;
    case WM_LBUTTONDOWN: {
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)}; app.pressed_button = hit_button(point);
        if (app.pressed_button >= 0) { SetCapture(window); InvalidateRect(window, nullptr, FALSE); } return 0;
    }
    case WM_LBUTTONUP: {
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)}; int released = hit_button(point), pressed = app.pressed_button;
        app.pressed_button = -1; ReleaseCapture(); InvalidateRect(window, nullptr, FALSE);
        if (released == pressed && pressed >= 0) {
            if (pressed == 0) execute_command(cmd_theme); else if (pressed == 1) execute_command(cmd_refresh);
            else if (pressed == 2) execute_command(cmd_topmost); else if (pressed == 3) toggle_visibility();
        } return 0;
    }
    case WM_RBUTTONUP: show_context_menu(); return 0;
    case WM_TIMER:
        if (wparam == kSecondTimer) InvalidateRect(window, nullptr, FALSE);
        else if (wparam == kRefreshTimer) begin_auto_refresh(quota::RefreshPart::usage);
        else if (wparam == kResetCreditsTimer) begin_auto_refresh(quota::RefreshPart::reset_credits);
        else if (wparam == kCollapseTimer) {
            cancel_collapse_timer();
            if (app.settings.auto_collapse && !app.compact && !app.moving && !app.context_menu_open && !cursor_in_window()) collapse_card();
        }
        else if (wparam == kRefreshAnimationTimer) {
            app.refresh_angle += 36.0f;
            if (app.refresh_angle >= 360.0f) {
                app.refresh_angle = 0;
                KillTimer(window, kRefreshAnimationTimer);
            }
            auto rect = button_rect(1);
            RECT dirty{rect.X, rect.Y, rect.GetRight(), rect.GetBottom()};
            InvalidateRect(window, &dirty, FALSE);
        }
        return 0;
    case kRefreshDone: {
        std::unique_ptr<quota::RefreshResult> result(reinterpret_cast<quota::RefreshResult*>(lparam));
        const bool was_plus = is_plus_layout();
        quota::merge_refresh_result(app.quota, *result);
        if (was_plus != is_plus_layout()) {
            resize_for_layout();
            apply_theme();
        }
        if (result->is_final) {
            app.refreshing = false;
            if (app.manual_refresh_pending) {
                app.manual_refresh_pending = false;
                start_refresh(quota::RefreshPart::combined);
            }
        }
        InvalidateRect(window, nullptr, FALSE); return 0;
    }
    case kTrayMessage:
        if (LOWORD(lparam) == WM_LBUTTONDBLCLK) toggle_visibility();
        else if (LOWORD(lparam) == WM_RBUTTONUP || LOWORD(lparam) == WM_CONTEXTMENU) show_context_menu();
        return 0;
    case WM_SETTINGCHANGE:
        if (_wcsicmp(app.settings.theme.c_str(), L"System") == 0) apply_theme(); return 0;
    case WM_DPICHANGED: {
        app.dpi = HIWORD(wparam); auto suggested = reinterpret_cast<RECT*>(lparam);
        SetWindowPos(window, nullptr, suggested->left, suggested->top, dip(card_logical_width()), dip(card_logical_height()), SWP_NOZORDER | SWP_NOACTIVATE);
        apply_window_corners(window); return 0;
    }
    case WM_CLOSE:
        if (!app.explicit_exit) { save_position(); ShowWindow(window, SW_HIDE); return 0; }
        break;
    case WM_DESTROY:
        KillTimer(window, kSecondTimer); KillTimer(window, kRefreshTimer); KillTimer(window, kResetCreditsTimer); KillTimer(window, kRefreshAnimationTimer); KillTimer(window, kCollapseTimer); Shell_NotifyIconW(NIM_DELETE, &app.tray);
        if (app.icon) { DestroyIcon(app.icon); app.icon = nullptr; }
        PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    app.instance = instance;
    app.mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (!app.mutex || GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    GdiplusStartupInput input; GdiplusStartup(&app.gdiplus_token, &input, nullptr);
    app.settings = quota::load_settings();

    WNDCLASSEXW window_class{sizeof(window_class)};
    window_class.lpfnWndProc = window_proc; window_class.hInstance = instance; window_class.lpszClassName = kClassName; window_class.style = 0;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW); window_class.hbrBackground = nullptr;
    RegisterClassExW(&window_class);

    app.dpi = GetDpiForSystem();
    int x = app.settings.window_left.value_or(CW_USEDEFAULT), y = app.settings.window_top.value_or(CW_USEDEFAULT);
    RECT rect{x, y, x == CW_USEDEFAULT ? x : x + dip(full_card_logical_width()), y == CW_USEDEFAULT ? y : y + dip(full_card_logical_height())};
    if (x != CW_USEDEFAULT) constrain_to_work_area(rect);
    HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | (app.settings.topmost ? WS_EX_TOPMOST : 0), kClassName, L"CodexQuotaCard",
        WS_POPUP, x == CW_USEDEFAULT ? CW_USEDEFAULT : rect.left, y == CW_USEDEFAULT ? CW_USEDEFAULT : rect.top,
        dip(card_logical_width()), dip(card_logical_height()), nullptr, nullptr, instance, nullptr);
    if (!window) return 1;
    ShowWindow(window, SW_SHOWNOACTIVATE); UpdateWindow(window);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageW(&message); }
    GdiplusShutdown(app.gdiplus_token);
    if (app.mutex) { ReleaseMutex(app.mutex); CloseHandle(app.mutex); }
    return static_cast<int>(message.wParam);
}
