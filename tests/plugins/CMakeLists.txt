# Comparisons that need the source plug-in itself, built with JUCE. tests/run.sh drives this:
#   GUTSHOT_SRC  the plug-in's Source folder at a fixed commit (run.sh extracts it)
#   JUCE_DIR     a JUCE checkout (GUTSHOT's own)
cmake_minimum_required(VERSION 3.22)
project(KobDSPPluginChecks VERSION 1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
add_subdirectory("${JUCE_DIR}" JUCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../.." KobDSP)

juce_add_console_app(GutshotCheck PRODUCT_NAME "GutshotCheck")
target_sources(GutshotCheck PRIVATE gutshot_check.cpp "${GUTSHOT_SRC}/PluginProcessor.cpp" "${GUTSHOT_SRC}/PluginEditor.cpp")
target_include_directories(GutshotCheck PRIVATE "${GUTSHOT_SRC}" "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_compile_definitions(GutshotCheck PRIVATE JucePlugin_Name="GUTSHOT" JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(GutshotCheck PRIVATE juce::juce_audio_utils juce::juce_dsp kobdsp::kobdsp)
