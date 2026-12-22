cmake_minimum_required(VERSION 3.16)
project(pad_hub CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# SDL2.dll is loaded at runtime, so no SDL headers or libs are needed to build.
# Build Win32 to share the 32-bit SDL2.dll the GoldenEye: Source mod ships,
# or x64 with a 64-bit SDL2.dll; set PADHUB_SDL2_DLL to the one to copy.
set(PADHUB_SDL2_DLL "C:/Program Files (x86)/Steam/steamapps/sourcemods/gesource/bin/SDL2.dll" CACHE FILEPATH "SDL2.dll copied next to the exe")

add_executable(pad-hub WIN32
	src/main.cpp src/hub.cpp src/json.cpp src/sdl_dyn.cpp src/log.cpp src/padpower.cpp src/library.cpp src/update.cpp src/catalog.cpp
	src/hub.h src/json.h src/sdl_dyn.h src/log.h src/padpower.h src/library.h src/update.h src/version.h src/catalog.h)
target_compile_definitions(pad-hub PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
# Release builds pass the version from the git tag (see .github/workflows/release.yml)
set(PADHUB_VERSION "" CACHE STRING "Version shown in Settings and compared with GitHub releases")
if(PADHUB_VERSION)
	target_compile_definitions(pad-hub PRIVATE PADHUB_VERSION="${PADHUB_VERSION}")
endif()
target_compile_options(pad-hub PRIVATE /W3 /utf-8)

add_custom_command(TARGET pad-hub POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/assets $<TARGET_FILE_DIR:pad-hub>/assets
	COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PADHUB_SDL2_DLL}" $<TARGET_FILE_DIR:pad-hub>/SDL2.dll)

# Console check for the drop-in game client (run it while the hub is running).
add_executable(padhub-client-test tools/client_test.cpp client/padhub_client.cpp client/json.cpp)
target_compile_options(padhub-client-test PRIVATE /W3 /utf-8)
