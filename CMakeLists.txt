cmake_minimum_required(VERSION 3.10)
project(CDF LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(CDF_BUILD_TESTER "Build the command line encoder (CDFTester)" ON)

# Encoding library. The Visual Studio projects keep using their precompiled
# header; here stdafx.h is simply included first by every source file.
add_library(CDFLibrary STATIC
	CDFLibrary/src/CDFLibrary.cpp
	CDFLibrary/src/ExtractCluster.cpp
	CDFLibrary/src/ExtractLayer.cpp
	CDFLibrary/src/FillArea.cpp
	CDFLibrary/src/SplitColorToLayer.cpp
)
target_include_directories(CDFLibrary PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/CDFLibrary)

if(CDF_BUILD_TESTER)
	add_executable(CDFTester
		CDFTester/CDFTester.cpp
		CDFTester/DumpBuffer.cpp
	)
	target_link_libraries(CDFTester PRIVATE CDFLibrary)
endif()
