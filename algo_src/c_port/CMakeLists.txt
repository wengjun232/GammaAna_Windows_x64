cmake_minimum_required(VERSION 3.10)
project(specpipe_c VERSION 1.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(SPECPIPE_BUILD_TESTS "构建端到端对标测试" ON)
option(SPECPIPE_BUILD_EXAMPLES "构建接入示例" ON)
option(SPECPIPE_BUILD_QT5_EXAMPLE "构建 Qt5 接入示例" ON)
option(SPECPIPE_BUILD_SINGLE_TEST "把单头文件与单源文件形式纳入验收" ON)

set(SPECPIPE_SINGLE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/single)
set(SPECPIPE_SINGLE_READY FALSE)
if(EXISTS ${SPECPIPE_SINGLE_DIR}/specpipe.c AND
   EXISTS ${SPECPIPE_SINGLE_DIR}/specpipe.h)
  set(SPECPIPE_SINGLE_READY TRUE)
endif()

set(SPECPIPE_SRC
  src/sp_core.c
  src/sp_module.c
  src/sp_calibration.c
  src/sp_deconvolve.c
  src/sp_identify.c
)

set(SPECPIPE_WARNINGS -O3 -Wall -Wextra -Wno-unused-parameter)

add_library(specpipe STATIC ${SPECPIPE_SRC})
set_target_properties(specpipe PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  EXPORT_NAME specpipe)
target_include_directories(specpipe PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(specpipe PUBLIC m)
target_compile_options(specpipe PRIVATE ${SPECPIPE_WARNINGS})

add_library(specpipe_shared SHARED ${SPECPIPE_SRC})
set_target_properties(specpipe_shared PROPERTIES
  OUTPUT_NAME specpipe
  VERSION ${PROJECT_VERSION}
  SOVERSION ${PROJECT_VERSION_MAJOR}
  POSITION_INDEPENDENT_CODE ON
  EXPORT_NAME specpipe_shared)
target_include_directories(specpipe_shared PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(specpipe_shared PUBLIC m)
target_compile_options(specpipe_shared PRIVATE ${SPECPIPE_WARNINGS})

if(SPECPIPE_BUILD_TESTS)
  add_executable(sp_test tests/test_pipeline.c)
  target_compile_options(sp_test PRIVATE -Wall -Wextra)
  target_link_libraries(sp_test PRIVATE specpipe)
  enable_testing()
  add_test(NAME pipeline_end_to_end
           COMMAND sp_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/data
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

  if(SPECPIPE_BUILD_SINGLE_TEST AND SPECPIPE_SINGLE_READY)
    add_executable(sp_single_test tests/test_pipeline.c
                   ${SPECPIPE_SINGLE_DIR}/specpipe.c)
    target_include_directories(sp_single_test PRIVATE ${SPECPIPE_SINGLE_DIR})
    target_compile_options(sp_single_test PRIVATE -Wall -Wextra)
    target_link_libraries(sp_single_test PRIVATE m)
    add_test(NAME single_file_end_to_end
             COMMAND sp_single_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/data
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

    find_program(SPECPIPE_PYTHON NAMES python3 python)
    if(SPECPIPE_PYTHON)
      add_test(NAME single_file_sync
               COMMAND ${SPECPIPE_PYTHON}
                       ${CMAKE_CURRENT_SOURCE_DIR}/tools/amalgamate.py --check
               WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    endif()
  endif()
endif()

if(SPECPIPE_BUILD_EXAMPLES)
  add_executable(sp_example examples/console/main.c)
  target_compile_options(sp_example PRIVATE -Wall -Wextra)
  target_link_libraries(sp_example PRIVATE specpipe)

  if(SPECPIPE_BUILD_QT5_EXAMPLE)
    find_package(Qt5 QUIET COMPONENTS Core Widgets)
    if(Qt5Core_FOUND AND Qt5Widgets_FOUND)
      add_executable(qt5_demo examples/qt5/cli_demo.cpp)
      target_link_libraries(qt5_demo PRIVATE specpipe Qt5::Core)

      add_executable(qt5_gui examples/qt5/main.cpp)
      target_compile_options(qt5_gui PRIVATE -Wall -Wextra)
      target_link_libraries(qt5_gui PRIVATE specpipe Qt5::Core Qt5::Widgets)
      if(SPECPIPE_BUILD_TESTS)
        add_test(NAME qt5_gui_selftest
                 COMMAND qt5_gui --selftest
                         ${CMAKE_CURRENT_SOURCE_DIR}/tests/data
                 WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
        set_tests_properties(qt5_gui_selftest PROPERTIES
                             ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
      endif()
    else()
      message(STATUS "Qt5Core 或 Qt5Widgets 未找到，跳过 Qt5 示例；C 库本身不依赖 Qt")
    endif()
  endif()
endif()

configure_file(cmake/specpipe.pc.in
               ${CMAKE_CURRENT_BINARY_DIR}/specpipe.pc @ONLY)
configure_package_config_file(
  cmake/specpipeConfig.cmake.in
  ${CMAKE_CURRENT_BINARY_DIR}/specpipeConfig.cmake
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/specpipe)
write_basic_package_version_file(
  ${CMAKE_CURRENT_BINARY_DIR}/specpipeConfigVersion.cmake
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion)

install(TARGETS specpipe specpipe_shared
        EXPORT specpipeTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES include/specpipe.h
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
if(SPECPIPE_SINGLE_READY)
  install(FILES ${SPECPIPE_SINGLE_DIR}/specpipe.h
                ${SPECPIPE_SINGLE_DIR}/specpipe.c
                ${SPECPIPE_SINGLE_DIR}/specpipe.pri
          DESTINATION ${CMAKE_INSTALL_DATADIR}/specpipe/single)
endif()
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/specpipe.pc
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
install(EXPORT specpipeTargets
        FILE specpipeTargets.cmake
        NAMESPACE specpipe::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/specpipe)
install(FILES
        ${CMAKE_CURRENT_BINARY_DIR}/specpipeConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/specpipeConfigVersion.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/specpipe)
