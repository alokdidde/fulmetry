// The 3D view as the chat drives it: isolation, where the camera should go, a Back stack and the views other
// threads offer behind Show me. GUI-free like WorkbenchModel, whose tabs, selection, explode and x-ray it moves.
// The live stage (app/ui/raven/LiveStage) reads isolated() and aim() and gives the camera for the Back stack.
// Owned by S5.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "fulmetry/core/Events.h"
#include "fulmetry/ui/WorkbenchModel.h"

namespace fulmetry::ui {

// Where the stage should put the camera, a new request each time seq changes.
struct CameraAim {
    enum class Kind { None, Fit, Look, Exact };
    uint64_t seq = 0;
    Kind kind = Kind::None;
    std::optional<PartId> part;          // Look: at this part; empty: the whole visible subject
    std::string from;                    // Look: front, back, left, right, top, bottom, iso; empty: keep the direction
    std::optional<CameraState> camera;   // Exact (Back)
};

class ViewControl {
public:
    explicit ViewControl(WorkbenchModel& model) : model_(model) {}

    // Bumped by every change; the stage and the view compare it.
    uint64_t version() const { return version_; }
    // Isolated parts; empty: every part of the scope shows.
    const std::vector<PartId>& isolated() const { return isolated_; }
    // True when isolation hides this part.
    bool hidden(const PartId& part) const;
    const CameraAim& aim() const { return aim_; }
    // The stage's camera now, kept on the Back stack.
    void setCameraSource(std::function<std::optional<CameraState>()> source) { cameraSource_ = std::move(source); }

    struct Outcome {
        bool changed = false;                // the view moved (a Back entry was added, or Back was taken)
        std::optional<bool> simulate;        // start (true) or stop Simulate: the caller owns Simulate
        std::vector<std::string> unknown;    // parts or objects no name or id matched
    };
    // Applies an agent's steps. Every batch that moves the view is one Back entry.
    Outcome apply(const std::vector<ViewStep>& steps);
    bool canGoBack() const { return !back_.empty(); }
    // Puts the view as it was before the last change. False when there is nothing to go back to.
    bool back();
    // Shows every part again (the stage's Show all), as one Back entry.
    void showAll();

    // A view another thread offers; Show me applies it.
    void offer(const AgentId& agent, std::vector<ViewStep> steps);
    bool offers(const AgentId& agent) const { return offers_.count(agent.value) > 0; }
    Outcome showMe(const AgentId& agent);

    // Parts by id, by name ("left wheel" finds "Left wheel"), or by the words of their name ("motors" finds both
    // gear motors). Exact matches win over word matches.
    std::vector<PartId> findParts(const std::string& query) const;
    // Object tab index (0: All objects) by object id or name, or "all".
    std::optional<int> findTab(const std::string& query) const;

    static constexpr size_t kMaxBack = 50;

private:
    struct Snapshot {
        int tab = 1;
        std::optional<PartId> selected;
        bool exploded = false, xray = false;
        std::vector<PartId> isolated;
        std::optional<CameraState> camera;
    };
    Snapshot snapshot() const;
    void push();
    void aimAt(CameraAim::Kind kind, std::optional<PartId> part = {}, std::string from = {});
    void showTabOf(const std::vector<PartId>& parts);
    std::optional<PartId> findPart(const std::string& query, Outcome& out) const;

    WorkbenchModel& model_;
    std::vector<PartId> isolated_;
    CameraAim aim_;
    std::vector<Snapshot> back_;
    std::map<std::string, std::vector<ViewStep>> offers_;
    std::function<std::optional<CameraState>()> cameraSource_;
    uint64_t version_ = 1;
};

}  // namespace fulmetry::ui
