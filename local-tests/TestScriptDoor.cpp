// Runs the real CApplication::Render(), FrameMove() and (Un)LockFrameMoveGuard() with everything around them replaced.
// Time is simulated: drawing takes DRAW_MS, a sleep takes what it is asked for, and a frame is shown at the next refresh.
// During a sleep another thread makes real calls through the guard, as a script does.
#include "guilib/IDirtyRegionSolver.h"
#include "guilib/WindowIDs.h"
#include "threads/CriticalSection.h"
#include "threads/SingleLock.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

namespace
{
constexpr double DRAW_MS = 5;
constexpr unsigned int CALLS_PER_MS = 20;

struct World
{
  double now = 0; // ms
  float fps = 60;
  bool moving = false; // the window manager draws something
  bool visualizeRegions = false;
  int algorithm = DIRTYREGION_SOLVER_FILL_VIEWPORT_ON_CHANGE;
  bool beginRender = true;
  bool renderGui = true;
  bool videoLayer = false;
  bool playing = false;
  bool paused = false;
  bool script = true; // a script that calls all the time
  std::set<int> dialogs;
  std::vector<int> sleeps;
  std::vector<double> shown;
  unsigned int calls = 0;
};
World g;
void ScriptCalls(unsigned int count);
} // namespace

namespace KODI::TIME
{
void Sleep(std::chrono::milliseconds duration)
{
  g.sleeps.push_back(duration.count());
  g.now += duration.count();
  if (g.script)
    ScriptCalls(duration.count() * CALLS_PER_MS);
}
} // namespace KODI::TIME

enum class RenderStereoMode { OFF, MONO };
enum class RenderStereoView { OFF, LEFT, RIGHT };

struct CGraphicContext : CCriticalSection
{
  bool IsFullScreenVideo() { return g.playing; }
  RenderStereoMode GetStereoMode() { return RenderStereoMode::OFF; }
  void SetStereoView(RenderStereoView) {}
  float GetFPS() const { return g.fps; }
  void Flip(bool rendered, bool)
  {
    // the next refresh, also if nothing was drawn, as the window systems do
    const double refresh = 1000.0 / g.fps;
    g.now = (std::floor(g.now / refresh + 1e-6) + 1) * refresh;
    if (rendered)
      g.shown.push_back(g.now);
  }
};
struct CGUIDialogKaiToast
{
  bool DoWork() { return false; }
  void Open() {}
};
constexpr int GUI_MSG_REFRESH_TIMER = 0;
struct CGUIWindowManager
{
  template<typename T>
  T* GetWindow(int) const { return nullptr; }
  int GetActiveWindowOrDialog() const { return WINDOW_HOME; }
  bool IsWindowActive(int id, bool = true) const { return g.dialogs.count(id) > 0; }
  bool HasDirtyRegions() const { return g.moving; }
  void MarkDirty() {}
  void SendMessage(int, int, int) {}
  void Process(unsigned int) {}
  void FrameMove() {}
  bool Render()
  {
    const bool draw = g.moving || g.visualizeRegions || g.algorithm == DIRTYREGION_SOLVER_FILL_VIEWPORT_ALWAYS;
    if (draw)
      g.now += DRAW_MS;
    return draw;
  }
  void AfterRender() {}
  void RenderEx() {}
};
struct InfoProvider
{
  void ResetContainerMovingCache() {}
  void UpdateFPS() {}
};
struct CGUIInfoManager
{
  InfoProvider provider;
  CGUIInfoManager& GetInfoProviders() { return *this; }
  InfoProvider& GetGUIControlsInfoProvider() { return provider; }
  InfoProvider& GetSystemInfoProvider() { return provider; }
  void ResetCache() {}
  void PublishCurrentListItem() {}
};
struct GUI
{
  CGUIWindowManager windowManager;
  CGUIInfoManager infoManager;
  CGUIWindowManager& GetWindowManager() { return windowManager; }
  CGUIInfoManager& GetInfoManager() { return infoManager; }
};
struct WinSystem
{
  CGraphicContext context;
  CGraphicContext& GetGfxContext() { return context; }
  void PumpInputEvents() {}
  void DriveRenderLoop() {}
  bool BeginGuiComposite(bool) { return false; }
  void EndGuiComposite() {}
  void CompositeGui() {}
};
struct RenderSystem
{
  bool BeginRender() { return g.beginRender; }
  void EndRender() {}
};
struct CaptureService
{
  bool LatchFrame() { return false; }
  void FrameComplete() {}
};
struct InputManager
{
  void Process(int, float) {}
};
struct AdvancedSettings
{
  bool m_guiSmartRedraw = false;
  bool m_guiVisualizeDirtyRegions = g.visualizeRegions;
  int m_guiAlgorithmDirtyRegions = g.algorithm;
};
struct SettingsComponent
{
  AdvancedSettings settings;
  AdvancedSettings* GetAdvancedSettings() { settings = {}; return &settings; }
};
struct CServiceBroker
{
  static WinSystem* GetWinSystem() { static WinSystem s; return &s; }
  static RenderSystem* GetRenderSystem() { static RenderSystem s; return &s; }
  static GUI* GetGUI() { static GUI s; return &s; }
  static std::shared_ptr<CaptureService> GetCaptureService() { return nullptr; }
  static InputManager& GetInputManager() { static InputManager s; return s; }
  static SettingsComponent* GetSettingsComponent() { static SettingsComponent s; return &s; }
};
struct CTimeUtils
{
  static void UpdateFrameTime(bool) {}
  static unsigned int GetFrameTime() { return 0; }
};

