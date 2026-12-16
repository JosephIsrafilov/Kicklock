# KickLock 2 test suites.

set(KICKLOCK_AUDIO_HARNESS_SOURCES
    DspTestMain.cpp
    audio/AudioTestHarness.cpp
    audio/AudioFixtureGenerators.cpp
    DynamicReleaseFixture.cpp
)

function(kicklock_add_audio_test target)
    add_executable(${target} ${KICKLOCK_AUDIO_HARNESS_SOURCES} ${ARGN})
    target_include_directories(${target}
        PRIVATE
            .
            ../src
            ../src/dsp/v2
            ${CMAKE_BINARY_DIR}/KickLock_artefacts/JuceLibraryCode
    )
    target_compile_features(${target} PRIVATE cxx_std_20)
    set_target_properties(${target} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_link_libraries(${target}
        PRIVATE
            KickLock
            juce::juce_core
            juce::juce_dsp
            juce::juce_audio_utils
            juce::juce_audio_formats
    )
    if(MSVC)
        target_link_options(${target} PRIVATE "/STACK:8388608")
        target_compile_options(${target} PRIVATE "$<$<CONFIG:Debug>:/O2>")
    endif()
endfunction()

kicklock_add_audio_test(KickLockAudioSmokeTests AudioSmokeTests.cpp)
kicklock_add_audio_test(KickLockAudioAcceptanceTests AudioAcceptanceTests.cpp)
kicklock_add_audio_test(KickLockAudioStressTests AudioStressTests.cpp)

add_test(NAME KickLockAudioSmokeTests COMMAND KickLockAudioSmokeTests)
add_test(NAME KickLockAudioAcceptanceTests COMMAND KickLockAudioAcceptanceTests)
add_test(NAME KickLockAudioStressTests COMMAND KickLockAudioStressTests)

# Compiled-plugin acceptance: loads the generated VST3 through JUCE's VST3 host.
add_executable(KickLockHostAcceptanceTests
    DspTestMain.cpp
    HostAcceptanceTests.cpp
)
target_include_directories(KickLockHostAcceptanceTests
    PRIVATE
        .
        ../src
        ../src/dsp/v2
        ${CMAKE_BINARY_DIR}/KickLock_artefacts/JuceLibraryCode
)
target_compile_features(KickLockHostAcceptanceTests PRIVATE cxx_std_20)
target_compile_definitions(KickLockHostAcceptanceTests PRIVATE JUCE_PLUGINHOST_VST3=1
    KICKLOCK_HOST_VST3_PATH="$<TARGET_GENEX_EVAL:KickLock_VST3,$<TARGET_PROPERTY:KickLock_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>"
    KICKLOCK_HOST_VST3_MODULE="$<TARGET_FILE:KickLock_VST3>")
add_dependencies(KickLockHostAcceptanceTests KickLock_VST3)
target_link_libraries(KickLockHostAcceptanceTests PRIVATE KickLock juce::juce_core juce::juce_dsp
    juce::juce_audio_utils juce::juce_audio_formats juce::juce_audio_processors)
if(MSVC)
    target_link_options(KickLockHostAcceptanceTests PRIVATE "/STACK:8388608")
    target_compile_options(KickLockHostAcceptanceTests PRIVATE "$<$<CONFIG:Debug>:/O2>")
endif()
add_test(NAME KickLockHostAcceptanceTests COMMAND KickLockHostAcceptanceTests)

# Deterministic editor/component acceptance.
add_executable(KickLockGuiAcceptanceTests
    DspTestMain.cpp
    GuiAcceptanceTests.cpp
)
target_include_directories(KickLockGuiAcceptanceTests
    PRIVATE
        ../src
        ../src/dsp/v2
        ${CMAKE_BINARY_DIR}/KickLock_artefacts/JuceLibraryCode
)
target_compile_features(KickLockGuiAcceptanceTests PRIVATE cxx_std_20)
set_target_properties(KickLockGuiAcceptanceTests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
target_link_libraries(KickLockGuiAcceptanceTests
    PRIVATE
        KickLock
        juce::juce_core
        juce::juce_dsp
        juce::juce_audio_utils
)
if(MSVC)
    target_link_options(KickLockGuiAcceptanceTests PRIVATE "/STACK:8388608")
    target_compile_options(KickLockGuiAcceptanceTests PRIVATE "$<$<CONFIG:Debug>:/O2>")
endif()
add_test(NAME KickLockGuiAcceptanceTests COMMAND KickLockGuiAcceptanceTests)
set_tests_properties(KickLockGuiAcceptanceTests PROPERTIES
    ENVIRONMENT "KICKLOCK_UI_PREVIEW_DIR=${CMAKE_BINARY_DIR}/ui-preview")

# Malformed/adversarial host state safety tests.
add_executable(KickLockMalformedStateTests
    DspTestMain.cpp
    MalformedStateTests.cpp
)
target_include_directories(KickLockMalformedStateTests
    PRIVATE
        ../src
        ../src/dsp/v2
        ${CMAKE_BINARY_DIR}/KickLock_artefacts/JuceLibraryCode
)
target_compile_features(KickLockMalformedStateTests PRIVATE cxx_std_20)
set_target_properties(KickLockMalformedStateTests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
target_link_libraries(KickLockMalformedStateTests
    PRIVATE
        KickLock
        juce::juce_core
        juce::juce_dsp
        juce::juce_audio_utils
)
if(MSVC)
    target_link_options(KickLockMalformedStateTests PRIVATE "/STACK:8388608")
    target_compile_options(KickLockMalformedStateTests PRIVATE "$<$<CONFIG:Debug>:/O2>")
endif()
add_test(NAME KickLockMalformedStateTests COMMAND KickLockMalformedStateTests)
