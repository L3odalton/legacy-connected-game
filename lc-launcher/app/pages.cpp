#include "pages.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <fstream>

#include "../ini.h"
#include "../trax.h"
#include "imgui_internal.h"
#include "look.h"
#include "plat.h"
#include "version.h"
#include "xbox.h"

using namespace look;
namespace fs = std::filesystem;

namespace {
constexpr uint64_t kGB = 1ull << 30;   // as Explorer counts

std::string gb(uint64_t n) { return std::to_string(n / kGB) + " GB"; }
std::string percent(double f) { return std::to_string((int)(std::clamp(f, 0.0, 1.0) * 100)) + "%"; }

// A page's width: what the window has, up to where a row's text and its buttons still
// read as one line.
float page_width(ImVec2 size, float most = 960) { return std::min(most * S, size.x - 80 * S); }

// Can this user write there? Asked at the nearest folder that exists.
bool can_write(fs::path p)
{
    std::error_code ec;
    while (!p.empty() && !fs::is_directory(p, ec) && p != p.parent_path()) p = p.parent_path();
    const fs::path probe = p / ".nhl_legacy_write_test";
    { std::ofstream f(probe); if (!f) return false; }
    fs::remove(probe, ec);
    return true;
}

}  // namespace

struct RowButton { const char* id; std::string label; Kind kind; std::function<void()> act; };

App::~App()
{
    cancel = true;
    if (worker.joinable()) worker.join();
}

void App::start(const std::vector<std::string>& args, const path& exe)
{
    path program, into;
    for (size_t i = 0; i < args.size(); i++) {
        if (args[i] == "--remove" && i + 1 < args.size()) { dir = plat::from_utf8(args[++i]); removing = true; }
        else if (args[i] == "--program" && i + 1 < args.size()) program = plat::from_utf8(args[++i]);
        else if (args[i] == "--updated") carry_on = true;
        else if (args[i] == "--dir" && i + 1 < args.size()) into = plat::from_utf8(args[++i]);
    }
    source = package::find(exe, program);
    given = source.server;
    brings = package::brought(source);
    const path here = exe.parent_path();
    std::error_code ec;
    if (removing) go(Page::Remove, "remove");
    else if (!source.zip_size && xbox::installed(here)) { dir = here; enter_home(); }
    else {
        const path old = plat::registered_dir(kAppName);
        if (!source.zip_size && fs::exists(here / "program_files.txt", ec)) dir = here;   // the game files are gone
        else if (!into.empty()) dir = into;
        else dir = old.empty() ? plat::programs_dir() / kAppName : old;
        check_dir();
        go(Page::Setup, dir_used ? "update" : "iso");
    }
    Ini ini;
    if (ini.load((dir / "nhl_settings.ini").wstring())) {
        const std::string t = ini.get("launcher", "theme");
        if (!t.empty()) set_theme(t == "light");
    }
}

void App::save_theme()
{
    if (page == Page::Home || page == Page::SignIn) save("launcher", "theme", look::light ? "light" : "dark");   // setup writes it with the rest
}

void App::go(Page p, const char* first)
{
    page = p;
    focus = first;
}

// The controller and the keys need a place to start on every page; the mouse does not.
void App::focus_on(const char* id)
{
    if (focus != id || (!pad_used && !jumping && !ImGui::GetIO().NavVisible)) return;     // with the mouse it waits for the controller's first press
    focus.clear();
    jumping = false;
    ImGuiContext& g = *ImGui::GetCurrentContext();
    // The item that is left, drawn later in this frame in another window, would take it back.
    if (g.NavWindow != ImGui::GetCurrentWindow()) g.NavId = 0;
    ImGui::SetKeyboardFocusHere(-1);
    ImGui::SetNavCursorVisible(true);
}

// ---- what the player brings ----------------------------------------------------