struct CApplicationPlayer
{
  bool IsExternalPlaying() { return false; }
  bool IsPlayingVideo() { return g.playing; }
  bool IsPausedPlayback() { return g.paused; }
  bool IsRenderingVideoLayer() { return g.videoLayer; }
  CApplicationPlayer& GetSeekHandler() { return *this; }
  void FrameMove() {}
};
struct CApplicationPowerHandling
{
  bool GetRenderGUI() { return g.renderGui; }
  void ResetScreenSaver() {}
};
void ServiceCaptureTaps(CApplicationPlayer&) {}

struct Stopwatch
{
  float GetElapsedSeconds() { return 0; }
  void StartZero() {}
  bool IsTimePast() { return false; }
  void Set(std::chrono::milliseconds) {}
};
struct Handler
{
  void HandleEvents() {}
  void ProcessInertialScroll(float) {}
};

struct CApplication
{
  CApplication() { m_frameMoveGuard.lock(); }
  ~CApplication() { m_frameMoveGuard.unlock(); }

  template<typename T>
  std::shared_ptr<T> GetComponent() { return std::make_shared<T>(); }
  void UpdateDrawnPicture() {}

  void Render();
  void FrameMove(bool processEvents, bool processGUI = true);
  void LockFrameMoveGuard();
  void UnlockFrameMoveGuard();

  // as RunIteration() does
  void Frame()
  {
    FrameMove(true, g.renderGui);
    if (g.renderGui)
      Render();
    else
      g.now += 15;
  }

  bool m_bStop{false};
  bool m_AppFocused{true};
  bool m_skipGuiRender{false};
  std::chrono::time_point<std::chrono::steady_clock> m_lastRenderTime;
  Stopwatch m_frameTime;
  Stopwatch m_guiRefreshTimer;
  std::unique_ptr<Handler> m_pMsgHandling = std::make_unique<Handler>();
  std::unique_ptr<Handler> m_pInertialScrollingHandler = std::make_unique<Handler>();
#include "Members.inc"
};

#include "Application.inc"

namespace
{
CApplication* g_app;

void ScriptCalls(unsigned int count)
{
  std::thread(
      [count]
      {
        for (unsigned int i = 0; i < count; ++i)
        {
          g_app->LockFrameMoveGuard();
          ++g.calls;
          g_app->UnlockFrameMoveGuard();
        }
      })
      .join();
}

class TestScriptDoor : public testing::Test
{
protected:
  TestScriptDoor()
  {
    g = {};
    g_app = &app;
    app.m_WaitingExternalCalls = 1; // the script waits at the closed door
  }
  // the last window after enough frames for it to grow as far as it may
  int Window()
  {
    for (int i = 0; i < 40; ++i)
      app.Frame();
    return g.sleeps.empty() ? 0 : g.sleeps.back();
  }
  int MissedRefreshes() const
  {
    int missed = 0;
    for (size_t i = 1; i < g.shown.size(); ++i)
      missed += std::lround((g.shown[i] - g.shown[i - 1]) * g.fps / 1000) - 1;
    return missed;
  }
  CApplication app;
};
} // namespace

TEST_F(TestScriptDoor, NoFrameIsLateWhileTheMenuMoves)
{
  Window();
  g.moving = true;
  app.Frame(); // comes from a still menu, so its window is still long
  g.shown.clear();
  for (int i = 0; i < 270; ++i)
    app.Frame();
  EXPECT_EQ(270u, g.shown.size());
  EXPECT_EQ(0, MissedRefreshes());
}

