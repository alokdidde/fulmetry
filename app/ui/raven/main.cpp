// fulmetry_workbench: the M1 workbench shell (Raven GUI) on the real project model and a fake agent back end.
//
//   fulmetry_workbench [--project fulmetry.project.json|sample] [--chat sample-chat.json] [--assets app/ui/assets]
//                      [--size 1440x900] [--chat-left] [--open tray|menu] [--select <part id>] [--hover <part id>] [--tab N]
//                      [--explode] [--xray] [--orbit DX,DY] [--zoom N] [--still] [--interactive-scale S]
//                      [--frames N] [--run-seconds S] [--shot out.png] [--headless] [--strict]
//                      [--harnesses fresh|some|all] [--cli-accounts] [--open onboard|picker|switcher] [--onboard <harness id>] [--do <command>]...
//                      [--simulate [setup.json]] [--sim-seconds T] [--sim-drive THROTTLE,STEER]
//
// Without --project the app opens an empty workbench whose first chat message becomes a new project; the
// switcher under the Fulmetry logo (or Ctrl/Cmd+P, --open switcher) opens a recent project or the sample, and
// "--project sample" opens the desk rover. New projects go to FULMETRY_PROJECTS_DIR, else ~/Documents/Fulmetry.
// --do create:<idea> starts one as that first message would.
// Built with FULMETRY_WITH_WICKED, the stage is the live Wicked render of the project (LiveStage); --still
// shows the pre-rendered image instead, which is all a build without Wicked has. --shot waits for the stage's
// resting (soft-shadow) render. --orbit drags the camera by DX,DY stage units and --zoom turns the wheel N
// notches (positive: closer) before that.
// --headless uses Raven's null platform and backend (no display, no GPU): the ctest runs it that way.
// --strict exits with 2 when Raven reported any warning or error (unknown XML tag or attribute, missing file...).
// --harnesses sets which harnesses the fake back end starts with ready (fresh: none, the first-run onboarding).
// Without it, fresh until the sign-in wizard has been finished once (settings.json), so the first run opens it,
// and Claude Code and Codex are the real ones: installed, signed in and out through their own CLIs (CliSignIn).
// --cli-accounts does that with --harnesses too.
// --do runs a harness command once the window is up, as its button would (WorkbenchView::harnessCommand), e.g.
// --do signin:codex. --do send:<text> sends a chat message; --do tab:threads|tab:context opens that tab;
// --do open:<n> opens the nth newest thread in a pane; --do comment:send sends the pinned comment;
// --do view:<steps> applies view steps as the project chat would, e.g. view:[{"do":"isolate","parts":["Battery pack"]}]
// (contracts/agent/fulmetry-ext.schema.json, viewStep). The chosen harness and model are kept in settings.json under FULMETRY_CONFIG_DIR, else
// $XDG_CONFIG_HOME/fulmetry or ~/.config/fulmetry (%APPDATA%\Fulmetry on Windows).
// Simulate (the button, or --simulate at start) drives the object in a room: fixtures/rover/sim/living-room.json by
// default, on MuJoCo when this build has it (FULMETRY_WITH_MUJOCO), else on the kinematic fake. --sim-seconds steps
// the physics to that time as fast as it can and holds there, for screenshots; --sim-drive replaces the scripted
// drive with that input.
#include <Raven.h>

#include <chrono>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#if !defined(_WIN32)
#include <unistd.h>
#endif

#include <nlohmann/json.hpp>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC  // Wicked links its own copy of stb_image_write
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include <stb/stb_image_write.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include "LiveStage.h"
#include "SimulateMode.h"
#include "WorkbenchView.h"
#include "fakes/FakeAgentClient.h"
#include "fakes/FakeSimulation.h"
#include "fulmetry/net/AgentClient.h"
#include "fulmetry/net/CliSignIn.h"
#include "fulmetry/net/T3AgentClient.h"
#include "fulmetry/project/ProjectIO.h"
#include "fulmetry/ui/ProjectLibrary.h"
#if defined(FULMETRY_HAS_WICKED)
#include "fulmetry/viewport/WickedViewport.h"
#endif
#if defined(FULMETRY_HAS_MUJOCO)
#include "fulmetry/sim/MujocoSimulation.h"
#endif

