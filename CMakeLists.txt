cmake_minimum_required(VERSION 3.21)

project(GripSwitch VERSION 2.1.13 LANGUAGES CXX)

include(FetchContent)

set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
	commonlibsse-ng
	GIT_REPOSITORY https://github.com/alandtse/CommonLibSSE-NG.git
	GIT_TAG        v20.1.0
	GIT_SHALLOW    TRUE
)
FetchContent_Declare(
	skse_menu_framework_api
	GIT_REPOSITORY https://github.com/QTR-Modding/SKSE-Menu-Framework-3-API.git
	GIT_TAG        1dcb70179076aae4ab626f43c5baab2735ca5877 # main
	GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(commonlibsse-ng skse_menu_framework_api)

list(APPEND CMAKE_MODULE_PATH "${commonlibsse-ng_SOURCE_DIR}/cmake")
include("${commonlibsse-ng_SOURCE_DIR}/cmake/CommonLibSSE.cmake")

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
		src/ied_compat.h
		src/main.cpp
		src/standalone_placement.cpp
		src/standalone_placement.h
		src/test_ipc.h
)

target_compile_options(${PROJECT_NAME} PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/src/PCH.h")
target_include_directories(${PROJECT_NAME} PRIVATE "${skse_menu_framework_api_SOURCE_DIR}")
target_link_libraries(${PROJECT_NAME} PRIVATE SimpleIni::SimpleIni optimized ${DETOURS_RELEASE} debug ${DETOURS_DEBUG})

set(PACKAGE_STAGE_DIR "${CMAKE_CURRENT_BINARY_DIR}/package")
set(PACKAGE_ZIP "${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}-${PROJECT_VERSION}.zip")
add_custom_target(stage_mod
	DEPENDS ${PROJECT_NAME}
	COMMAND ${CMAKE_COMMAND} -E rm -rf "${PACKAGE_STAGE_DIR}"
	COMMAND ${CMAKE_COMMAND} -E make_directory "${PACKAGE_STAGE_DIR}/SKSE/Plugins"
	COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${PROJECT_NAME}>" "${PACKAGE_STAGE_DIR}/SKSE/Plugins/"
	COMMAND ${CMAKE_COMMAND} -E copy_directory
		"${CMAKE_CURRENT_SOURCE_DIR}/ied/SKSE"
		"${PACKAGE_STAGE_DIR}/SKSE"
	COMMAND ${CMAKE_COMMAND} -E copy_directory
		"${CMAKE_CURRENT_SOURCE_DIR}/behavior/Nemesis_Engine/mod/gripswitch"
		"${PACKAGE_STAGE_DIR}/Nemesis_Engine/mod/gripswitch"
)
add_custom_target(package_mod
	DEPENDS stage_mod
	COMMAND ${CMAKE_COMMAND} -E rm -f "${PACKAGE_ZIP}"
	COMMAND ${CMAKE_COMMAND} -E chdir "${PACKAGE_STAGE_DIR}"
		${CMAKE_COMMAND} -E tar cf "${PACKAGE_ZIP}" --format=zip SKSE Nemesis_Engine
	COMMENT "Packaging ${PACKAGE_ZIP}"
)

option(GRIPSWITCH_BUILD_TESTS "Build the in-game SKSE automated test plugin (GripSwitchTests.dll)" ON)
if (GRIPSWITCH_BUILD_TESTS)
	add_commonlibsse_plugin(GripSwitchTests
		AUTHOR "Metab0i"
		NAME "GripSwitchTests"
		DESCRIPTION "In-game automated test runner for GripSwitch."
		VERSION ${PROJECT_VERSION}
		SOURCES
			src/PCH.h
			src/test_ipc.h
			tests/plugin/test_runner.cpp
	)
	target_compile_options(GripSwitchTests PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/src/PCH.h")
	target_include_directories(GripSwitchTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
endif()
