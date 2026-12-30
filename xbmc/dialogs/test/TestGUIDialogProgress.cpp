/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "ServiceBroker.h"
#include "application/Application.h"
#include "dialogs/GUIDialogProgress.h"
#include "guilib/test/TestGUIStubs.h"
#include "threads/CriticalSection.h"
#include "threads/Event.h"

#include <chrono>
#include <mutex>
#include <thread>

#include <gtest/gtest.h>

using namespace std::chrono_literals;
using KODI::GUILIB::TEST::CTestGUIComponent;
using KODI::GUILIB::TEST::CTestWinSystem;

// A plugin that is waited for can need the GUI, e.g. for getCondVisibility(). Someone else can have
// closed the progress dialog by then.
TEST(TestGUIDialogProgress, WaitingWithTheDialogClosedLetsOtherThreadsUseTheGUI)
{
  CTestWinSystem winSystem;
  CServiceBroker::RegisterWinSystem(&winSystem);
  {
    CTestGUIComponent gui;
    CGUIDialogProgress dialog;

    CEvent event;
    bool usedGUI{false};
    std::unique_lock lock(g_application.GetFrameMoveGuard());
    std::thread plugin(
        [&]
        {
          CCriticalSection& guard = g_application.GetFrameMoveGuard();
          // give up some time, so that the test fails and does not hang
          for (int i = 0; i < 2000 && !usedGUI; ++i)
          {
            usedGUI = guard.try_lock();
            if (usedGUI)
              guard.unlock();
            else
              std::this_thread::sleep_for(1ms);
          }
          event.Set();
        });

    EXPECT_TRUE(dialog.WaitOnEvent(event));
    plugin.join();
    EXPECT_TRUE(usedGUI);
  }
  CServiceBroker::UnregisterWinSystem();
}
