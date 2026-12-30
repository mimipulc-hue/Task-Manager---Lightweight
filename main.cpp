// Light Task Manager: processes, performance graphs and startup programs.
#include <FL/Fl.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Menu_Item.H>
#include <FL/Fl_Preferences.H>
#include <FL/Fl_Table.H>
#include <FL/Fl_Tabs.H>
#include <FL/fl_ask.H>
#include <FL/fl_draw.H>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <set>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <FL/x.H>
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif
#include "sys.h"

static double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static std::string lower(std::string s) {
    for (auto &c : s) c = (char)tolower((unsigned char)c);
    return s;
}
// FLTK reads "@" in labels as a drawing command; "@@" shows a real one.
static std::string escape(const std::string &s) {
    std::string out;
    for (char c : s) out += c == '@' ? "@@" : std::string(1, c);
    return out;
}
static std::string format(const char *f, double a, double b = 0, double c = 0) {
    char text[160];
    snprintf(text, sizeof text, f, a, b, c);
    return text;
}

static bool darkMode = false;

// 1234567 bytes -> "1.2 MB"
static std::string bytes(double n) {
    const char *units[] = {"B", "KB", "MB", "GB", "TB"};
    int u = 0;
    while (n >= 1000 && u < 4) { n /= 1024; u++; }
    char text[32];
    snprintf(text, sizeof text, u ? "%.1f %s" : "%.0f %s", n, units[u]);
    return text;
}

// A read-only table where whole rows can be selected. Rows are identified by id.
class Table : public Fl_Table {
public:
    struct Row { int id; std::vector<std::string> cells; };
    std::vector<Row> data;
    std::set<int> selected;
    std::function<void(int)> onHeader;
    std::function<void()> onMenu, onDelete;
    std::vector<std::string> titles;
    std::vector<bool> right;

    Table(int x, int y, int w, int h, std::vector<std::string> t, std::vector<int> widths,
          std::vector<bool> r, int stretch)
        : Fl_Table(x, y, w, h), titles(t), right(r), stretch_(stretch) {
        cols((int)t.size());
        for (size_t i = 0; i < widths.size(); i++) col_width((int)i, widths[i]);
        col_header(1);
        col_header_height(24);
        col_resize(1);
        row_height_all(22);
        end();
        fit();
    }
    void set(std::vector<Row> rowsNow) {
        data = std::move(rowsNow);
        if (rows() != (int)data.size()) {
            rows((int)data.size());
            row_height_all(22);
        }
        redraw();
    }
    void resize(int x, int y, int w, int h) override {
        Fl_Table::resize(x, y, w, h);
        fit();
    }
    int handle(int event) override {
        if (event == FL_PUSH) {
            int row, col;
            ResizeFlag flag;
            TableContext where = cursor2rowcol(row, col, flag);
            if (where == CONTEXT_COL_HEADER && flag == RESIZE_NONE && onHeader && Fl::event_button() == 1) {
                onHeader(col);
                return 1;
            }
            if (where == CONTEXT_CELL && row < (int)data.size()) {
                take_focus();
                click(row);
                if (Fl::event_button() == 3 && onMenu) onMenu();
                return 1;
            }
        }
        if (event == FL_FOCUS || event == FL_UNFOCUS) return 1;
        if (event == FL_KEYBOARD) {
            int key = Fl::event_key();
            if (key == FL_Delete && onDelete) { onDelete(); return 1; }
            if ((key == FL_Up || key == FL_Down) && !data.empty()) {
                int row = std::max(0, std::min((int)data.size() - 1, indexOf(cursor_) + (key == FL_Up ? -1 : 1)));
                selected = {data[row].id};
                cursor_ = data[row].id;
                int top, bottom, left, rightCol;
                visible_cells(top, bottom, left, rightCol);
                if (row <= top) row_position(row);
                else if (row >= bottom) row_position(std::max(0, top + 1));
                redraw();
                return 1;
            }
        }
        return Fl_Table::handle(event);
    }

private:
    int stretch_, cursor_ = -1;
    int indexOf(int id) const {
        for (size_t i = 0; i < data.size(); i++)
            if (data[i].id == id) return (int)i;
        return -1;
    }
    void click(int row) {
        int id = data[row].id, from = indexOf(cursor_);
        if (Fl::event_button() == 3 && selected.count(id)) return;
        if (Fl::event_state(FL_SHIFT) && from >= 0) {
            selected.clear();
            for (int i = std::min(from, row); i <= std::max(from, row); i++) selected.insert(data[i].id);
        } else if (Fl::event_state(FL_CTRL)) {
            if (!selected.erase(id)) selected.insert(id);
            cursor_ = id;
        } else {
            selected = {id};
            cursor_ = id;
        }
        redraw();
    }
    void fit() {   // one column takes the spare width
        if (stretch_ >= cols()) return;
        int used = 20;
        for (int i = 0; i < cols(); i++)
            if (i != stretch_) used += col_width(i);
        col_width(stretch_, std::max(160, w() - used));
    }
    void draw_cell(TableContext context, int r, int c, int x, int y, int w, int h) override {
        if (context == CONTEXT_STARTPAGE) { fl_font(FL_HELVETICA, 13); return; }
        if (context != CONTEXT_CELL && context != CONTEXT_COL_HEADER) return;
        fl_push_clip(x, y, w, h);
        bool header = context == CONTEXT_COL_HEADER;
        bool chosen = !header && r < (int)data.size() && selected.count(data[r].id);
        fl_color(header ? FL_BACKGROUND_COLOR : chosen ? fl_rgb_color(0, 95, 184) : FL_BACKGROUND2_COLOR);
        fl_rectf(x, y, w, h);
        if (header) { fl_color(FL_DARK2); fl_line(x + w - 1, y, x + w - 1, y + h); fl_line(x, y + h - 1, x + w, y + h - 1); }
        fl_font(header ? FL_HELVETICA_BOLD : FL_HELVETICA, 13);
        fl_color(chosen ? fl_rgb_color(255, 255, 255) : FL_FOREGROUND_COLOR);
        const std::string &text = header ? titles[c] : r < (int)data.size() ? data[r].cells[c] : "";
        fl_draw(text.c_str(), x + 5, y, w - 10, h, right[c] && !header ? FL_ALIGN_RIGHT : FL_ALIGN_LEFT, 0, 0);
        fl_pop_clip();
    }
};

