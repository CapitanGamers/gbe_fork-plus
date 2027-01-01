#include "game_launch.h"
#include "common_helpers/peer_endpoints.hpp"

#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <dwmapi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <future>
#include <optional>
#include <thread>

namespace {

namespace fs = std::filesystem;
namespace launcher = steamem_launcher;
namespace peers = steamem_peers;

#ifdef STEAMEM_EPIC_LAN
constexpr bool epic_lan = true;
constexpr auto app_title = L"Epic LAN";
constexpr auto brand_subtitle = L"ANYEM · EOS · PROS · OFFLINE P2P";

constexpr COLORREF background          = RGB(11, 15, 25);
constexpr COLORREF header_bg           = RGB(15, 21, 35);
constexpr COLORREF sidebar_bg          = RGB(13, 19, 32);
constexpr COLORREF panel               = RGB(19, 28, 45);
constexpr COLORREF panel_alt           = RGB(14, 22, 36);
constexpr COLORREF input_bg            = RGB(11, 17, 29);
constexpr COLORREF edge                = RGB(38, 55, 82);
constexpr COLORREF edge_subtle         = RGB(27, 40, 61);
constexpr COLORREF btn_secondary       = RGB(27, 40, 62);
constexpr COLORREF btn_secondary_hover = RGB(38, 56, 86);
constexpr COLORREF btn_secondary_down  = RGB(47, 69, 104);
constexpr COLORREF nav_hover           = RGB(21, 32, 52);
constexpr COLORREF nav_selected        = RGB(24, 40, 66);
constexpr COLORREF row_selected        = RGB(22, 45, 76);
constexpr COLORREF row_alt             = RGB(14, 21, 35);
constexpr COLORREF accent              = RGB(56, 189, 248);
constexpr COLORREF accent_hover        = RGB(96, 207, 252);
constexpr COLORREF accent_down         = RGB(14, 165, 233);
constexpr COLORREF accent_dark_bg      = RGB(15, 42, 66);
#else
constexpr bool epic_lan = false;
constexpr auto app_title = L"AnyEm";
constexpr auto brand_subtitle = L"OFFLINE LAN & VPN RUNTIME";

constexpr COLORREF background          = RGB(13, 19, 29);
constexpr COLORREF header_bg           = RGB(17, 25, 37);
constexpr COLORREF sidebar_bg          = RGB(15, 22, 33);
constexpr COLORREF panel               = RGB(22, 32, 47);
constexpr COLORREF panel_alt           = RGB(16, 24, 37);
constexpr COLORREF input_bg            = RGB(13, 20, 31);
constexpr COLORREF edge                = RGB(44, 62, 84);
constexpr COLORREF edge_subtle         = RGB(31, 45, 63);
constexpr COLORREF btn_secondary       = RGB(31, 45, 64);
constexpr COLORREF btn_secondary_hover = RGB(42, 61, 86);
constexpr COLORREF btn_secondary_down  = RGB(52, 74, 103);
constexpr COLORREF nav_hover           = RGB(24, 35, 51);
constexpr COLORREF nav_selected        = RGB(27, 43, 62);
constexpr COLORREF row_selected        = RGB(24, 50, 66);
constexpr COLORREF row_alt             = RGB(16, 24, 36);
constexpr COLORREF accent              = RGB(94, 220, 210);
constexpr COLORREF accent_hover        = RGB(126, 232, 223);
constexpr COLORREF accent_down         = RGB(66, 192, 183);
constexpr COLORREF accent_dark_bg      = RGB(16, 48, 52);
#endif

constexpr COLORREF accent_text_dark = RGB(8, 15, 26);
constexpr COLORREF foreground       = RGB(241, 245, 249);
constexpr COLORREF muted            = RGB(148, 163, 184);
constexpr COLORREF dim_text         = RGB(100, 116, 139);
constexpr COLORREF success_color    = RGB(52, 211, 153);
constexpr COLORREF success_bg       = RGB(13, 43, 36);
constexpr COLORREF success_border   = RGB(26, 86, 70);
constexpr COLORREF warn_color       = RGB(251, 191, 36);
constexpr COLORREF error_color      = RGB(248, 113, 113);
constexpr COLORREF danger_hover     = RGB(153, 38, 48);

#if defined(_M_X64) || defined(_M_ARM64)
constexpr auto arch_badge_text = L"64-BIT";
#else
constexpr auto arch_badge_text = L"32-BIT";
#endif

constexpr UINT kEmSetCueBanner = 0x1501;
constexpr int kEpicLanIconId = 101;
constexpr wchar_t kPropOrigProc[] = L"SteamEMOrigWndProc";
constexpr wchar_t kPropHovered[]  = L"SteamEMBtnHovered";

enum class Page { Library, Peers, Activity };
enum Control {
    LibraryTab = 100, PeersTab, ActivityTab,
    PlayerNameEdit, SavePlayerName,
    Title, Subtitle, StatusLabel,
    OpenFolder, PickExecutable, GameList, GameName, GamePath, GameInfo, ArgumentsLabel, ArgumentsEdit, Launch,
    CopyLocalIp, PeerLabel, PeerEdit, PortLabel, PortEdit, AddPeer, PeerList, RemovePeer, PeerHelp,
    ActivityList, OpenLog, ClearLog, ControlEnd
};

constexpr auto nav_controls = std::array{LibraryTab, PeersTab, ActivityTab};
constexpr auto library_controls = std::array{OpenFolder, PickExecutable, GameList, GameName, GamePath, GameInfo,
                                             ArgumentsLabel, ArgumentsEdit, Launch};
constexpr auto peer_controls = std::array{CopyLocalIp, PeerLabel, PeerEdit, PortLabel, PortEdit, AddPeer, PeerList,
                                          RemovePeer, PeerHelp};
constexpr auto activity_controls = std::array{ActivityList, OpenLog, ClearLog};

struct ReleaseCom {
    void operator()(IUnknown *object) const noexcept { object->Release(); }
};

void enable_high_dpi_awareness()
{
    if (const HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using SetDpiCtxFn = BOOL(WINAPI *)(DPI_AWARENESS_CONTEXT);
        if (const auto set_ctx = reinterpret_cast<SetDpiCtxFn>(
                reinterpret_cast<void *>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")))) {
            if (set_ctx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return;
        }
    }
    SetProcessDPIAware();
}

UINT query_system_dpi()
{
    if (const HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using GetSysDpiFn = UINT(WINAPI *)();
        if (const auto get_dpi = reinterpret_cast<GetSysDpiFn>(
                reinterpret_cast<void *>(GetProcAddress(user32, "GetDpiForSystem")))) {
            const UINT dpi = get_dpi();
            if (dpi > 0) return dpi;
        }
    }
    const HDC dc = GetDC(nullptr);
    const int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return dpi > 0 ? static_cast<UINT>(dpi) : 96u;
}

UINT query_window_dpi(HWND hwnd)
{
    if (const HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using GetWndDpiFn = UINT(WINAPI *)(HWND);
        if (const auto get_dpi = reinterpret_cast<GetWndDpiFn>(
                reinterpret_cast<void *>(GetProcAddress(user32, "GetDpiForWindow")))) {
            const UINT dpi = get_dpi(hwnd);
            if (dpi > 0) return dpi;
        }
    }
    return query_system_dpi();
}

template <class Work>
auto run_in_background(Work work)
{
    std::packaged_task task(std::move(work));
    auto future = task.get_future();
    std::thread(std::move(task)).detach();
    return future;
}

std::wstring wide_text(std::string_view text)
{
    if (text.empty()) return {};
    const auto length = static_cast<int>(text.size());
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, nullptr, 0);
    if (!count) return L"Details unavailable";
    std::wstring result(count, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, result.data(), count);
    return result;
}

std::wstring control_text(HWND control)
{
    const int length = GetWindowTextLengthW(control);
    std::wstring result(static_cast<size_t>(length) + 1, L'\0');
    result.resize(GetWindowTextW(control, result.data(), length + 1));
    return result;
}

bool copy_text_to_clipboard(HWND owner, const std::wstring &text)
{
    if (text.empty() || !OpenClipboard(owner)) return false;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) {
        CloseClipboard();
        return false;
    }
    void *ptr = GlobalLock(mem);
    if (ptr) {
        std::memcpy(ptr, text.c_str(), bytes);
        GlobalUnlock(mem);
        SetClipboardData(CF_UNICODETEXT, mem);
    } else {
        GlobalFree(mem);
    }
    CloseClipboard();
    return ptr != nullptr;
}

fs::path activity_file()
{
    PWSTR path = nullptr;
    const auto result = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &path);
    fs::path file;
    if (SUCCEEDED(result)) file = fs::path(path) / L"SteamEM" / (epic_lan ? L"epic-lan.log" : L"launcher.log");
    CoTaskMemFree(path);
    return file;
}

fs::path endpoint_file()
{
    auto file = peers::default_file();
    if (epic_lan && !file.empty()) file.replace_filename(L"epic_lan_endpoints.txt");
    return file;
}