#ifndef FULMETRY_UI_ASSETS
#define FULMETRY_UI_ASSETS "app/ui/assets"
#endif
#ifndef FULMETRY_SOURCE_DIR
#define FULMETRY_SOURCE_DIR "."
#endif

namespace {

struct Options {
    std::string assets = FULMETRY_UI_ASSETS;
    std::string project;  // empty: no project yet (chat-first); "sample": the rover
    std::string sample = FULMETRY_SOURCE_DIR "/fixtures/rover/fulmetry.project.json";
    std::string chat;
    std::string stage;
    std::string open;
    std::string select, hover;
    std::string shot;
    std::string harnesses;  // empty: fresh on the first run (no harness chosen yet), else some
    std::string onboard;
    std::vector<std::string> commands;
    std::string simSetup = FULMETRY_SOURCE_DIR "/fixtures/rover/sim/living-room.json";
    bool simulate = false;
    double simSeconds = 0;
    bool simDrive = false;
    double simThrottle = 0, simSteer = 0;
    int width = 0, height = 0;
    int frames = 0;          // quit after this many frames (0: run until closed or --run-seconds)
    double runSeconds = 0;
    int tab = -1;
    float orbitX = 0, orbitY = 0, zoom = 0;
    float interactiveScale = 1;
    bool chatLeft = false, headless = false, strict = false;
    bool cliAccounts = false;
    bool still = false, explode = false, xray = false;
};

int g_reports = 0;

void onError(RError code, RSeverity severity, const char* detail) {
    if (severity >= R_SEVERITY_WARNING) ++g_reports;
    std::fprintf(stderr, "[raven] %s (%s): %s\n", Rerror_to_string(code), Rseverity_to_string(severity),
                 detail ? detail : "");
}

std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

std::filesystem::path executableDir() {
    namespace fs = std::filesystem;
    std::error_code ec;
#if defined(__APPLE__)
    char buf[4096];
    uint32_t size = sizeof buf;
    if (_NSGetExecutablePath(buf, &size) == 0) return fs::canonical(buf, ec).parent_path();
#elif defined(__linux__)
    return fs::canonical("/proc/self/exe", ec).parent_path();
#endif
    return {};
}

// A packaged app keeps what it reads beside the executable: Fulmetry.app/Contents/Resources on macOS,
// <root>/share/fulmetry for the Linux tarball (tools/package). Empty in a build tree, which reads the sources.
std::filesystem::path packagedResources() {
    const auto exe = executableDir();
    if (exe.empty()) return {};
    for (const auto& r : {exe.parent_path() / "Resources", exe.parent_path() / "share" / "fulmetry"})
        if (std::filesystem::exists(r / "assets" / "workbench.xml")) return r;
    return {};
}

std::filesystem::path userCacheDir() {
    namespace fs = std::filesystem;
    const char* home = std::getenv("HOME");
#if defined(__APPLE__)
    return home ? fs::path(home) / "Library" / "Caches" / "Fulmetry" : fs::temp_directory_path() / "Fulmetry";
#else
    if (const char* x = std::getenv("XDG_CACHE_HOME"); x && *x) return fs::path(x) / "fulmetry";
    return home ? fs::path(home) / ".cache" / "fulmetry" : fs::temp_directory_path() / "fulmetry";
#endif
}

void setDefaultEnv(const char* name, const std::string& value) {
#if !defined(_WIN32)
    setenv(name, value.c_str(), 0);
#endif
}

Options parse(int argc, char** argv) {
    Options o;
    if (const auto res = packagedResources(); !res.empty()) {
        o.assets = (res / "assets").string();
        o.sample = (res / "fixtures" / "rover" / "fulmetry.project.json").string();
        o.simSetup = (res / "fixtures" / "rover" / "sim" / "living-room.json").string();
        // Wicked compiles its shaders on first use from the shipped sources and keeps them between runs.
        setDefaultEnv("FULMETRY_WICKED_SHADER_SOURCE", (res / "wicked-shaders").string());
        // The Mac app ships its Metal shaders compiled (tools/package/macos.sh), so nothing compiles on first launch.
        const auto shipped = res / "wicked-shaders-metal";
        setDefaultEnv("FULMETRY_WICKED_SHADER_CACHE",
                      (std::filesystem::exists(shipped) ? shipped : userCacheDir() / "shaders").string());
    }
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--assets") o.assets = next();
        else if (a == "--project") o.project = next();
        else if (a == "--chat") o.chat = next();
        else if (a == "--stage") o.stage = next();
        else if (a == "--open") o.open = next();
        else if (a == "--select") o.select = next();
        else if (a == "--hover") o.hover = next();
        else if (a == "--shot") o.shot = next();
        else if (a == "--harnesses") o.harnesses = next();
        else if (a == "--cli-accounts") o.cliAccounts = true;
        else if (a == "--onboard") o.onboard = next();
        else if (a == "--do") o.commands.push_back(next());
        else if (a == "--simulate") {
            o.simulate = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') o.simSetup = next();
        } else if (a == "--sim-seconds") o.simSeconds = std::atof(next().c_str());
        else if (a == "--sim-drive") {
            o.simDrive = std::sscanf(next().c_str(), "%lf,%lf", &o.simThrottle, &o.simSteer) >= 1;
        } else if (a == "--frames") o.frames = std::atoi(next().c_str());
        else if (a == "--run-seconds") o.runSeconds = std::atof(next().c_str());
        else if (a == "--size") std::sscanf(next().c_str(), "%dx%d", &o.width, &o.height);
        else if (a == "--chat-left") o.chatLeft = true;
        else if (a == "--tab") o.tab = std::atoi(next().c_str());
        else if (a == "--orbit") std::sscanf(next().c_str(), "%f,%f", &o.orbitX, &o.orbitY);
        else if (a == "--zoom") o.zoom = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--interactive-scale") o.interactiveScale = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--still") o.still = true;
        else if (a == "--explode") o.explode = true;
        else if (a == "--xray") o.xray = true;
        else if (a == "--headless") o.headless = true;
        else if (a == "--strict") o.strict = true;
        else std::fprintf(stderr, "unknown argument %s\n", a.c_str());
    }
    if (o.chat.empty()) o.chat = o.assets + "/sample-chat.json";
    if (o.stage.empty()) o.stage = o.assets + "/stage/rover-highkey.png";
    return o;
}

