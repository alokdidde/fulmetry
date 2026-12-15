// The project switcher (the "switcher" panel in workbench.xml), opened from the brand or Ctrl/Cmd+P: find a
// project, start one from an idea, or open a recent one or the sample. Dots show threads working or waiting in
// each project; the brand's badge counts threads waiting on the person in the other projects.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>

#include "WorkbenchView.h"

namespace fulmetry::ui {

using namespace kit;
using namespace kit::color;

namespace {

void setText(Rid label, const std::string& text) {
    if (label != R_INVALID_ID) Rlabel_set_text(label, text.c_str());
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string shorten(const std::string& s, size_t max) {
    if (s.size() <= max) return s;
    size_t cut = max;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    return s.substr(0, cut) + "\xE2\x80\xA6";
}

std::string folderOf(const std::string& projectFile) {
    std::error_code ec;
    auto dir = std::filesystem::weakly_canonical(std::filesystem::absolute(projectFile).parent_path(), ec);
    return ec ? std::filesystem::absolute(projectFile).parent_path().string() : dir.string();
}

std::string canonical(const std::string& folder) {
    std::error_code ec;
    auto dir = std::filesystem::weakly_canonical(folder, ec);
    return ec ? folder : dir.string();
}

}  // namespace

void WorkbenchView::bindSwitcher() {
    Rid search = find("switcher.search");
    Rwidget_set_font(search, fonts_.regular);
    Rwidget_set_metric(search, R_METRIC_FONT_SIZE, 13.5f);
    Rtext_input_set_changed_callback(
        search, [](Rid, const char*, void* user) {
            auto* v = static_cast<WorkbenchView*>(user);
            v->post([v] { v->buildSwitcher(); });
        },
        this);
    // Enter opens the only match, or starts a project from what was typed.
    Rtext_input_set_committed_callback(
        search,
        [](Rid w, const char*, void* user) {
            auto* v = static_cast<WorkbenchView*>(user);
            const std::string text = Rtext_input_get_text(w) ? Rtext_input_get_text(w) : "";
            v->post([v, text] {
                const std::string q = lower(text);
                std::vector<const ProjectEntry*> hits;
                for (const auto* list : {&v->projects_.recent, &v->projects_.samples})
                    for (const auto& e : *list)
                        if (!q.empty() && lower(e.name).find(q) != std::string::npos) hits.push_back(&e);
                if (hits.size() == 1) v->openProject(hits.front()->path);
                else if (hits.empty()) v->createProject(text);
            });
        },
        this);
    onClick(find("brand.button"), [this] { post([this] { setSwitcherOpen(!switcherOpen_); }); },
            {kHud, kHud2, 1, 1, true});
    onClick(find("switcher.agents"), [this] { post([this] { setSwitcherOpen(false); setOnboardOpen(true); }); },
            {kHud2, 0xE9ECEF, 1, 1, true});
    Raction_bind(
        "wb.switcher",
        [](Rid, const char*, void* user) {
            auto* v = static_cast<WorkbenchView*>(user);
            v->post([v] { v->setSwitcherOpen(!v->switcherOpen_); });
        },
        this);
}

void WorkbenchView::setProjectLists(ProjectLists lists) {
    projects_ = std::move(lists);
    if (switcherOpen_) buildSwitcher();
    buildBrandBadge();
}

void WorkbenchView::setNoProject(bool none) {
    noProject_ = none;
    shownVersion_ = shownChat_ = 0;
}

void WorkbenchView::setSwitcherOpen(bool open) {
    switcherOpen_ = open;
    if (open) {
        setPickerOpen(false);
        setMenuOpen(false);
        Rtext_input_set_text(find("switcher.search"), "");
        buildSwitcher();
    }
    Rwidget_set_visibility(find("switcher"), open ? R_VISIBLE : R_COLLAPSED);
    std::printf("switcher %s\n", open ? "open" : "closed");
    std::fflush(stdout);
}

void WorkbenchView::buildBrandBadge() {
    const std::string here = projects_.current.empty() ? std::string() : folderOf(projects_.current);
    int waiting = 0;
    for (const auto& a : model_.projectActivity())
        if (canonical(a.root) != here) waiting += a.waiting;
    Rwidget_set_visibility(find("brand.badge"), waiting > 0 ? R_VISIBLE : R_COLLAPSED);
    setText(find("brand.badge.label"), std::to_string(waiting));
}

void WorkbenchView::buildSwitcher() {
    const bool signedIn = !model_.needsOnboarding();
    setText(find("switcher.harness"), signedIn ? model_.choiceLabel() : "No coding agent connected");
    setBackground(find("switcher.harness.dot"), signedIn ? kPass : kAccent);

    const char* raw = Rtext_input_get_text(find("switcher.search"));
    const std::string typed = raw ? raw : "";
    const std::string q = lower(typed);
    const std::string here = projects_.current.empty() ? std::string() : folderOf(projects_.current);
    Rid list = find("switcher.list");
    Rwidget_clear_children(list);

    auto row = [&](const ProjectEntry& e) {
        const bool current = !here.empty() && folderOf(e.path) == here;
        Rid b = border(list, current ? kHud2 : kHud, 1, 4, 10, 8);
        Rid line = hbox(b, 10);
        Rid text = vbox(line, 2);
        Rslot_set_fill(text, 1);
        label(text, e.name, fonts_.semibold, 13.5f, kInk);
        label(text, current ? "Open now" : e.detail, fonts_.regular, 12, kMute);
        // Threads at work in that project, and those waiting on the person.
        const std::string folder = folderOf(e.path);
        for (const auto& a : model_.projectActivity()) {
            if (canonical(a.root) != folder) continue;
            auto count = [&](int n, uint32_t c) {
                if (n <= 0) return;
                Rid pill = hbox(line, 4);
                Rslot_set_valign(pill, R_VALIGN_CENTER);
                Rid d = border(pill, c, 1, 3.5f, 0, 0);
                Rwidget_set_size(d, 7, 7);
                Rslot_set_valign(d, R_VALIGN_CENTER);
                Rid l = label(pill, std::to_string(n), fonts_.medium, 12, kMute);
                Rslot_set_valign(l, R_VALIGN_CENTER);
            };
            count(a.waiting, kRun);
            count(a.working, kPass);
        }
        if (!current)
            onClick(b, [this, path = e.path] { post([this, path] { openProject(path); }); }, {kHud, kHud2, 1, 1, true});
    };
    bool any = false;
    auto section = [&](const char* title, const std::vector<ProjectEntry>& entries) {
        bool head = false;
        for (const auto& e : entries) {
            if (!q.empty() && lower(e.name).find(q) == std::string::npos) continue;
            // The sample is listed once, under Sample, even after it was opened.
            if (&entries == &projects_.recent &&
                std::any_of(projects_.samples.begin(), projects_.samples.end(),
                            [&](const ProjectEntry& s) { return folderOf(s.path) == folderOf(e.path); }))
                continue;
            if (!head) {
                Rid h = eyebrow(list, title, 10.5f);
                Rslot_set_padding(h, 8, any ? 8 : 2, 0, 2);
                head = true;
            }
            any = true;
            row(e);
        }
    };
    section("Your projects", projects_.recent);
    section("Sample", projects_.samples);

    // Always last: a new project, from what was typed when nothing matches it.
    Rid make = border(list, kHud, 1, 4, 10, 8);
    Rid line = hbox(make, 8);
    Rid plus = label(line, "+", fonts_.semibold, 15, kAccent);
    Rslot_set_valign(plus, R_VALIGN_CENTER);
    const std::string what = typed.find_first_not_of(" \t") == std::string::npos
                                 ? std::string("New project: type what you want to make above")
                                 : "New project: \xE2\x80\x9C" + shorten(typed, 40) + "\xE2\x80\x9D";
    Rid l = label(line, what, fonts_.semibold, 13, typed.empty() ? kMute : kInk);
    Rslot_set_valign(l, R_VALIGN_CENTER);
    if (!typed.empty())
        onClick(make, [this, typed] { post([this, typed] { createProject(typed); }); }, {kHud, kHud2, 1, 1, true});
}

bool WorkbenchView::createProject(const std::string& idea) {
    if (!createHandler_) return false;
    const bool ok = createHandler_(idea);
    std::printf("create project from idea: %s\n", ok ? "made" : "refused");
    std::fflush(stdout);
    return ok;
}

void WorkbenchView::openProject(const std::string& path) {
    std::printf("open project: %s\n", path.c_str());
    std::fflush(stdout);
    if (openHandler_) openHandler_(path);
}

}  // namespace fulmetry::ui