// Part name on top, current value below it, then two minutes of history.
class Graph : public Fl_Widget {
public:
    std::string name, value;
    bool rate = false;
    Graph(const char *title, Fl_Color color) : Fl_Widget(0, 0, 10, 10), value(title), color_(color) {}
    void add(double amount, const std::string &text) {
        double t = now();
        points_.push_back({t, amount});
        while (t - points_.front().first > 120) points_.pop_front();
        value = text;
        if (visible_r()) redraw();
    }
    void draw() override {
        fl_push_clip(x(), y(), w(), h());
        fl_color(FL_BACKGROUND_COLOR);
        fl_rectf(x(), y(), w(), h());
        int lineCount = 1 + (int)std::count(name.begin(), name.end(), '\n');
        int top = y() + 8 + lineCount * 19 + 20;
        fl_color(FL_FOREGROUND_COLOR);
        fl_font(FL_HELVETICA_BOLD, 15);
        fl_draw(name.c_str(), x() + 10, y() + 6, w() - 20, lineCount * 19, Fl_Align(FL_ALIGN_LEFT | FL_ALIGN_TOP), 0, 0);
        fl_font(FL_HELVETICA, 13);
        fl_draw(value.c_str(), x() + 10, top - 20, w() - 20, 18, FL_ALIGN_LEFT, 0, 0);
        int gx = x() + 10, gw = w() - 20, gh = std::max(20, y() + h() - top - 4);
        double full = 100;
        if (rate) {   // next power of two above the highest point, at least 16 KB/s
            full = 16384;
            for (auto &p : points_)
                while (p.second > full) full *= 2;
        }
        fl_color(FL_BACKGROUND2_COLOR);
        fl_rectf(gx, top, gw, gh);
        fl_color(FL_DARK2);
        fl_rect(gx, top, gw, gh);
        fl_font(FL_HELVETICA, 11);
        for (int level = 25; level < 100; level += 25) {
            int yy = top + gh - gh * level / 100;
            fl_color(darkMode ? fl_rgb_color(62, 62, 62) : fl_rgb_color(228, 228, 228));
            fl_line(gx + 1, yy, gx + gw - 2, yy);
            fl_color(fl_rgb_color(130, 130, 130));
            std::string mark = rate ? bytes(full * level / 100) + "/s" : std::to_string(level) + "%";
            fl_draw(mark.c_str(), gx + 4, yy - 2);
        }
        if (points_.size() > 1) {
            fl_color(color_);
            fl_line_style(FL_SOLID, 2);
            fl_begin_line();
            for (auto &p : points_) {
                double px = gx + gw - 2 - (points_.back().first - p.first) / 120.0 * (gw - 3);
                fl_vertex(px, top + gh - 2 - (gh - 4) * p.second / full);
            }
            fl_end_line();
            fl_line_style(0);
        }
        fl_pop_clip();
    }

private:
    Fl_Color color_;
    std::deque<std::pair<double, double>> points_;
};