void App::picked(Pick what, const path& p)
{
    if (busy()) return;
    switch (what) {
    case Pick::Iso:
        game = {};
        if (!xbox::disc(p)) { game.error = "This is not an Xbox 360 ISO."; break; }
        game.src = p;           // whether it is the game shows when it is copied
        game.found = "Xbox 360 disc";
        check_dir();
        break;
    case Pick::Target: set_dir(p); break;
    default: break;
    }
}

void App::drop(const path& p)
{
    if (page == Page::Setup) picked(Pick::Iso, p);
}

void App::picked(Pick what, const std::vector<path>& all)
{
    if (all.empty()) return;
    if (what == Pick::Songs) add_songs({ { add_to, all } });
    else if (what == Pick::Pack) pick_pack(all[0]);
    else if (what == Pick::Mod) add_mods(all);
    else picked(what, all[0]);
}

void App::set_dir(const path& p)
{
    std::error_code ec;
    // A folder with other things in it gets one of our own inside.
    const bool ours = xbox::installed(p) || fs::exists(p / "program_files.txt", ec);
    dir = ours || p.filename() == kAppName ? p : p / kAppName;
    check_dir();
}

void App::check_dir()
{
    std::error_code ec;
    dir_error.clear();
    busy_there.clear();
    if (repairing) { dir_used = false; return; }    // the folder is this one, and has room
    dir_used = xbox::installed(dir);
    if (!can_write(dir)) { dir_error = "Only an administrator can write here. Choose another folder."; dir_used = false; return; }
    if (dir_used) {
        has = package::installed(dir);
        fresher = (has.id.empty() || has.id != brings.id) && !package::older(brings, has);
        return;
    }
    const uint64_t all = xbox::kNeeds * kGB, have = package::folder_size(xbox::game(dir));
    const uint64_t need = all > have ? all - have : 0;
    path p = dir;
    while (!fs::exists(p, ec) && p != p.parent_path()) p = p.parent_path();
    const uint64_t room = fs::space(p, ec).available;
    if (ec) { dir_error = "This drive cannot be read. Choose another folder."; return; }
    if (room < need) dir_error = "Needs " + gb(need) + ", only " + gb(room) + " free";
    dir_note = "Needs " + gb(need) + ", " + gb(room) + " free";
}

// ---- the controller's file list --------------------------------------------------

void App::choose(Pick what)
{
    const char* own = what == Pick::Songs ? SDL_GetUserFolder(SDL_FOLDER_MUSIC) : what == Pick::Pack || what == Pick::Mod ? SDL_GetUserFolder(SDL_FOLDER_DOWNLOADS) : nullptr;
    path from = what == Pick::Target ? dir.parent_path() : own ? plat::from_utf8(own) : path();
    if (!from.has_filename()) from = from.parent_path();       // "...\\Music\\", as SDL gives it
    ticked.clear();
    if (!pad_used) { system_dialog(window, what, from); return; }
    pick = what;
    page = Page::Browse;
    std::error_code ec;
    open_list(fs::is_directory(from, ec) ? from : path());
}

void App::open_list(path p, path from)
{
    at = p;
    entries.clear();
    list_error.clear();
    if (p.empty()) {
        for (const path& d : plat::drives()) entries.push_back({ d, plat::utf8(d), true });
    } else {
        auto wanted = [&](const path& f, const std::string& ext) {
            if (pick == Pick::Songs) return is_song_file(f.wstring(), add_to == trax_dir());
            return pick == Pick::Iso ? ext == ".iso" : pick == Pick::Mod ? ext == ".zip" || ext == ".rar" || ext == ".7z" : pick == Pick::Pack && (ext == ".nhlaudio" || ext == ".zip");
        };
        std::error_code ec;
        fs::directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end;
        if (ec) list_error = "This folder cannot be opened.";
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            const std::string name = plat::utf8(it->path().filename());
            const bool folder = it->is_directory(e2);
            std::string ext = plat::utf8(it->path().extension());
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            if (name[0] == '.' || name[0] == '$' || (!folder && !wanted(it->path(), ext))) continue;
            entries.push_back({ it->path(), name, folder });
        }
        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
            if (a.folder != b.folder) return a.folder;
            return std::lexicographical_compare(a.name.begin(), a.name.end(), b.name.begin(), b.name.end(),
                                                [](unsigned char x, unsigned char y) { return std::tolower(x) < std::tolower(y); });
        });
    }
    focus = "back";
    if (!entries.empty()) focus = "e0";
    for (size_t i = 0; i < entries.size(); i++) if (entries[i].p == from) focus = "e" + std::to_string(i);
}

