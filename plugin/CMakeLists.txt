cmake_minimum_required(VERSION 3.29)

project(d2r-freeze-test LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(D2RL_SDK_DIR "C:/Users/Unreal/AppData/Local/Temp/opencode/sdk" CACHE PATH "D2RLoader PluginSDK root")

add_library(d2r-freeze-test SHARED
	freeze_test.cpp
	freeze_test.rc
)

target_include_directories(d2r-freeze-test PRIVATE "${D2RL_SDK_DIR}/include")

set_target_properties(d2r-freeze-test PROPERTIES
	OUTPUT_NAME "d2r-freeze-test"
	PREFIX ""
	RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin"
	RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin"
)

add_library(d2r-imagedump SHARED
	imagedump.cpp
	imagedump.rc
)

target_include_directories(d2r-imagedump PRIVATE "${D2RL_SDK_DIR}/include")

set_target_properties(d2r-imagedump PROPERTIES
	OUTPUT_NAME "d2r-imagedump"
	PREFIX ""
	RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin"
	RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin"
)

add_library(d2r-pause SHARED
	pause.cpp
	pause.rc
)

target_include_directories(d2r-pause PRIVATE "${D2RL_SDK_DIR}/include")

set_target_properties(d2r-pause PROPERTIES
	OUTPUT_NAME "d2r-politemonsters"
	PREFIX ""
	RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin"
	RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin"
)

if(MSVC)
	target_compile_options(d2r-freeze-test PRIVATE /W3 /permissive- /EHsc)
endif()
