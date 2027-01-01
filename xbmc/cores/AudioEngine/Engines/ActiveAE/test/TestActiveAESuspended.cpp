/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "ServiceBroker.h"
#include "cores/AudioEngine/AESinkFactory.h"
#include "cores/AudioEngine/Engines/ActiveAE/ActiveAE.h"
#include "cores/AudioEngine/Interfaces/AESink.h"
#include "cores/AudioEngine/Interfaces/AEStream.h"
#include "cores/AudioEngine/Utils/AEStreamData.h"
#include "settings/Settings.h"
#include "settings/SettingsComponent.h"

#include <atomic>
#include <chrono>
#include <future>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using namespace std::chrono_literals;
using namespace ActiveAE;

namespace
{
std::atomic<int> opened{0};
std::atomic<int> closed{0};
std::atomic<int> closeTime{0};
std::atomic<bool> broken{false};
std::atomic<int> packets{0};

// HDMI output that takes its time to close, as real ones do
class CSlowSink : public IAESink
{
public:
  const char* GetName() override { return "TEST"; }
  bool Initialize(AEAudioFormat& format, std::string& device) override
  {
    if (broken)
      return false;
    if (format.m_dataFormat != AE_FMT_RAW)
      format.m_dataFormat = AE_FMT_FLOAT;
    format.m_frames = format.m_sampleRate / 20;
    format.m_frameSize = format.m_channelLayout.Count() * sizeof(float);
    ++opened;
    return true;
  }
  void Deinitialize() override
  {
    std::this_thread::sleep_for(std::chrono::milliseconds(closeTime.load()));
    ++closed;
  }
  double GetCacheTotal() override { return 0.1; }
  unsigned int AddPackets(uint8_t**, unsigned int frames, unsigned int) override
  {
    std::this_thread::sleep_for(10ms);
    ++packets;
    return frames;
  }
  void GetDelay(AEDelayStatus& status) override { status.SetDelay(0.05); }
};

long long Took(std::chrono::steady_clock::time_point start)
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                               start)
      .count();
}
} // namespace

class TestActiveAESuspended : public testing::Test
{
protected:
  void SetUp() override
  {
    closeTime = 0;
    broken = false;
    AE::CAESinkFactory::ClearSinks();
    AE::AESinkRegEntry entry;
    entry.sinkName = "TEST";
    entry.createFunc = [](std::string& device, AEAudioFormat& format) -> std::unique_ptr<IAESink>
    {
      auto sink = std::make_unique<CSlowSink>();
      return sink->Initialize(format, device) ? std::move(sink) : nullptr;
    };
    entry.enumerateFunc = [](AEDeviceInfoList& list, bool)
    {
      CAEDeviceInfo info;
      info.m_deviceName = "hdmi";
      info.m_displayName = "hdmi";
      info.m_deviceType = AE_DEVTYPE_HDMI;
      info.m_channels = AE_CH_LAYOUT_2_0;
      info.m_sampleRates = {44100, 48000};
      info.m_dataFormats = {AE_FMT_FLOAT, AE_FMT_RAW};
      info.m_streamTypes = {CAEStreamInfo::STREAM_TYPE_AC3};
      info.m_wantsIECPassthrough = true;
      list.push_back(info);
    };
    AE::CAESinkFactory::RegisterSink(entry);
    const auto settings = CServiceBroker::GetSettingsComponent()->GetSettings();
    settings->SetString(CSettings::SETTING_AUDIOOUTPUT_AUDIODEVICE, "TEST:hdmi");
    settings->SetString(CSettings::SETTING_AUDIOOUTPUT_PASSTHROUGHDEVICE, "TEST:hdmi");
    settings->SetBool(CSettings::SETTING_AUDIOOUTPUT_PASSTHROUGH, true);
    settings->SetBool(CSettings::SETTING_AUDIOOUTPUT_AC3PASSTHROUGH, true);
    ae = std::make_unique<CActiveAE>();
    ae->Start();
    raw.m_dataFormat = AE_FMT_RAW;
    raw.m_sampleRate = 48000;
    raw.m_channelLayout = AE_CH_LAYOUT_2_0;
    raw.m_streamInfo.m_type = CAEStreamInfo::STREAM_TYPE_AC3;
    raw.m_streamInfo.m_sampleRate = 48000;
    raw.m_streamInfo.m_channels = 6;
    raw.m_streamInfo.m_frameSize = 1792;
    pcm.m_dataFormat = AE_FMT_FLOAT;
    pcm.m_sampleRate = 48000;
    pcm.m_channelLayout = AE_CH_LAYOUT_2_0;
  }
  void TearDown() override
  {
    ae->Shutdown();
    ae.reset();
    AE::CAESinkFactory::ClearSinks();
  }

