cmake_minimum_required(VERSION 3.10)
project(specpipe_consumer LANGUAGES C)

if(NOT DEFINED ENV{SPECPIPE_PREFIX})
  message(FATAL_ERROR "请设置环境变量 SPECPIPE_PREFIX，指向 specpipe 安装前缀")
endif()

find_package(specpipe 1.0 REQUIRED CONFIG
             PATHS "$ENV{SPECPIPE_PREFIX}/lib/cmake/specpipe"
             NO_DEFAULT_PATH)

add_executable(consumer_static main.c)
target_link_libraries(consumer_static PRIVATE specpipe::specpipe)

add_executable(consumer_shared main.c)
target_link_libraries(consumer_shared PRIVATE specpipe::specpipe_shared)
