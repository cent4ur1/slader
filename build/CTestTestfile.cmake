# CMake generated Testfile for 
# Source directory: /home/pc/slader
# Build directory: /home/pc/slader/build
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test("schema" "/home/pc/slader/build/sladar_schema_test")
set_tests_properties("schema" PROPERTIES  TIMEOUT "30" _CMAKE_TEST_BUILD_DEPENDS "/home/pc/slader/build/sladar_schema_test" _BACKTRACE_TRIPLES "/home/pc/slader/CMakeLists.txt;101;add_test;/home/pc/slader/CMakeLists.txt;0;")
add_test("json" "/home/pc/slader/build/sladar_json_test")
set_tests_properties("json" PROPERTIES  TIMEOUT "30" _CMAKE_TEST_BUILD_DEPENDS "/home/pc/slader/build/sladar_json_test" _BACKTRACE_TRIPLES "/home/pc/slader/CMakeLists.txt;106;add_test;/home/pc/slader/CMakeLists.txt;0;")
add_test("server" "/home/pc/slader/build/sladar_server_test")
set_tests_properties("server" PROPERTIES  TIMEOUT "30" _CMAKE_TEST_BUILD_DEPENDS "/home/pc/slader/build/sladar_server_test" _BACKTRACE_TRIPLES "/home/pc/slader/CMakeLists.txt;111;add_test;/home/pc/slader/CMakeLists.txt;0;")