class App : public Fl_Double_Window {
public:
    App() : Fl_Double_Window(850, 700, "Light Task Manager") {
        tabs = new Fl_Tabs(0, 0, 850, 674);

        pages[0] = new Fl_Group(0, 26, 850, 648, "Processes");
        Fl_Group *bar = new Fl_Group(0, 26, 850, 44);
        search = new Fl_Input(70, 35, 250, 26, "Search:");
        search->when(FL_WHEN_CHANGED);
        search->callback([](Fl_Widget *, void *a) { ((App *)a)->fillProcesses(); }, this);
        Fl_Box_ *gap = new Fl_Box_(330, 35, 180, 26);
        pause = new Fl_Check_Button(520, 35, 80, 26, "Pause");
        button(620, 35, 100, "End tree", [](Fl_Widget *, void *a) { ((App *)a)->endTask(true); });
        button(730, 35, 110, "End task", [](Fl_Widget *, void *a) { ((App *)a)->endTask(false); });
        bar->resizable(gap);
        bar->end();
        processes = new Table(8, 70, 834, 600, {"Name", "PID", "CPU %", "Memory (MB)", "Status", "User"},
                              {260, 70, 70, 110, 90, 180}, {false, true, true, true, false, false}, 0);
        processes->onHeader = [this](int c) {
            if (c == sortColumn) descending = !descending;
            else { sortColumn = c; descending = c == 2 || c == 3; }
            fillProcesses();
        };
        processes->onMenu = [this] { menu(); };
        processes->onDelete = [this] { endTask(false); };
        pages[0]->resizable(processes);
        pages[0]->end();

        pages[1] = new Fl_Group(0, 26, 850, 648, "Performance");
        graphs[0] = new Graph("CPU", fl_rgb_color(31, 119, 180));
        graphs[1] = new Graph("Memory", fl_rgb_color(142, 68, 173));
        graphs[2] = new Graph("GPU", fl_rgb_color(46, 139, 87));
        for (int i = 0; i < 3; i++) graphs[i]->resize(0, 28 + i * 215, 850, 215);
        pages[1]->end();

        pages[2] = new Fl_Group(0, 26, 850, 648, "Startup");
        Fl_Group *bar2 = new Fl_Group(0, 26, 850, 44);
        button(8, 35, 90, "Enable", [](Fl_Widget *, void *a) { ((App *)a)->switchStartup(true); });
        button(104, 35, 90, "Disable", [](Fl_Widget *, void *a) { ((App *)a)->switchStartup(false); });
        Fl_Box_ *gap2 = new Fl_Box_(200, 35, 500, 26);
        button(752, 35, 90, "Reload", [](Fl_Widget *, void *a) { ((App *)a)->loadStartup(); });
        bar2->resizable(gap2);
        bar2->end();
        startup = new Table(8, 70, 834, 600, {"Name", "State", "For", "Command"}, {200, 80, 80, 400},
                            {false, false, false, false}, 3);
        pages[2]->resizable(startup);
        pages[2]->end();

        pages[3] = new Fl_Group(0, 26, 850, 648, "Network");
        graphs[3] = new Graph("Download", fl_rgb_color(230, 126, 34));
        graphs[4] = new Graph("Upload", fl_rgb_color(22, 160, 133));
        for (int i = 3; i < 5; i++) {
            graphs[i]->resize(0, 28 + (i - 3) * 322, 850, 322);
            graphs[i]->rate = true;
        }
        pages[3]->end();

        tabs->end();
        tabs->callback([](Fl_Widget *, void *a) { ((App *)a)->tabChanged(); }, this);
        dark = new Fl_Check_Button(742, 674, 104, 26, "Dark mode");
        dark->callback([](Fl_Widget *, void *a) {
            App *app = (App *)a;
            app->applyTheme(app->dark->value() != 0);
            app->settings.set("dark", app->dark->value() ? 1 : 0);
            app->settings.flush();
        }, this);
        status = new Fl_Box_(8, 674, 730, 26);
        status->align(Fl_Align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE));
        end();
        resizable(tabs);
        size_range(640, 560);
        // Escape clears the search box instead of closing the window.
        callback([](Fl_Widget *w, void *) {
            if (Fl::event() == FL_SHORTCUT && Fl::event_key() == FL_Escape) return;
            w->hide();
        });