  static void Free(IAE::StreamPtr& stream)
  {
    stream.get_deleter().setFinish(false);
    stream.reset();
  }

  std::unique_ptr<CActiveAE> ae;
  AEAudioFormat raw;
  AEAudioFormat pcm;
};

TEST_F(TestActiveAESuspended, StreamIsFreedAtOnce)
{
  auto stream = ae->MakeStream(raw);
  ASSERT_TRUE(stream);
  ae->OnLostDisplay();
  ASSERT_TRUE(ae->IsSuspended());
  const auto start = std::chrono::steady_clock::now();
  Free(stream);
  EXPECT_LT(Took(start), 500);
}

TEST_F(TestActiveAESuspended, StreamRequestedWhileSuspendingIsThereAtOnce)
{
  auto stream = ae->MakeStream(raw);
  ASSERT_TRUE(stream);
  Free(stream);
  closeTime = 300;
  auto lost = std::async(std::launch::async, [this] { ae->OnLostDisplay(); });
  std::this_thread::sleep_for(100ms);
  auto start = std::chrono::steady_clock::now();
  stream = ae->MakeStream(raw);
  EXPECT_LT(Took(start), 1000);
  ASSERT_TRUE(stream);
  lost.get();
  // stopped before the reset: the next one must not find a leftover
  start = std::chrono::steady_clock::now();
  Free(stream);
  EXPECT_LT(Took(start), 500);
  ae->OnResetDisplay();
  EXPECT_TRUE(ae->MakeStream(raw));
}

TEST_F(TestActiveAESuspended, StreamMadeWhileSuspendedPlaysAfterTheReset)
{
  for (const AEAudioFormat& format : {raw, pcm})
  {
    ae->OnLostDisplay();
    ASSERT_TRUE(ae->IsSuspended());
    const auto start = std::chrono::steady_clock::now();
    auto stream = ae->MakeStream(const_cast<AEAudioFormat&>(format), AESTREAM_PAUSED);
    EXPECT_LT(Took(start), 500);
    ASSERT_TRUE(stream);
    // what the player may call before the reset
    stream->Flush();
    stream->Pause();
    stream->Resume();
    stream->GetDelay();
    stream->GetSyncInfo();
    stream->SetVolume(0.5f);
    ae->OnSettingsChange();
    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(0u, stream->GetSpace());
    ae->OnResetDisplay();
    for (int i = 0; i < 100 && !stream->GetSpace(); ++i)
      std::this_thread::sleep_for(20ms);
    EXPECT_GT(stream->GetSpace(), 0u);
    std::vector<uint8_t> data(format.m_dataFormat == AE_FMT_RAW ? 1792 : 480 * 8);
    const uint8_t* planes[1] = {data.data()};
    const unsigned int frames = format.m_dataFormat == AE_FMT_RAW ? 1792 : 480;
    const int before = packets;
    stream->Resume();
    for (int i = 0; i < 20; ++i)
      EXPECT_EQ(frames, stream->AddData(planes, 0, frames, nullptr));
    std::this_thread::sleep_for(300ms);
    EXPECT_LT(before, packets);
    Free(stream);
  }
}

