/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "FileItem.h"
#include "GUIInfoManager.h"
#include "guilib/guiinfo/GUIInfoLabels.h"
#include "guilib/guiinfo/PicturesGUIInfo.h"
#include "guilib/test/TestGUIStubs.h"
#include "music/tags/MusicInfoTag.h"
#include "video/VideoInfoTag.h"

#include <atomic>
#include <string>
#include <thread>

#include <gtest/gtest.h>

using namespace KODI::GUILIB::GUIINFO;
using KODI::GUILIB::TEST::CTestGUIComponent;

namespace
{
// Long enough to be allocated, so that reading it from a released item is noticed
const std::string TITLE(64, 'a');

CFileItem Video(const std::string& title)
{
  CFileItem item("/videos/" + title + ".mkv", false);
  item.GetVideoInfoTag()->SetTitle(title);
  item.SetArt("thumb", title); // else one is looked for
  return item;
}
} // namespace

TEST(TestGUIInfoManager, ATagStaysValidWhenTheCurrentItemIsReset)
{
  CTestGUIComponent gui{CTestGUIComponent::InfoManager::WITH};
  CGUIInfoManager& infoManager = gui.GetInfoManager();

  infoManager.SetCurrentItem(Video(TITLE));
  const auto tag = infoManager.GetCurrentMovieTag();
  ASSERT_NE(nullptr, tag);

  infoManager.ResetCurrentItem();

  EXPECT_EQ(TITLE, tag->GetTitle());
  EXPECT_EQ(nullptr, infoManager.GetCurrentMovieTag());
}

// What an add-on does when it reads a label while playback starts or stops
TEST(TestGUIInfoManager, LabelsCanBeReadWhileTheCurrentItemChanges)
{
  CTestGUIComponent gui{CTestGUIComponent::InfoManager::WITH};
  CGUIInfoManager& infoManager = gui.GetInfoManager();
  const CFileItem video = Video(TITLE);

  std::atomic_bool done{false};
  std::atomic_int wrong{0};
  std::atomic_int read{0};
  std::thread reader(
      [&]
      {
        while (!done)
        {
          if (const std::string label = infoManager.GetLabel(VIDEOPLAYER_TITLE, 0);
              !label.empty() && label != TITLE)
            ++wrong;
          if (const auto tag = infoManager.GetCurrentMovieTag(); tag && tag->GetTitle() != TITLE)
            ++wrong;
          ++read;
        }
      });

  for (int i = 0; i < 20000 || read < 1000; ++i)
  {
    infoManager.ResetCurrentItem();
    if (i % 2)
      infoManager.SetCurrentItem(video);
    else
      infoManager.UpdateCurrentItem(video);
  }
  done = true;
  reader.join();

  EXPECT_EQ(0, wrong);
}

TEST(TestGUIInfoManager, SlideshowLabelsCanBeReadWhileTheSlideChanges)
{
  CTestGUIComponent gui{CTestGUIComponent::InfoManager::WITH};
  CGUIInfoManager& infoManager = gui.GetInfoManager();
  auto& pictures = infoManager.GetInfoProviders().GetPicturesInfoProvider();
  const std::string name = TITLE + ".jpg";
  CFileItem slide("/pictures/" + name, false);

  std::atomic_bool done{false};
  std::atomic_int wrong{0};
  std::atomic_int read{0};
  std::thread reader(
      [&]
      {
        while (!done)
        {
          if (const std::string label = infoManager.GetLabel(SLIDESHOW_FILE_NAME, 0);
              !label.empty() && label != name)
            ++wrong;
          ++read;
        }
      });

  for (int i = 0; i < 500000 || read < 20000; ++i)
  {
    pictures.SetCurrentSlide(&slide);
    pictures.SetCurrentSlide(nullptr);
  }
  pictures.SetCurrentSlide(&slide);
  done = true;
  reader.join();

  EXPECT_EQ(0, wrong);
  EXPECT_EQ(name, infoManager.GetLabel(SLIDESHOW_FILE_NAME, 0));
}

// E.g. a stream has a new title while an add-on updates the item
TEST(TestGUIInfoManager, AChangeDoesNotUndoTheOneOfAnotherThread)
{
  CTestGUIComponent gui{CTestGUIComponent::InfoManager::WITH};
  CGUIInfoManager& infoManager = gui.GetInfoManager();

  std::atomic_int lost{0};
  std::thread thread(
      [&]
      {
        CFileItem song;
        for (int i = 0; i < 5000; ++i)
        {
          song.GetMusicInfoTag()->SetTitle(std::to_string(i));
          infoManager.UpdateCurrentItem(song);
          if (infoManager.GetCurrentSongTag()->GetTitle() != std::to_string(i))
            ++lost;
        }
      });

  CFileItem video;
  for (int i = 0; i < 5000; ++i)
  {
    video.GetVideoInfoTag()->SetTitle(std::to_string(i));
    infoManager.UpdateCurrentItem(video);
    if (infoManager.GetCurrentMovieTag()->GetTitle() != std::to_string(i))
      ++lost;
  }
  thread.join();

  EXPECT_EQ(0, lost);
}
