set(SOURCES TestActiveAEBuffer.cpp
            TestActiveAEEngineStats.cpp
            TestActiveAEFilter.cpp
            TestActiveAESink.cpp
            TestActiveAEResampleFFMPEG.cpp
            TestActiveAESound.cpp
            TestActiveAEStream.cpp
            TestActiveAESuspended.cpp
            TestActiveAESync.cpp)

core_add_test_library(audioengine_activeae_test)
