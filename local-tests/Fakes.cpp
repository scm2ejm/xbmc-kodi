// The parts of Kodi that all local tests replace: the log keeps its lines, so that a test can read them
#include "Fakes.h"

#include "ServiceBroker.h"
#include "resources/ResourcesComponent.h"
#include "utils/log.h"

#include <cstdio>
#include <cstdlib>
#include <mutex>

#include <gtest/gtest.h>
#include <unistd.h>

static std::mutex g_logMutex;
static std::string g_log;

std::string FAKES::TakeLog()
{
  std::lock_guard lock(g_logMutex);
  return std::exchange(g_log, {});
}

CLog& CLog::GetInstance()
{
  alignas(CLog) static char log[sizeof(CLog)];
  return reinterpret_cast<CLog&>(log);
}

spdlog::level::level_enum CLog::MapLogLevel(int)
{
  return spdlog::level::info;
}

bool CLog::CanLogComponent(uint32_t) const
{
  return true;
}

void CLog::FormatAndLogInternal(spdlog::level::level_enum, uint32_t, fmt::string_view format, fmt::format_args args)
{
  std::lock_guard lock(g_logMutex);
  g_log += fmt::vformat(format, args) + "\n";
}

CServiceBroker::CServiceBroker() = default;
CServiceBroker::~CServiceBroker() = default;

extern "C" void NotReplaced(const char* symbol)
{
  std::fprintf(stderr, "The test got into code that it does not replace: %s\n", symbol);
  std::abort();
}

int main(int argc, char** argv)
{
  testing::InitGoogleTest(&argc, argv);
  const int result = RUN_ALL_TESTS();
  // without the destructors of Kodi's globals, whose constructors are stubs
  std::fflush(nullptr);
  _exit(result);
}
