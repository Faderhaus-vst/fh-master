cmake_minimum_required(VERSION 3.22)

# Statische MSVC-Runtime: das Plugin braucht kein extra VC++-Redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Versionsnummer kommt aus der Datei VERSION (wird beim Release hochgezählt)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" APP_VERSION LIMIT_COUNT 1)
string(STRIP "${APP_VERSION}" APP_VERSION)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

project(PbMaster VERSION ${APP_VERSION})

add_subdirectory(libs/JUCE)
include(design/DesignSystem.cmake)
include(kit/PbKit.cmake)

# Module = die Plugins aus den Nachbarordnern (D:\Claude Projekte\PB ...), beim Konfigurieren in den Build-Ordner
# eingebunden (tools/import_modules.py). Ändert sich ein Plugin, konfiguriert CMake beim nächsten Build selbst neu.
# Abweichungen (Kit/Designsystem anders als in PB Master, Muster nicht gefunden) brechen hier ab.
set(PBM_GEN "${CMAKE_BINARY_DIR}/pbm")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/import_modules.py" --dest "${PBM_GEN}/Modules"
                RESULT_VARIABLE pbm_import_result OUTPUT_VARIABLE pbm_import_out ERROR_VARIABLE pbm_import_err)
message(STATUS "${pbm_import_out}")
if(NOT pbm_import_result EQUAL 0)
    message(FATAL_ERROR "${pbm_import_err}")
endif()
include("${PBM_GEN}/Modules/sources.cmake")
include("${PBM_GEN}/Modules/depends.cmake")
include_directories("${PBM_GEN}")

set(PBM_ENGINE_SOURCES
    Source/Engine/Modules.cpp
    Source/Engine/Chain.cpp
    Source/Engine/Analysis.cpp
    Source/Engine/Genres.cpp
    Source/Engine/Assistant.cpp
    Source/Engine/Embedded.cpp
    Source/MasterDsp.cpp
    ${PBM_MODULE_SOURCES}
    ${PBM_EMBEDDED_SOURCES})

pb_add_plugin(PbMaster
    NAME        "FH Master"
    CODE        Mstr
    CATEGORIES  Fx Mastering
    CHAIN
    SOURCES     ${PBM_ENGINE_SOURCES} Source/Engine/Params.cpp Source/Services.cpp Source/Ui/MasterView.cpp Source/Plugin.cpp
    DSP_SOURCES ${PBM_ENGINE_SOURCES}
    TEST        Tests/MasterTest.cpp
    STRINGS     Source/Strings.cpp ${PBM_MODULE_STRINGS})

# Referenz-Tracks: MP3 und (Windows) AAC/M4A/WMA lesen
target_compile_definitions(PbMaster PRIVATE JUCE_USE_MP3AUDIOFORMAT=1 JUCE_USE_WINDOWS_MEDIA_FORMAT=1)
target_link_libraries(PbMaster PRIVATE juce::juce_audio_formats)

# Messprogramm: die eingebetteten Plugins sind ganze pb::Processor - dafür braucht der Test Kit, Wörterbuch und GUI
target_sources(PbMasterTest PRIVATE kit/PbPlugin.cpp kit/PbPresets.cpp kit/PbI18n.cpp kit/FhPro.cpp kit/FhChain.cpp
               Source/Strings.cpp ${PBM_MODULE_STRINGS})
target_link_libraries(PbMasterTest PRIVATE juce::juce_audio_utils)
target_compile_definitions(PbMasterTest PRIVATE JucePlugin_Name="FH Master" JUCE_USE_MP3AUDIOFORMAT=1 PB_PRO=1 PB_CHAIN=1)
if(MSVC)
    # main() hält mehrere MasterDsp (je einige 100 kB) auf dem Stack: 1 MB Standard reicht nicht mehr
    target_link_options(PbMasterTest PRIVATE "/STACK:8388608")
endif()
design_system_add(PbMasterTest)

design_system_add_test()
