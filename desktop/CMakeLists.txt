# The desktop build: every plugin in plugins.txt as a VST3 bundle (docs/VST3.md).
#
#   cmake -S desktop -B build-vst3 -DCMAKE_BUILD_TYPE=Release && cmake --build build-vst3 -j
#   (tools/build_vst3.py does this, signs the bundles and can install them)
#
# Windows (x64): clang-cl, as the DSP uses Clang's vector extensions (__builtin_shufflevector)
# that MSVC's cl does not have. From a Visual Studio x64 developer prompt:
#   cmake -S desktop -B build-vst3 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
#
# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.25.0)

set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
# Windows: the C runtime linked in, so the bundles need no Visual C++ redistributable
option(SMTG_USE_STATIC_CRT "" ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES "" OFF)
option(SMTG_ENABLE_VST3_HOSTING_EXAMPLES "" ON)     # the validator and the editor host
option(SMTG_CREATE_PLUGIN_LINK "" OFF)              # never touch ~/Library from a build
option(SMTG_ENABLE_AUV2_BUILDS "" OFF)
option(PEACOCK_EDITOR "Build the VSTGUI editor (off: the host's own parameter list)" ON)

set(PEACOCK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(vst3sdk_SOURCE_DIR "${PEACOCK_ROOT}/vendor/vst3sdk")
set(MPC_SDK_FRAMEWORK "${PEACOCK_ROOT}/vendor/mpc-plugin-builder-sdk/framework")
if(NOT EXISTS "${vst3sdk_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "No VST3 SDK in vendor/vst3sdk: run tools/bootstrap.sh")
endif()

if(CMAKE_HOST_APPLE)
    set(PEACOCK_LANGUAGES C CXX OBJC OBJCXX)
else()
    set(PEACOCK_LANGUAGES C CXX)
endif()
project(PeacockDesktop VERSION 1.0.0 LANGUAGES ${PEACOCK_LANGUAGES})
if(WIN32 AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "Windows: build with clang-cl (-DCMAKE_CXX_COMPILER=clang-cl); MSVC's cl lacks the vector extensions the DSP uses")
endif()

# What every Peacock target compiles with on Windows: M_PI from <cmath>, no min/max macros from
# <windows.h>, and the plain floating point the macOS and MPC builds use (the SDK sets /fp:fast).
function(peacock_windows_options target)
    if(WIN32)
        target_compile_definitions(${target} PRIVATE _USE_MATH_DEFINES NOMINMAX)
        target_compile_options(${target} PRIVATE /fp:precise)
    endif()
endfunction()

set(SMTG_VSTGUI_ROOT "${vst3sdk_SOURCE_DIR}")
add_subdirectory(${vst3sdk_SOURCE_DIR} ${PROJECT_BINARY_DIR}/vst3sdk)
smtg_enable_vst3_sdk()

set(ADAPTER_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/vst3/core.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vst3/adapter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vst3/entry.cpp
    ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/vstsinglecomponenteffect.cpp
)
if(PEACOCK_EDITOR)
    file(GLOB EDITOR_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/editor/*.cpp)
else()
    set(EDITOR_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/vst3/no_editor.cpp)
endif()

# One bundle per line of plugins.txt: the line names the folder, plugin.json the bundle
# (the target and bundle id keep the folder name).
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/plugins.txt" PLUGIN_LINES REGEX "^[A-Za-z]")
set(PEACOCK_TARGETS "")
foreach(line ${PLUGIN_LINES})
    # <Folder>, the sub-categories up to hide= or the end (a category may hold a space:
    # "Fx|Pitch Shift"), then the hide= list
    string(STRIP "${line}" line)
    string(REGEX MATCH "^([^ \t]+)[ \t]+(.+)$" fields "${line}")
    set(name "${CMAKE_MATCH_1}")
    set(subcats "${CMAKE_MATCH_2}")
    set(hidden "")
    if(subcats MATCHES "^(.*[^ \t])[ \t]+hide=([^ \t]+)$")
        set(subcats "${CMAKE_MATCH_1}")
        set(hidden "${CMAKE_MATCH_2}")
    endif()

    set(dir "${PEACOCK_ROOT}/plugins/${name}")
    file(READ "${dir}/plugin.json" json)
    string(JSON pname GET "${json}" name)
    string(JSON uid GET "${json}" uid)
    string(JSON version GET "${json}" version)
    string(JSON vendor GET "${json}" manufacturer)
    file(GLOB plugin_sources CONFIGURE_DEPENDS "${dir}/src/*.cpp")

    set(target "peacock_${name}")
    smtg_add_vst3plugin(${target} PACKAGE_NAME "${pname}" SOURCES_LIST ${plugin_sources} ${ADAPTER_SOURCES} ${EDITOR_SOURCES})
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_include_directories(${target} PRIVATE "${MPC_SDK_FRAMEWORK}" "${dir}/src" "${CMAKE_CURRENT_SOURCE_DIR}/vst3"
                                                 "${CMAKE_CURRENT_SOURCE_DIR}/editor")
    target_compile_definitions(${target} PRIVATE
        PEACOCK_NAME="${pname}"
        PEACOCK_VENDOR="${vendor}"
        PEACOCK_UID="${uid}"
        PEACOCK_VERSION="${version}"
        PEACOCK_SUBCATEGORIES="${subcats}"
        PEACOCK_HIDDEN="${hidden}"
        # the plugin's MPC entry point becomes an internal factory of the bundle
        VSTPluginMain=peacock_mpc_entry
        main_macho=peacock_mpc_entry_macho)
    target_link_libraries(${target} PRIVATE sdk)
    peacock_windows_options(${target})
    if(PEACOCK_EDITOR)
        target_link_libraries(${target} PRIVATE vstgui_support)
        target_compile_definitions(${target} PRIVATE PEACOCK_EDITOR=1)
        target_include_directories(${target} PRIVATE "${vst3sdk_SOURCE_DIR}/vstgui4/vstgui/thirdparty/rapidjson/include")
    endif()

    # Content/ (Plume's sources) goes where mpc::contentPath looks: in a macOS bundle
    # Contents/Resources/Content, elsewhere a Content folder next to the binary
    # (Contents/x86_64-win/Content), as in the SDK's own native builds.
    if(EXISTS "${dir}/Content")
        if(SMTG_MAC)
            file(GLOB_RECURSE content_files RELATIVE "${dir}/Content" CONFIGURE_DEPENDS "${dir}/Content/*")
            foreach(f ${content_files})
                get_filename_component(sub "${f}" DIRECTORY)
                smtg_target_add_plugin_resources(${target} RESOURCES "${dir}/Content/${f}" OUTPUT_SUBDIRECTORY "Content/${sub}")
            endforeach()
        else()
            add_custom_command(TARGET ${target} PRE_LINK
                COMMAND ${CMAKE_COMMAND} -E copy_directory "${dir}/Content" "$<TARGET_FILE_DIR:${target}>/Content")
        endif()
    endif()
    # The generated editor layout and art (ui/peacock_desktop.py), when there is one.
    set(gen "${PEACOCK_ROOT}/build-desktop-ui/${name}")
    if(PEACOCK_EDITOR AND EXISTS "${gen}/layout.json")
        file(GLOB ui_files CONFIGURE_DEPENDS "${gen}/*")
        smtg_target_add_plugin_resources(${target} RESOURCES ${ui_files} OUTPUT_SUBDIRECTORY "UI")
        # VSTGUI registers the fonts in Resources/Fonts when the editor first draws text. Outside
        # macOS the SDK copies a resource with a custom command whose main dependency is the file,
        # and a file can be that for one command only: every plugin but one would go without the
        # fonts they share. There they are copied as a folder instead.
        if(SMTG_MAC)
            file(GLOB font_files CONFIGURE_DEPENDS "${PEACOCK_ROOT}/build-desktop-ui/Fonts/*.ttf")
            smtg_target_add_plugin_resources(${target} RESOURCES ${font_files} OUTPUT_SUBDIRECTORY "Fonts")
        else()
            add_custom_command(TARGET ${target} PRE_LINK
                COMMAND ${CMAKE_COMMAND} -E copy_directory "${PEACOCK_ROOT}/build-desktop-ui/Fonts"
                        "$<TARGET_FILE_DIR:${target}>/../Resources/Fonts")
        endif()
    endif()

    if(SMTG_MAC)
        string(TOLOWER "${name}" lname)
        smtg_target_set_bundle(${target} BUNDLE_IDENTIFIER "audio.peacock.${lname}" COMPANY_NAME "${vendor}")
        # smtg_target_set_bundle fills the Info.plist for Xcode only; this does it for every generator
        set_target_properties(${target} PROPERTIES
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in"
            MACOSX_BUNDLE_GUI_IDENTIFIER "audio.peacock.${lname}"
            MACOSX_BUNDLE_BUNDLE_NAME "${pname}"
            MACOSX_BUNDLE_BUNDLE_VERSION "${version}"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${version}"
            MACOSX_BUNDLE_COPYRIGHT "${vendor}")
    endif()
    list(APPEND PEACOCK_TARGETS ${target})
endforeach()

add_custom_target(peacock_all DEPENDS ${PEACOCK_TARGETS})

# The offline VST3 host the checks use (desktop/tests/parity.py).
add_executable(render3 tests/render3.cpp ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module.cpp
                       ${vst3sdk_SOURCE_DIR}/public.sdk/source/common/memorystream.cpp)
if(SMTG_MAC)
    target_sources(render3 PRIVATE ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module_mac.mm)
    set_source_files_properties(${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module_mac.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
elseif(WIN32)
    target_sources(render3 PRIVATE ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module_win32.cpp)
endif()
target_compile_features(render3 PRIVATE cxx_std_17)
peacock_windows_options(render3)
target_link_libraries(render3 PRIVATE sdk_hosting)
if(SMTG_MAC)
    target_link_libraries(render3 PRIVATE "-framework CoreFoundation" "-framework Foundation")
endif()

# The editor drawn offscreen, every page to a PNG (macOS): desktop/tests/shot3.mm.
if(SMTG_MAC AND PEACOCK_EDITOR)
    add_executable(shot3 tests/shot3.mm ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module.cpp
                         ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module_mac.mm)
    set_source_files_properties(tests/shot3.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_compile_features(shot3 PRIVATE cxx_std_17)
    target_link_libraries(shot3 PRIVATE sdk_hosting "-framework Cocoa")
endif()
