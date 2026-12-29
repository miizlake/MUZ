# CMake generated Testfile for 
# Source directory: /app/applet
# Build directory: /app/applet/build-windows-x86_64
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test(muz_unit_and_integration_tests "/app/applet/build-windows-x86_64/muz_tests.exe")
set_tests_properties(muz_unit_and_integration_tests PROPERTIES  ENVIRONMENT "MUZ_FFI_PLUGIN_PATH=/app/applet/build-windows-x86_64/examples/phase9/ffi_plugin.dll;PATH=/app/applet/build-windows-x86_64\\;/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:/home/appuser/.local/bin:/opt/flutter/bin" WORKING_DIRECTORY "/app/applet" _BACKTRACE_TRIPLES "/app/applet/CMakeLists.txt;186;add_test;/app/applet/CMakeLists.txt;0;")
