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
	CDFLibrary/src/Verify.cpp
	CDFLibrary/src/CellSolver.cpp
	CDFLibrary/src/Correction.cpp
)
target_include_directories(CDFLibrary PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/CDFLibrary)

if(CDF_BUILD_TESTER)
	add_executable(CDFTester
		CDFTester/CDFTester.cpp
		CDFTester/DumpBuffer.cpp
	)
	target_link_libraries(CDFTester PRIVATE CDFLibrary)
endif()

# Measurement bench (ROADMAP 0.1), unit tests and non regression test.
include(CTest)
if(BUILD_TESTING)
	add_executable(cdf_bench
		tests/cdf_bench.cpp
		tests/Decoder.cpp
		tests/Image.cpp
		tests/Metrics.cpp
	)
	target_link_libraries(cdf_bench PRIVATE CDFLibrary)
	target_compile_definitions(cdf_bench PRIVATE CDF_TESTDATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
	add_test(NAME cdf_bench_regression
		COMMAND cdf_bench --corpus --baseline ${CMAKE_CURRENT_SOURCE_DIR}/tests/baseline.txt)

	if(CDF_BUILD_TESTER)
		add_executable(cdf_tests
			tests/unit_tests.cpp
			tests/Image.cpp
			CDFTester/DumpBuffer.cpp
		)
		target_link_libraries(cdf_tests PRIVATE CDFLibrary)
		target_include_directories(cdf_tests PRIVATE
			${CMAKE_CURRENT_SOURCE_DIR}/CDFLibrary/src ${CMAKE_CURRENT_SOURCE_DIR}/CDFTester)
		add_test(NAME cdf_unit_tests COMMAND cdf_tests)

		# ARCHITECTURE.md §6.9: exit codes and messages of the tester.
		add_test(NAME cdf_tester_usage COMMAND CDFTester)
		set_tests_properties(cdf_tester_usage PROPERTIES PASS_REGULAR_EXPRESSION "usage:")
		add_test(NAME cdf_tester_missing_file COMMAND CDFTester ${CMAKE_CURRENT_BINARY_DIR}/does_not_exist.tga)
		set_tests_properties(cdf_tester_missing_file PROPERTIES PASS_REGULAR_EXPRESSION "cannot open")
	endif()

	# Contract verifier of the guaranteed mode (ROADMAP G3).
	add_executable(cdf_verify
		tools/cdf_verify.cpp
		CDFTester/DumpBuffer.cpp
	)
	target_link_libraries(cdf_verify PRIVATE CDFLibrary)
	target_include_directories(cdf_verify PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/CDFLibrary/src ${CMAKE_CURRENT_SOURCE_DIR}/CDFTester)
	add_test(NAME cdf_verify_patrick COMMAND cdf_verify ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/patrick_star_512.tga --d 5.66 --map patrick_violations.tga)
	set_tests_properties(cdf_verify_patrick PROPERTIES PASS_REGULAR_EXPRESSION "contract violated")
	# ROADMAP G6: correction of the zones, one round on the same image.
	add_test(NAME cdf_correct_patrick COMMAND cdf_verify ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/patrick_star_512.tga --d 5.66 --correct patrick_corrected.tga --max-rounds 1 --max-events 3)
	set_tests_properties(cdf_correct_patrick PROPERTIES PASS_REGULAR_EXPRESSION "correction:")
endif()