        int saved = 0;
        settings.get("dark", saved, systemPrefersDark() ? 1 : 0);
        dark->value(saved);
        applyTheme(saved != 0);
        totalCpuPercent();
        gpuPercent();
        refresh();
        Fl::add_timeout(0.5, tick, this);   // the first CPU reading needs a second pass
    }

    void applyTheme(bool on) {
        darkMode = on;
        if (on) {
            Fl::background(43, 43, 43);
            Fl::background2(30, 30, 30);
            Fl::foreground(232, 232, 232);
        } else {
            Fl::background(192, 192, 192);
            Fl::background2(255, 255, 255);
            Fl::foreground(0, 0, 0);
        }
#ifdef _WIN32
        if (shown()) setTitleBar((void *)fl_xid(this), on);
#endif
        Fl::redraw();
    }

    int handle(int event) override {
        if (event == FL_SHORTCUT || event == FL_KEYBOARD) {
            if (Fl::event_key() == FL_F + 5) { refresh(); return 1; }
            if (Fl::event_key() == FL_Escape) { search->value(""); fillProcesses(); return 1; }
            if (Fl::event_key() == 'f' && Fl::event_state(FL_CTRL)) { search->take_focus(); return 1; }
        }
        int used = Fl_Double_Window::handle(event);
        if (event == FL_SHOW) {
            refresh();   // restored after being minimized
#ifdef _WIN32
            setTitleBar((void *)fl_xid(this), darkMode);
#endif
        }
        return used;
    }

