cmake_minimum_required(VERSION 3.24)
project(iiColorManager VERSION 0.1.1 LANGUAGES CXX)
include(./cmake/ModuleImports.cmake)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(GenerateExportHeader)
include(CTest)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
find_package(LittleCMS2 REQUIRED)
option(BUILD_SHARED_LIBS "Build iiColorManager as a shared library" ON)
option(IICOLORMANAGER_BUILD_PYTHON "Build the CPython color-management API" ON)
if(PROJECT_IS_TOP_LEVEL AND CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    if(DEFINED ENV{HOME} AND NOT "$ENV{HOME}" STREQUAL "")
        set(CMAKE_INSTALL_PREFIX "$ENV{HOME}/.local/SDK/iiColorManager" CACHE PATH "Install prefix" FORCE)
    elseif(DEFINED ENV{USERPROFILE} AND NOT "$ENV{USERPROFILE}" STREQUAL "")
        set(CMAKE_INSTALL_PREFIX "$ENV{USERPROFILE}/.local/SDK/iiColorManager" CACHE PATH "Install prefix" FORCE)
    else()
        message(FATAL_ERROR "Set CMAKE_INSTALL_PREFIX explicitly")
    endif()
endif()
foreach(_header ColorManager.h ColorValue.h ColorManagement.h ColorVision.h NativeColorSamples.h NativeLayerConversion.h)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/include/iiColorManager/${_header}"
        CONTENT "#pragma once\n#include \"${CMAKE_CURRENT_SOURCE_DIR}/src/${_header}\"\n")