// Where the harness choice is kept between runs.
std::filesystem::path settingsPath() {
    namespace fs = std::filesystem;
    if (const char* d = std::getenv("FULMETRY_CONFIG_DIR"); d && *d) return fs::path(d) / "settings.json";
#ifdef _WIN32
    if (const char* d = std::getenv("APPDATA"); d && *d) return fs::path(d) / "Fulmetry" / "settings.json";
#else
    if (const char* d = std::getenv("XDG_CONFIG_HOME"); d && *d) return fs::path(d) / "fulmetry" / "settings.json";
    if (const char* d = std::getenv("HOME"); d && *d) return fs::path(d) / ".config" / "fulmetry" / "settings.json";
#endif
    return {};
}

fulmetry::ui::HarnessChoice loadChoice() {
    const auto path = settingsPath();
    if (path.empty()) return {};
    auto j = nlohmann::json::parse(slurp(path.string()), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return {};
    return {j.value("harness", ""), j.value("model", "")};
}

void saveChoice(const fulmetry::ui::HarnessChoice& c) {
    const auto path = settingsPath();
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto j = nlohmann::json::parse(slurp(path.string()), nullptr, false);
    if (j.is_discarded() || !j.is_object()) j = nlohmann::json::object();
    j["harness"] = c.harness;
    j["model"] = c.model;
    std::ofstream(path, std::ios::binary | std::ios::trunc) << j.dump(2) << "\n";
}

// Set once a coding agent is signed in: later launches skip the sign-in wizard.
bool loadOnboarded() {
    const auto path = settingsPath();
    if (path.empty()) return false;
    auto j = nlohmann::json::parse(slurp(path.string()), nullptr, false);
    return j.is_object() && j.value("onboarded", false);
}

void saveOnboarded() {
    const auto path = settingsPath();
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto j = nlohmann::json::parse(slurp(path.string()), nullptr, false);
    if (j.is_discarded() || !j.is_object()) j = nlohmann::json::object();
    j["onboarded"] = true;
    std::ofstream(path, std::ios::binary | std::ios::trunc) << j.dump(2) << "\n";
}

bool saveShot(Rid window, const std::string& path) {
    int w = 0, h = 0;
    uint8_t* px = Rwindow_capture(window, &w, &h);
    if (!px) return false;
    const int ok = stbi_write_png(path.c_str(), w, h, 4, px, w * 4);
    Rpixels_free(px);
    return ok != 0;
}

// Where new projects go: FULMETRY_PROJECTS_DIR, else Documents/Fulmetry in the home folder.
std::string projectsDir() {
    namespace fs = std::filesystem;
    if (const char* d = std::getenv("FULMETRY_PROJECTS_DIR"); d && *d) return d;
#ifdef _WIN32
    if (const char* d = std::getenv("USERPROFILE"); d && *d) return (fs::path(d) / "Documents" / "Fulmetry").string();
#else
    if (const char* d = std::getenv("HOME"); d && *d) return (fs::path(d) / "Documents" / "Fulmetry").string();
#endif
    return (fs::temp_directory_path() / "Fulmetry").string();
}

std::string clockNow() {
    const std::time_t t = std::time(nullptr);
    char buf[8];
    std::strftime(buf, sizeof buf, "%H:%M", std::localtime(&t));
    return buf;
}

}  // namespace