void App::close_list()
{
    if (pick == Pick::Songs || pick == Pick::Pack || pick == Pick::Mod) { go(Page::Home, pick == Pick::Pack ? "import" : "add"); return; }
    go(Page::Setup, pick == Pick::Iso ? "iso" : "dir");
}

// ---- the work ------------------------------------------------------------------

void App::install()
{
    if (busy()) return;
    go(Page::Installing, "cancel");
    cancel = work_done = false;
    program_frac = 0;
    game_frac = 0;
    work_error.clear();
    const std::string theme = look::light ? "light" : "dark";
    job = Job::Install;
    worker = std::thread([this, theme, whole = !dir_used, anew = repairing] {
        work_error = whole ? package::install(source, dir, program_frac, cancel) : package::update(source, dir, program_frac, cancel);
        if (work_error.empty() && whole) {
            std::string log;
            work_error = xbox::install(dir, game.src, anew, game_frac, cancel, log);
            std::ofstream(dir / "logs" / "install.log", std::ios::binary) << log;
            if (work_error.empty()) {       // for a repair
                Ini ini;
                ini.load((dir / "nhl_settings.ini").wstring());
                ini.set("launcher", "game_source", plat::utf8(game.src));
                ini.save((dir / "nhl_settings.ini").wstring(), kIniHead);
            }
        }
        if (work_error.empty() && !anew) {
            Ini ini;
            ini.load((dir / "nhl_settings.ini").wstring());
            ini.set("launcher", "theme", theme);
            if (!given.empty()) ini.set("online", "server", given);
            ini.save((dir / "nhl_settings.ini").wstring(), kIniHead);
            const std::string v = package::installed(dir).version;
            // An update leaves the shortcuts as the player has them, and Windows' entry to an installation elsewhere.
            std::error_code e;
            if (!whole && fs::exists(plat::registered_dir(kAppName) / package::kLauncher, e)) plat::registered_version(dir, kAppName, v);
            else work_error = plat::register_app(dir, kAppName, v.empty() ? APP_VERSION : v, package::folder_size(dir), menu, desktop);
        }
        work_done = true;
    });
}

void App::remove()
{
    if (busy()) return;
    work_done = false;
    work_error.clear();
    job = Job::Remove;
    worker = std::thread([this] {
        work_error = package::uninstall(dir, keep);
        std::error_code ec;
        if (!fs::exists(dir / package::kLauncher, ec)) plat::unregister_app(dir, kAppName);
        work_done = true;
    });
}

// A thread that has finished hands its result to the page.
void App::poll()
{
    poll_home();
    if (!work_done || !worker.joinable()) return;
    worker.join();
    work_done = false;
    if (job == Job::Remove) { if (work_error.empty()) go(Page::Removed, "close"); return; }
    if (job == Job::Prepare) { prepared(); return; }
    if (job == Job::Update) { update_over(); return; }
    if (job == Job::Songs || job == Job::Import || job == Job::Export) { music_done(); return; }
    if (job == Job::Mods) { mods_done(); return; }
    if (job == Job::Report) { report_made(); return; }
    if (work_error.empty() && std::exchange(repairing, false)) go(Page::Home, "repair");
    else if (work_error.empty()) installed();
    else if (work_error == "cancelled") { work_error.clear(); check_dir(); go(Page::Setup, dir_used ? "update" : "install"); }
    else focus = "again";
}

// ---- drawing -------------------------------------------------------------------

