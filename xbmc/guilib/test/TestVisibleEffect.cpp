/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "ServiceBroker.h"
#include "guilib/VisibleEffect.h"
#include "guilib/test/TestGUIStubs.h"
#include "utils/TransformMatrix.h"
#include "utils/XBMCTinyXML2.h"

#include <string>

#include <gtest/gtest.h>

namespace
{
constexpr unsigned int START = 1000;
constexpr unsigned int DELAY = 400;

unsigned int AlphaAt(CAnimation& animation, unsigned int time)
{
  animation.Animate(time, true);
  TransformMatrix matrix;
  animation.RenderAnimation(matrix);
  return matrix.TransformAlpha(0xFF000000) >> 24;
}
} // namespace

TEST(TestVisibleEffect, DelayedFadeWithoutDurationWaitsForItsDelay)
{
  CAnimation fade = CAnimation::CreateFader(100.0f, 0.0f, DELAY, 0);
  fade.QueueAnimation(ANIM_PROCESS_NORMAL);

  EXPECT_EQ(255U, AlphaAt(fade, START));
  EXPECT_EQ(255U, AlphaAt(fade, START + DELAY - 1));
  EXPECT_EQ(0U, AlphaAt(fade, START + DELAY));
  EXPECT_EQ(0U, AlphaAt(fade, START + DELAY + 1000));
}

TEST(TestVisibleEffect, DelayedFadeWithoutDurationIsUndoneInReverse)
{
  CAnimation fade = CAnimation::CreateFader(100.0f, 0.0f, DELAY, 0);
  fade.QueueAnimation(ANIM_PROCESS_NORMAL);
  AlphaAt(fade, START);
  ASSERT_EQ(0U, AlphaAt(fade, START + DELAY));

  fade.QueueAnimation(ANIM_PROCESS_REVERSE);
  EXPECT_EQ(255U, AlphaAt(fade, START + 2 * DELAY));
  EXPECT_EQ(255U, AlphaAt(fade, START + 2 * DELAY + 1000));
}

TEST(TestVisibleEffect, DelayedFadeWithoutDurationReversedDuringItsDelay)
{
  CAnimation fade = CAnimation::CreateFader(100.0f, 0.0f, DELAY, 0);
  fade.QueueAnimation(ANIM_PROCESS_NORMAL);
  AlphaAt(fade, START);

  fade.QueueAnimation(ANIM_PROCESS_REVERSE);
  EXPECT_EQ(255U, AlphaAt(fade, START + DELAY / 2));
  EXPECT_EQ(255U, AlphaAt(fade, START + 2 * DELAY));
}

TEST(TestVisibleEffect, FadeWithoutDurationAtTheEndOfASlide)
{
  CXBMCTinyXML2 doc;
  ASSERT_TRUE(doc.Parse(std::string{R"(<animation type="focus">
                           <effect type="slide" end="100,0" time="400"/>
                           <effect type="fade" start="100" end="0" delay="400" time="0"/>
                         </animation>)"}));
  CAnimation animation;
  CGUIComponent* previousGUI = CServiceBroker::GetGUI();
  {
    // an effect asks the GUI for the skin when it is read
    KODI::GUILIB::TEST::CTestGUIComponent gui;
    animation.Create(doc.RootElement(), CRect(), 0);
  }
  CServiceBroker::RegisterGUI(previousGUI);

  animation.QueueAnimation(ANIM_PROCESS_NORMAL);
  EXPECT_EQ(255U, AlphaAt(animation, START));
  EXPECT_EQ(255U, AlphaAt(animation, START + DELAY - 1));
  EXPECT_EQ(0U, AlphaAt(animation, START + DELAY));

  animation.QueueAnimation(ANIM_PROCESS_REVERSE);
  AlphaAt(animation, START + 1000);
  EXPECT_EQ(255U, AlphaAt(animation, START + 1001));
  EXPECT_EQ(255U, AlphaAt(animation, START + 1000 + DELAY));
}

TEST(TestVisibleEffect, FadeWithoutDelayAndDurationAppliesAtOnce)
{
  CAnimation fade = CAnimation::CreateFader(100.0f, 0.0f, 0, 0);
  fade.QueueAnimation(ANIM_PROCESS_NORMAL);
  EXPECT_EQ(0U, AlphaAt(fade, START));

  fade.QueueAnimation(ANIM_PROCESS_REVERSE);
  EXPECT_EQ(255U, AlphaAt(fade, START + 100));
}

TEST(TestVisibleEffect, DelayedFadeWithDurationIsUnchanged)
{
  CAnimation fade = CAnimation::CreateFader(100.0f, 0.0f, DELAY, 200);
  fade.QueueAnimation(ANIM_PROCESS_NORMAL);
  EXPECT_EQ(255U, AlphaAt(fade, START));
  EXPECT_NEAR(127, AlphaAt(fade, START + DELAY + 100), 1);
  EXPECT_EQ(0U, AlphaAt(fade, START + DELAY + 200));

  fade.QueueAnimation(ANIM_PROCESS_REVERSE);
  EXPECT_EQ(0U, AlphaAt(fade, START + 1000));
  EXPECT_NEAR(127, AlphaAt(fade, START + 1100), 1);
  EXPECT_EQ(255U, AlphaAt(fade, START + 1200));
}
