cmake_minimum_required(VERSION 3.16)
project(DharatLibraryExample LANGUAGES CXX)

find_package(DharatTools 1 REQUIRED CONFIG)
add_executable(estimate estimate.cpp)
target_link_libraries(estimate PRIVATE DharatTools::dharat_tools)
