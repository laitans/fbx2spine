cmake_minimum_required(VERSION 3.16)
project(FBX2Spine VERSION 3.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(BUILD_CLI "Build CLI executable" ON)
option(BUILD_GUI "Build GUI executable" ON)
option(BUILD_TESTS "Build test executable" OFF)

# FBX SDK is proprietary (Autodesk) and is NOT bundled. It is located in this order:
#   1. -DFBX_SDK_ROOT=<path>  (cached)
#   2. <source>/libs/fbx-sdk  (see libs/README.md)
#   3. auto-detected under the default Autodesk install location
set(FBX_SDK_ROOT "" CACHE PATH "FBX SDK root directory")
if(NOT EXISTS "${FBX_SDK_ROOT}/include/fbxsdk")
    if(EXISTS "${CMAKE_SOURCE_DIR}/libs/fbx-sdk/include/fbxsdk")
        set(FBX_SDK_ROOT "${CMAKE_SOURCE_DIR}/libs/fbx-sdk" CACHE PATH "FBX SDK root directory" FORCE)
    else()
        file(GLOB _fbx_sdk_candidates
            "$ENV{ProgramFiles}/Autodesk/FBX/FBX SDK/*"
            "$ENV{ProgramFiles\(x86\)}/Autodesk/FBX/FBX SDK/*"
            "C:/Program Files/Autodesk/FBX/FBX SDK/*")
        list(FILTER _fbx_sdk_candidates EXCLUDE REGEX "/(2025|2026)")
        list(SORT _fbx_sdk_candidates)
        if(_fbx_sdk_candidates)
            list(POP_BACK _fbx_sdk_candidates _fbx_sdk_latest)
            if(EXISTS "${_fbx_sdk_latest}/include/fbxsdk")
                set(FBX_SDK_ROOT "${_fbx_sdk_latest}" CACHE PATH "FBX SDK root directory" FORCE)
                message(STATUS "FBX SDK auto-detected: ${FBX_SDK_ROOT}")
            endif()
        endif()
    endif()
endif()
if(NOT EXISTS "${FBX_SDK_ROOT}/include/fbxsdk")
    message(FATAL_ERROR
        "FBX SDK not found. Download it from Autodesk and pass the install dir, e.g.\n"
        "  cmake -DFBX_SDK_ROOT=\"C:/Program Files/Autodesk/FBX/FBX SDK/2020.3.9\" ...\n"
        "or extract it to ${CMAKE_SOURCE_DIR}/libs/fbx-sdk. See libs/README.md.")
endif()

# Vendored third-party libraries (glfw / imgui / stb / glad live in libs/).
set(GLFW_ROOT "${CMAKE_SOURCE_DIR}/libs/glfw" CACHE PATH "GLFW root directory")
set(IMGUI_ROOT "${CMAKE_SOURCE_DIR}/libs/imgui" CACHE PATH "ImGui root directory")
set(STB_ROOT "${CMAKE_SOURCE_DIR}/libs/stb" CACHE PATH "stb root directory")
set(GLAD_ROOT "${CMAKE_SOURCE_DIR}/libs/glad" CACHE PATH "GLAD root directory")

include_directories(
    ${CMAKE_SOURCE_DIR}/include
    ${FBX_SDK_ROOT}/include
    ${GLFW_ROOT}/include
    ${IMGUI_ROOT}
    ${IMGUI_ROOT}/backends
    ${STB_ROOT}
    ${GLAD_ROOT}/include
)

if(NOT WIN32)
    message(FATAL_ERROR "FBX2Spine currently only supports Windows (MSVC + FBX SDK).")
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(FBX_LIB_DIR "${FBX_SDK_ROOT}/lib/x64")
else()
    set(FBX_LIB_DIR "${FBX_SDK_ROOT}/lib/x86")
endif()

link_directories(
    ${FBX_LIB_DIR}/release
    ${GLFW_ROOT}/lib
)

# The executables dynamically link the FBX SDK, so libfbxsdk.dll must sit next
# to the exe. Copy it next to every built target, and bundle it in the local
# install / CPack package so the result is runnable out of the box.
set(FBX_SDK_DLL "${FBX_LIB_DIR}/release/libfbxsdk.dll")
set(FBX2SPINE_DLL_INSTALLED OFF)
function(fbx2spine_copy_runtime_dll target)
    if(EXISTS "${FBX_SDK_DLL}")
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FBX_SDK_DLL}" "$<TARGET_FILE_DIR:${target}>"
            VERBATIM)
        if(NOT FBX2SPINE_DLL_INSTALLED)
            install(FILES "${FBX_SDK_DLL}" DESTINATION bin)
            set(FBX2SPINE_DLL_INSTALLED ON PARENT_SCOPE)
        endif()
    endif()