float App::row(ImVec2 at, float width, const char* title, const std::vector<std::pair<std::string, ImU32>>& lines, bool ticked,
               const std::vector<RowButton>& buttons, bool first)
{
    const float bh = 34 * S;
    float bw = 0;
    for (const RowButton& b : buttons) bw += button_width(b.label) + 10 * S;
    const float tw = width - bw - 6 * S;
    float h = 22 * S;
    std::vector<float> lh;
    for (const auto& [s, c] : lines) { lh.push_back(std::max(18 * S, measure(s, 13, Font::Regular, tw).y)); h += lh.back(); }
    if (!first) ImGui::GetWindowDrawList()->AddLine(at, at + ImVec2(width, 0), C.line, S);
    const float pad = 17 * S, inner = std::max(h, bh);
    ImVec2 p = at + ImVec2(0, pad + (inner - h) / 2);
    text(p, title, 15, C.text, Font::Bold);
    p.y += 22 * S;
    for (size_t i = 0; i < lines.size(); i++) {
        float x = 0;
        if (ticked && !i) { tick(p + ImVec2(0, 4 * S), 10 * S, lines[i].second); x = 14 * S; }
        text(p + ImVec2(x, 0), lines[i].first, 13, lines[i].second, Font::Regular, tw - x);
        p.y += lh[i];
    }
    float x = at.x + width - bw + 10 * S;
    for (const RowButton& b : buttons) {
        const float w = button_width(b.label);
        if (button(b.id, ImVec2(x, at.y + pad + (inner - bh) / 2), ImVec2(w, bh), b.label, b.kind)) b.act();
        focus_on(b.id);
        x += w + 10 * S;
    }
    return inner + 2 * pad;
}

// The folder holds the game already.
void App::draw_installed(ImVec2 o, ImVec2 size)
{
    const float w = page_width(size, 640), pad = 28 * S, in = w - 2 * pad;
    static float card = 0;                          // of the last frame
    const std::string head = fresher ? std::string("Update ") + kAppName : kAppName;
    const ImVec2 hs = measure(head, 26, Font::Bold);
    const float x = o.x + std::round((size.x - w) / 2);
    float y = o.y + std::max(16 * S, std::round((size.y - card - hs.y - 16 * S) / 2));
    text(ImVec2(o.x + (size.x - hs.x) / 2, y), head, 26, C.text, Font::Bold);
    y += hs.y + 16 * S;
    panel(ImVec2(x, y), ImVec2(x + w, y + card));
    const float top = y;
    y += 12 * S;
    const std::string v = !fresher || has.version == brings.version || has.version.empty() || brings.version.empty()
                              ? (fresher && !brings.version.empty() ? brings.version : has.version) : has.version + " \u2192 " + brings.version;
    if (!v.empty()) y += row(ImVec2(x + pad, y), in, "Version", { { v, C.dim } }, false, {}, true);
    std::vector<std::pair<std::string, ImU32>> l = { { shorten(plat::utf8(dir), 13, in - button_width("Change") - 20 * S), C.dim } };
    if (!dir_error.empty()) l.push_back({ dir_error, C.error });
    y += row(ImVec2(x + pad, y), in, "Folder", l, false, { { "dir", "Change", Kind::Quiet, [this] { choose(Pick::Target); } } }, v.empty());
    y += 6 * S;
    const std::string wrong = !source.ok() ? "This download is not complete. Download it again." : busy_there;
    if (!wrong.empty()) y += text(ImVec2(x + pad, y), wrong, 13, C.error, Font::Regular, in).y + 12 * S;
    if (button("update", ImVec2(x + pad, y), ImVec2(in, 40 * S), fresher ? "Update" : "Open", Kind::Primary, source.ok() && dir_error.empty(), 15)) {
        if (!fresher) { if (plat::start(dir / package::kLauncher, {}, dir)) quit = true; }
        else if (!plat::first(dir / package::kLauncher)) busy_there = std::string(kAppName) + " is open. Close it first.";
        else install();
    }
    focus_on("update");
    card = y + 40 * S + pad - top;
    const float uw = measure("Uninstall", 13).x + 20 * S;
    if (button("uninstall", ImVec2(o.x + (size.x - uw) / 2, top + card + 12 * S), ImVec2(uw, 28 * S), "Uninstall", Kind::Link, true, 13)) { work_error.clear(); go(Page::Remove, "no"); }
    focus_on("uninstall");
}

