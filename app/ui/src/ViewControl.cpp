#include "fulmetry/ui/ViewControl.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace fulmetry::ui {

namespace {

// Lower-case words, punctuation dropped, a plural's s taken off: "Left gear-motors" -> left gear motor.
std::vector<std::string> words(const std::string& text) {
    std::string clean;
    for (unsigned char c : text) clean += std::isalnum(c) ? static_cast<char>(std::tolower(c)) : ' ';
    std::vector<std::string> out;
    std::istringstream in(clean);
    for (std::string w; in >> w;) {
        if (w == "the" || w == "a" || w == "an" || w == "of") continue;
        if (w.size() > 3 && w.back() == 's') w.pop_back();
        out.push_back(w);
    }
    return out;
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::optional<ObjectId> objectOf(const Project& project, const PartId& part) {
    for (const auto& o : project.objects)
        for (const auto& p : o.parts)
            if (p.id == part) return o.id;
    return std::nullopt;
}

}  // namespace

bool ViewControl::hidden(const PartId& part) const {
    if (isolated_.empty()) return false;
    return std::find(isolated_.begin(), isolated_.end(), part) == isolated_.end();
}

std::vector<PartId> ViewControl::findParts(const std::string& query) const {
    const auto parts = model_.project().allParts();
    const std::string q = lower(query);
    std::vector<PartId> exact, byWords;
    const auto want = words(query);
    for (const Part* p : parts) {
        if (p->id.value == query || lower(p->name) == q) {
            exact.push_back(p->id);
            continue;
        }
        if (want.empty()) continue;
        const auto have = words(p->name);
        if (std::all_of(want.begin(), want.end(), [&](const std::string& w) {
                return std::find(have.begin(), have.end(), w) != have.end();
            }))
            byWords.push_back(p->id);
    }
    return exact.empty() ? byWords : exact;
}

std::optional<int> ViewControl::findTab(const std::string& query) const {
    const std::string q = lower(query);
    if (q == "all" || q == "all objects") return 0;
    const auto& objects = model_.project().objects;
    for (size_t i = 0; i < objects.size(); ++i)
        if (objects[i].id.value == query || lower(objects[i].name) == q) return static_cast<int>(i) + 1;
    return std::nullopt;
}

std::optional<PartId> ViewControl::findPart(const std::string& query, Outcome& out) const {
    auto found = findParts(query);
    if (found.empty()) {
        out.unknown.push_back(query);
        return std::nullopt;
    }
    // Of several, one the person can see now.
    const auto scope = model_.scope();
    for (const auto& id : found)
        if (!scope || objectOf(model_.project(), id) == *scope) return id;
    return found.front();
}

ViewControl::Snapshot ViewControl::snapshot() const {
    Snapshot s;
    s.tab = model_.activeTab();
    s.selected = model_.selectedPart();
    s.exploded = model_.exploded();
    s.xray = model_.xray();
    s.isolated = isolated_;
    if (cameraSource_) s.camera = cameraSource_();
    return s;
}

void ViewControl::push() {
    back_.push_back(snapshot());
    if (back_.size() > kMaxBack) back_.erase(back_.begin());
}

void ViewControl::aimAt(CameraAim::Kind kind, std::optional<PartId> part, std::string from) {
    aim_ = {aim_.seq + 1, kind, std::move(part), std::move(from), std::nullopt};
}

void ViewControl::showTabOf(const std::vector<PartId>& parts) {
    // Parts outside the open object: show their object, or All objects when they span several.
    const auto scope = model_.scope();
    std::optional<ObjectId> one;
    bool several = false, outside = false;
    for (const auto& id : parts) {
        const auto o = objectOf(model_.project(), id);
        if (!o) continue;
        if (scope && *o != *scope) outside = true;
        if (one && *one != *o) several = true;
        one = o;
    }
    if (!outside) return;
    if (several || !one) {
        model_.selectTab(0);
        return;
    }
    if (auto tab = findTab(one->value)) model_.selectTab(*tab);
}

ViewControl::Outcome ViewControl::apply(const std::vector<ViewStep>& steps) {
    using K = ViewStep::Kind;
    Outcome out;
    bool pushed = false;
    const auto change = [&] {
        if (!pushed) push();
        pushed = true;
        out.changed = true;
    };
    for (const auto& step : steps) {
        switch (step.kind) {
            case K::Back:
                if (back()) out.changed = true;
                pushed = false;  // later steps are a change of their own
                break;
            case K::Simulate:
                out.simulate = step.on;
                break;
            case K::Isolate: {
                std::vector<PartId> parts;
                for (const auto& q : step.parts) {
                    auto found = findParts(q);
                    if (found.empty()) out.unknown.push_back(q);
                    for (auto& id : found)
                        if (std::find(parts.begin(), parts.end(), id) == parts.end()) parts.push_back(id);
                }
                if (parts.empty()) break;
                change();
                isolated_ = parts;
                showTabOf(parts);
                aimAt(CameraAim::Kind::Fit);
                break;
            }
            case K::ShowAll:
            case K::Reset:
                change();
                if (step.kind == K::ShowAll) isolated_.clear();
                aimAt(CameraAim::Kind::Fit);
                break;
            case K::Select: {
                if (step.parts.empty()) break;
                auto part = findPart(step.parts.front(), out);
                if (!part) break;
                change();
                model_.selectPart(*part);
                break;
            }
            case K::Frame:
            case K::Look: {
                std::optional<PartId> part;
                if (!step.parts.empty()) {
                    part = findPart(step.parts.front(), out);
                    if (!part) break;
                    showTabOf({*part});
                    if (hidden(*part)) isolated_.clear();
                }
                change();
                if (step.kind == K::Frame && !part) aimAt(CameraAim::Kind::Fit);
                else aimAt(CameraAim::Kind::Look, part, step.kind == K::Look ? step.from : std::string());
                break;
            }
            case K::Object: {
                auto tab = findTab(step.object);
                if (!tab) {
                    out.unknown.push_back(step.object);
                    break;
                }
                change();
                isolated_.clear();
                model_.selectTab(*tab);
                aimAt(CameraAim::Kind::Fit);
                break;
            }
            case K::Explode:
                change();
                model_.setExploded(step.on);
                break;
            case K::Xray:
                change();
                model_.setXray(step.on);
                break;
        }
    }
    if (out.changed) ++version_;
    return out;
}

bool ViewControl::back() {
    if (back_.empty()) return false;
    Snapshot s = std::move(back_.back());
    back_.pop_back();
    if (s.selected) model_.selectPart(*s.selected);
    else model_.clearSelection();
    model_.selectTab(s.tab);  // All objects keeps the selection; an object tab holds the part it was taken with
    model_.setExploded(s.exploded);
    model_.setXray(s.xray);
    isolated_ = std::move(s.isolated);
    if (s.camera) aim_ = {aim_.seq + 1, CameraAim::Kind::Exact, std::nullopt, {}, s.camera};
    else aimAt(CameraAim::Kind::Fit);
    ++version_;
    return true;
}

void ViewControl::showAll() { apply({ViewStep{ViewStep::Kind::ShowAll, {}, {}, {}, true}}); }

void ViewControl::offer(const AgentId& agent, std::vector<ViewStep> steps) {
    offers_[agent.value] = std::move(steps);
    ++version_;
}

ViewControl::Outcome ViewControl::showMe(const AgentId& agent) {
    auto it = offers_.find(agent.value);
    if (it == offers_.end()) return {};
    return apply(it->second);
}

}  // namespace fulmetry::ui