endfunction()

set(COMMON_SOURCES
    src/Utils/MathUtils.cpp
    src/Utils/Logger.cpp
    src/Utils/ErrorCode.cpp
    src/Core/AnimationData.cpp
    src/Core/FBXLoader.cpp
    src/Core/Projector.cpp
    src/Core/Retargeter.cpp
    src/Core/KeyframeSimplifier.cpp
    src/Core/SpineExporter.cpp
    src/Core/ImageExporter.cpp
    src/Core/SpineAtlasExporter.cpp
    src/Core/ConversionPipeline.cpp
)

if(BUILD_CLI)
    add_executable(FBX2Spine_CLI
        src/App/main.cpp
        ${COMMON_SOURCES}
    )
    if(WIN32)
        set_target_properties(FBX2Spine_CLI PROPERTIES
            LINK_FLAGS "/ENTRY:wmainCRTStartup"
        )
        target_link_libraries(FBX2Spine_CLI
            libfbxsdk-md
            libxml2-md
            zlib-md
            glfw3
            opengl32
            gdi32
            user32
            kernel32
            advapi32
        )
    endif()
    fbx2spine_copy_runtime_dll(FBX2Spine_CLI)
endif()

if(BUILD_GUI)
    set(IMGUI_SOURCES
        ${IMGUI_ROOT}/imgui.cpp
        ${IMGUI_ROOT}/imgui_draw.cpp
        ${IMGUI_ROOT}/imgui_tables.cpp
        ${IMGUI_ROOT}/imgui_widgets.cpp
        ${IMGUI_ROOT}/imgui_demo.cpp
        ${IMGUI_ROOT}/backends/imgui_impl_glfw.cpp
        ${IMGUI_ROOT}/backends/imgui_impl_opengl3.cpp
    )

    add_executable(FBX2Spine_GUI
        src/App/GUI.cpp
        src/App/PreviewRenderer.cpp
        ${GLAD_ROOT}/src/glad.c
        ${COMMON_SOURCES}
        ${IMGUI_SOURCES}
    )
    if(WIN32)
        target_link_libraries(FBX2Spine_GUI
            libfbxsdk-md
            libxml2-md
            zlib-md
            glfw3
            opengl32
            gdi32
            user32
            kernel32
            advapi32
            shell32
            comdlg32
            ole32
        )
    endif()
    fbx2spine_copy_runtime_dll(FBX2Spine_GUI)
endif()

if(BUILD_TESTS)
    enable_testing()
    find_package(GTest)

    if(GTest_FOUND)
        set(CORE_TEST_SOURCES
            src/Utils/MathUtils.cpp
            src/Utils/ErrorCode.cpp
            src/Core/AnimationData.cpp
            src/Core/KeyframeSimplifier.cpp
            src/Core/SpineExporter.cpp
        )
        add_executable(FBX2Spine_Tests
            tests/test_main.cpp
            tests/test_MathUtils.cpp
            tests/test_KeyframeSimplifier.cpp
            tests/test_ErrorCode.cpp
            tests/test_SpineExporter.cpp
            ${CORE_TEST_SOURCES}
        )
        target_link_libraries(FBX2Spine_Tests GTest::GTest GTest::Main)
        add_test(NAME FBX2Spine_Tests COMMAND FBX2Spine_Tests)
        target_include_directories(FBX2Spine_Tests PRIVATE
            ${CMAKE_SOURCE_DIR}/include
        )
    else()
        message(STATUS "GTest not found, tests will not be built")
    endif()
endif()

set(INSTALL_TARGETS "")
if(BUILD_CLI)
    list(APPEND INSTALL_TARGETS FBX2Spine_CLI)
endif()
if(BUILD_GUI)
    list(APPEND INSTALL_TARGETS FBX2Spine_GUI)
endif()
if(INSTALL_TARGETS)
    install(TARGETS ${INSTALL_TARGETS}
        RUNTIME DESTINATION bin
    )
endif()

set(CPACK_GENERATOR ZIP)
set(CPACK_PACKAGE_NAME "FBX2Spine")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_CONTACT "FBX2Spine Developer")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "FBX to Spine JSON converter tool")
include(CPack)