void App::draw_setup(ImVec2 o, ImVec2 size)
{
    if (dir_used && !repairing) { draw_installed(o, size); return; }
    const float w = page_width(size), pad = 28 * S, in = w - 2 * pad;
    static float height = 0;                        // of the last frame; the text decides it
    const float x = o.x + std::round((size.x - w) / 2);
    float y = o.y + std::max(16 * S, std::round((size.y - height) / 2));
    const float top = y;
    const std::string head = repairing ? "Repair" : "Set up your game";
    const ImVec2 hs = measure(head, 26, Font::Bold);
    text(ImVec2(o.x + (size.x - hs.x) / 2, y), head, 26, C.text, Font::Bold);
    y += hs.y + 16 * S;

    static float card = 0;
    panel(ImVec2(x, y), ImVec2(x + w, y + card));
    const float card_top = y;
    y += 12 * S;
    const ImVec2 left(x + pad, 0);
    auto at_y = [&] { return ImVec2(left.x, y); };

    {
        std::vector<std::pair<std::string, ImU32>> l;
        std::vector<RowButton> b;
        if (!game.src.empty()) {
            l = { { game.found, C.good } };
            b = { { "iso", "Change", Kind::Quiet, [this] { game = {}; check_dir(); focus = "iso"; } } };
        } else {
            l = { game.error.empty() ? std::pair{ std::string("Xbox 360 ISO"), C.dim } : std::pair{ game.error, C.error } };
            b = { { "iso", "Choose ISO", Kind::Quiet, [this] { choose(Pick::Iso); } } };
        }
        y += row(at_y(), in, "NHL Legacy Edition", l, !game.src.empty(), b, true);
    }
    const ImU32 dc = dir_error.empty() ? C.dim : C.error;
    if (!repairing) {
    y += row(at_y(), in, "Install to", { { shorten(plat::utf8(dir), 13, in - button_width("Change") - 20 * S), dc }, { dir_error.empty() ? dir_note : dir_error, dc } },
             false, { { "dir", "Change", Kind::Quiet, [this] { choose(Pick::Target); } } });

    ImGui::GetWindowDrawList()->AddLine(at_y(), at_y() + ImVec2(in, 0), C.line, S);
    y += 17 * S;
    text(at_y() + ImVec2(0, 1 * S), "Shortcuts", 15, C.text, Font::Bold);
    float cx = x + w - pad - check_width("Desktop");
    const float cx1 = cx - 24 * S - check_width("Start menu");
    check("menu", ImVec2(cx1, y), "Start menu", &menu);
    check("desktop", ImVec2(cx, y), "Desktop", &desktop);
    y += 24 * S + 22 * S;
    }

    if (!source.ok()) y += text(at_y(), "This download is not complete. Download it again.", 13, C.error).y + 10 * S;
    const bool ready = source.ok() && dir_error.empty() && !game.src.empty();
    if (button("install", at_y(), ImVec2(in, 40 * S), repairing ? "Repair" : "Install", Kind::Primary, ready, 15)) install();
    focus_on("install");
    y += 40 * S;
    if (repairing) {
        y += 10 * S;
        const bool back = button("leave", at_y(), ImVec2(in, 40 * S), "Cancel", Kind::Quiet, true, 15);
        focus_on("leave");
        if (back || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            repairing = false;
            go(Page::Home, "repair");
        }
        y += 40 * S;
    }
    y += pad;
    card = y - card_top;
    height = y - top;
}

