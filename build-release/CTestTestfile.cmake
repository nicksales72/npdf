# CMake generated Testfile for 
# Source directory: /home/raskolnikov/Programming/pdf-viewer
# Build directory: /home/raskolnikov/Programming/pdf-viewer/build-release
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test([=[starts_and_reports_version]=] "/home/raskolnikov/Programming/pdf-viewer/build-release/npdf" "--version")
set_tests_properties([=[starts_and_reports_version]=] PROPERTIES  ENVIRONMENT "QT_QPA_PLATFORM=offscreen" _BACKTRACE_TRIPLES "/home/raskolnikov/Programming/pdf-viewer/CMakeLists.txt;82;add_test;/home/raskolnikov/Programming/pdf-viewer/CMakeLists.txt;0;")
add_test([=[document_engine]=] "/home/raskolnikov/Programming/pdf-viewer/build-release/document_engine_test")
set_tests_properties([=[document_engine]=] PROPERTIES  _BACKTRACE_TRIPLES "/home/raskolnikov/Programming/pdf-viewer/CMakeLists.txt;98;add_test;/home/raskolnikov/Programming/pdf-viewer/CMakeLists.txt;0;")
add_test([=[application_integration]=] "/home/raskolnikov/Programming/pdf-viewer/build-release/application_integration_test" "/home/raskolnikov/Programming/pdf-viewer/build-release/npdf")
set_tests_properties([=[application_integration]=] PROPERTIES  TIMEOUT "45" _BACKTRACE_TRIPLES "/home/raskolnikov/Programming/pdf-viewer/CMakeLists.txt;107;add_test;/home/raskolnikov/Programming/pdf-viewer/CMakeLists.txt;0;")
