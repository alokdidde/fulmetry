// The view the chat drives: applying an agent's view steps (or offering them behind Show me) and the view bar on
// the stage, with Back, Show all and the names a view could not find.
#include <algorithm>
#include <cstdio>

#include "WorkbenchView.h"

namespace fulmetry::ui {

using namespace kit;
using namespace kit::color;

void WorkbenchView::onViewRequested(const ViewRequested& request) {
    if (request.steps.empty()) return;
    const auto& panes = model_.panes();
    const bool typedHere = typedIn_ && *typedIn_ == request.agent &&
                           std::find(panes.begin(), panes.end(), request.agent) != panes.end();
    std::printf("view from %s: %zu steps, %s\n", request.chat ? "the chat" : request.agent.value.c_str(),
                request.steps.size(), request.chat || typedHere ? "applied" : "offered");
    std::fflush(stdout);
    if (request.chat || typedHere) applyView(request.steps);
    else views_.offer(request.agent, request.steps);
}

void WorkbenchView::applyView(const std::vector<ViewStep>& steps) { applyOutcome(views_.apply(steps)); }

void WorkbenchView::applyOutcome(const ViewControl::Outcome& out) {
    if (out.simulate && *out.simulate != simulating_ && simulateHandler_) simulateHandler_();
    notFound_ = out.unknown;
    for (const auto& name : out.unknown) std::printf("view: no part or object called \"%s\"\n", name.c_str());
    std::fflush(stdout);
    shownViews_ = 0;  // the bar shows what was not found even when nothing moved
}

void WorkbenchView::buildViewBar() {
    Rid bar = find("viewbar");
    if (bar == R_INVALID_ID) return;
    Rwidget_clear_children(bar);
    const bool isolated = !views_.isolated().empty();
    if (views_.canGoBack())
        button(bar, "Back", false, [this] {
            notFound_.clear();
            views_.back();
        });
    if (isolated) {
        const Part* p = model_.project().findPart(views_.isolated().front());
        std::string what = p ? p->name : views_.isolated().front().value;
        if (views_.isolated().size() > 1) what += " +" + std::to_string(views_.isolated().size() - 1);
        Rid l = label(bar, "Only " + what, fonts_.regular, 12, kMute);
        Rslot_set_valign(l, R_VALIGN_CENTER);
        button(bar, "Show all", false, [this] {
            notFound_.clear();
            views_.showAll();
        });
    }
    if (!notFound_.empty()) {
        std::string names;
        for (const auto& n : notFound_) names += (names.empty() ? "\"" : ", \"") + n + "\"";
        Rid l = label(bar, "Could not find " + names, fonts_.regular, 12, kAccent);
        Rslot_set_valign(l, R_VALIGN_CENTER);
    }
    const bool any = views_.canGoBack() || isolated || !notFound_.empty();
    Rwidget_set_visibility(bar, any ? R_VISIBLE : R_COLLAPSED);
}

}  // namespace fulmetry::ui