void App::draw_list(ImVec2 o, ImVec2 size)
{
    const float w = page_width(size), x = o.x + std::round((size.x - w) / 2);
    float y = o.y + 24 * S;
    const bool folders = pick == Pick::Target, many = pick == Pick::Songs;
    const char* title = pick == Pick::Iso ? "Choose your ISO" : many ? "Add songs" : pick == Pick::Pack ? "Import" : pick == Pick::Mod ? "Add" : "Install to";
    const std::string add = "Add " + std::to_string(ticked.size()) + (ticked.size() == 1 ? " song" : " songs");
    text(ImVec2(x, y), title, 20, C.text, Font::Bold);
    const float bw = button_width("Cancel"), uw = button_width(many ? add : "Use this folder");
    bool leave = button("back", ImVec2(x + w - bw, y - 2 * S), ImVec2(bw, 34 * S), "Cancel", Kind::Quiet);
    focus_on("back");
    path use;
    if (folders && !at.empty()) {
        if (button("use", ImVec2(x + w - bw - uw - 10 * S, y - 2 * S), ImVec2(uw, 34 * S), "Use this folder", Kind::Primary)) use = at;
        focus_on("use");
    }
    if (many && !ticked.empty()) {
        // X when it is let go: until then the library keeps the selection to itself.
        const bool done = button("use", ImVec2(x + w - bw - uw - 10 * S, y - 2 * S), ImVec2(uw, 34 * S), add, Kind::Primary) || ImGui::IsKeyReleased(ImGuiKey_GamepadFaceLeft);
        focus_on("use");
        // From anywhere in the list, however long it is.
        const ImGuiContext& g = *ImGui::GetCurrentContext();
        if (g.NavMoveSubmitted && g.NavMoveDir == ImGuiDir_Right && g.NavWindow != ImGui::GetCurrentWindow()) jump("use");
        if (done) { const std::vector<path> all = ticked; close_list(); picked(Pick::Songs, all); return; }
    }
    y += 30 * S;
    text(ImVec2(x, y), shorten(at.empty() ? "This PC" : plat::utf8(at), 13, w - bw - uw - 30 * S), 13, C.dim);
    y += 30 * S;

    path into;
    ImGui::SetCursorScreenPos(ImVec2(x - 6 * S, y));
    ImGui::BeginChild("list", ImVec2(w + 12 * S, o.y + size.y - y - 8 * S), ImGuiChildFlags_NavFlattened);
    const float rh = 38 * S;
    const ImVec2 base = ImGui::GetCursorScreenPos();
    for (size_t i = 0; i < entries.size(); i++) {
        const Entry& e = entries[i];
        const std::string id = "e" + std::to_string(i);
        const ImVec2 a = base + ImVec2(6 * S, 4 * S + rh * i);
        ImGui::SetCursorScreenPos(a);
        const bool hit = ImGui::InvisibleButton(id.c_str(), ImVec2(w - 8 * S, rh), ImGuiButtonFlags_EnableNav);
        if (ImGui::IsItemHovered()) ImGui::GetWindowDrawList()->AddRectFilled(a, a + ImVec2(w - 8 * S, rh), C.hover, 4 * S);
        focus_on(id.c_str());
        icon(at.empty() ? Icon::Drive : e.folder ? Icon::Folder : Icon::File, a + ImVec2(20 * S, rh / 2), e.folder ? C.dim : C.accent);
        text(a + ImVec2(42 * S, (rh - measure(e.name, 14).y) / 2), shorten(e.name, 14, w - 60 * S), 14, C.text);
        const auto mark = std::find(ticked.begin(), ticked.end(), e.p);
        if (mark != ticked.end()) tick(a + ImVec2(w - 34 * S, (rh - 14 * S) / 2), 14 * S, C.accent);
        if (!hit) continue;
        if (e.folder) into = e.p;
        else if (!many) use = e.p;
        else if (mark != ticked.end()) ticked.erase(mark);
        else ticked.push_back(e.p);
    }
    if (entries.empty())
        text(base + ImVec2(6 * S, 8 * S), !list_error.empty() ? list_error : pick == Pick::Iso ? "No ISO here" : many ? "No songs here" : pick == Pick::Mod ? "No mods here" : pick == Pick::Pack ? "No music file here" : "No folders here", 14, C.dim);
    ImGui::Dummy(ImVec2(1, 4 * S));
    ImGui::EndChild();

    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (at.empty()) leave = true;
        else { const path up = at.parent_path(); open_list(up == at ? path() : up, at); return; }
    }
    if (!into.empty()) open_list(into);
    else if (!use.empty()) { close_list(); picked(pick, std::vector<path>{ use }); }
    else if (leave) close_list();
}

