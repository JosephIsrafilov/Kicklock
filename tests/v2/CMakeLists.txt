add_executable(KickLockV2DspTests
    KickLockV2DspTests.cpp
    ../../src/dsp/v2/ZeroLatencyPartitionedConvolver.cpp
    ../../src/dsp/v2/LinearPhaseHilbertFIR.cpp
    ../../src/dsp/v2/EllipticHilbertIIR.cpp
    ../../src/dsp/v2/SubTaperAllPass.cpp
    ../../src/dsp/v2/DualBranchCrossfader.cpp
    ../../src/dsp/v2/KickOnsetDetector.cpp
    ../../src/dsp/v2/AnalyticPhaseEstimator.cpp
    ../../src/dsp/v2/PhaseAlignmentEngine.cpp
)
target_include_directories(KickLockV2DspTests PRIVATE ../../src/dsp/v2)
target_link_libraries(KickLockV2DspTests PRIVATE juce::juce_dsp)
target_compile_definitions(KickLockV2DspTests PRIVATE JUCE_USE_CURL=0)
add_test(NAME KickLockV2DspTests COMMAND KickLockV2DspTests)
