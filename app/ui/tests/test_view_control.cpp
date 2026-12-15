#include <doctest/doctest.h>

#include <fstream>
#include <sstream>

#include "fulmetry/project/ProjectIO.h"
#include "fulmetry/ui/ViewControl.h"

using namespace fulmetry;
using namespace fulmetry::ui;
using K = ViewStep::Kind;

namespace {

Project roverProject() {
    std::ifstream in(FULMETRY_SOURCE_DIR "/fixtures/rover/fulmetry.project.json", std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    auto p = parseProject(s.str());
    REQUIRE(p.ok());
    return p.value();
}

ViewStep step(K kind, std::vector<std::string> parts = {}, std::string from = {}) {
    ViewStep s;
    s.kind = kind;
    s.parts = std::move(parts);
    s.from = std::move(from);
    return s;
}

}  // namespace

TEST_CASE("view control: parts are found by id, name or the words of their name") {
    WorkbenchModel m(roverProject());
    ViewControl v(m);
    CHECK(v.findParts("part:rover/wheel-l") == std::vector<PartId>{PartId("part:rover/wheel-l")});
    CHECK(v.findParts("left wheel") == std::vector<PartId>{PartId("part:rover/wheel-l")});
    CHECK(v.findParts("the gear motors") ==
          std::vector<PartId>{PartId("part:rover/motor-l"), PartId("part:rover/motor-r")});
    CHECK(v.findParts("propeller").empty());
    CHECK(v.findTab("Wireless remote") == 2);
    CHECK(v.findTab("all") == 0);
}

TEST_CASE("view control: isolate, look from below, and Back puts the view as it was") {
    WorkbenchModel m(roverProject());
    ViewControl v(m);
    CameraState now;
    now.eye = {1, 2, 3};
    v.setCameraSource([&] { return std::optional<CameraState>(now); });
    CHECK_FALSE(v.canGoBack());

    auto out = v.apply({step(K::Isolate, {"Left gear motor"}), step(K::Look, {"Left wheel"}, "bottom")});
    CHECK(out.changed);
    CHECK(out.unknown.empty());
    // Looking at a part the isolation hides shows everything again.
    CHECK(v.isolated().empty());
    CHECK(v.aim().kind == CameraAim::Kind::Look);
    CHECK(v.aim().part == PartId("part:rover/wheel-l"));
    CHECK(v.aim().from == "bottom");

    out = v.apply({step(K::Isolate, {"Left gear motor"}), step(K::Explode)});
    CHECK(v.isolated() == std::vector<PartId>{PartId("part:rover/motor-l")});
    CHECK(v.hidden(PartId("part:rover/wheel-l")));
    CHECK_FALSE(v.hidden(PartId("part:rover/motor-l")));
    CHECK(m.exploded());

    // One Back per batch: first the explode and isolation go, then the look.
    now.eye = {9, 9, 9};
    REQUIRE(v.back());
    CHECK(v.isolated().empty());
    CHECK_FALSE(m.exploded());
    CHECK(v.aim().kind == CameraAim::Kind::Exact);
    CHECK(v.aim().camera->eye.x == 1);
    REQUIRE(v.back());
    CHECK_FALSE(v.back());
}

TEST_CASE("view control: a part of another object opens its tab; unknown names are reported") {
    WorkbenchModel m(roverProject());
    ViewControl v(m);
    REQUIRE(m.activeTab() == 1);
    auto out = v.apply({step(K::Isolate, {"Thumb joystick", "warp drive"})});
    CHECK(m.activeTab() == 2);
    CHECK(out.unknown == std::vector<std::string>{"warp drive"});
    out = v.apply({step(K::Isolate, {"Left wheel", "Thumb joystick"})});
    CHECK(m.activeTab() == 0);
    out = v.apply({step(K::Select, {"nothing at all"})});
    CHECK_FALSE(out.changed);
}

TEST_CASE("view control: Simulate is left to the caller; another thread's view waits for Show me") {
    WorkbenchModel m(roverProject());
    ViewControl v(m);
    auto out = v.apply({step(K::Simulate)});
    CHECK(out.simulate == true);
    CHECK_FALSE(out.changed);

    v.offer(AgentId("t1"), {step(K::Isolate, {"Battery pack"})});
    CHECK(v.offers(AgentId("t1")));
    CHECK(v.isolated().empty());
    out = v.showMe(AgentId("t1"));
    CHECK(out.changed);
    CHECK(v.isolated() == std::vector<PartId>{PartId("part:rover/battery")});
    v.showAll();
    CHECK(v.isolated().empty());
    REQUIRE(v.back());
    CHECK(v.isolated().size() == 1);
}
