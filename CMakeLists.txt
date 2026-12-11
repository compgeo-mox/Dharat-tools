cmake_minimum_required(VERSION 3.16)
project(DharatToolsCpp VERSION 1.1.0 LANGUAGES C CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

option(BUILD_SHARED_LIBS "Build shared libraries instead of static libraries" ON)
option(DHARAT_BUILD_CLI "Build the Dharat-tools-cpp command-line client" ON)
option(DHARAT_FETCH_XLSXWRITER "Download libxlsxwriter if it is not installed" ON)

find_package(GDAL 3.0 REQUIRED)
find_package(Threads REQUIRED)
find_package(XlsxWriter QUIET)
if(XlsxWriter_FOUND)
    set(DHARAT_XLSX_TARGET XlsxWriter::XlsxWriter)
elseif(DHARAT_FETCH_XLSXWRITER)
    find_package(ZLIB REQUIRED)
    include(FetchContent)
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    FetchContent_Declare(libxlsxwriter
        URL https://codeload.github.com/jmcnamara/libxlsxwriter/tar.gz/refs/tags/v1.2.2
        URL_HASH SHA256=8ab0aced8a6e82f12f567b48d2cb3ca7b925893126607a619666da467e9ac14f)
    FetchContent_MakeAvailable(libxlsxwriter)
    # Upstream has no CMake export set. Present the same imported dependency
    # name used by installed consumers without exporting upstream build paths.
    add_library(XlsxWriter::XlsxWriter INTERFACE IMPORTED)
    set_target_properties(XlsxWriter::XlsxWriter PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${libxlsxwriter_SOURCE_DIR}/include"
        INTERFACE_LINK_LIBRARIES "$<TARGET_FILE:xlsxwriter>;$<TARGET_PROPERTY:xlsxwriter,LINK_LIBRARIES>")
    add_dependencies(XlsxWriter::XlsxWriter xlsxwriter)
    set(DHARAT_XLSX_TARGET XlsxWriter::XlsxWriter)
else()
    message(FATAL_ERROR "Install libxlsxwriter or enable DHARAT_FETCH_XLSXWRITER")
endif()

add_library(dharat_tools src/dharat.cpp)
add_library(DharatTools::dharat_tools ALIAS dharat_tools)
target_compile_features(dharat_tools PUBLIC cxx_std_17)
set_target_properties(dharat_tools PROPERTIES
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
    WINDOWS_EXPORT_ALL_SYMBOLS ON
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR})
target_include_directories(dharat_tools
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(dharat_tools PRIVATE GDAL::GDAL Threads::Threads
    $<BUILD_INTERFACE:${DHARAT_XLSX_TARGET}>
    $<INSTALL_INTERFACE:XlsxWriter::XlsxWriter>)
if(MSVC)
    target_compile_options(dharat_tools PRIVATE /W4)
else()
    target_compile_options(dharat_tools PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(DHARAT_BUILD_CLI)
    add_executable(Dharat-tools-cpp Dharat-tools.cpp)
    target_link_libraries(Dharat-tools-cpp PRIVATE DharatTools::dharat_tools)
    install(TARGETS Dharat-tools-cpp RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

install(TARGETS dharat_tools EXPORT DharatToolsTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
set(DHARAT_CMAKE_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/DharatTools")
configure_package_config_file(cmake/DharatToolsConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/DharatToolsConfig.cmake"
    INSTALL_DESTINATION "${DHARAT_CMAKE_INSTALL_DIR}")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/DharatToolsConfigVersion.cmake"
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
install(EXPORT DharatToolsTargets NAMESPACE DharatTools::
    DESTINATION "${DHARAT_CMAKE_INSTALL_DIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/DharatToolsConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/DharatToolsConfigVersion.cmake" cmake/FindXlsxWriter.cmake
    DESTINATION "${DHARAT_CMAKE_INSTALL_DIR}")

find_package(Doxygen QUIET)
if(DOXYGEN_FOUND)
    add_custom_target(docs
        COMMAND "${DOXYGEN_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/Doxyfile"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Generating DharatTools HTML API documentation"
        VERBATIM)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(test_cpp_spline tests/test_cpp_spline.cpp)
    target_compile_features(test_cpp_spline PRIVATE cxx_std_17)
    target_include_directories(test_cpp_spline PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME cpp_spline COMMAND test_cpp_spline)
    add_executable(test_cpp_library tests/test_cpp_library.cpp)
    target_link_libraries(test_cpp_library PRIVATE DharatTools::dharat_tools GDAL::GDAL)
    add_test(NAME cpp_library COMMAND test_cpp_library)
    if(DHARAT_BUILD_CLI)
        add_test(NAME cpp_help COMMAND Dharat-tools-cpp --help)
    endif()
endif()