fs::path pick_path(HWND parent, bool folder)
{
    IFileOpenDialog *opened = nullptr;
    HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&opened));
    if (FAILED(result)) throw std::system_error(result, std::system_category(), "File picker");
    std::unique_ptr<IFileOpenDialog, ReleaseCom> dialog(opened);

    DWORD options = 0;
    dialog->GetOptions(&options);
    options |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
    if (folder) {
        options |= FOS_PICKFOLDERS;
        dialog->SetTitle(L"Choose a game folder");
    } else {
        options |= FOS_FILEMUSTEXIST;
        const COMDLG_FILTERSPEC filter{L"Windows executable", L"*.exe"};
        dialog->SetFileTypes(1, &filter);
        dialog->SetTitle(L"Choose the game's executable");
    }
    dialog->SetOptions(options);
    result = dialog->Show(parent);
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    if (FAILED(result)) throw std::system_error(result, std::system_category(), "File picker");

    IShellItem *item = nullptr;
    result = dialog->GetResult(&item);
    if (FAILED(result)) throw std::system_error(result, std::system_category(), "Selected path");
    std::unique_ptr<IShellItem, ReleaseCom> selected(item);
    PWSTR name = nullptr;
    result = selected->GetDisplayName(SIGDN_FILESYSPATH, &name);
    if (FAILED(result)) throw std::system_error(result, std::system_category(), "Selected path");
    fs::path picked(name);
    CoTaskMemFree(name);
    return picked;
}

void paint_rect(HDC dc, RECT rect, COLORREF color)
{
    const HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
}

void paint_round_box(HDC dc, RECT rect, int radius, COLORREF fill, COLORREF border)
{
    const HBRUSH brush = CreateSolidBrush(fill);
    const HPEN pen = CreatePen(PS_SOLID, 1, border);
    const HGDIOBJ old_brush = SelectObject(dc, brush);
    const HGDIOBJ old_pen = SelectObject(dc, pen);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(pen);
    DeleteObject(brush);
}

void paint_circle(HDC dc, int cx, int cy, int r, COLORREF color)
{
    const HBRUSH brush = CreateSolidBrush(color);
    const HPEN pen = CreatePen(PS_SOLID, 1, color);
    const HGDIOBJ old_brush = SelectObject(dc, brush);
    const HGDIOBJ old_pen = SelectObject(dc, pen);
    Ellipse(dc, cx - r, cy - r, cx + r, cy + r);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(pen);
    DeleteObject(brush);
}

bool is_secondary_helper_exe(std::wstring_view name)
{
    std::wstring lower(name);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return lower.find(L"crash") != std::wstring::npos ||
           lower.find(L"eosauth") != std::wstring::npos ||
           lower.find(L"unins") != std::wstring::npos ||
           lower.find(L"redist") != std::wstring::npos ||
           lower.find(L"report") != std::wstring::npos ||
           lower.find(L"epiclan") != std::wstring::npos ||
           lower.find(L"steamem") != std::wstring::npos;
}