TEST_F(TestActiveAESuspended, SinkThatFailsAfterTheReset)
{
  ae->OnLostDisplay();
  auto stream = ae->MakeStream(raw);
  ASSERT_TRUE(stream);
  broken = true;
  ae->OnResetDisplay();
  std::this_thread::sleep_for(200ms);
  stream->Flush();
  stream->Drain(false);
  Free(stream);
  broken = false;
  std::this_thread::sleep_for(1500ms);
  EXPECT_TRUE(ae->MakeStream(raw));
}

TEST_F(TestActiveAESuspended, SystemSuspendsWhileTheDisplayIsLost)
{
  ae->OnLostDisplay();
  auto stream = ae->MakeStream(raw);
  ASSERT_TRUE(stream);
  ASSERT_TRUE(ae->Suspend());
  ae->OnResetDisplay();
  std::this_thread::sleep_for(200ms);
  EXPECT_EQ(0u, stream->GetSpace());
  EXPECT_TRUE(ae->Resume());
  for (int i = 0; i < 100 && !stream->GetSpace(); ++i)
    std::this_thread::sleep_for(20ms);
  EXPECT_GT(stream->GetSpace(), 0u);
}

TEST_F(TestActiveAESuspended, FlushedStreamIsFreedAtOnce)
{
  auto stream = ae->MakeStream(raw);
  ASSERT_TRUE(stream);
  ae->OnLostDisplay();
  stream->Flush();
  const auto start = std::chrono::steady_clock::now();
  Free(stream);
  stream = ae->MakeStream(raw);
  EXPECT_LT(Took(start), 500);
  EXPECT_TRUE(stream);
}

TEST_F(TestActiveAESuspended, SettingsChangeDoesNotOpenTheSink)
{
  ae->OnLostDisplay();
  const int before = opened;
  ae->OnSettingsChange();
  std::this_thread::sleep_for(200ms);
  EXPECT_EQ(before, opened);
  ae->OnResetDisplay();
  std::this_thread::sleep_for(300ms);
  EXPECT_LT(before, opened);
}

TEST_F(TestActiveAESuspended, NoStreamWhileTheSystemSuspends)
{
  ASSERT_TRUE(ae->Suspend());
  std::this_thread::sleep_for(200ms);
  const auto start = std::chrono::steady_clock::now();
  EXPECT_FALSE(ae->MakeStream(raw));
  EXPECT_LT(Took(start), 500);
  EXPECT_TRUE(ae->Resume());
  EXPECT_TRUE(ae->MakeStream(raw));
}

TEST_F(TestActiveAESuspended, SinkIsOpenedAgainAfterTheReset)
{
  auto stream = ae->MakeStream(raw);
  ASSERT_TRUE(stream);
  ae->OnLostDisplay();
  const int before = opened;
  Free(stream);
  std::this_thread::sleep_for(200ms);
  EXPECT_EQ(before, opened); // stays closed until the reset
  EXPECT_TRUE(ae->IsSuspended());
  ae->OnResetDisplay();
  std::this_thread::sleep_for(300ms);
  EXPECT_LT(before, opened);
  EXPECT_FALSE(ae->IsSuspended());
  EXPECT_TRUE(ae->MakeStream(pcm));
}

TEST_F(TestActiveAESuspended, StreamSurvivesTheSuspension)
{
  auto stream = ae->MakeStream(raw);
  ASSERT_TRUE(stream);
  ae->OnLostDisplay();
  ae->OnResetDisplay();
  std::this_thread::sleep_for(300ms);
  EXPECT_FALSE(ae->IsSuspended());
  EXPECT_FALSE(ae->MakeStream(raw)); // only one passthrough stream, and the first is still there
  const auto start = std::chrono::steady_clock::now();
  Free(stream);
  EXPECT_LT(Took(start), 500);
  EXPECT_TRUE(ae->MakeStream(raw));
}