TEST_F(TestScriptDoor, WindowIsAFifthOfAFrameWhileTheMenuMoves)
{
  g.moving = true;
  for (const auto& [fps, window] : std::vector<std::pair<float, int>>{
           {23.976f, 8}, {24, 8}, {25, 8}, {30, 6}, {50, 4}, {59.94f, 3}, {60, 3}, {120, 2}, {144, 2}})
  {
    g.fps = fps;
    EXPECT_EQ(window, Window()) << fps;
  }
}

TEST_F(TestScriptDoor, WindowIsNeverLongerThanBefore)
{
  g.moving = true;
  g.fps = 1; // Windows reports 1 Hz for the default of the hardware
  EXPECT_EQ(80, Window());
}

TEST_F(TestScriptDoor, WindowStaysLongWhileTheMenuIsStill)
{
  EXPECT_EQ(80, Window());
}

TEST_F(TestScriptDoor, WindowStaysLongOnAStillMenuThatIsAlwaysDrawn)
{
  for (const bool visualize : {false, true})
  {
    g.visualizeRegions = visualize;
    g.algorithm = visualize ? DIRTYREGION_SOLVER_COST_REDUCTION : DIRTYREGION_SOLVER_FILL_VIEWPORT_ALWAYS;
    g.moving = false;
    EXPECT_EQ(80, Window()) << visualize;
    g.moving = true;
    EXPECT_EQ(3, Window()) << visualize;
  }
}

TEST_F(TestScriptDoor, WindowIsLongAgainAfterTheMovement)
{
  g.moving = true;
  EXPECT_EQ(3, Window());
  g.moving = false;
  app.Frame(); // the frame before it was still drawn
  EXPECT_EQ(3, g.sleeps.back());
  app.Frame();
  EXPECT_EQ(80, g.sleeps.back());
}

TEST_F(TestScriptDoor, AFewCallsGetTheShortestWindow)
{
  g.script = false;
  for (const bool moving : {false, true})
  {
    g.moving = moving;
    EXPECT_EQ(2, Window());
  }
}

TEST_F(TestScriptDoor, WindowIsLongWhenRenderingStops)
{
  g.moving = true;
  EXPECT_EQ(3, Window());
  g.beginRender = false; // e.g. the device is lost
  EXPECT_EQ(80, Window());
  g.beginRender = true;
  EXPECT_EQ(3, Window());
  g.renderGui = false; // e.g. minimised
  EXPECT_EQ(80, Window());
}

TEST_F(TestScriptDoor, PlayingVideoIsAsBefore)
{
  g.playing = true;
  EXPECT_EQ(10, Window());
  g.moving = true; // also video that is drawn with the menu
  EXPECT_EQ(10, Window());
}

TEST_F(TestScriptDoor, PausedVideoIsAsTheMenu)
{
  g.playing = g.paused = true;
  EXPECT_EQ(80, Window());
  g.moving = true;
  EXPECT_EQ(3, Window());
  g.moving = false;
  g.videoLayer = true; // skips the GUI, as nothing is dirty
  EXPECT_EQ(80, Window());
}

TEST_F(TestScriptDoor, WindowStaysLongWhileTheUserWaits)
{
  g.moving = true;
  for (const int dialog : {WINDOW_DIALOG_BUSY, WINDOW_DIALOG_BUSY_NOCANCEL, WINDOW_DIALOG_PROGRESS})
  {
    g.dialogs = {dialog};
    EXPECT_EQ(80, Window());
    g.dialogs = {WINDOW_DIALOG_EXT_PROGRESS}; // in a corner, nobody waits
    EXPECT_EQ(3, Window());
  }
}

TEST_F(TestScriptDoor, NestedRenderLoopsDoNotOpenTheDoor)
{
  g.moving = true;
  EXPECT_EQ(3, Window());
  g.sleeps.clear();
  app.FrameMove(false); // ProcessRenderLoop(renderOnly)
  app.Render();
  EXPECT_TRUE(g.sleeps.empty());
  app.Frame();
  EXPECT_EQ(std::vector<int>{3}, g.sleeps);
}

TEST_F(TestScriptDoor, ScriptsGetOnWhileTheMenuMoves)
{
  g.moving = true;
  Window();
  g.calls = 0;
  for (int i = 0; i < 60; ++i)
    app.Frame();
  EXPECT_GE(g.calls, 60 * 2 * CALLS_PER_MS);
}

TEST_F(TestScriptDoor, NoWindowWithoutAWaitingCallOrAfterTheStop)
{
  g.moving = true;
  app.m_WaitingExternalCalls = 0;
  app.Frame();
  app.m_WaitingExternalCalls = 1;
  app.m_frameMoveGuardReleased = true;
  app.Frame();
  app.m_frameMoveGuardReleased = false;
  app.m_bStop = true;
  app.Frame();
  EXPECT_TRUE(g.sleeps.empty());
}
