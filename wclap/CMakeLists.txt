# LibreArp as a WCLAP, see circuit-forge/cmake/circuit-forge.cmake for the two configurations. It needs no submodules.
cmake_minimum_required(VERSION 3.25)
project(librearp-wclap VERSION 2.5 LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CIRCUIT_FORGE "${CMAKE_CURRENT_LIST_DIR}/../../circuit-forge" CACHE PATH "circuit-forge checkout")

set(CIRCUIT_FORGE_JUCE_DEFINITIONS
    JucePlugin_Name="LibreArp" JucePlugin_Desc="LibreArp" JucePlugin_Manufacturer="The LibreArp contributors"
    JucePlugin_VersionString="${PROJECT_VERSION}" JucePlugin_IsSynth=1 JucePlugin_WantsMidiInput=1
    JucePlugin_ProducesMidiOutput=1 JucePlugin_IsMidiEffect=1 JucePlugin_EditorRequiresKeyboardFocus=1)
include("${CIRCUIT_FORGE}/cmake/circuit-forge-juce.cmake")

set(ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
set(SRC "${ROOT}/Source")
set(BUNDLE "${CMAKE_BINARY_DIR}/librearp.wclap")

# The version code is the one in the original's CMakeLists.txt
add_library(librearp_processor OBJECT "${SRC}/ArpBuiltEvents.cpp" "${SRC}/ArpNote.cpp" "${SRC}/ArpPattern.cpp" "${SRC}/Globals.cpp"
    "${SRC}/LibreArp.cpp" "${SRC}/NoteData.cpp" "${SRC}/editor/EditorState.cpp")
target_include_directories(librearp_processor PUBLIC "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_LIST_DIR}/shim"
    "${CMAKE_CURRENT_BINARY_DIR}/generated" "${SRC}")
target_compile_definitions(librearp_processor PUBLIC LIBREARP_VERSION="${PROJECT_VERSION}" LIBREARP_VERSION_CODE="020500" LIBREARP_WEBCLAP=1
    $<$<NOT:$<STREQUAL:${CIRCUIT_FORGE_VARIANT},editor>>:LIBREARP_HEADLESS=1>)
target_compile_options(librearp_processor PRIVATE -w)
target_link_libraries(librearp_processor PUBLIC circuit_forge_juce)

if(CIRCUIT_FORGE_VARIANT STREQUAL "editor")
    circuit_forge_binary_data(FONT LibreArpBin "${ROOT}/Fonts/overpass-regular.otf")
    file(GLOB_RECURSE UI_SOURCES CONFIGURE_DEPENDS "${SRC}/editor/*.cpp")
    list(REMOVE_ITEM UI_SOURCES "${SRC}/editor/EditorState.cpp")
    add_executable(librearp_editor editor.cpp updater.cpp ${UI_SOURCES} ${FONT})
    target_compile_options(librearp_editor PRIVATE -w)
    target_link_libraries(librearp_editor PRIVATE librearp_processor)
    circuit_forge_editor(librearp_editor BUNDLE "${BUNDLE}" PAGE "${CMAKE_CURRENT_LIST_DIR}/index.html")
else()
    add_executable(librearp_module module.cpp "${CIRCUIT_FORGE}/modules/wclap_juce/plugin.cpp")
    target_link_libraries(librearp_module PRIVATE librearp_processor)
    circuit_forge_module(librearp_module BUNDLE "${BUNDLE}")
    add_custom_command(TARGET librearp_module POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy "${ROOT}/LICENSE.md" "${BUNDLE}/LICENSE" VERBATIM)
endif()