void App::draw_installing(ImVec2 o, ImVec2 size)
{
    const bool failed = !work_error.empty() && !worker.joinable();
    const float w = page_width(size, 640), pad = 28 * S, in = w - 2 * pad;
    const float body = failed ? measure(work_error, 14, Font::Regular, in).y + 20 * S : 50 * S;
    const float h = pad * 2 + 38 * S + body + 40 * S;
    const ImVec2 a(o.x + std::round((size.x - w) / 2), o.y + std::round((size.y - h) / 2));
    panel(a, a + ImVec2(w, h));
    ImVec2 p = a + ImVec2(pad, pad);
    text(p, failed ? (dir_used ? "The update failed" : "Installation stopped") : repairing ? "Repairing" : dir_used ? "Updating" : "Installing", 20, C.text, Font::Bold);
    p.y += 38 * S;
    if (failed) {
        text(p, work_error, 14, C.error, Font::Regular, in);
        p.y += body;
        const float bw = (in - 10 * S) / 2;
        if (button("again", p, ImVec2(bw, 40 * S), "Try again", Kind::Primary)) install();
        focus_on("again");
        if (button("back", p + ImVec2(bw + 10 * S, 0), ImVec2(bw, 40 * S), "Back", Kind::Quiet)) { work_error.clear(); check_dir(); go(Page::Setup, dir_used ? "update" : "install"); }
        return;
    }
    const double gf = game_frac, f = dir_used ? (double)program_frac : .02 * program_frac + .98 * gf;
    static double shown = 0;                      // never backwards within one run
    shown = gf > 0 || program_frac > .5 ? std::max(shown, f) : f;
    look::progress(p, in, shown);
    const std::string pc = percent(shown);
    text(p + ImVec2(0, 16 * S), cancel ? "Stopping" : gf >= .45 ? "Unpacking the game" : gf > 0 ? "Copying the game" : "Copying the program", 13, C.dim);
    text(p + ImVec2(in - measure(pc, 13).x, 16 * S), pc, 13, C.dim);
    p.y += body;
    if (button("cancel", p, ImVec2(in, 40 * S), "Cancel", Kind::Quiet, !cancel)) cancel = true;
    focus_on("cancel");
}

void App::draw_remove(ImVec2 o, ImVec2 size)
{
    const bool gone = page == Page::Removed;
    const float w = page_width(size, 640), pad = 28 * S, in = w - 2 * pad;
    const std::string where = plat::utf8(dir);
    const std::string note = !gone ? where : keep ? "Your saves, music, mods and settings are still in " + where + "." : "";
    const float nh = note.empty() ? 12 * S : measure(note, 13, Font::Regular, in).y + 18 * S;
    const float eh = work_error.empty() ? 0 : measure(work_error, 13, Font::Regular, in).y + 14 * S;
    const float h = pad * 2 + 36 * S + nh + (gone ? 0 : 44 * S) + eh + 40 * S;
    const ImVec2 a(o.x + std::round((size.x - w) / 2), o.y + std::round((size.y - h) / 2));
    panel(a, a + ImVec2(w, h));
    ImVec2 p = a + ImVec2(pad, pad);
    text(p, gone ? std::string(kAppName) + " is uninstalled" : std::string("Uninstall ") + kAppName + "?", 20, C.text, Font::Bold);
    p.y += 36 * S;
    if (nh) { text(p, note, 13, C.dim, Font::Regular, in); p.y += nh; }
    if (gone) {
        if (button("close", p, ImVec2(in, 40 * S), "Close", Kind::Primary)) quit = true;
        focus_on("close");
        return;
    }
    check("keep", p, "Keep saves, music, mods and settings", &keep);
    p.y += 44 * S;
    if (eh) { text(p, work_error, 13, C.error, Font::Regular, in); p.y += eh; }
    const float bw = (in - 10 * S) / 2;
    if (button("remove", p, ImVec2(bw, 40 * S), busy() ? "Uninstalling" : "Uninstall", Kind::Primary, !busy())) remove();
    focus_on("remove");
    if (button("no", p + ImVec2(bw + 10 * S, 0), ImVec2(bw, 40 * S), "Cancel", Kind::Quiet, !busy())) {
        if (removing) quit = true;
        else { work_error.clear(); check_dir(); go(Page::Setup, "uninstall"); }
    }
    focus_on("no");
}

