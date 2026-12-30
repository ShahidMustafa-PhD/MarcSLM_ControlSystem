cmake_minimum_required(VERSION 3.16)

# Early Environment Validation for Windows/MSVC
if(MSVC OR (WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC"))
    if(NOT DEFINED ENV{INCLUDE} OR NOT DEFINED ENV{LIB})
        message(WARNING "Visual Studio environment variables (INCLUDE/LIB) are not set.\n"
                        "When using Ninja, you MUST run CMake from an 'x64 Native Tools Command Prompt'.\n"
                        "Falling back to path search, which may result in LNK1104 or LNK1112 errors.")
    endif()
endif()

project(MarcSLM_ControlSystem LANGUAGES CXX C)

# Enforce x64 build - project requires x64 vcpkg packages
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "This project requires a 64-bit (x64) build.\n\nTo build for x64, use:\n  cmake -S . -B build-x64 -A x64 -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake\n  cmake --build build-x64 --config Release\n\nOr use the x64-release preset if your environment supports it.\n\n32-bit builds are not supported.")
endif()

# C++ Version
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/Zc:__cplusplus /permissive-)
endif()

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

add_definitions(-DQT_NO_CONCEPTS -D_MBCS -UUNICODE -U_UNICODE)

# vcpkg integration:
# Prefer discovery from the CMAKE_TOOLCHAIN_FILE provided by the build environment.
# Do not hard-code a machine-specific vcpkg root here.
# (Visual Studio CMake integration and vcpkg toolchain will populate CMAKE_PREFIX_PATH automatically.)
if(NOT CMAKE_PREFIX_PATH)
    set(CMAKE_PREFIX_PATH "C:/vcpkg/installed/x64-windows")
endif()

set(Qt6_DIR "C:/Qt/6.9.3/msvc2022_64/lib/cmake/Qt6" CACHE PATH "Qt6 CMake config directory")
# Find Qt6
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Svg Xml SvgWidgets Concurrent OpenGL OpenGLWidgets)
set(_qt_targets Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Svg Qt6::Xml Qt6::SvgWidgets Qt6::Concurrent Qt6::OpenGL Qt6::OpenGLWidgets)


# ---------------------------
# VERSION CONFIGURATION
# ---------------------------
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Version.cmake)
message(STATUS "${MARCSLM_PRODUCT_NAME} Version: ${MARCSLM_VERSION_FULL}")
message(STATUS "Product: ${MARCSLM_PRODUCT_NAME}")
message(STATUS "Company: ${MARCSLM_COMPANY_NAME}")

# ---------------------------
# RTC5 LIBRARY CONFIGURATION
# ---------------------------
set(RTC5_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/RTC5 Files")
set(RTC5_LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/RTC5 Files")

# Detect architecture for correct library
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    # 64-bit build
    set(RTC5_LIBRARY "${RTC5_LIB_DIR}/RTC5DLLx64.lib")
    message(STATUS "Using 64-bit RTC5 library: ${RTC5_LIBRARY}")
else()
    # 32-bit build (not supported by this project)
    set(RTC5_LIBRARY "${RTC5_LIB_DIR}/RTC5DLL.lib")
    message(STATUS "Using 32-bit RTC5 library: ${RTC5_LIBRARY}")
endif()

# Verify library exists
if(NOT EXISTS "${RTC5_LIBRARY}")
    message(FATAL_ERROR "RTC5 library not found at: ${RTC5_LIBRARY}")
endif()

# ---------------------------
# SOURCE FILES
# ---------------------------
# OPC DA library removed - migrated to OPC UA

include_directories(${CMAKE_CURRENT_SOURCE_DIR})
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/opcserver)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/scanner)

# Add controllers directory to include path
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/controllers)

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/ui)
include_directories(${RTC5_INCLUDE_DIR})

if(CMAKE_BUILD_TYPE)
    string(TOLOWER ${CMAKE_BUILD_TYPE} BUILD_TYPE_LOWER)
else()
    set(BUILD_TYPE_LOWER "release")