endforeach()
add_library(iiColorManager src/ColorManager.cpp src/ColorManagement.cpp src/ColorVision.cpp src/NativeColorSamples.cpp src/NativeLayerConversion.cpp)
add_library(iiColorManager::iiColorManager ALIAS iiColorManager)
add_library(iiColorManagerValues INTERFACE)
add_library(iiColorManager::Values ALIAS iiColorManagerValues)
set_target_properties(iiColorManagerValues PROPERTIES EXPORT_NAME Values)
target_compile_features(iiColorManagerValues INTERFACE cxx_std_23)
target_include_directories(iiColorManagerValues INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(iiColorManager PUBLIC iiColorManager::Values)
target_link_libraries(iiColorManager PRIVATE LittleCMS2::LittleCMS2)
target_compile_features(iiColorManager PUBLIC cxx_std_23)
set_target_properties(iiColorManager PROPERTIES CXX_EXTENSIONS OFF
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN YES
    POSITION_INDEPENDENT_CODE ON
    VERSION ${PROJECT_VERSION} SOVERSION 0.1)
generate_export_header(iiColorManager BASE_NAME IICOLORMANAGER
    EXPORT_FILE_NAME "${CMAKE_CURRENT_BINARY_DIR}/include/iiColorManager/Export.h")
target_include_directories(iiColorManager PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(iiColorManager PUBLIC IICOLORMANAGER_STATIC_DEFINE)
endif()
if(MSVC)
    target_compile_options(iiColorManager PRIVATE /W4 /permissive-)
else()
    target_compile_options(iiColorManager PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(IICOLORMANAGER_BUILD_PYTHON)
    find_package(Python3 COMPONENTS Interpreter Development.Module REQUIRED)
    Python3_add_library(_iicolormanager MODULE WITH_SOABI src/PythonColorManagement.cpp)
    target_compile_features(_iicolormanager PRIVATE cxx_std_23)
    target_link_libraries(_iicolormanager PRIVATE iiColorManager::iiColorManager)
    set_target_properties(_iicolormanager PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/python/$<0:>"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/python/$<0:>")
    if(APPLE)
        set_target_properties(_iicolormanager PROPERTIES INSTALL_RPATH "@loader_path/../..")
    elseif(UNIX)
        set_target_properties(_iicolormanager PROPERTIES INSTALL_RPATH "$ORIGIN/../..")
    endif()
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/python")
    configure_file(src/iiColorManager.py "${CMAKE_CURRENT_BINARY_DIR}/python/iiColorManager.py" COPYONLY)
    if(WIN32 AND BUILD_SHARED_LIBS)
        add_custom_command(TARGET _iicolormanager POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            $<TARGET_RUNTIME_DLLS:_iicolormanager> $<TARGET_RUNTIME_DLLS:iiColorManager>
            "$<TARGET_FILE_DIR:_iicolormanager>" COMMAND_EXPAND_LISTS)
    endif()
    install(TARGETS _iicolormanager LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/iiColorManager/python" COMPONENT Python
        RUNTIME DESTINATION "${CMAKE_INSTALL_LIBDIR}/iiColorManager/python" COMPONENT Python)
    if(WIN32 AND BUILD_SHARED_LIBS)
        install(FILES "$<TARGET_FILE:iiColorManager>" DESTINATION "${CMAKE_INSTALL_LIBDIR}/iiColorManager/python" COMPONENT Python)
        install(FILES $<TARGET_RUNTIME_DLLS:iiColorManager> DESTINATION "${CMAKE_INSTALL_LIBDIR}/iiColorManager/python" COMPONENT Python)
        install(FILES resources/licenses/LittleCMS-LICENSE DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/iiColorManager" COMPONENT Python)
    endif()
    install(FILES src/iiColorManager.py DESTINATION "${CMAKE_INSTALL_LIBDIR}/iiColorManager/python" COMPONENT Python)
endif()
set(_package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/iiColorManager")
install(TARGETS iiColorManager EXPORT iiColorManagerTargets
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(TARGETS iiColorManagerValues EXPORT iiColorManagerValuesTargets COMPONENT Values)
install(FILES
    src/ColorManager.h
    src/ColorManagement.h
    src/NativeColorSamples.h
    src/NativeLayerConversion.h
    src/ColorVision.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/iiColorManager)
install(FILES src/ColorValue.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/iiColorManager COMPONENT Values)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/include/iiColorManager/Export.h"
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/iiColorManager)
install(EXPORT iiColorManagerTargets NAMESPACE iiColorManager:: DESTINATION "${_package_dir}")
install(EXPORT iiColorManagerValuesTargets NAMESPACE iiColorManager:: DESTINATION "${_package_dir}" COMPONENT Values)
configure_package_config_file(cmake/iiColorManagerConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/iiColorManagerConfig.cmake" INSTALL_DESTINATION "${_package_dir}")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/iiColorManagerConfigVersion.cmake"
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMinorVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/iiColorManagerConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/iiColorManagerConfigVersion.cmake" DESTINATION "${_package_dir}" COMPONENT Values)
install(FILES README.md DESTINATION ${CMAKE_INSTALL_DATADIR}/iiColorManager)
install(FILES cmake/FindLittleCMS2.cmake DESTINATION "${_package_dir}")
install(DIRECTORY docs/ DESTINATION ${CMAKE_INSTALL_DATADIR}/iiColorManager/docs)
if(BUILD_TESTING)
    find_package(Threads REQUIRED)
    if(IICOLORMANAGER_BUILD_PYTHON)
        add_executable(iiColorProfileFixture tests/ProfileFixture.cpp)
        target_link_libraries(iiColorProfileFixture PRIVATE LittleCMS2::LittleCMS2)
        set(_profile_generator "$<TARGET_FILE:iiColorProfileFixture>")
        add_test(NAME iiColorManager.python COMMAND "${CMAKE_COMMAND}" -E env
            "PYTHONPATH=$<TARGET_FILE_DIR:_iicolormanager>" "PYTHONDONTWRITEBYTECODE=1"
            "IICOLORMANAGER_TEST_PROFILE_GENERATOR=$<TARGET_FILE:iiColorProfileFixture>"
            "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/ColorManagementPythonTest.py")
        if(WIN32 AND BUILD_SHARED_LIBS)
            add_test(NAME iiColorManager.python_runtime_dlls COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/PythonRuntimeWindows.py" "$<TARGET_FILE_DIR:_iicolormanager>")
        endif()
    endif()
    add_executable(iiColorManagementTests tests/ColorManagementTest.cpp)
    target_link_libraries(iiColorManagementTests PRIVATE iiColorManager::iiColorManager LittleCMS2::LittleCMS2 Threads::Threads)
    add_test(NAME iiColorManager.color_management COMMAND iiColorManagementTests)
    add_test(NAME iiColorManager.source_layout COMMAND "${CMAKE_COMMAND}"
        "-DPROJECT_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/SourceLayout.cmake")
    add_executable(iiColorValueTests tests/ColorValueTest.cpp)
    target_link_libraries(iiColorValueTests PRIVATE iiColorManager::Values)
    add_test(NAME iiColorManager.values COMMAND iiColorValueTests)
    add_test(NAME iiColorManager.installed_consumers COMMAND "${CMAKE_COMMAND}"
        "-DBUILD_ROOT=${CMAKE_CURRENT_BINARY_DIR}" "-DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DCTEST_COMMAND=${CMAKE_CTEST_COMMAND}" "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DBUILD_GENERATOR=${CMAKE_GENERATOR}" "-DINSTALL_LIBDIR=${CMAKE_INSTALL_LIBDIR}" "-DBUILD_CONFIG=$<CONFIG>"
        "-DCONSUMER_FLAGS=${CMAKE_CXX_FLAGS}" "-DDEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
        "-DPYTHON_ENABLED=${IICOLORMANAGER_BUILD_PYTHON}" "-DPYTHON_EXECUTABLE=${Python3_EXECUTABLE}"
        "-DSHARED_LIBRARY=${BUILD_SHARED_LIBS}"
        "-DPROFILE_GENERATOR=${_profile_generator}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/InstallConsumers.cmake")
    set_tests_properties(iiColorManager.installed_consumers PROPERTIES TIMEOUT 600)
    add_executable(iiColorManagerTests tests/ColorManagerTest.cpp)
    target_link_libraries(iiColorManagerTests PRIVATE iiColorManager::iiColorManager)
    foreach(_case conversions lab state modes surfaces validation)
        add_test(NAME iiColorManager.${_case} COMMAND iiColorManagerTests ${_case})
    endforeach()
endif()
