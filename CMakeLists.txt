cmake_minimum_required(VERSION 3.24)

project(ResolumeSlides
    VERSION 1.2.0
    DESCRIPTION "Cross-platform PPTX, PDF & Image Slide Presenter FFGL 2.1 Plugin for Resolume"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(APPLE)
    if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
        set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS deployment version")
    endif()
    # Keep symbols visible for FFGL plugMain export on macOS
    set(CMAKE_CXX_VISIBILITY_PRESET default)
endif()

include(FetchContent)

# 1. Official Resolume FFGL 2.x SDK
set(FFGL_BUILD_EXAMPLE_PLUGINS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    ffgl
    GIT_REPOSITORY https://github.com/resolume/ffgl.git
    GIT_TAG        master
    GIT_SHALLOW    TRUE
)

# 2. cpp-httplib (header-only cross-platform HTTP server)
set(HTTPLIB_COMPILE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_INSTALL OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_OPENSSL_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_ZLIB_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_BROTLI_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG        v0.18.3
    GIT_SHALLOW    TRUE
)

# 3. nlohmann/json (header-only JSON library)
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
)

# 4. stb (header-only stb_image.h)
FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        master
    GIT_SHALLOW    TRUE
)

FetchContent_MakeAvailable(ffgl httplib nlohmann_json stb)

# Ensure static GLEW macro is applied when building static GLEW on Windows
if(WIN32 AND GLEW_USE_STATIC_LIBS)
    target_compile_definitions(ffgl-sdk PUBLIC GLEW_STATIC)
elseif(APPLE)
    target_compile_definitions(ffgl-sdk PRIVATE GL_SILENCE_DEPRECATION)
endif()

# Embed web/index.html (+ optional offline PDF.js in web/vendor/) into C++ header
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(EMBEDDED_WEB_HEADER "${GENERATED_DIR}/EmbeddedWebAssets.h")
set(EMBEDDED_WEB_SOURCE "${GENERATED_DIR}/EmbeddedWebAssets.cpp")

file(MAKE_DIRECTORY "${GENERATED_DIR}")

# Generate immediately at configure time so all IDE/build graphs have the files ready
execute_process(
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/embed_web.py"
            --web-dir "${CMAKE_CURRENT_SOURCE_DIR}/web"
            --out-header "${EMBEDDED_WEB_HEADER}"
            --out-source "${EMBEDDED_WEB_SOURCE}"
    RESULT_VARIABLE EMBED_RES
)
if(NOT EMBED_RES EQUAL 0)
    message(FATAL_ERROR "Failed to generate EmbeddedWebAssets.h / EmbeddedWebAssets.cpp")
endif()

add_custom_command(
    OUTPUT "${EMBEDDED_WEB_HEADER}" "${EMBEDDED_WEB_SOURCE}"
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/embed_web.py"
            --web-dir "${CMAKE_CURRENT_SOURCE_DIR}/web"
            --out-header "${EMBEDDED_WEB_HEADER}"
            --out-source "${EMBEDDED_WEB_SOURCE}"
    DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/embed_web.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/web/index.html"
        "${CMAKE_CURRENT_SOURCE_DIR}/web/celular.html"
    COMMENT "Embedding web control panel assets into EmbeddedWebAssets"
    VERBATIM
)

set(PLUGIN_SOURCES
    src/SlideDeck.h
    src/SlideDeck.cpp
    src/PlatformUtils.h
    src/PlatformUtils.cpp
    src/PptxConverter.h
    src/PptxConverter.cpp
    src/GlobalClicker.h
    src/GlobalClicker.cpp
    src/HttpServer.h
    src/HttpServer.cpp
    src/ResolumeSlidesPlugin.h
    src/ResolumeSlidesPlugin.cpp
    "${EMBEDDED_WEB_HEADER}"
    "${EMBEDDED_WEB_SOURCE}"
)

if(APPLE)
    add_library(ResolumeSlides MODULE ${PLUGIN_SOURCES})
    set_target_properties(ResolumeSlides PROPERTIES
        BUNDLE TRUE
        BUNDLE_EXTENSION "bundle"
        PREFIX ""
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Info.plist.in"
    )
elseif(WIN32)
    add_library(ResolumeSlides SHARED ${PLUGIN_SOURCES} cmake/exports.def)
    set_target_properties(ResolumeSlides PROPERTIES
        PREFIX ""
        OUTPUT_NAME "ResolumeSlides"
    )
else()
    add_library(ResolumeSlides SHARED ${PLUGIN_SOURCES})
    set_target_properties(ResolumeSlides PROPERTIES PREFIX "")
endif()

target_include_directories(ResolumeSlides PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${GENERATED_DIR}"
    "${stb_SOURCE_DIR}"
)

# Link ffgl::sdk with WHOLE_ARCHIVE so plugMain and SetLogCallback are never stripped
target_link_libraries(ResolumeSlides PRIVATE
    "$<LINK_LIBRARY:WHOLE_ARCHIVE,ffgl::sdk>"
    httplib::httplib
    nlohmann_json::nlohmann_json
)

if(WIN32)
    find_package(GLEW REQUIRED)
    target_link_libraries(ResolumeSlides PRIVATE
        GLEW::GLEW
        opengl32
        ws2_32
        iphlpapi
        shell32
        user32
    )
    target_compile_definitions(ResolumeSlides PRIVATE
        _WIN32_WINNT=0x0A00
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
    )
    if(GLEW_USE_STATIC_LIBS)
        target_compile_definitions(ResolumeSlides PRIVATE GLEW_STATIC)
    endif()
    if(MSVC)
        target_compile_options(ResolumeSlides PRIVATE /utf-8 /bigobj /EHsc)
    endif()
elseif(APPLE)
    find_library(OPENGL_FRAMEWORK OpenGL REQUIRED)
    find_library(COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
    find_library(APPLICATIONSERVICES_FRAMEWORK ApplicationServices REQUIRED)
    target_link_libraries(ResolumeSlides PRIVATE
        "${OPENGL_FRAMEWORK}"
        "${COREFOUNDATION_FRAMEWORK}"
        "${APPLICATIONSERVICES_FRAMEWORK}"
    )
    target_compile_definitions(ResolumeSlides PRIVATE GL_SILENCE_DEPRECATION)
    # Explicitly ensure FFGL entry points remain exported in the Mach-O bundle
    target_link_options(ResolumeSlides PRIVATE
        "-Wl,-exported_symbol,_plugMain"
        "-Wl,-exported_symbol,_SetLogCallback"
    )
else()
    find_package(OpenGL REQUIRED)
    find_package(GLEW REQUIRED)
    find_package(Threads REQUIRED)
    target_link_libraries(ResolumeSlides PRIVATE
        OpenGL::GL
        GLEW::GLEW
        Threads::Threads
    )
endif()
