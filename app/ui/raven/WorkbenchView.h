// The M1 workbench shell in Raven: assets/workbench.xml for the frame, the model for the content.
// Owned by S5.
#pragma once
#include <Raven.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Kit.h"
#include "StageImage.h"
#include "fulmetry/core/Events.h"
#include "fulmetry/core/IAgentClient.h"
#include "fulmetry/ui/ProjectLibrary.h"
#include "fulmetry/ui/ViewControl.h"
#include "fulmetry/ui/WorkbenchModel.h"

namespace fulmetry::ui {

class WorkbenchView {
public:
    struct Options {
        std::string assets;      // app/ui/assets: workbench.xml, theme.xml, fonts, icons, stage
        bool chatLeft = false;   // the "Dock left" setting
        double agentPollSeconds = 0.7;
    };

    WorkbenchView(WorkbenchModel& model, IAgentClient* agent, EventBus& bus, Options options);

    // Loads fonts and theme, registers <Stage>, builds the window. False when the layout cannot be built.
    bool build();
    Rid window() const { return window_; }
    StageImage& stage() { return stage_; }
    // Frame-space anchor of a part on the current stage image, for the pinned comment.
    void setPinAnchor(const PartId& part, float x, float y) {
        anchors_[part.value] = {x, y};
        shownVersion_ = 0;  // rebuild the pin on the next update
    }
    // Live stage (LiveStage): where a comment's anchor is on the stage now, in stage widget units, or nothing
    // when its part is not shown. With a locator the card floats beside the subject with a leader line, and
    // `avoid` (stage units, the subject's screen box) is kept clear when there is room.
    struct Rect { float x0 = 0, y0 = 0, x1 = 0, y1 = 0; };
    using PinLocator = std::function<std::optional<std::pair<float, float>>(const Comment&)>;
    void setPinLocator(PinLocator locator, std::function<std::optional<Rect>()> avoid);
    // Actions the stage owns (reset-view); the menu calls this after its own handling.
    void setActionHandler(std::function<void(const std::string&)> handler) { actionHandler_ = std::move(handler); }
    // Stage-space rectangle that floating panels leave free for the subject (stage widget units).
    Rect freeStageRect() const;
    // Selects a part (as a chip, tray row or stage click does): opens the part card. Queued.
    void selectPart(const PartId& part);

    // Prints where the object tabs, the first chip of each part in the chat and Send are, in window
    // coordinates ("tab-at 1 362 33"), for the X11 test script (app/ui/tests/shots.sh).
    void reportLayout() const;

    // Call once per frame, after Rdraw_frame/Rwait_frame: runs queued commands, polls the agent back end,
    // brings the widgets up to date with the model and keeps the pinned comment over its part.
    void update(double now);

    // Commands (the buttons call these; the headless run and the tests call them directly).
    void setChatLeft(bool left);
    bool chatLeft() const { return chatLeft_; }
    void setTrayOpen(bool open);
    void setMenuOpen(bool open);
    void send();
    void sendText(const std::string& text);  // as typing it into the composer and pressing Send
    enum class DockTab { Chat, Threads, Context };
    void showDockTab(DockTab tab) { setDockTab(tab); }
    // The Context tab shows the project's AGENTS.md (its Instructions and Memory), read again each time it opens.
    void setInstructionsFile(std::string path) { instructionsFile_ = std::move(path); }
    // Opens a thread in a pane beside the chat (as many as fit beside a usable stage) and follows its conversation.
    void openThread(const AgentId& id);
    void closeThread(const AgentId& id);
    // Starts the agent for a comment, as its Send button does.
    void sendComment(const Comment& comment);
    // Harnesses: the onboarding screen (connect, install, sign in) and the picker under the composer.
    // `select` opens the screen on that harness ("registry" for the ACP registry search).
    void setOnboardOpen(bool open, const std::string& select = {});
    bool onboardOpen() const { return onboardOpen_; }
    void setPickerOpen(bool open);
    // Runs a harness command as its button would: install:<id>, signin:<id>, answer:<id>, cancel:<id>,
    // signout:<id>, off:<id>, on:<id>, add:<registry id>, remove:<id>, choose:<id>[/<model>]. For the shots.
    bool harnessCommand(const std::string& command);
    // The project switcher under the brand (click it, or Ctrl/Cmd+P): find a project, start one from an idea,
    // or open a recent one or the sample, with dots for threads working or waiting in each.
    struct ProjectLists {
        std::vector<ProjectEntry> recent, samples;
        std::string current;  // the open project's file; empty before the first project
    };
    void setProjectLists(ProjectLists lists);
    void setSwitcherOpen(bool open);
    bool switcherOpen() const { return switcherOpen_; }
    // First launch, no project yet: the empty workbench asks what to make, and the first chat message creates
    // the project from it.
    void setNoProject(bool none);
    // `create` makes a project from the idea and opens it, false when it could not; `open` opens a project file.
    void setProjectHandlers(std::function<bool(const std::string& idea)> create,
                         std::function<void(const std::string& path)> open) {
        createHandler_ = std::move(create);
        openHandler_ = std::move(open);
    }
    bool createProject(const std::string& idea);
    void openProject(const std::string& path);
    // Simulate mode (SimulateMode): the Simulate button, the menu's Simulate and Esc call `handler`;
    // setSimulating swaps the part card for the drive-test card (the "drive" panel) and Simulate for Stop.
    void setSimulateHandler(std::function<void()> handler) { simulateHandler_ = std::move(handler); }
    void setSimulating(bool on);
    bool simulating() const { return simulating_; }
    // Starts an agent on `part` with `text`, as asking in the chat with that part selected does.
    void askAbout(const PartId& part, const std::string& text);
    Rid widget(const char* name) const { return find(name); }
    WorkbenchModel& model() { return model_; }
    // The view as the chat drives it; the live stage applies it.
    ViewControl& views() { return views_; }
    // An agent's view: applied now for the project chat and for the thread pane the person last typed in, else
    // offered behind Show me on that thread.
    void onViewRequested(const ViewRequested& request);
    void applyView(const std::vector<ViewStep>& steps);
    void showMe(const AgentId& agent) { applyOutcome(views_.showMe(agent)); }
    const kit::Fonts& fonts() const { return fonts_; }
    const std::string& assets() const { return opt_.assets; }
    Rid eyebrow(Rid parent, const std::string& text, float size = 12);
    Rid button(Rid parent, const std::string& text, bool primary, std::function<void()> onClick,
               const std::string& iconName = {});
    // Queues work for update(): widget callbacks must not destroy the widgets they run on.
    void post(std::function<void()> fn) { queue_.push_back(std::move(fn)); }

private:
    Rid find(const char* name) const;
    void bindStatic();
    void sync();
    void buildTabs();
    void buildTotals();
    void buildTray();
    void buildInspector();
    void buildMenu();
    void buildPin();
    void buildChat();
    void placePin();
    void bindHarness();
    void bindSwitcher();
    void buildSwitcher();
    void buildBrandBadge();
    void buildHarnessChip();
    void buildPicker();
    void buildOnboard();
    void onboardRow(Rid list, const Harness& h);
    void onboardDetail(Rid body, const Harness& h);
    void onboardSetup(Rid body, const Harness& h);
    void onboardRegistry(Rid body);
    Rid monogram(Rid parent, const Harness& h, float size);
    Rid statusPill(Rid parent, const Harness& h);
    bool runHarness(const std::string& verb, const std::string& id);
    void report(const char* what, const std::string& id, const Status& st);

