add_executable(KickLockV2DspTests
    KickLockV2DspTests.cpp
    ../audio/AudioFixtureGenerators.cpp
    ../DynamicReleaseFixture.cpp
)
target_include_directories(KickLockV2DspTests PRIVATE ../../src ../../src/dsp/v2 ${CMAKE_BINARY_DIR}/KickLock_artefacts/JuceLibraryCode)
target_link_libraries(KickLockV2DspTests PRIVATE KickLock juce::juce_audio_utils juce::juce_dsp)
target_compile_definitions(KickLockV2DspTests PRIVATE JUCE_USE_CURL=0)
add_test(NAME KickLockV2DspTests COMMAND KickLockV2DspTests)

add_executable(HitReadoutTests HitReadoutTests.cpp
    ../../src/dsp/v2/AnalyticPhaseEstimator.cpp
    ../../src/dsp/v2/KickOnsetDetector.cpp)
target_include_directories(HitReadoutTests PRIVATE ../../src)
add_test(NAME HitReadoutTests COMMAND HitReadoutTests)