int main(int argc, char** argv) {
    using namespace fulmetry;
    Options o = parse(argc, argv);
    Rerror_set_callback(onError);
    ui::ProjectLibrary library(projectsDir(), settingsPath().string());
    // The first run (the sign-in wizard never finished) starts with no coding agent signed in, so the wizard opens.
    bool onboarded = loadOnboarded();
    // A plain launch talks to real coding agents through T3 Code; --harnesses (tests, screenshots) and --headless
    // keep the scripted fake.
    const bool realAgents = o.harnesses.empty() && !o.headless;
    if (o.harnesses.empty()) {
        o.harnesses = onboarded ? "some" : "fresh";
        o.cliAccounts = true;
    }

    RInitDesc desc{};
    desc.backend = o.headless ? R_BACKEND_NULL : R_BACKEND_VULKAN;
    desc.headless = o.headless ? R_TRUE : R_FALSE;
    desc.app_name = "fulmetry-workbench";
#if defined(__APPLE__)
    // Raven loads Vulkan by its bare name (libMoltenVK.dylib), which dlopen also looks for in the working
    // directory: point that at the bundle's Frameworks while it loads, then put it back.
    const auto frameworks = executableDir().parent_path() / "Frameworks";
    const auto cwd = std::filesystem::current_path();
    const bool bundled = std::filesystem::exists(frameworks / "libMoltenVK.dylib");
    if (bundled) std::filesystem::current_path(frameworks);
    const bool ravenUp = Rinit_ex(&desc);
    if (bundled) std::filesystem::current_path(cwd);
#else
    const bool ravenUp = Rinit_ex(&desc);
#endif
    if (!ravenUp) {
        std::fprintf(stderr, "Rinit_ex failed\n");
        return 1;
    }

    // The stage outlives the projects: the engine starts once, and each project is loaded into it.
    std::unique_ptr<IViewport> viewport;
    bool viewportTried = false;
#if defined(FULMETRY_HAS_WICKED)
    viewport::WickedViewport* wickedStage = nullptr;
    viewport::WickedOptions wo;
#endif
    ui::LiveStage::Options lo;
    lo.interactiveScale = o.interactiveScale;

    // No --project: an empty workbench whose first chat message makes the project.
    std::string next = o.project == "sample" ? o.sample : o.project;
    bool first = true;
    std::vector<std::shared_ptr<std::function<void(int)>>> deferred;  // --do open: steps, kept for the run
    std::string idea;  // the first message of a project just made from it, sent once it opens
    int status = 0;
    std::vector<Harness> harnessState;  // what was installed and signed in, kept when another project opens
    std::unique_ptr<IAgentClient> agentOwned;
    while (true) {
        const bool home = next.empty();
        const bool isSample = !home && std::filesystem::path(next) == std::filesystem::path(o.sample);
        Project placeholder;
        placeholder.name = "Fulmetry";
        auto project = home ? Result<Project>(placeholder) : loadProject(next);
        if (!project.ok()) {
            std::fprintf(stderr, "cannot load %s: %s\n", next.c_str(), project.error().message.c_str());
            if (first) {
                status = 1;
                break;
            }
            next.clear();
            continue;
        }
        if (!home) library.touch(next);
        // Projects made before AGENTS.md get one; the sample ships its own.
        if (!home && !isSample)
            if (auto st = ui::ProjectLibrary::ensureInstructions(next, project->name); !st.ok())
                std::fprintf(stderr, "instructions: %s\n", st.error().message.c_str());
        ui::WorkbenchModel model(project.value());
        // The sample keeps its scripted chat; a project of yours keeps its own beside its file.
        // A project just made from an idea skips its saved chat: the idea is sent below, which shows it again.
        const std::string chatFile = isSample          ? o.chat
                                     : home || !idea.empty() ? std::string()
                                                             : ui::ProjectLibrary::chatPath(next);
        if (!chatFile.empty() && std::filesystem::exists(chatFile))
            if (auto st = model.loadChat(slurp(chatFile)); !st.ok())
                std::fprintf(stderr, "chat %s: %s\n", chatFile.c_str(), st.error().message.c_str());
        if (first) {
            if (o.tab >= 0) model.selectTab(o.tab);
            if (!o.select.empty() && !model.selectPart(PartId(o.select)))
                std::fprintf(stderr, "no part %s\n", o.select.c_str());
            model.setExploded(o.explode);
            model.setXray(o.xray);
        }

        // The stage: the live render when this build has one, else the still image.
#if defined(FULMETRY_HAS_WICKED)
        if (!o.still && !viewportTried) {
            viewportTried = true;
            wo.assetRoot = home ? std::string() : std::filesystem::absolute(next).parent_path().string();
            auto wicked = std::make_unique<viewport::WickedViewport>(wo);
            // The engine starts on the first render: one small one tells whether this machine's GPU can run it.
            Status st = wicked->loadProject(project.value());
            if (st.ok())
                if (auto probe = wicked->renderToImage(16, 16); !probe.ok()) st = probe.error();
            if (!st.ok()) {
                // No GPU the engine can use: the still stage, so the rest of the workbench still works.
                std::printf("stage: still image, the live stage cannot start: %s\n", st.error().message.c_str());
            } else {
                lo.idleFrames = wo.frames;
                lo.setFrames = [v = wicked.get()](int n) { v->setSoftShadowFrames(n); };
                lo.setFraming = [v = wicked.get()](double l, double t, double r, double b) { v->setFramingRect(l, t, r, b); };
                wickedStage = wicked.get();
                viewport = std::move(wicked);
            }
        } else if (wickedStage) {
            wickedStage->setAssetRoot(home ? std::string() : std::filesystem::absolute(next).parent_path().string());
            if (auto st = wickedStage->loadProject(project.value()); !st.ok())
                std::fprintf(stderr, "stage: %s\n", st.error().message.c_str());
        }
        if (wickedStage) {
            for (const auto& w : wickedStage->meshWarnings()) std::fprintf(stderr, "stage: %s\n", w.c_str());
            std::printf("stage: Wicked, %d parts drawn from meshes\n", wickedStage->meshFileCount());
        }
#endif
        (void)viewportTried;

        net::AgentClientOptions ao;
        ao.forceFake = !realAgents;
        ao.fakeHarnesses = o.harnesses == "fresh" ? net::AgentClientOptions::FakeHarnesses::Fresh
                           : o.harnesses == "all" ? net::AgentClientOptions::FakeHarnesses::All
                                                  : net::AgentClientOptions::FakeHarnesses::Some;
        ao.projectRoot = home ? library.root() : std::filesystem::absolute(next).parent_path().string();
        if (home) {
            std::error_code ec;
            std::filesystem::create_directories(ao.projectRoot, ec);
        }
        // One connection to T3 Code for the whole run: switching projects keeps the last project's agents
        // working. A client that serves one project (the fake) is made again for each.
        if (!agentOwned || !agentOwned->openProject(project.value(), ao.projectRoot).ok()) {
            agentOwned.reset();
            agentOwned = net::makeAgentClient(project.value(), ao);
            // Only the fake (forced, or the fallback when T3 Code cannot start) keeps harness state here; the
            // real client gets it from T3 Code.
            auto* fake = dynamic_cast<fakes::FakeAgentClient*>(agentOwned.get());
            if (fake && !harnessState.empty()) fake->restoreHarnesses(harnessState);
            std::printf("agents: %s\n", fake ? "simulated" : "T3 Code");
            if (o.cliAccounts) {
                net::CliSignInOptions co;
                if (fake)
                    co.onReadyChanged = [fake](const std::string& id, bool ready) { fake->setHarnessReady(id, ready); };
                agentOwned = std::make_unique<net::CliSignInClient>(std::move(agentOwned), std::move(co));
            }
        } else {
            std::printf("agents: T3 Code, now on %s\n", ao.projectRoot.c_str());
        }
        IAgentClient& agent = *agentOwned;
        model.setPreferredChoice(loadChoice());
        ui::HarnessChoice savedChoice = model.preferredChoice();
        EventBus bus;

        Rid window = R_INVALID_ID;
        bool switching = false;
        {
            ui::WorkbenchView::Options vo;
            vo.assets = o.assets;
            vo.chatLeft = o.chatLeft;
            ui::WorkbenchView view(model, &agent, bus, vo);
            if (!view.build()) {
                status = 1;
                break;
            }
            window = view.window();
            std::unique_ptr<ui::LiveStage> live;
            if (viewport) {
                live = std::make_unique<ui::LiveStage>(*viewport, model, view, lo);
                live->attach();
            } else if (isSample) {
                if (!view.stage().loadFile(o.stage)) std::fprintf(stderr, "cannot load stage image %s\n", o.stage.c_str());
                // Pins for the stage image: where each anchored part lands in that frame.
                const std::string sidecar = o.stage.substr(0, o.stage.find_last_of('.')) + ".json";
                auto j = nlohmann::json::parse(slurp(sidecar), nullptr, false);
                if (!j.is_discarded() && j.contains("pins"))
                    for (auto& [part, xy] : j["pins"].items())
                        if (xy.is_array() && xy.size() == 2) view.setPinAnchor(PartId(part), xy[0].get<float>(), xy[1].get<float>());
            }
            // Simulate: the room and its physics, for the stage when it is live. Only the sample has a room so far.
            std::unique_ptr<ui::SimulateMode> sim;
            if (viewport && isSample) {
                namespace fs = std::filesystem;
                auto setup = ui::parseSimSetup(slurp(o.simSetup), project.value());
                if (!setup.ok()) {
                    std::fprintf(stderr, "simulate: %s: %s\n", o.simSetup.c_str(), setup.error().message.c_str());
                } else {
                    ui::SimulateMode::Options so;
                    so.mjcf = slurp((fs::path(o.simSetup).parent_path() / setup->model).string());
                    so.fixedSeconds = o.simSeconds;
#if defined(FULMETRY_HAS_MUJOCO)
                    std::unique_ptr<ISimulation> physics = sim::makeMujocoSimulation();
                    std::printf("simulate: MuJoCo\n");
#else
                    std::unique_ptr<ISimulation> physics = std::make_unique<fakes::FakeSimulation>();
                    std::printf("simulate: kinematic fake (build with FULMETRY_WITH_MUJOCO for the physics)\n");
#endif
                    sim = std::make_unique<ui::SimulateMode>(view, live.get(), *viewport, std::move(physics),
                                                             std::move(setup.value()), so);
                    sim->attach();
                }
            }

            // The switcher: the projects of this machine and the sample; making or opening one switches to it.
            view.setProjectLists({library.recent(),
                                  {{"Desk rover", o.sample, "A small two-wheeled rover with a camera head and a wireless "
                                                            "remote, with Simulate"}},
                                  home ? std::string() : next});
            view.setNoProject(home);
            view.setInstructionsFile(home ? std::string() : ui::ProjectLibrary::instructionsPath(next));
            view.setProjectHandlers(
                [&](const std::string& text) {
                    auto made = library.createFromIdea(text, clockNow());
                    if (!made.ok()) {
                        std::printf("create project: %s\n", made.error().message.c_str());
                        return false;
                    }
                    std::printf("create project: %s\n", made.value().c_str());
                    next = made.value();
                    idea = text;
                    switching = true;
                    return true;
                },
                [&](const std::string& path) {
                    next = path;
                    switching = true;
                });

            if (o.width > 0 && o.height > 0) Rwindow_set_size(view.window(), o.width, o.height);
            // A project made from an idea starts work on it straight away.
            if (!idea.empty()) view.post([&view, text = idea] { view.sendText(text); });
            idea.clear();
            if (first) {
                if (o.open == "tray") view.setTrayOpen(true);
                if (o.open == "menu") view.setMenuOpen(true);
                if (o.open == "switcher") view.setSwitcherOpen(true);
                for (const auto& cmd : o.commands)
                    if (cmd.rfind("create:", 0) == 0) view.post([&view, idea = cmd.substr(7)] { view.createProject(idea); });
                    else if (cmd.rfind("send:", 0) == 0) view.post([&view, text = cmd.substr(5)] { view.sendText(text); });
                    else if (cmd == "tab:threads") view.post([&view] { view.showDockTab(ui::WorkbenchView::DockTab::Threads); });
                    else if (cmd == "tab:context") view.post([&view] { view.showDockTab(ui::WorkbenchView::DockTab::Context); });
                    else if (cmd.rfind("view:", 0) == 0) {
                        auto request = net::wire::viewRequested(R"({"agentId":"chat","role":"chat","steps":)" +
                                                                cmd.substr(5) + "}");
                        view.post([&view, request] { view.onViewRequested(request); });
                    }
                    else if (cmd == "comment:send")
                        view.post([&view] {
                            if (const Comment* c = view.model().stagePin().comment) view.sendComment(*c);
                        });
                    else if (cmd.rfind("open:", 0) == 0) {
                        // A few seconds of frames later, once sent messages have their threads and the window its layout.
                        auto step = std::make_shared<std::function<void(int)>>();
                        *step = [&view, n = std::atoi(cmd.c_str() + 5), weak = std::weak_ptr(step)](int left) {
                            if (left > 0) {
                                view.post([s = weak.lock(), left] { if (s) (*s)(left - 1); });
                                return;
                            }
                            const auto& all = view.model().threads();  // open:1 is the newest thread
                            if (n >= 1 && size_t(n) <= all.size()) view.openThread(all[all.size() - n].id);
                        };
                        deferred.push_back(step);
                        view.post([step] { (*step)(150); });
                    }
                    else if (!view.harnessCommand(cmd)) std::fprintf(stderr, "harness command %s failed\n", cmd.c_str());
                if (o.open == "onboard" || !o.onboard.empty()) view.setOnboardOpen(true, o.onboard);
                if (o.open == "picker") view.setPickerOpen(true);
                if (o.simulate) {
                    if (!sim) std::fprintf(stderr, "simulate: needs the live stage (a build with Wicked, without --still)\n");
                    else if (sim->start() && o.simDrive) sim->setDrive(DriveInput{o.simThrottle, o.simSteer});
                }
            }
            std::printf("workbench ready: %s, %zu chat entries\n", home ? "no project" : model.project().name.c_str(),
                        model.chat().size());
            std::fflush(stdout);

            const auto start = std::chrono::steady_clock::now();
            int frame = 0;
            bool orbited = !first || (o.orbitX == 0 && o.orbitY == 0 && o.zoom == 0 && o.hover.empty());
            while (!switching && (o.headless ? Rdraw_frame() : Rwait_frame(sim && sim->running() ? 1.0 / 120 : 0.05))) {
                const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                view.update(t);
                if (sim) sim->update(t);
                if (!(model.preferredChoice() == savedChoice)) {
                    savedChoice = model.preferredChoice();
                    saveChoice(savedChoice);
                }
                if (!onboarded && !model.needsOnboarding()) {
                    onboarded = true;
                    saveOnboarded();
                }
                if (live) {
                    live->update(t);
                    if (!orbited && live->settled()) {
                        // A scripted drag in steps, as a mouse would send it: quick frames, then one resting render.
                        for (int i = 0; i < 4; ++i) live->orbit(o.orbitX / 4, o.orbitY / 4);
                        if (o.zoom != 0) live->zoom(o.zoom, 360, 450);
                        if (!o.hover.empty()) live->hoverPart(PartId(o.hover));
                        orbited = true;
                    }
                }
                ++frame;
                if (frame == 20) view.reportLayout();
                // Screenshots and frame counts wait for the stage's resting render (at most 120 s).
                const bool stageReady = !live || (live->settled() && orbited) || t > 120;
                if (o.frames > 0 && frame >= o.frames && stageReady) break;
                if (o.runSeconds > 0 && t >= o.runSeconds) break;
            }
            if (!switching) {
                if (sim && sim->running()) {
                    const auto& d = sim->drive();
                    std::printf("simulate: t %.2f s, %.2f m, at %.0f %.0f mm, speed %.2f m/s, on %s, battery %.2f%%\n",
                                d.time(), d.distanceM(), d.position().x, d.position().y, d.speed(), d.surface().c_str(),
                                d.batteryPct());
                    for (const auto& f : d.findings())
                        std::printf("finding %s (%s): %s\n", f.id.c_str(), f.good ? "good" : "bad", f.text.c_str());
                }
                if (live)
                    std::printf("stage frame times: quick %.0f ms, resting %.0f ms\n", live->interactiveMs(), live->idleMs());
                if (!o.shot.empty()) {
                    if (saveShot(view.window(), o.shot)) std::printf("screenshot: %s\n", o.shot.c_str());
                    else std::fprintf(stderr, "screenshot failed (backend cannot capture)\n");
                }
                std::printf("new agents run on: %s/%s\n", model.choice().harness.c_str(), model.choice().model.c_str());
                std::printf("frames: %d, raven reports: %d, chat entries: %zu, selection: %s\n", frame, g_reports,
                            model.chat().size(), model.selectedPart() ? model.selectedPart()->value.c_str() : "none");
            }
        }
        if (!(model.preferredChoice() == savedChoice)) saveChoice(model.preferredChoice());
        harnessState = agent.harnesses();
        if (!switching) break;
        // The next project gets a window of its own.
        Rwindow_destroy(window);
        first = false;
    }
    Rshutdown();
    return status != 0 ? status : o.strict && g_reports > 0 ? 2 : 0;
}