endif()
set(INSTALL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/install")
# ---------------------------
# BUILD MARCCONTROL DLL (All-in-One)
# ---------------------------
add_library(MarcControl SHARED
    # DLL Entry Point
    launcher/MarcControlEntry.cpp
    launcher/MarcControl.h
    
    # Core UI
    launcher/mainwindow.cpp
    launcher/mainwindow.h
    launcher/ProjectManager.cpp
    launcher/ProjectManager.h
    launcher/RibbonBar.cpp
    launcher/RibbonBar.h
    launcher/RibbonIcons.cpp
    launcher/RibbonIcons.h
    launcher/SimViewport3D.cpp
    launcher/SimViewport3D.h
    launcher/SimTelemetryHud.cpp
    launcher/SimTelemetryHud.h
    launcher/ThermalLegendWidget.cpp
    launcher/ThermalLegendWidget.h
    
    # Controllers
    controllers/opccontroller.cpp
    controllers/opccontroller.h
    controllers/scannercontroller.cpp
    controllers/scannercontroller.h
    controllers/processcontroller.cpp
    controllers/processcontroller.h
    controllers/scanstreamingmanager.cpp
    controllers/scanstreamingmanager.h
    controllers/slm_worker_manager.cpp
    controllers/slm_worker_manager.h
    controllers/simulationmanager.cpp
    controllers/simulationmanager.h
    controllers/simlayercompiler.cpp
    controllers/simlayercompiler.h
    controllers/simplaybackcontroller.cpp
    controllers/simplaybackcontroller.h
    controllers/structuredlogbuffer.cpp
    controllers/structuredlogbuffer.h
    
    # I/O
    io/readSlices.cpp
    io/readSlices.h
    io/writeSVG.cpp
    io/writeSVG.h
    io/file2RTC.cpp
    io/file2RTC.h
    io/streamingmarcreader.cpp
    io/streamingmarcreader.h
    io/buildstyle.cpp
    io/buildstyle.h
    io/rtccommandblock.cpp
    io/rtccommandblock.h
    io/MarcFormatV2.cpp
    io/MarcFormatV2.hpp
    io/marcformatdispatch.cpp
    io/marcformatdispatch.h
    io/marcv2jobvalidator.cpp
    io/marcv2jobvalidator.h
    io/marcv2svg.cpp
    io/marcv2svg.h
    io/thermalsegmentpalette.h
    
    # OPC UA Library (merged into DLL) - replaces OPC DA
    opcserver/opcserverua.cpp
    opcserver/opcserverua.h
    
    # Scanner Library (merged into DLL)
    scanner/Scanner.cpp
    scanner/Scanner.h
    ${RTC5_INCLUDE_DIR}/RTC5expl.c
)

# Define export macro for DLL
target_compile_definitions(MarcControl PRIVATE 
    MARCCONTROL_EXPORTS
    QT_NO_CONCEPTS
    _MBCS
)

# Set DLL properties
set_target_properties(MarcControl PROPERTIES
    OUTPUT_NAME "MarcControl"
    PREFIX ""
    SUFFIX ".dll"
    RUNTIME_OUTPUT_DIRECTORY "${INSTALL_DIR}"
)

# Enable Qt MOC for DLL
set_target_properties(MarcControl PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
)

# Find and link nlohmann_json
find_package(nlohmann_json CONFIG REQUIRED)

# Find open62541 (OPC UA library)
# Prefer discovery from the parent toolchain (e.g., vcpkg toolchain).
find_package(open62541 CONFIG QUIET)
if(open62541_FOUND)
    message(STATUS "Found open62541")
else()
    message(WARNING "open62541 package not found; MarcControl will be built without embedded OPC UA server support.")
endif()

# Link all dependencies to DLL
target_link_libraries(MarcControl PRIVATE
    ${_qt_targets}
    ${RTC5_LIBRARY}
    nlohmann_json::nlohmann_json
)

if(open62541_FOUND)
    target_link_libraries(MarcControl PRIVATE open62541::open62541)
    target_compile_definitions(MarcControl PRIVATE MARCSLM_HAS_OPEN62541=1)
else()
    target_compile_definitions(MarcControl PRIVATE MARCSLM_HAS_OPEN62541=0)
endif()

target_include_directories(MarcControl PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/opcserver
    ${CMAKE_CURRENT_SOURCE_DIR}/scanner
    ${CMAKE_CURRENT_SOURCE_DIR}/controllers
    ${CMAKE_CURRENT_SOURCE_DIR}/io
    ${CMAKE_CURRENT_SOURCE_DIR}/launcher
    ${RTC5_INCLUDE_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}
)

# MSVC-specific linker flags
if(MSVC)
    target_link_options(MarcControl PRIVATE 
        /ignore:4006
        /ignore:4217
    )
endif()

# ---------------------------
# BUILD MINIMAL LAUNCHER
# ---------------------------
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_executable(MarcSLM_Launcher launcher/main.cpp)
else()
    add_executable(MarcSLM_Launcher WIN32 launcher/main.cpp)
endif()

target_link_libraries(MarcSLM_Launcher PRIVATE
    ${_qt_targets}
)

target_include_directories(MarcSLM_Launcher PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

set_target_properties(MarcSLM_Launcher PROPERTIES
    OUTPUT_NAME "MarcSLM_Launcher"
    RUNTIME_OUTPUT_DIRECTORY "${INSTALL_DIR}"
)

# ---------------------------
# POST-BUILD: COPY RTC5 DLL
# ---------------------------
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(RTC5_DLL "${RTC5_LIB_DIR}/RTC5DLLx64.dll")
else()
    set(RTC5_DLL "${RTC5_LIB_DIR}/RTC5DLL.dll")
endif()

# ---------------------------
# BUILD STANDALONE RTC5 DEMO3 CONSOLE EXECUTABLE (Demo3.exe)
# ---------------------------
add_executable(Demo3
    scanner/Demo3.cpp
    ${RTC5_INCLUDE_DIR}/RTC5expl.c
)

set_target_properties(Demo3 PROPERTIES
    OUTPUT_NAME "Demo3"
    RUNTIME_OUTPUT_DIRECTORY "${INSTALL_DIR}"
    AUTOMOC OFF
    AUTOUIC OFF
    AUTORCC OFF
)

target_include_directories(Demo3 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/scanner
    ${RTC5_INCLUDE_DIR}
)

target_link_libraries(Demo3 PRIVATE
    ${RTC5_LIBRARY}
)

if(MSVC)
    # Demo3.cpp uses legacy 'void __cdecl main(void*, void*)' and POSIX kbhit()/getch()
    target_compile_options(Demo3 PRIVATE /permissive)
    target_compile_definitions(Demo3 PRIVATE _CRT_NONSTDC_NO_DEPRECATE _CRT_SECURE_NO_WARNINGS)
endif()

add_custom_command(TARGET Demo3 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${RTC5_DLL}" "${INSTALL_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${RTC5_LIB_DIR}/RTC5Dat.dat" "${INSTALL_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${RTC5_LIB_DIR}/RTC5Out.out" "${INSTALL_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${RTC5_LIB_DIR}/RTC5RBF.rbf" "${INSTALL_DIR}"
    COMMENT "Copying RTC5 runtime files alongside Demo3.exe in install directory"
)

add_custom_command(TARGET MarcControl POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${RTC5_DLL}"
        "${INSTALL_DIR}"
    COMMENT "Copying RTC5 DLL to install directory"
)

add_custom_command(TARGET MarcControl POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${RTC5_LIB_DIR}/RTC5Dat.dat"
        "${INSTALL_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${RTC5_LIB_DIR}/RTC5Out.out"
        "${INSTALL_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${RTC5_LIB_DIR}/RTC5RBF.rbf"
        "${INSTALL_DIR}"
    COMMENT "Copying RTC5 firmware and data files (RTC5Dat.dat, RTC5Out.out, RTC5RBF.rbf) to install directory"
)

# ---------------------------
# POST-BUILD: DEPLOY QT6 RUNTIME & PLUGINS
# ---------------------------
# Automatically deploy Qt6 DLLs and plugins (e.g., platforms/qwindows.dll)
# alongside the built executables/DLLs using Qt6's windeployqt without hard-coded paths.
if(WIN32)
    set(_qt6_windeployqt "")
    if(TARGET Qt6::windeployqt)
        set(_qt6_windeployqt "$<TARGET_FILE:Qt6::windeployqt>")
    else()
        get_target_property(_qt6_qmake_exe Qt6::qmake IMPORTED_LOCATION)
        if(_qt6_qmake_exe)
            get_filename_component(_qt6_bin_dir "${_qt6_qmake_exe}" DIRECTORY)
            find_program(_qt6_windeployqt_bin NAMES windeployqt windeployqt6 HINTS "${_qt6_bin_dir}" NO_DEFAULT_PATH)
            if(_qt6_windeployqt_bin)
                set(_qt6_windeployqt "${_qt6_windeployqt_bin}")
            endif()
        endif()
    endif()

    if(_qt6_windeployqt)
        add_custom_command(TARGET MarcControl POST_BUILD
            COMMAND "${_qt6_windeployqt}"
                --force
                $<$<CONFIG:Debug>:--debug>
                $<$<NOT:$<CONFIG:Debug>>:--release>
                --no-translations
                --no-compiler-runtime
                --dir "$<TARGET_FILE_DIR:MarcControl>"
                "$<TARGET_FILE:MarcControl>"
            COMMENT "Deploying Qt6 runtime DLLs and plugins to $<TARGET_FILE_DIR:MarcControl>"
        )
    else()
        message(WARNING "Qt6 windeployqt not found; Qt6 runtime DLLs and plugins will not be auto-deployed.")
    endif()
endif()

# Copy open62541 OPC UA library (only if found)
if(open62541_FOUND)
    add_custom_command(TARGET MarcControl POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:open62541::open62541>"
            "${INSTALL_DIR}"
        COMMENT "Copying open62541 OPC UA library"
    )
endif()

# Qt6 runtime deployment is handled by the windeployqt post-build step above.

# ---------------------------
# OPTIONAL: OPC UA Simulator
# ---------------------------
add_subdirectory(OPCUASimulator)

message(STATUS "OPCUASimulator added to build")
message(STATUS "To build the simulator, use OPCUASimulator/CMakeLists.txt")

# ---------------------------
# OPTIONAL: OPC UA Production Server
# ---------------------------
add_subdirectory(OPCUAServer)

message(STATUS "OPCUAServer (Production) added to build")
message(STATUS "Features: Fail-safe controller, RAII memory management, Industrial SLM control")