add_executable(KickLockV2DspTests
    KickLockV2DspTests.cpp
    ../audio/AudioFixtureGenerators.cpp
    ../DynamicReleaseFixture.cpp

)
target_include_directories(KickLockV2DspTests PRIVATE ../../src ../../src/dsp/v2 ../../src/dsp ${CMAKE_BINARY_DIR}/KickLock_artefacts/JuceLibraryCode)
target_link_libraries(KickLockV2DspTests PRIVATE KickLock juce::juce_audio_utils juce::juce_dsp)
target_compile_definitions(KickLockV2DspTests PRIVATE JUCE_USE_CURL=0)
add_test(NAME KickLockV2DspTests COMMAND KickLockV2DspTests)
