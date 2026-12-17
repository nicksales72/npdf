cmake_minimum_required(VERSION 3.24)

project(npdf VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CTest)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Network)

find_path(MUPDF_INCLUDE_DIR NAMES mupdf/fitz.h)
find_library(MUPDF_LIBRARY NAMES mupdf)
if(NOT MUPDF_INCLUDE_DIR OR NOT MUPDF_LIBRARY)
    message(FATAL_ERROR "MuPDF development files were not found. Install mupdf-devel or libmupdf-dev.")
endif()

add_library(MuPDF::MuPDF UNKNOWN IMPORTED)
set_target_properties(MuPDF::MuPDF PROPERTIES
    IMPORTED_LOCATION "${MUPDF_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${MUPDF_INCLUDE_DIR}"
)

add_executable(npdf
    src/main.cpp
    src/DocumentView.cpp
    src/DocumentView.h
    src/LibraryPage.cpp
    src/LibraryPage.h
    src/MainWindow.cpp
    src/MainWindow.h
    src/MuDocument.cpp
    src/MuDocument.h
    src/RenderService.cpp
    src/RenderService.h
    src/StateStore.cpp
    src/StateStore.h
    src/ZoomLimits.h
)

target_link_libraries(npdf PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    MuPDF::MuPDF
)

target_compile_definitions(npdf PRIVATE
    NPDF_VERSION="${PROJECT_VERSION}"
    QT_NO_CAST_FROM_ASCII
    QT_NO_CAST_TO_ASCII
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(npdf PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wshadow
        $<$<CONFIG:Release>:-ffunction-sections>
        $<$<CONFIG:Release>:-fdata-sections>
    )
    target_link_options(npdf PRIVATE $<$<CONFIG:Release>:-Wl,--gc-sections>)
endif()

install(TARGETS npdf RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES packaging/io.github.npdf.Reader.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES assets/npdf.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
    RENAME io.github.npdf.Reader.svg)
install(FILES packaging/io.github.npdf.Reader.metainfo.xml
    DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(FILES README.md LICENSE
    DESTINATION ${CMAKE_INSTALL_DOCDIR})

if(BUILD_TESTING)
    add_test(NAME starts_and_reports_version COMMAND npdf --version)
    set_tests_properties(starts_and_reports_version PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(document_engine_test
        tests/DocumentEngineTest.cpp
        src/MuDocument.cpp
        src/MuDocument.h
    )
    target_include_directories(document_engine_test PRIVATE src)
    target_link_libraries(document_engine_test PRIVATE
        Qt6::Core Qt6::Gui MuPDF::MuPDF)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(document_engine_test PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    endif()
    add_test(NAME document_engine COMMAND document_engine_test)

    add_executable(application_integration_test
        tests/ApplicationIntegrationTest.cpp)
    target_link_libraries(application_integration_test PRIVATE Qt6::Core)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(application_integration_test PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    endif()
    add_test(NAME application_integration
        COMMAND application_integration_test $<TARGET_FILE:npdf>)
    set_tests_properties(application_integration PROPERTIES TIMEOUT 45)
endif()