LRESULT CALLBACK hover_button_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    const auto orig = reinterpret_cast<WNDPROC>(GetPropW(hwnd, kPropOrigProc));
    switch (msg) {
    case WM_SETCURSOR:
        if (IsWindowEnabled(hwnd)) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE:
        if (GetPropW(hwnd, kPropHovered) == nullptr) {
            SetPropW(hwnd, kPropHovered, reinterpret_cast<HANDLE>(1));
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (GetPropW(hwnd, kPropHovered) != nullptr) {
            RemovePropW(hwnd, kPropHovered);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_NCDESTROY:
        RemovePropW(hwnd, kPropHovered);
        RemovePropW(hwnd, kPropOrigProc);
        break;
    }
    return orig ? CallWindowProcW(orig, hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK focus_frame_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    const auto orig = reinterpret_cast<WNDPROC>(GetPropW(hwnd, kPropOrigProc));
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
        if (const HWND parent = GetParent(hwnd)) {
            InvalidateRect(parent, nullptr, FALSE);
        }
    } else if (msg == WM_NCDESTROY) {
        RemovePropW(hwnd, kPropOrigProc);
    }
    return orig ? CallWindowProcW(orig, hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

void install_subclass(HWND hwnd, WNDPROC proc)
{
    if (!hwnd) return;
    const auto prev = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(proc)));
    if (prev) SetPropW(hwnd, kPropOrigProc, reinterpret_cast<HANDLE>(prev));
}

class App {
public:
    HWND window = nullptr;
    LRESULT handle(UINT message, WPARAM wparam, LPARAM lparam);

private:
    std::array<HWND, ControlEnd - LibraryTab> controls{};
    Page page = Page::Library;
    UINT dpi = 96;
    HFONT body_font = nullptr;
    HFONT small_font = nullptr;
    HFONT caps_font = nullptr;
    HFONT title_font = nullptr;
    HFONT strong_font = nullptr;
    HFONT brand_font = nullptr;
    HFONT mono_font = nullptr;
    HBRUSH panel_brush = nullptr;
    HBRUSH panel_alt_brush = nullptr;
    HBRUSH input_brush = nullptr;
    HBRUSH background_brush = nullptr;
    HBRUSH header_brush = nullptr;
    HICON brand_icon = nullptr;

    fs::path game_folder;
    std::vector<fs::path> games;
    fs::path selected_game;
    launcher::GameInfo selected_info{};
    fs::path scanned_folder;
    std::future<std::vector<fs::path>> scan;
    std::future<launcher::LaunchResult> launch;
    launcher::ProcessHandle process;
    DWORD process_id = 0;
    ULONGLONG started = 0;
    bool window_seen = false;
    bool window_timeout_reported = false;

    fs::path peer_file = endpoint_file();
    std::vector<peers::Endpoint> peer_list;
    std::optional<fs::file_time_type> peer_time;
    std::vector<std::wstring> local_ips;

    fs::path log_file = activity_file();
    bool status_error = false;

    // Cached control frame rects (in physical window pixels) for rounded input borders
    RECT player_edit_frame{};
    RECT args_edit_frame{};
    RECT game_list_frame{};
    RECT peer_edit_frame{};
    RECT port_edit_frame{};
    RECT peer_list_frame{};
    RECT activity_list_frame{};

    int x(int pixels) const { return MulDiv(pixels, dpi, 96); }
    HWND control(Control id) const { return controls[id - LibraryTab]; }
    void create(Control id, const wchar_t *class_name, const wchar_t *text, DWORD style, DWORD extended = 0);
    void create_window();
    void change_page(Page next);
    void layout();
    void paint();
    void paint_canvas(HDC dc, const RECT &bounds);
    void draw_button(const DRAWITEMSTRUCT &item) const;
    void draw_listbox_item(const DRAWITEMSTRUCT &item) const;
    void refresh_fonts();
    void update_list_heights();
    void status(const std::wstring &message, bool error = false);
    void log(const std::wstring &message);
    void save_player_profile();
    void refresh_local_ips();
    void copy_primary_ip();
    void choose_game(bool folder);
    void show_games();
    void select_game();
    void start_game();
    void poll();
    bool refresh_peers(bool force = false);
    void edit_peers(bool remove);
};

void App::create(Control id, const wchar_t *class_name, const wchar_t *text, DWORD style, DWORD extended)
{
    controls[id - LibraryTab] = CreateWindowExW(extended, class_name, text, WS_CHILD | style,
        0, 0, 0, 0, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
}

void App::create_window()
{
    dpi = query_window_dpi(window);
    panel_brush = CreateSolidBrush(panel);
    panel_alt_brush = CreateSolidBrush(panel_alt);
    input_brush = CreateSolidBrush(input_bg);
    background_brush = CreateSolidBrush(background);
    header_brush = CreateSolidBrush(header_bg);

    constexpr DWORD button = BS_OWNERDRAW | WS_TABSTOP;
    constexpr DWORD listbox = LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | LBS_NOTIFY | WS_TABSTOP | WS_VSCROLL;
    constexpr DWORD label = SS_NOPREFIX;

    create(LibraryTab, L"BUTTON", L"Game Library", button | WS_VISIBLE);
    create(PeersTab, L"BUTTON", epic_lan ? L"Peers & VPN" : L"LAN Peers", button | WS_VISIBLE);
    create(ActivityTab, L"BUTTON", L"Activity Log", button | WS_VISIBLE);

    const std::wstring initial_player = launcher::get_local_player_name();
    create(PlayerNameEdit, L"EDIT", initial_player.c_str(), ES_AUTOHSCROLL | WS_TABSTOP | WS_VISIBLE);
    SendMessageW(control(PlayerNameEdit), EM_SETLIMITTEXT, 32, 0);
    SendMessageW(control(PlayerNameEdit), kEmSetCueBanner, TRUE, reinterpret_cast<LPARAM>(L"Nickname"));
    create(SavePlayerName, L"BUTTON", L"Save", button | WS_VISIBLE);

    create(Title, L"STATIC", L"", label | WS_VISIBLE);
    create(Subtitle, L"STATIC", L"", label | WS_VISIBLE);
    create(StatusLabel, L"STATIC", L"Ready — Select an executable or game folder to begin.", label | SS_ENDELLIPSIS | WS_VISIBLE);

    create(OpenFolder, L"BUTTON", L"Scan Folder", button);
    create(PickExecutable, L"BUTTON", L"Pick .EXE", button);
    create(GameList, L"LISTBOX", L"", listbox);
    create(GameName, L"STATIC", L"No executable selected", label | SS_ENDELLIPSIS);
    create(GamePath, L"STATIC", L"Pick a game executable (e.g. SnowRunner.exe) to inspect its offline runtime.", label | SS_PATHELLIPSIS);
    create(GameInfo, L"STATIC", L"Architecture: —\r\nPlatform SDKs: —", label);
    create(ArgumentsLabel, L"STATIC", epic_lan ?
        L"Optional launch arguments ({endpoint} expands to selected server)" :
        L"Optional command-line launch arguments", label);
    create(ArgumentsEdit, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP);
    SendMessageW(control(ArgumentsEdit), kEmSetCueBanner, TRUE,
                 reinterpret_cast<LPARAM>(epic_lan ? L"Optional flags (e.g. -windowed  or  {endpoint})" : L"Optional launch flags..."));
    create(Launch, L"BUTTON", L"Launch Game", button);
    EnableWindow(control(Launch), FALSE);

    create(CopyLocalIp, L"BUTTON", L"Copy My IP", button);
    create(PeerLabel, L"STATIC", epic_lan ? L"Friend VPN / Server IPv4 Address" : L"Friend's LAN / VPN IPv4 Address", label);
    create(PeerEdit, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP);
    SendMessageW(control(PeerEdit), EM_SETLIMITTEXT, 48, 0);
    SendMessageW(control(PeerEdit), kEmSetCueBanner, TRUE, reinterpret_cast<LPARAM>(L"e.g. 26.45.12.8  or  192.168.1.20"));
    create(PortLabel, L"STATIC", epic_lan ? L"UDP Port (opt)" : L"UDP Port (opt)", label);
    create(PortEdit, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP);
    SendMessageW(control(PortEdit), EM_SETLIMITTEXT, 12, 0);
    SendMessageW(control(PortEdit), kEmSetCueBanner, TRUE, reinterpret_cast<LPARAM>(epic_lan ? L"55789" : L"47584"));
    create(AddPeer, L"BUTTON", epic_lan ? L"Add Endpoint" : L"Add Peer", button);
    create(PeerList, L"LISTBOX", L"", listbox);
    create(RemovePeer, L"BUTTON", L"Remove Selected", button);
    create(PeerHelp, L"STATIC", epic_lan ?
        L"Saved LAN & VPN peer addresses automatically synchronize across Epic Online Services (EOS P2P), PROS / Hydra5 (SnowRunner Co-op), and SteamEM." :
        L"Saved peer addresses synchronize live with the in-game Shift+Tab overlay, EOS P2P, and PROS / Hydra5.", label);
    EnableWindow(control(RemovePeer), FALSE);

    create(ActivityList, L"LISTBOX", L"", listbox | WS_HSCROLL);
    SendMessageW(control(ActivityList), LB_SETHORIZONTALEXTENT, 1800, 0);
    create(OpenLog, L"BUTTON", L"Open Log File", button);
    create(ClearLog, L"BUTTON", L"Clear View", button);
    std::error_code log_error;
    EnableWindow(control(OpenLog), !log_file.empty() && fs::is_regular_file(log_file, log_error));

    for (auto id : {LibraryTab, PeersTab, ActivityTab, SavePlayerName, OpenFolder, PickExecutable,
                    Launch, CopyLocalIp, AddPeer, RemovePeer, OpenLog, ClearLog}) {
        install_subclass(control(id), hover_button_proc);
    }
    for (auto id : {PlayerNameEdit, ArgumentsEdit, PeerEdit, PortEdit, GameList, PeerList, ActivityList}) {
        install_subclass(control(id), focus_frame_proc);
    }

    refresh_fonts();
    update_list_heights();
    refresh_local_ips();
    refresh_peers(true);
    change_page(Page::Library);
    SetTimer(window, 1, 250, nullptr);
}

void App::refresh_fonts()
{
    for (const auto f : {body_font, small_font, caps_font, title_font, strong_font, brand_font, mono_font}) {
        if (f) DeleteObject(f);
    }
    const auto make_font = [&](int height, int weight, const wchar_t *face = L"Segoe UI") {
        return CreateFontW(-x(height), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    };
    body_font   = make_font(14, FW_NORMAL);
    small_font  = make_font(12, FW_NORMAL);
    caps_font   = make_font(11, FW_BOLD);
    title_font  = make_font(27, FW_SEMIBOLD);
    strong_font = make_font(18, FW_SEMIBOLD);
    brand_font  = make_font(17, FW_BOLD);
    mono_font   = make_font(13, FW_NORMAL, L"Cascadia Mono");

    for (auto hwnd : controls) {
        if (hwnd) SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(body_font), FALSE);
    }
    SendMessageW(control(Title), WM_SETFONT, reinterpret_cast<WPARAM>(title_font), FALSE);
    SendMessageW(control(GameName), WM_SETFONT, reinterpret_cast<WPARAM>(strong_font), FALSE);
    SendMessageW(control(GamePath), WM_SETFONT, reinterpret_cast<WPARAM>(small_font), FALSE);
    SendMessageW(control(PeerHelp), WM_SETFONT, reinterpret_cast<WPARAM>(small_font), FALSE);

    if (epic_lan) {
        if (brand_icon) {
            DestroyIcon(brand_icon);
            brand_icon = nullptr;
        }
        const int icon_px = x(32);
        brand_icon = static_cast<HICON>(LoadImageW(
            GetModuleHandleW(nullptr),
            MAKEINTRESOURCEW(kEpicLanIconId),
            IMAGE_ICON,
            icon_px,
            icon_px,
            LR_DEFAULTCOLOR));
    }
    SendMessageW(control(ArgumentsLabel), WM_SETFONT, reinterpret_cast<WPARAM>(small_font), FALSE);
    SendMessageW(control(StatusLabel), WM_SETFONT, reinterpret_cast<WPARAM>(small_font), FALSE);
    SendMessageW(control(ActivityList), WM_SETFONT, reinterpret_cast<WPARAM>(mono_font), FALSE);
}

void App::update_list_heights()
{
    SendMessageW(control(GameList), LB_SETITEMHEIGHT, 0, x(34));
    SendMessageW(control(PeerList), LB_SETITEMHEIGHT, 0, x(34));
    SendMessageW(control(ActivityList), LB_SETITEMHEIGHT, 0, x(25));
}

void App::refresh_local_ips()
{
    local_ips = launcher::query_local_lan_vpn_ipv4();
    if (control(CopyLocalIp)) {
        EnableWindow(control(CopyLocalIp), !local_ips.empty());
    }
}

void App::copy_primary_ip()
{
    refresh_local_ips();
    if (local_ips.empty()) {
        status(L"No active LAN or VPN IPv4 adapter detected.", true);
        return;
    }
    // Prefer routed VPN addresses (26.x Radmin, 10.x/100.x Tailscale/WireGuard/ZeroTier, 172.x) when multiple exist
    std::wstring chosen = local_ips.front();
    for (const auto &ip : local_ips) {
        if (ip.rfind(L"26.", 0) == 0 || ip.rfind(L"100.", 0) == 0 || ip.rfind(L"10.", 0) == 0) {
            chosen = ip;
            break;
        }
    }
    if (copy_text_to_clipboard(window, chosen)) {
        status(L"Copied local IPv4 address " + chosen + L" to clipboard.");
    }
}

void App::save_player_profile()
{
    const std::wstring name = control_text(control(PlayerNameEdit));
    if (!launcher::save_local_player_name(name)) {
        status(L"Enter a non-empty player nickname first.", true);
        return;
    }
    const std::wstring resolved = launcher::get_local_player_name();
    SetWindowTextW(control(PlayerNameEdit), resolved.c_str());
    status(L"Player profile saved as '" + resolved + L"' (shared across EOS, PROS, and SteamEM).");
    log(L"Updated player nickname: " + resolved);
    InvalidateRect(window, nullptr, FALSE);
}

void App::change_page(Page next)
{
    page = next;
    const auto show = [&](const auto &group, bool visible) {
        for (auto id : group) ShowWindow(control(id), visible ? SW_SHOWNA : SW_HIDE);
    };
    show(library_controls, page == Page::Library);
    show(peer_controls, page == Page::Peers);
    show(activity_controls, page == Page::Activity);

    switch (page) {
    case Page::Library:
        SetWindowTextW(control(Title), epic_lan ? L"Epic & PROS Game Library" : L"SteamEM Game Library");
        SetWindowTextW(control(Subtitle), epic_lan ?
            L"Auto-deploys offline EOSSDK & PROS runtimes, backs up originals, and launches with -EpicPortal." :
            L"Inspect installed titles, verify experimental overlay settings, and launch offline LAN sessions.");
        break;
    case Page::Peers:
        SetWindowTextW(control(Title), epic_lan ? L"VPN Peers & Dedicated Servers" : L"Direct LAN & VPN Peers");
        SetWindowTextW(control(Subtitle), epic_lan ?
            L"Add friends' VPN IPv4 addresses for routed P2P discovery (Radmin, ZeroTier, Tailscale, WireGuard)." :
            L"Register direct unicast peer addresses for routed VPN discovery.");
        refresh_local_ips();
        refresh_peers(true);
        break;
    case Page::Activity:
        SetWindowTextW(control(Title), L"Runtime Activity & Diagnostics");
        SetWindowTextW(control(Subtitle), L"Live process creation, window detection, and session exit telemetry.");
        break;
    }
    layout();
    InvalidateRect(window, nullptr, FALSE);
    for (auto id : nav_controls) InvalidateRect(control(id), nullptr, FALSE);
}

void App::layout()
{
    RECT rect{};
    GetClientRect(window, &rect);
    const int width = MulDiv(rect.right, 96, dpi);
    const int height = MulDiv(rect.bottom, 96, dpi);

    const int sidebar_w = 216;
    const int left = sidebar_w + 22;
    const int right = width - 24;
    const int body_width = (std::max)(300, right - left);
    const int card_top = 158;
    const int footer_h = 38;
    const int card_bottom = height - footer_h - 16;
    const int card_h = (std::max)(220, card_bottom - card_top);

    const int split = left + (body_width - 16) * 48 / 100;
    const int right_card_left = split + 16;
    const int left_inner_w = (std::max)(120, split - left - 32);
    const int right_inner_x = right_card_left + 20;
    const int right_inner_w = (std::max)(140, right - right_card_left - 40);

    const auto place = [&](Control id, int sx, int sy, int sw, int sh) {
        MoveWindow(control(id), x(sx), x(sy), x((std::max)(0, sw)), x((std::max)(0, sh)), TRUE);
    };
    const auto make_frame = [&](int sx, int sy, int sw, int sh) {
        return RECT{x(sx), x(sy), x(sx + sw), x(sy + sh)};
    };

    // Header player profile bar (top-right)
    const int prof_right = right;
    const int save_w = 64;
    const int edit_w = 156;
    place(SavePlayerName, prof_right - save_w, 17, save_w, 30);
    player_edit_frame = make_frame(prof_right - save_w - 8 - edit_w, 17, edit_w, 30);
    place(PlayerNameEdit, prof_right - save_w - 8 - edit_w + 10, 23, edit_w - 20, 19);

    // Sidebar navigation
    place(LibraryTab, 14, 98, sidebar_w - 28, 42);
    place(PeersTab, 14, 146, sidebar_w - 28, 42);
    place(ActivityTab, 14, 194, sidebar_w - 28, 42);

    // Page header & bottom status bar
    place(Title, left, 80, body_width - 150, 38);
    place(Subtitle, left, 120, body_width, 22);
    place(StatusLabel, left + 18, height - footer_h + 10, body_width - 120, 20);

    // Library Page
    place(OpenFolder, left + 16, card_top + 42, 118, 34);
    place(PickExecutable, left + 142, card_top + 42, 116, 34);
    game_list_frame = make_frame(left + 16, card_top + 88, left_inner_w, card_h - 104);
    place(GameList, left + 18, card_top + 90, left_inner_w - 4, card_h - 108);

    place(GameName, right_inner_x, card_top + 44, right_inner_w, 26);
    place(GamePath, right_inner_x, card_top + 73, right_inner_w, 20);
    place(GameInfo, right_inner_x + 14, card_top + 114, right_inner_w - 28, 66);
    place(ArgumentsLabel, right_inner_x, card_top + 244, right_inner_w, 18);
    args_edit_frame = make_frame(right_inner_x, card_top + 266, right_inner_w, 36);
    place(ArgumentsEdit, right_inner_x + 10, card_top + 275, right_inner_w - 20, 19);
    place(Launch, right_inner_x, card_top + 320, right_inner_w, 44);

    // Peers / Servers Page
    place(CopyLocalIp, right - 134, card_top + 18, 114, 30);
    const int peer_form_y = card_top + 68;
    const int port_w = 114;
    const int add_w = 126;
    const int ip_w = (std::max)(140, body_width - 40 - port_w - add_w - 24);
    place(PeerLabel, left + 20, peer_form_y, ip_w, 18);
    peer_edit_frame = make_frame(left + 20, peer_form_y + 22, ip_w, 36);
    place(PeerEdit, left + 30, peer_form_y + 31, ip_w - 20, 19);

    place(PortLabel, left + 20 + ip_w + 12, peer_form_y, port_w, 18);
    port_edit_frame = make_frame(left + 20 + ip_w + 12, peer_form_y + 22, port_w, 36);
    place(PortEdit, left + 30 + ip_w + 12, peer_form_y + 31, port_w - 20, 19);

    place(AddPeer, right - 20 - add_w, peer_form_y + 22, add_w, 36);

    const int plist_top = peer_form_y + 72;
    const int plist_h = (std::max)(90, card_bottom - plist_top - 96);
    peer_list_frame = make_frame(left + 20, plist_top, body_width - 40, plist_h);
    place(PeerList, left + 22, plist_top + 2, body_width - 44, plist_h - 4);
    place(RemovePeer, left + 20, plist_top + plist_h + 12, 152, 34);
    place(PeerHelp, left + 20, plist_top + plist_h + 54, body_width - 40, 34);

    // Activity Page
    place(OpenLog, right - 244, card_top + 14, 118, 32);
    place(ClearLog, right - 118, card_top + 14, 98, 32);
    activity_list_frame = make_frame(left + 20, card_top + 56, body_width - 40, card_h - 74);
    place(ActivityList, left + 22, card_top + 58, body_width - 44, card_h - 78);
}

void App::paint_canvas(HDC dc, const RECT &bounds)
{
    FillRect(dc, &bounds, background_brush);
    SetBkMode(dc, TRANSPARENT);

    const int header_h = x(64);
    const int sidebar_w = x(216);
    const int footer_h = x(38);
    const int footer_top = bounds.bottom - footer_h;

    // 1. Top Header Bar & Left Sidebar Shell
    paint_rect(dc, RECT{0, 0, bounds.right, header_h}, header_bg);
    paint_rect(dc, RECT{0, header_h, sidebar_w, footer_top}, sidebar_bg);
    paint_rect(dc, RECT{0, footer_top, bounds.right, bounds.bottom}, header_bg);

    // Hairline structural dividers
    paint_rect(dc, RECT{0, header_h - 1, bounds.right, header_h}, edge_subtle);
    paint_rect(dc, RECT{sidebar_w - 1, header_h, sidebar_w, footer_top}, edge_subtle);
    paint_rect(dc, RECT{0, footer_top, bounds.right, footer_top + 1}, edge_subtle);

    // 2. Brand Emblem + Title + Subtitle (Top-Left)
    const RECT emblem{x(14), x(11), x(54), x(51)};
    if (epic_lan && brand_icon) {
        paint_round_box(dc, emblem, x(10), panel_alt, edge);
        const int icon_px = x(32);
        const int ix = emblem.left + (emblem.right - emblem.left - icon_px) / 2;
        const int iy = emblem.top + (emblem.bottom - emblem.top - icon_px) / 2;
        DrawIconEx(dc, ix, iy, brand_icon, icon_px, icon_px, 0, nullptr, DI_NORMAL);
    } else {
        paint_round_box(dc, emblem, x(10), accent_dark_bg, accent);
        paint_circle(dc, x(29), x(31), x(5), accent);
        paint_circle(dc, x(39), x(31), x(4), foreground);
    }

    HGDIOBJ old_font = SelectObject(dc, brand_font);
    SetTextColor(dc, foreground);
    RECT brand_rc{x(62), x(11), sidebar_w + x(80), x(34)};
    DrawTextW(dc, app_title, -1, &brand_rc, DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_NOPREFIX);

    SelectObject(dc, caps_font);
    SetTextColor(dc, accent);
    RECT sub_rc{x(62), x(34), sidebar_w + x(110), x(51)};
    DrawTextW(dc, brand_subtitle, -1, &sub_rc, DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_NOPREFIX);

    // 3. Top-Right Player Profile Frame
    const HWND focus = GetFocus();
    SelectObject(dc, caps_font);
    SetTextColor(dc, muted);
    RECT prof_lbl{player_edit_frame.left - x(72), x(17), player_edit_frame.left - x(10), x(47)};
    DrawTextW(dc, L"PLAYER", -1, &prof_lbl, DT_SINGLELINE | DT_RIGHT | DT_VCENTER | DT_NOPREFIX);
    paint_round_box(dc, player_edit_frame, x(7), input_bg, focus == control(PlayerNameEdit) ? accent : edge);

    // 4. Sidebar Section Label & Bottom Runtime Info Card
    SelectObject(dc, caps_font);
    SetTextColor(dc, dim_text);
    RECT nav_hdr{x(20), x(76), sidebar_w - x(16), x(94)};
    DrawTextW(dc, L"WORKSPACE", -1, &nav_hdr, DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_NOPREFIX);

    if (footer_top - x(128) > x(250)) {
        const RECT info_card{x(14), footer_top - x(120), sidebar_w - x(14), footer_top - x(14)};
        paint_round_box(dc, info_card, x(10), panel_alt, edge_subtle);

        SelectObject(dc, caps_font);
        SetTextColor(dc, accent);
        RECT ic_hdr{info_card.left + x(12), info_card.top + x(10), info_card.right - x(12), info_card.top + x(26)};
        DrawTextW(dc, epic_lan ? L"EPIC OFFLINE STACK" : L"ANYEM RUNTIME", -1, &ic_hdr, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        SelectObject(dc, small_font);
        SetTextColor(dc, foreground);
        RECT ic_l1{info_card.left + x(12), info_card.top + x(31), info_card.right - x(12), info_card.top + x(50)};
        DrawTextW(dc, epic_lan ? L"EOS · PROS · Local STUN" : L"Overlay: Shift + Tab", -1, &ic_l1, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        SetTextColor(dc, muted);
        RECT ic_l2{info_card.left + x(12), info_card.top + x(52), info_card.right - x(12), info_card.top + x(71)};
        DrawTextW(dc, epic_lan ? L"Ports: UDP 55789–55798" : L"Discovery: UDP 47584", -1, &ic_l2, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        RECT ic_l3{info_card.left + x(12), info_card.top + x(73), info_card.right - x(12), info_card.top + x(92)};
        const std::wstring peers_stat = L"Saved Peers: " + std::to_wstring(peer_list.size());
        DrawTextW(dc, peers_stat.c_str(), -1, &ic_l3, DT_SINGLELINE | DT_LEFT | DT_VCENTER);
    }

    // 5. Top-Right Live State Badge in Content Header
    const LONG left = sidebar_w + x(22);
    const LONG right = bounds.right - x(24);
    const LONG card_top = x(158);
    const LONG card_bottom = footer_top - x(16);

    const bool is_busy = scan.valid() || launch.valid();
    const bool is_running = static_cast<bool>(process);
    const COLORREF pill_fg = status_error ? error_color : (is_running ? success_color : (is_busy ? warn_color : accent));
    const COLORREF pill_bg = status_error ? RGB(48, 18, 24) : (is_running ? success_bg : accent_dark_bg);
    const COLORREF pill_bd = status_error ? error_color : (is_running ? success_border : edge);
    const std::wstring pill_txt = is_running
        ? (L"RUNNING · PID " + std::to_wstring(process_id))
        : (is_busy ? L"WORKING..." : (status_error ? L"ATTENTION" : L"READY"));

    RECT state_pill{right - x(142), x(84), right, x(112)};
    paint_round_box(dc, state_pill, x(14), pill_bg, pill_bd);
    paint_circle(dc, state_pill.left + x(14), (state_pill.top + state_pill.bottom) / 2, x(4), pill_fg);
    SelectObject(dc, caps_font);
    SetTextColor(dc, pill_fg);
    RECT state_txt_rc{state_pill.left + x(24), state_pill.top, state_pill.right - x(8), state_pill.bottom};
    DrawTextW(dc, pill_txt.c_str(), -1, &state_txt_rc, DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_NOPREFIX);

    // 6. Active Page Cards & Custom Rounded Input Containers
    if (page == Page::Library) {
        const LONG split = left + (right - left - x(16)) * 48 / 100;
        const LONG right_card_left = split + x(16);

        const RECT left_card{left, card_top, split, card_bottom};
        const RECT right_card{right_card_left, card_top, right, card_bottom};
        paint_round_box(dc, left_card, x(12), panel, edge);
        paint_round_box(dc, right_card, x(12), panel, edge);

        // Card section headers
        SelectObject(dc, caps_font);
        SetTextColor(dc, muted);
        RECT lh{left_card.left + x(16), left_card.top + x(14), left_card.right - x(16), left_card.top + x(32)};
        DrawTextW(dc, L"EXECUTABLES", -1, &lh, DT_SINGLELINE | DT_LEFT | DT_VCENTER);
        paint_rect(dc, RECT{left_card.left + 1, left_card.top + x(34), left_card.right - 1, left_card.top + x(35)}, edge_subtle);

        RECT rh{right_card.left + x(20), right_card.top + x(14), right_card.right - x(20), right_card.top + x(32)};
        DrawTextW(dc, L"TARGET & OFFLINE RUNTIME", -1, &rh, DT_SINGLELINE | DT_LEFT | DT_VCENTER);
        paint_rect(dc, RECT{right_card.left + 1, right_card.top + x(34), right_card.right - 1, right_card.top + x(35)}, edge_subtle);

        // Rounded ListBox & Edit frames
        paint_round_box(dc, game_list_frame, x(8), input_bg, focus == control(GameList) ? accent : edge_subtle);

        // Inner inspector summary card + readiness badge
        const RECT info_box{right_card.left + x(20), card_top + x(104), right_card.right - x(20), card_top + x(228)};
        paint_round_box(dc, info_box, x(9), panel_alt, edge_subtle);

        if (!selected_game.empty()) {
            const bool rdy = selected_info.runtime_ready;
            const RECT badge{info_box.left + x(12), info_box.bottom - x(36), info_box.right - x(12), info_box.bottom - x(10)};
            paint_round_box(dc, badge, x(6), rdy ? success_bg : input_bg, rdy ? success_border : edge_subtle);
            paint_circle(dc, badge.left + x(12), (badge.top + badge.bottom) / 2, x(3), rdy ? success_color : muted);
            SelectObject(dc, small_font);
            SetTextColor(dc, rdy ? success_color : muted);
            RECT btxt{badge.left + x(22), badge.top, badge.right - x(8), badge.bottom};
            const std::wstring bmsg = !selected_info.overlay_setting.empty()
                ? selected_info.overlay_setting
                : L"Standard Win32 executable (direct launch)";
            DrawTextW(dc, bmsg.c_str(), -1, &btxt, DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        }

        paint_round_box(dc, args_edit_frame, x(8), input_bg, focus == control(ArgumentsEdit) ? accent : edge);
    } else if (page == Page::Peers) {
        const RECT main_card{left, card_top, right, card_bottom};
        paint_round_box(dc, main_card, x(12), panel, edge);

        // Top Local IPv4 Banner inside Peers card
        const RECT ip_bar{left + x(16), card_top + x(12), right - x(16), card_top + x(54)};
        paint_round_box(dc, ip_bar, x(8), panel_alt, edge_subtle);

        SelectObject(dc, caps_font);
        SetTextColor(dc, accent);
        RECT ip_tag{ip_bar.left + x(14), ip_bar.top, ip_bar.left + x(132), ip_bar.bottom};
        DrawTextW(dc, L"YOUR LAN / VPN IP", -1, &ip_tag, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        std::wstring ip_summary;
        if (local_ips.empty()) {
            ip_summary = L"No active network adapter detected";
        } else {
            for (size_t i = 0; i < local_ips.size() && i < 4; ++i) {
                if (i > 0) ip_summary += L"   ·   ";
                ip_summary += local_ips[i];
            }
        }
        SelectObject(dc, body_font);
        SetTextColor(dc, foreground);
        RECT ip_val{ip_bar.left + x(138), ip_bar.top, right - x(146), ip_bar.bottom};
        DrawTextW(dc, ip_summary.c_str(), -1, &ip_val, DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

        paint_round_box(dc, peer_edit_frame, x(8), input_bg, focus == control(PeerEdit) ? accent : edge);
        paint_round_box(dc, port_edit_frame, x(8), input_bg, focus == control(PortEdit) ? accent : edge);
        paint_round_box(dc, peer_list_frame, x(8), input_bg, focus == control(PeerList) ? accent : edge_subtle);
    } else if (page == Page::Activity) {
        const RECT main_card{left, card_top, right, card_bottom};
        paint_round_box(dc, main_card, x(12), panel, edge);

        SelectObject(dc, caps_font);
        SetTextColor(dc, muted);
        RECT ah{left + x(20), card_top + x(18), right - x(260), card_top + x(42)};
        DrawTextW(dc, L"SESSION LAUNCH & PROCESS EVENTS", -1, &ah, DT_SINGLELINE | DT_LEFT | DT_VCENTER);

        paint_round_box(dc, activity_list_frame, x(8), input_bg, focus == control(ActivityList) ? accent : edge_subtle);
    }

    // 7. Footer Status Dot & Architecture Pill
    const COLORREF dot_col = status_error ? error_color : (is_running ? success_color : accent);
    paint_circle(dc, left + x(6), footer_top + footer_h / 2, x(4), dot_col);

    SelectObject(dc, caps_font);
    SetTextColor(dc, dim_text);
    RECT arch_rc{right - x(110), footer_top, right, bounds.bottom};
    const std::wstring footer_tag = std::wstring(app_title) + L" · " + arch_badge_text;
    DrawTextW(dc, footer_tag.c_str(), -1, &arch_rc, DT_SINGLELINE | DT_RIGHT | DT_VCENTER | DT_NOPREFIX);

    SelectObject(dc, old_font);
}

void App::paint()
{
    PAINTSTRUCT ps{};
    const HDC dc = BeginPaint(window, &ps);
    RECT bounds{};
    GetClientRect(window, &bounds);
    const int w = bounds.right - bounds.left;
    const int h = bounds.bottom - bounds.top;

    if (w > 0 && h > 0) {
        const HDC mem_dc = CreateCompatibleDC(dc);
        const HBITMAP mem_bmp = CreateCompatibleBitmap(dc, w, h);
        if (mem_dc && mem_bmp) {
            const HGDIOBJ old_bmp = SelectObject(mem_dc, mem_bmp);
            paint_canvas(mem_dc, bounds);
            BitBlt(dc, 0, 0, w, h, mem_dc, 0, 0, SRCCOPY);
            SelectObject(mem_dc, old_bmp);
            DeleteObject(mem_bmp);
            DeleteDC(mem_dc);
        } else {
            if (mem_bmp) DeleteObject(mem_bmp);
            if (mem_dc) DeleteDC(mem_dc);
            paint_canvas(dc, bounds);
        }
    }
    EndPaint(window, &ps);
}

void App::draw_button(const DRAWITEMSTRUCT &item) const
{
    const auto id = static_cast<Control>(item.CtlID);
    const bool nav = id >= LibraryTab && id <= ActivityTab;
    const bool selected = (id == LibraryTab && page == Page::Library) ||
                          (id == PeersTab && page == Page::Peers) ||
                          (id == ActivityTab && page == Page::Activity);
    const bool primary = (id == Launch || id == AddPeer);
    const bool danger = (id == RemovePeer);
    const bool hovered = GetPropW(item.hwndItem, kPropHovered) != nullptr;
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const bool down = (item.itemState & ODS_SELECTED) != 0;

    // Clear parent background behind rounded corners
    const COLORREF parent_bg = nav ? sidebar_bg :
                               (id == SavePlayerName) ? header_bg : panel;
    paint_rect(item.hDC, item.rcItem, parent_bg);

    COLORREF fill = btn_secondary;
    COLORREF border = edge;
    COLORREF text_col = foreground;

    if (disabled) {
        fill = input_bg;
        border = edge_subtle;
        text_col = dim_text;
    } else if (primary) {
        fill = down ? accent_down : (hovered ? accent_hover : accent);
        border = fill;
        text_col = accent_text_dark;
    } else if (nav) {
        fill = selected ? nav_selected : (down || hovered ? nav_hover : sidebar_bg);
        border = selected ? edge : (hovered ? edge_subtle : sidebar_bg);
        text_col = selected ? accent : (hovered ? foreground : muted);
    } else if (danger && (hovered || down)) {
        fill = danger_hover;
        border = error_color;
        text_col = foreground;
    } else {
        fill = down ? btn_secondary_down : (hovered ? btn_secondary_hover : btn_secondary);
        border = hovered ? accent : edge;
        text_col = foreground;
    }

    paint_round_box(item.hDC, item.rcItem, x(nav ? 8 : 7), fill, border);

    const HGDIOBJ prev_font = SelectObject(item.hDC, (primary && id == Launch) ? strong_font : body_font);
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, text_col);

    RECT text_rc = item.rcItem;
    if (nav) {
        text_rc.left += x(18);
        text_rc.right -= x(10);
        if (selected) {
            const RECT bar{item.rcItem.left + x(4), item.rcItem.top + x(9),
                           item.rcItem.left + x(7), item.rcItem.bottom - x(9)};
            paint_round_box(item.hDC, bar, x(3), accent, accent);
        }
        // Peer count pill on PeersTab
        if (id == PeersTab && !peer_list.empty()) {
            const std::wstring cnt = std::to_wstring(peer_list.size());
            RECT badge{item.rcItem.right - x(36), item.rcItem.top + x(11),
                       item.rcItem.right - x(10), item.rcItem.bottom - x(11)};
            paint_round_box(item.hDC, badge, x(9), selected ? accent_dark_bg : panel, edge);
            SelectObject(item.hDC, caps_font);
            SetTextColor(item.hDC, accent);
            DrawTextW(item.hDC, cnt.c_str(), -1, &badge, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
            SelectObject(item.hDC, body_font);
            SetTextColor(item.hDC, text_col);
            text_rc.right = badge.left - x(6);
        }
    }

    const std::wstring label = control_text(item.hwndItem);
    DrawTextW(item.hDC, label.c_str(), -1, &text_rc,
              DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | (nav ? DT_LEFT : DT_CENTER));

    if ((item.itemState & ODS_FOCUS) != 0 && (item.itemState & ODS_NOFOCUSRECT) == 0 && !nav) {
        RECT inset = item.rcItem;
        InflateRect(&inset, -x(3), -x(3));
        DrawFocusRect(item.hDC, &inset);
    }
    SelectObject(item.hDC, prev_font);
}

void App::draw_listbox_item(const DRAWITEMSTRUCT &item) const
{
    paint_rect(item.hDC, item.rcItem, (item.itemID % 2 == 1) ? row_alt : input_bg);
    if (item.itemID == static_cast<UINT>(-1)) return;

    const LRESULT len = SendMessageW(item.hwndItem, LB_GETTEXTLEN, item.itemID, 0);
    if (len <= 0) return;
    std::wstring text(static_cast<size_t>(len) + 1, L'\0');
    SendMessageW(item.hwndItem, LB_GETTEXT, item.itemID, reinterpret_cast<LPARAM>(text.data()));
    text.resize(static_cast<size_t>(len));

    const auto id = static_cast<Control>(item.CtlID);
    const bool selected = (item.itemState & ODS_SELECTED) != 0;

    if (selected) {
        RECT sel = item.rcItem;
        InflateRect(&sel, -x(3), -x(2));
        paint_round_box(item.hDC, sel, x(6), row_selected, accent);
        RECT bar{sel.left + x(3), sel.top + x(5), sel.left + x(6), sel.bottom - x(5)};
        paint_round_box(item.hDC, bar, x(2), accent, accent);
    }

    SetBkMode(item.hDC, TRANSPARENT);
    const HGDIOBJ prev_font = SelectObject(item.hDC, id == ActivityList ? mono_font : body_font);

    RECT text_rc = item.rcItem;
    text_rc.left += x(selected ? 16 : 12);
    text_rc.right -= x(10);

    if (id == GameList) {
        const bool helper = is_secondary_helper_exe(text);
        const wchar_t *tag = helper ? L"HELPER" : L"GAME";
        RECT pill{item.rcItem.right - x(68), item.rcItem.top + x(7),
                  item.rcItem.right - x(10), item.rcItem.bottom - x(7)};
        paint_round_box(item.hDC, pill, x(6), helper ? panel_alt : accent_dark_bg, helper ? edge_subtle : edge);
        SelectObject(item.hDC, caps_font);
        SetTextColor(item.hDC, helper ? dim_text : accent);
        DrawTextW(item.hDC, tag, -1, &pill, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);

        SelectObject(item.hDC, body_font);
        SetTextColor(item.hDC, selected ? foreground : (helper ? muted : foreground));
        text_rc.right = pill.left - x(8);
    } else if (id == PeerList) {
        RECT pill{item.rcItem.right - x(84), item.rcItem.top + x(7),
                  item.rcItem.right - x(10), item.rcItem.bottom - x(7)};
        paint_round_box(item.hDC, pill, x(6), success_bg, success_border);
        SelectObject(item.hDC, caps_font);
        SetTextColor(item.hDC, success_color);
        DrawTextW(item.hDC, L"LAN / VPN", -1, &pill, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);

        SelectObject(item.hDC, mono_font);
        SetTextColor(item.hDC, foreground);
        text_rc.right = pill.left - x(8);
    } else {
        SetTextColor(item.hDC, selected ? foreground : muted);
    }

    DrawTextW(item.hDC, text.c_str(), -1, &text_rc,
              DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(item.hDC, prev_font);
}

void App::status(const std::wstring &message, bool error)
{
    status_error = error;
    SetWindowTextW(control(StatusLabel), message.c_str());
    InvalidateRect(window, nullptr, FALSE);
}

void App::log(const std::wstring &message)
{
    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t stamp[28]{};
    swprintf(stamp, std::size(stamp), L"%04u-%02u-%02u %02u:%02u:%02u", time.wYear, time.wMonth, time.wDay,
             time.wHour, time.wMinute, time.wSecond);
    const auto line = std::wstring(stamp) + L"  " + message;
    const HWND list = control(ActivityList);
    if (SendMessageW(list, LB_GETCOUNT, 0, 0) >= 300) SendMessageW(list, LB_DELETESTRING, 0, 0);
    const auto index = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
    if (index >= 0) SendMessageW(list, LB_SETTOPINDEX, index, 0);

    if (log_file.empty()) return;
    std::error_code error;
    fs::create_directories(log_file.parent_path(), error);
    if (error) return;
    std::ofstream stream(log_file, std::ios::binary | std::ios::app);
    const int size = static_cast<int>(line.size());
    const int count = WideCharToMultiByte(CP_UTF8, 0, line.data(), size, nullptr, 0, nullptr, nullptr);
    if (!stream || !count) return;
    std::string utf8(count, '\0');
    WideCharToMultiByte(CP_UTF8, 0, line.data(), size, utf8.data(), count, nullptr, nullptr);
    stream << utf8 << "\r\n";
    stream.close();
    EnableWindow(control(OpenLog), stream.good());
}

void App::choose_game(bool folder)
{
    const auto path = pick_path(window, folder);
    if (path.empty()) return;
    if (!folder) {
        game_folder = path.parent_path();
        games = {path};
        show_games();
        return;
    }

    scanned_folder = path;
    scan = run_in_background([path] { return launcher::find_executables(path); });
    EnableWindow(control(OpenFolder), FALSE);
    EnableWindow(control(PickExecutable), FALSE);
    status(L"Scanning selected game directory for executables…");
}

void App::show_games()
{
    const HWND list = control(GameList);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int preferred_index = -1;
    for (size_t i = 0; i < games.size(); ++i) {
        const auto display = games[i].lexically_relative(game_folder).native();
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(display.c_str()));
        if (preferred_index < 0 && !is_secondary_helper_exe(display)) {
            preferred_index = static_cast<int>(i);
        }
    }
    if (games.size() == 1) preferred_index = 0;
    SendMessageW(list, LB_SETCURSEL, preferred_index, 0);
    select_game();
    if (games.empty()) status(L"No executables found. Use Pick .EXE to select a file directly.", true);
    else if (games.size() > 1) status(L"Found " + std::to_wstring(games.size()) + L" executables — verify target and click Launch Game.");
}

void App::select_game()
{
    const auto index = SendMessageW(control(GameList), LB_GETCURSEL, 0, 0);
    selected_game = index >= 0 && static_cast<size_t>(index) < games.size() ? games[index] : fs::path{};
    EnableWindow(control(Launch), !selected_game.empty() && !launch.valid() && !process);
    if (selected_game.empty()) {
        selected_info = {};
        SetWindowTextW(control(GameName), L"No executable selected");
        SetWindowTextW(control(GamePath), L"Pick a game executable (e.g. SnowRunner.exe) to inspect its offline runtime.");
        SetWindowTextW(control(GameInfo), L"Architecture: —\r\nPlatform SDKs: —");
        InvalidateRect(window, nullptr, FALSE);
        return;
    }
    selected_info = launcher::inspect_game(selected_game);
    SetWindowTextW(control(GameName), selected_game.stem().c_str());
    SetWindowTextW(control(GamePath), selected_game.c_str());
    const std::wstring summary = L"Architecture:  " + selected_info.architecture +
                                 L"\r\nDetected SDKs:  " + selected_info.detected_apis;
    SetWindowTextW(control(GameInfo), summary.c_str());
    if (!process && !launch.valid()) status(L"Ready to launch " + selected_game.filename().native());
    InvalidateRect(window, nullptr, FALSE);
}

void App::start_game()
{
    if (selected_game.empty() || launch.valid() || process) return;

    // Auto-save player nickname if edited in the top bar before launching
    const std::wstring typed_name = control_text(control(PlayerNameEdit));
    if (!typed_name.empty()) {
        launcher::save_local_player_name(typed_name);
    }

    const auto path = selected_game;
    auto options = control_text(control(ArgumentsEdit));
    if (epic_lan && options.find(launcher::endpoint_argument) != std::wstring::npos) {
        if (!refresh_peers(true)) return;
        const auto index = SendMessageW(control(PeerList), LB_GETCURSEL, 0, 0);
        if (index < 0 || static_cast<size_t>(index) >= peer_list.size()) {
            change_page(Page::Peers);
            status(L"Select an endpoint in Peers & VPN to use {endpoint} in launch arguments.", true);
            return;
        }
        options = launcher::with_server_endpoint(std::move(options), wide_text(peers::format(peer_list[index])));
    }
    launch = run_in_background([path, options] { return launcher::launch_game(path, options); });
    EnableWindow(control(Launch), FALSE);
    SetWindowTextW(control(Launch), L"Launching…");
    status(L"Provisioning offline runtime & starting " + path.filename().native() + L"…");
    log(L"Launch requested: " + path.native());
}

void App::poll()
{
    using namespace std::chrono_literals;
    if (scan.valid() && scan.wait_for(0s) == std::future_status::ready) {
        EnableWindow(control(OpenFolder), TRUE);
        EnableWindow(control(PickExecutable), TRUE);
        try {
            games = scan.get();
            game_folder = std::move(scanned_folder);
            show_games();
        } catch (const std::system_error &error) {
            const auto message = L"Could not scan folder. " + launcher::describe_error(error.code().value());
            status(message, true);
            log(message);
        }
    }
    if (launch.valid() && launch.wait_for(0s) == std::future_status::ready) {
        auto result = launch.get();
        process = std::move(result.process);
        process_id = result.process_id;
        if (!process) {
            const auto message = L"Launch failed. " + launcher::describe_error(result.error);
            status(message, true);
            log(message);
            SetWindowTextW(control(Launch), L"Launch Game");
            EnableWindow(control(Launch), !selected_game.empty());
        } else {
            started = GetTickCount64();
            window_seen = false;
            window_timeout_reported = false;
            SetWindowTextW(control(Launch), L"Game Running");
            status(L"Process started (PID " + std::to_wstring(process_id) + L"). Waiting for game window…");
            log(L"Created game process PID " + std::to_wstring(process_id));
        }
    }

    if (process) {
        const auto result = WaitForSingleObject(process.get(), 0);
        if (result == WAIT_OBJECT_0 || result == WAIT_FAILED) {
            const DWORD wait_error = result == WAIT_FAILED ? GetLastError() : ERROR_SUCCESS;
            DWORD code = 0;
            std::wstring message;
            bool failed = wait_error != ERROR_SUCCESS;
            if (failed || !GetExitCodeProcess(process.get(), &code)) {
                const DWORD error = failed ? wait_error : GetLastError();
                message = L"Could not read process status. " + launcher::describe_error(error);
                failed = true;
            } else {
                wchar_t hex[16]{};
                swprintf(hex, std::size(hex), L"0x%08lX", code);
                message = window_seen ? L"Game process exited. " : L"Process exited before a game window appeared. ";
                message += std::wstring(L"Exit code ") + hex + L".";
                failed = code != 0;
            }
            status(message, failed);
            log(message);
            process.reset();
            SetWindowTextW(control(Launch), L"Launch Game");
            EnableWindow(control(Launch), !selected_game.empty());
        } else if (!window_seen && launcher::has_visible_window(process_id)) {
            window_seen = true;
            status(L"Game running (PID " + std::to_wstring(process_id) + L") — Offline LAN/VPN active.");
            log(L"Game window detected for PID " + std::to_wstring(process_id));
        } else if (!window_seen && !window_timeout_reported && GetTickCount64() - started >= 12000) {
            window_timeout_reported = true;
            const std::wstring message = L"Process is running in background (no visible top-level window yet).";
            status(message);
            log(message);
        }
    }
    if (page == Page::Peers) refresh_peers();
}

bool App::refresh_peers(bool force)
{
    std::error_code error;
    const auto time = fs::last_write_time(peer_file, error);
    const std::optional<fs::file_time_type> current = error ? std::nullopt : std::optional{time};
    if (!force && current == peer_time) return true;

    std::vector<peers::Endpoint> updated;
    std::string reason;
    if (!peers::read(peer_file, updated, reason)) {
        status(L"Could not read peer addresses. " + wide_text(reason), true);
        return false;
    }
    peer_time = current;
    const HWND list = control(PeerList);
    const auto selection = SendMessageW(list, LB_GETCURSEL, 0, 0);
    const auto selected = selection >= 0 && static_cast<size_t>(selection) < peer_list.size() ?
        peers::format(peer_list[selection]) : std::string{};
    peer_list = std::move(updated);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    bool selected_again = false;
    for (size_t index = 0; index < peer_list.size(); ++index) {
        const auto entry = peers::format(peer_list[index]);
        const auto display = wide_text(entry);
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(display.c_str()));
        if (entry == selected) {
            SendMessageW(list, LB_SETCURSEL, index, 0);
            selected_again = true;
        }
    }
    EnableWindow(control(RemovePeer), selected_again);
    InvalidateRect(control(PeersTab), nullptr, FALSE);
    InvalidateRect(window, nullptr, FALSE);
    return true;
}

void App::edit_peers(bool remove)
{
    std::string reason;
    bool saved = false;
    peers::Endpoint endpoint{};
    if (remove) {
        const auto selection = SendMessageW(control(PeerList), LB_GETCURSEL, 0, 0);
        if (selection < 0 || static_cast<size_t>(selection) >= peer_list.size()) return;
        endpoint = peer_list[selection];
        saved = peers::remove(peer_file, endpoint, reason);
    } else {
        const auto ip = control_text(control(PeerEdit));
        const auto port = control_text(control(PortEdit));
        if (ip.find(L':') != std::wstring::npos || port.find(L':') != std::wstring::npos) {
            status(L"Enter the IPv4 address and port in their separate fields.", true);
            return;
        }
        const bool has_port = port.find_first_not_of(L" \t") != std::wstring::npos;
        const std::wstring effective_port = has_port ? port : (epic_lan ? L"55789" : L"");
        const auto input = effective_port.empty() ? ip : ip + L":" + effective_port;
        std::string endpoint_text;
        endpoint_text.reserve(input.size());
        for (auto ch : input) {
            if (ch > 0x7f) {
                status(L"Enter the address and port using ASCII digits 0–9.", true);
                return;
            }
            endpoint_text.push_back(static_cast<char>(ch));
        }
        if (!peers::parse(endpoint_text, endpoint, reason)) {
            status(wide_text(reason), true);
            return;
        }
        saved = peers::add(peer_file, endpoint, reason);
    }
    if (!saved) {
        status(L"Could not update peer addresses. " + wide_text(reason), true);
        return;
    }
    // Sync peer IP across SteamEM (custom_broadcasts.txt), EOS (eos_peers.txt), and EpicLAN (epic_lan_endpoints.txt)
    if (!peer_file.empty()) {
        std::string sync_reason;
        const fs::path dir = peer_file.parent_path();
        peers::Endpoint steam_ep{endpoint.address, 47584};
        peers::Endpoint eos_ep{endpoint.address, 55789};
        if (remove) {
            peers::remove(dir / L"custom_broadcasts.txt", steam_ep, sync_reason);
            peers::remove(dir / L"eos_peers.txt", eos_ep, sync_reason);
            peers::remove(dir / L"epic_lan_endpoints.txt", eos_ep, sync_reason);
        } else {
            peers::add(dir / L"custom_broadcasts.txt", steam_ep, sync_reason);
            peers::add(dir / L"eos_peers.txt", eos_ep, sync_reason);
            if (!epic_lan) peers::add(dir / L"epic_lan_endpoints.txt", eos_ep, sync_reason);
        }
    }
    if (!remove) {
        SetWindowTextW(control(PeerEdit), L"");
        SetWindowTextW(control(PortEdit), L"");
    }
    refresh_peers(true);
    if (epic_lan) status(remove ? L"Peer / server endpoint removed." : L"Peer / server endpoint saved & synced across EOS/PROS/SteamEM.");
    else status(remove ? L"Peer removed." : L"Peer saved. See the in-game Shift+Tab overlay for discovery status.");
}

LRESULT App::handle(UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_CREATE: create_window(); return 0;
    case WM_SIZE: layout(); InvalidateRect(window, nullptr, FALSE); return 0;
    case WM_DPICHANGED: {
        dpi = LOWORD(wparam);
        const auto &suggested = *reinterpret_cast<const RECT *>(lparam);
        SetWindowPos(window, nullptr, suggested.left, suggested.top, suggested.right - suggested.left,
                     suggested.bottom - suggested.top, SWP_NOZORDER | SWP_NOACTIVATE);
        refresh_fonts();
        update_list_heights();
        layout();
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto &tracking = *reinterpret_cast<MINMAXINFO *>(lparam);
        tracking.ptMinTrackSize = POINT{x(990), x(680)};
        return 0;
    }
    case WM_MEASUREITEM: {
        auto *mi = reinterpret_cast<MEASUREITEMSTRUCT *>(lparam);
        if (mi && mi->CtlType == ODT_LISTBOX) {
            mi->itemHeight = static_cast<UINT>(x(mi->CtlID == ActivityList ? 25 : 34));
            return TRUE;
        }
        break;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint(); return 0;
    case WM_DRAWITEM: {
        const auto &dis = *reinterpret_cast<const DRAWITEMSTRUCT *>(lparam);
        if (dis.CtlType == ODT_BUTTON) {
            draw_button(dis);
            return TRUE;
        }
        if (dis.CtlType == ODT_LISTBOX) {
            draw_listbox_item(dis);
            return TRUE;
        }
        break;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        SetTextColor(reinterpret_cast<HDC>(wparam), foreground);
        SetBkColor(reinterpret_cast<HDC>(wparam), input_bg);
        return reinterpret_cast<LRESULT>(input_brush);
    case WM_CTLCOLORSTATIC: {
        const auto id = GetDlgCtrlID(reinterpret_cast<HWND>(lparam));
        const auto dc = reinterpret_cast<HDC>(wparam);
        if (id == StatusLabel) {
            SetTextColor(dc, status_error ? error_color : muted);
            SetBkColor(dc, header_bg);
            return reinterpret_cast<LRESULT>(header_brush);
        }
        if (id == GameInfo) {
            SetTextColor(dc, foreground);
            SetBkColor(dc, panel_alt);
            return reinterpret_cast<LRESULT>(panel_alt_brush);
        }
        const bool on_panel = id == GameName || id == GamePath || id == ArgumentsLabel ||
                              id == PeerLabel || id == PortLabel || id == PeerHelp;
        SetTextColor(dc, (id == Title || id == GameName || id == PeerLabel || id == PortLabel) ? foreground : muted);
        SetBkColor(dc, on_panel ? panel : background);
        return reinterpret_cast<LRESULT>(on_panel ? panel_brush : background_brush);
    }
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case LibraryTab: change_page(Page::Library); break;
        case PeersTab: change_page(Page::Peers); break;
        case ActivityTab: change_page(Page::Activity); break;
        case SavePlayerName: save_player_profile(); break;
        case CopyLocalIp: copy_primary_ip(); break;
        case OpenFolder: choose_game(true); break;
        case PickExecutable: choose_game(false); break;
        case GameList:
            if (HIWORD(wparam) == LBN_SELCHANGE) select_game();
            if (HIWORD(wparam) == LBN_DBLCLK) start_game();
            break;
        case Launch: start_game(); break;
        case AddPeer: edit_peers(false); break;
        case RemovePeer: edit_peers(true); break;
        case PeerList:
            EnableWindow(control(RemovePeer), SendMessageW(control(PeerList), LB_GETCURSEL, 0, 0) != LB_ERR);
            break;
        case OpenLog:
            if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", log_file.c_str(), nullptr, nullptr, SW_SHOW)) <= 32) {
                status(L"Windows could not open the activity log.", true);
            }
            break;
        case ClearLog:
            SendMessageW(control(ActivityList), LB_RESETCONTENT, 0, 0);
            status(L"Cleared activity log view.");
            break;
        }
        return 0;
    case WM_TIMER: poll(); return 0;
    case WM_DESTROY:
        KillTimer(window, 1);
        for (auto f : {body_font, small_font, caps_font, title_font, strong_font, brand_font, mono_font}) {
            if (f) DeleteObject(f);
        }
        for (auto b : {panel_brush, panel_alt_brush, input_brush, background_brush, header_brush}) {
            if (b) DeleteObject(b);
        }
        if (brand_icon) {
            DestroyIcon(brand_icon);
            brand_icon = nullptr;
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    auto app = reinterpret_cast<App *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        app = static_cast<App *>(reinterpret_cast<const CREATESTRUCTW *>(lparam)->lpCreateParams);
        app->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    if (!app) return DefWindowProcW(window, message, wparam, lparam);
    try {
        return app->handle(message, wparam, lparam);
    } catch (const std::exception &error) {
        const auto message_text = wide_text(error.what());
        MessageBoxW(window, message_text.c_str(), app_title, MB_OK | MB_ICONERROR);
        return message == WM_CREATE ? -1 : 0;
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    enable_high_dpi_awareness();
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (epic_lan) {
        window_class.hIcon = static_cast<HICON>(LoadImageW(
            instance, MAKEINTRESOURCEW(kEpicLanIconId), IMAGE_ICON,
            GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
        window_class.hIconSm = static_cast<HICON>(LoadImageW(
            instance, MAKEINTRESOURCEW(kEpicLanIconId), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    }
    if (!window_class.hIcon) window_class.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    if (!window_class.hIconSm) window_class.hIconSm = window_class.hIcon;
    window_class.lpszClassName = L"SteamEMMainWindow";
    RegisterClassExW(&window_class);

    App app;
    const UINT dpi = query_system_dpi();
    const auto window = CreateWindowExW(
        0,
        window_class.lpszClassName,
        app_title,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        MulDiv(1140, dpi, 96),
        MulDiv(750, dpi, 96),
        nullptr,
        nullptr,
        instance,
        &app);
    if (!window) {
        if (SUCCEEDED(com)) CoUninitialize();
        return 1;
    }

    const BOOL dark_caption = TRUE;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark_caption, sizeof(dark_caption));
    const DWORD round_pref = 2; // DWMWCP_ROUND (Windows 11+)
    DwmSetWindowAttribute(window, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round_pref, sizeof(round_pref));
    DwmSetWindowAttribute(window, 35 /* DWMWA_CAPTION_COLOR */, &header_bg, sizeof(header_bg));
    DwmSetWindowAttribute(window, 34 /* DWMWA_BORDER_COLOR */, &edge, sizeof(edge));

    ShowWindow(window, show);
    UpdateWindow(window);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == WM_KEYDOWN && message.wParam == VK_RETURN) {
            if (message.hwnd == GetDlgItem(window, PlayerNameEdit)) {
                SendMessageW(window, WM_COMMAND, SavePlayerName, 0);
                continue;
            }
            if (message.hwnd == GetDlgItem(window, PeerEdit) || message.hwnd == GetDlgItem(window, PortEdit)) {
                SendMessageW(window, WM_COMMAND, AddPeer, 0);
                continue;
            }
            if (message.hwnd == GetDlgItem(window, ArgumentsEdit) || message.hwnd == GetDlgItem(window, GameList)) {
                SendMessageW(window, WM_COMMAND, Launch, 0);
                continue;
            }
            if (GetParent(message.hwnd) == window) {
                const int ctrl_id = GetDlgCtrlID(message.hwnd);
                if (ctrl_id >= LibraryTab && ctrl_id < ControlEnd &&
                    (GetWindowLongW(message.hwnd, GWL_STYLE) & BS_OWNERDRAW) != 0 &&
                    IsWindowEnabled(message.hwnd)) {
                    SendMessageW(window, WM_COMMAND, static_cast<WPARAM>(ctrl_id), reinterpret_cast<LPARAM>(message.hwnd));
                    continue;
                }
            }
        }
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return static_cast<int>(message.wParam);
}