    Rid checkRow(Rid parent, const Check& c);
    Rid pill(Rid parent, Verdict v);
    Rid chip(Rid parent, const Chip& c);
    Rid closeButton(Rid parent, std::function<void()> onClick);
    void chatEntry(Rid list, const ChatEntry& e);
    void agentCard(Rid parent, const AgentCardView& card);  // a thread's output, grouped under its name
    Rid progress(Rid parent, const AgentCardView& card);   // moving dots while it works, else a status dot
    void buildDockTabs();
    void buildThreads();
    void threadRow(Rid list, const AgentCardView& card);
    void buildPanes();
    void buildViewBar();
    void applyOutcome(const ViewControl::Outcome& out);
    void pane(Rid host, const AgentId& id);
    void replyIn(const AgentId& id);
    void answer(const AgentCardView& card, ApprovalDecision decision);
    void setDockTab(DockTab tab);
    void buildContext();
    void animateDots(double t);
    std::string now() const;

    WorkbenchModel& model_;
    ViewControl views_{model_};
    uint64_t shownViews_ = 0;
    std::optional<AgentId> typedIn_;          // the thread pane the person last replied in; cleared by the chat
    std::vector<std::string> notFound_;       // names the last view could not find, shown in the view bar
    IAgentClient* agent_;
    EventBus& bus_;
    Options opt_;
    kit::Fonts fonts_;
    StageImage stage_;
    Rid window_ = R_INVALID_ID;
    bool chatLeft_ = false;
    bool trayOpen_ = false, menuOpen_ = false, inspectorOpen_ = false;  // opens on selecting a part or object
    uint64_t shownVersion_ = 0, shownChat_ = 0;
    double lastPoll_ = 0;
    int scrollFrames_ = 0;
    std::vector<Rid> tabWidgets_;
    std::map<std::string, Rid> chatChips_;  // part id -> its first chip in the chat
    DockTab dockTab_ = DockTab::Chat;
    std::string instructionsFile_;
    std::vector<Rid> dots_;                 // three per working thread, in the chat and the Threads tab
    int dotPhase_ = -1;
    std::vector<Rid> pinDots_;  // the stage tag's, rebuilt with the pin rather than the chat
    bool totalsShown_ = true;
    std::map<std::string, Rid> paneInputs_;      // thread id -> its pane's reply field
    std::map<std::string, Rid> paneScrolls_;     // thread id -> its pane's message list
    std::map<std::string, size_t> paneShown_;    // thread id -> messages shown, to scroll on news
    std::vector<std::function<void()>> queue_;
    std::map<std::string, std::pair<float, float>> anchors_;
    PinLocator pinLocator_;
    std::function<std::optional<Rect>()> pinAvoid_;
    std::function<void(const std::string&)> actionHandler_;
    std::function<void()> simulateHandler_;
    bool simulating_ = false;
    void setSimulateButton(bool stop);
    // harnesses
    bool onboardOpen_ = false, pickerOpen_ = false, onboardAuto_ = true;
    std::string onboardSel_;        // harness id, or "registry"
    std::string registryQuery_;
    std::vector<RegistryHarness> registryHits_;
    std::map<std::string, Rid> credentialInputs_;  // field name -> its TextInput, for the shown sign-in prompt
    std::map<std::string, std::string> credentialDraft_;
    uint64_t shownHarness_ = 0;
    std::string shownOnboardSel_;
    // home
    bool switcherOpen_ = false, noProject_ = false;
    ProjectLists projects_;
    std::function<bool(const std::string&)> createHandler_;
    std::function<void(const std::string&)> openHandler_;
};

}  // namespace fulmetry::ui