void App::draw(ImVec2 o, ImVec2 size)
{
    // As on the website: always in sight, the version on the left. The buttons are shown to
    // whoever used a controller last.
    const bool ours = page == Page::Home || page == Page::SignIn || page == Page::News;
    const float bar = 29 * S;
    const ImVec2 in(size.x, size.y - bar);
    const Page now = page;
    area = Area::None;
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    if (ImGuiWindow* w = ImGui::GetCurrentWindow(); now == Page::Home && g.NavId && g.NavWindow && g.NavWindow->RootWindowForNav == w) {
        const ImVec2 c = ImGui::WindowRectRelToAbs(g.NavWindow, g.NavWindow->NavRectRel[ImGuiNavLayer_Main]).GetCenter();
        area = c.y < o.y ? Area::Bar : c.x < o.x + 190 * S ? Area::Menu : Area::Page;
    }
    switch (now) {
    case Page::Setup: draw_setup(o, in); break;
    case Page::Browse: draw_list(o, in); break;
    case Page::Installing: draw_installing(o, in); break;
    case Page::Home: draw_home(o, in); break;
    case Page::SignIn: draw_sign(o, in); break;
    case Page::News: draw_news(o, in); break;
    case Page::Remove:
    case Page::Removed: draw_remove(o, in); break;
    }
    const ImVec2 f(o.x, o.y + size.y - bar);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(f, o + size, C.side);
    dl->AddRectFilled(f, ImVec2(o.x + size.x, f.y + std::max(1.0f, std::floor(S))), C.line);
    if (ours && !version.empty()) {
        const std::string t = "Version " + version;
        text(f + ImVec2(16 * S, (bar - measure(t, 12).y) / 2), t, 12, C.dim);
    }
    if (!pad_used) return;
    ImVec2 r(o.x + size.x - 16 * S, f.y + bar / 2);
    const bool list = !g.OpenPopupStack.empty();
    if (list || (now == Page::Setup && repairing) || now == Page::Browse || now == Page::SignIn || now == Page::News) r.x -= hint(r, "B", "Back") + 18 * S;
    else if (now == Page::Home && (area == Area::Page || area == Area::Bar)) r.x -= hint(r, "B", area == Area::Page && (view != View::Main || keys) ? "Back" : "Menu") + 18 * S;
    if (keys && (now == Page::SignIn || (now == Page::Home && (tab == Tab::Music || tab == Tab::Help)))) r.x -= hint(r, "X", "Delete") + 18 * S;
    if (now == Page::Browse && pick == Pick::Songs && !ticked.empty()) r.x -= hint(r, "X", "Add") + 18 * S;
    if (now == Page::Home && area == Area::Page && (view == View::Servers || (tab == Tab::Mods && view == View::Main)) && removable) r.x -= hint(r, "X", tab == Tab::Mods ? "More" : "Remove") + 18 * S;
    r.x -= hint(r, "A", "Select") + 18 * S;
    if (now == Page::Home && !list) hint(r, "LB  RB", "Pages");
}
