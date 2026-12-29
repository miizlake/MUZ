# CMake generated Testfile for 
# Source directory: /app/applet
# Build directory: /app/applet/build-linux-arm64
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test(muz_unit_and_integration_tests "/app/applet/build-linux-arm64/muz_tests")
set_tests_properties(muz_unit_and_integration_tests PROPERTIES  ENVIRONMENT "MUZ_FFI_PLUGIN_PATH=/app/applet/build-linux-arm64/examples/phase9/ffi_plugin.so" WORKING_DIRECTORY "/app/applet" _BACKTRACE_TRIPLES "/app/applet/CMakeLists.txt;179;add_test;/app/applet/CMakeLists.txt;0;")