private:
    // A plain label-less box, used for spacing and for the status line.
    struct Fl_Box_ : Fl_Widget {
        Fl_Box_(int x, int y, int w, int h) : Fl_Widget(x, y, w, h) {}
        void draw() override {
            fl_color(FL_BACKGROUND_COLOR);
            fl_rectf(x(), y(), this->w(), h());
            fl_color(FL_FOREGROUND_COLOR);
            fl_font(FL_HELVETICA, 13);
            if (label()) fl_draw(label(), x(), y(), this->w(), h(), FL_ALIGN_LEFT, 0, 0);
        }
    };

    Fl_Tabs *tabs;
    Fl_Group *pages[4];
    Fl_Check_Button *dark;
    Fl_Preferences settings{Fl_Preferences::USER, "LightTaskManager", "settings"};
    std::map<std::string, std::pair<uint64_t, uint64_t>> lastNet;
    double netTime = 0, received = 0, sent = 0;
    Fl_Input *search;
    Fl_Check_Button *pause;
    Table *processes, *startup;
    Graph *graphs[5];
    Fl_Box_ *status;
    std::vector<Process> list;
    std::vector<StartupItem> items;
    std::map<std::pair<int, uint64_t>, uint64_t> lastCpu;
    double lastTime = 0;
    int sortColumn = 2;
    bool descending = true, namesLoaded = false, startupLoaded = false, asking = false;

    void button(int x, int y, int w, const char *label, Fl_Callback *cb) {
        (new Fl_Button(x, y, w, 26, label))->callback(cb, this);
    }
    bool minimized() { return shown() && !visible(); }

    static void tick(void *a) {
        App *app = (App *)a;
        if (!app->shown()) return;
        app->refresh();
        Fl::repeat_timeout(app->minimized() ? 5.0 : 2.0, tick, a);
    }

    void refresh() {
        refreshNetwork();
        double cpu = totalCpuPercent(), gpu = gpuPercent();
        Memory m = readMemory();
        double percent = m.totalGB ? 100 * m.usedGB / m.totalGB : 0;
        graphs[0]->add(cpu, format("CPU: %.0f%%", cpu));
        graphs[1]->add(percent, format("Memory: %.0f%%  (%.1f of %.1f GB)", percent, m.usedGB, m.totalGB));
        if (gpu < 0) graphs[2]->value = "GPU: usage not available";
        else graphs[2]->add(gpu, format("GPU: %.0f%%", gpu));

        // The process list is only read while you are looking at it.
        bool wanted = tabs->value() == pages[0] && !minimized() && !asking && (!pause->value() || list.empty());
        int count = wanted ? readList() : countProcesses();
        status->copy_label((format("Processes: %.0f    CPU: %.0f%%    ", count, cpu) +
                            format("Memory: %.0f%% (%.1f of %.1f GB)", percent, m.usedGB, m.totalGB)).c_str());
        status->redraw();
    }

    void refreshNetwork() {
        double t = now(), elapsed = t - netTime;
        if (netTime && elapsed < 0.4) return;   // too soon for a meaningful speed
        std::vector<Adapter> adapters = readNetwork();
        double down = 0, up = 0, bootDown = 0, bootUp = 0;
        std::string names;
        std::map<std::string, std::pair<uint64_t, uint64_t>> seen;
        for (auto &a : adapters) {
            auto old = lastNet.find(a.id);
            if (old != lastNet.end() && a.received >= old->second.first && a.sent >= old->second.second) {
                down += double(a.received - old->second.first);
                up += double(a.sent - old->second.second);
            }
            seen[a.id] = {a.received, a.sent};
            bootDown += double(a.received);
            bootUp += double(a.sent);
            names += (names.empty() ? "" : "\n") + a.name;
            if (a.linkMbit > 0) names += format("  (link speed %.0f Mbit/s)", a.linkMbit);
        }
        lastNet.swap(seen);
        received += down;
        sent += up;
        if (netTime) { down /= elapsed; up /= elapsed; }
        netTime = t;

        graphs[3]->name = names.empty() ? "No network connection" : names;
        graphs[4]->name = "Upload";
        auto text = [](const char *what, double speed, double session, double boot) {
            return std::string(what) + ": " + bytes(speed) + "/s" + format("  (%.1f Mbit/s)", speed * 8 / 1e6) +
                   "     Used: " + bytes(session) + " since the app opened, " + bytes(boot) + " since startup";
        };
        graphs[3]->add(down, text("Download", down, received, bootDown));
        graphs[4]->add(up, text("Upload", up, sent, bootUp));
    }

    int readList() {
        list = readProcesses();
        double t = now(), scale = (t - lastTime) * ticksPerSecond() * cpuCount();
        std::map<std::pair<int, uint64_t>, uint64_t> seen;
        for (auto &p : list) {
            auto key = std::make_pair(p.pid, p.started);
            auto old = lastCpu.find(key);
            if (old != lastCpu.end() && scale > 0 && p.cpuTime >= old->second)
                p.cpu = std::min(100.0, 100.0 * (p.cpuTime - old->second) / scale);
            seen[key] = p.cpuTime;
        }
        lastCpu.swap(seen);
        lastTime = t;
        fillProcesses();
        return (int)list.size();
    }

    void fillProcesses() {
        std::string text = lower(search->value());
        std::vector<const Process *> shownList;
        for (auto &p : list)
            if (text.empty() || lower(p.name).find(text) != std::string::npos || text == std::to_string(p.pid))
                shownList.push_back(&p);
        int c = sortColumn;
        bool down = descending;
        std::stable_sort(shownList.begin(), shownList.end(), [&](const Process *x, const Process *y) {
            const Process &a = down ? *y : *x, &b = down ? *x : *y;
            if (c == 1) return a.pid < b.pid;
            if (c == 2) return a.cpu < b.cpu;
            if (c == 3) return a.memMB < b.memMB;
            if (c == 4) return a.status < b.status;
            return lower(c == 0 ? a.name : a.user) < lower(c == 0 ? b.name : b.user);
        });
        std::vector<Table::Row> rows;
        for (auto p : shownList)
            rows.push_back({p->pid, {p->name, std::to_string(p->pid), format("%.1f", p->cpu),
                                     format("%.1f", p->memMB), p->status, p->user}});
        processes->set(std::move(rows));
    }

    void tabChanged() {
        if (tabs->value() == pages[1] && !namesLoaded) {
            namesLoaded = true;
            graphs[0]->name = cpuName();
            graphs[1]->name = ramName();
            graphs[2]->name = gpuName();
        }
        if (tabs->value() == pages[2] && !startupLoaded) loadStartup();
        if (tabs->value() == pages[0]) refresh();
        redraw();
    }

    void menu() {
        Fl_Menu_Item entries[] = {{"End task"}, {"End process tree", 0, 0, 0, FL_MENU_DIVIDER},
                                  {"Open file location"}, {0}};
        asking = true;   // keep the list still while the menu is open
        const Fl_Menu_Item *m = entries->popup(Fl::event_x(), Fl::event_y());
        asking = false;
        if (m == &entries[0]) endTask(false);
        else if (m == &entries[1]) endTask(true);
        else if (m == &entries[2]) {
            for (auto &p : list)
                if (processes->selected.count(p.pid)) {
                    if (!openLocation(p)) fl_alert("The file location is not available.");
                    break;
                }
        }
    }

    void endTask(bool tree) {
        std::vector<Process> targets;
        std::set<int> added;
        for (auto &p : list)
            if (processes->selected.count(p.pid) && added.insert(p.pid).second) targets.push_back(p);
        if (targets.empty()) return;
        if (tree) {
            std::vector<Process> all = readProcesses();
            for (size_t i = 0; i < targets.size(); i++) {
                Process parent = targets[i];
                for (auto &p : all)   // a child cannot be older than its parent
                    if (p.ppid == parent.pid && p.started >= parent.started && added.insert(p.pid).second)
                        targets.push_back(p);
            }
            std::reverse(targets.begin(), targets.end());   // children first
        }
        int self = getpid();
        targets.erase(std::remove_if(targets.begin(), targets.end(), [&](const Process &p) {
            return isProtected(p.pid) || p.pid == self; }), targets.end());
        if (targets.empty()) { fl_alert("This process cannot be ended from here."); return; }

        static const std::set<std::string> critical = {
            "system", "registry", "smss.exe", "csrss.exe", "wininit.exe", "winlogon.exe", "services.exe",
            "lsass.exe", "svchost.exe", "dwm.exe", "memory compression", "systemd", "init", "dbus-daemon",
            "dbus-broker", "xorg", "xwayland", "gnome-shell", "gnome-session-binary", "kwin_x11",
            "kwin_wayland", "plasmashell", "gdm3", "sddm", "lightdm"};
        std::string message = "End " + std::to_string(targets.size()) + " process(es)?\n\n";
        bool danger = false;
        for (size_t i = 0; i < targets.size(); i++) {
            danger |= critical.count(lower(targets[i].name)) > 0;
            if (i < 10) message += targets[i].name + "\n";
        }
        if (targets.size() > 10) message += "...and " + std::to_string(targets.size() - 10) + " more\n";
        message += "\nUnsaved work in them will be lost.";
        if (danger) message += "\n\nWARNING: this includes a system process.\nYour PC may crash or sign you out.";

        asking = true;
        // "Cancel" is what Escape chooses, and Enter never ends anything.
        int answer = fl_choice("%s", "Cancel", 0, "End", message.c_str());
        asking = false;
        if (answer != 2) return;
        std::string failed;
        for (auto &p : targets)
            if (!killProcess(p)) failed += p.name + "\n";
        if (!failed.empty())
            fl_alert("Could not end:\n%s\nTry running as administrator (root on Linux).", failed.c_str());
        processes->selected.clear();
        refresh();
    }

    void loadStartup() {
        startupLoaded = true;
        items = startupItems();
        std::stable_sort(items.begin(), items.end(), [](const StartupItem &a, const StartupItem &b) {
            return lower(a.name) < lower(b.name); });
        std::vector<Table::Row> rows;
        for (size_t i = 0; i < items.size(); i++)
            rows.push_back({(int)i, {items[i].name, items[i].enabled ? "Enabled" : "Disabled",
                                     items[i].who, items[i].command}});
        startup->set(std::move(rows));
    }

    void switchStartup(bool enabled) {
        std::string failed;
        for (int i : startup->selected)
            if (i < (int)items.size() && !setStartup(items[i], enabled)) failed += items[i].name + "\n";
        loadStartup();
        if (!failed.empty())
            fl_alert("Could not change:\n%s\nOn Windows, entries for all users need administrator rights.",
                     failed.c_str());
    }
};

int main(int argc, char **argv) {
    Fl::scheme("gtk+");
    fl_message_title_default("Light Task Manager");
    App app;
    app.show(argc, argv);
    return Fl::run();
}
