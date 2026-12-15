cmake_minimum_required(VERSION 3.21)

project(GripSwitch VERSION 0.1.0 LANGUAGES CXX)

# CommonLibSSE-NG is consumed from lib/commonlibsse-ng (pinned to a release tag).
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
# The published prebuilt bundle is built with a newer MSVC than this machine has, so build from source.
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/lib/commonlibsse-ng/cmake")
add_subdirectory(lib/commonlibsse-ng)
include("${CMAKE_CURRENT_SOURCE_DIR}/lib/commonlibsse-ng/cmake/CommonLibSSE.cmake")

find_package(SimpleIni CONFIG REQUIRED)
set(detours_root "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
find_library(DETOURS_RELEASE detours PATHS "${detours_root}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(DETOURS_DEBUG detours PATHS "${detours_root}/debug/lib" NO_DEFAULT_PATH REQUIRED)

add_commonlibsse_plugin(${PROJECT_NAME}
	AUTHOR "Metab0i"
	NAME "${PROJECT_NAME}"
	DESCRIPTION "Switches an equipped melee weapon between its two-handed and one-handed grip in place."
	VERSION ${PROJECT_VERSION}
	SOURCES
		src/PCH.h
		src/diagnostics.h
		src/main.cpp
)

target_compile_options(${PROJECT_NAME} PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/src/PCH.h")
target_include_directories(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/extern")
target_link_libraries(${PROJECT_NAME} PRIVATE SimpleIni::SimpleIni optimized ${DETOURS_RELEASE} debug ${DETOURS_DEBUG})
