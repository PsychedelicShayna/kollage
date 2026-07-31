# SPDX-FileCopyrightText: 2020 Carl Schwan <carl@carlschwan.eu>
#
# SPDX-License-Identifier: BSD-2-Clause

cmake_minimum_required(VERSION 3.16)

set(REQUIRED_KF_VERSION 6.13.0)
set(REQUIRED_QT_VERSION 6.8.0)

project(Kollage LANGUAGES CXX VERSION 0.6.2)

set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(ECM ${REQUIRED_KF_VERSION} NO_MODULE)
set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} ${ECM_MODULE_PATH})

include(FeatureSummary)
include(CMakePackageConfigHelpers)
include(CMakeDependentOption)

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings)
include(KDEClangFormat)
include(KDEGitCommitHooks)
include(KDEPackageAppTemplates)

include(ECMAddTests)
include(ECMSetupVersion)
include(ECMGenerateExportHeader)
include(ECMGenerateHeaders)
include(ECMQmlModule)
include(ECMGenerateQDoc)

find_package(Qt6 ${REQUIRED_QT_VERSION} COMPONENTS Core Qml Quick Concurrent REQUIRED)
find_package(KF6 ${REQUIRED_KF_VERSION} REQUIRED Config)
find_package(HWY 1.3.0 REQUIRED)

set(CMAKECONFIG_INSTALL_DIR "${KDE_INSTALL_CMAKEPACKAGEDIR}/Kollage")
set(Kollage_INSTALL_INCLUDEDIR ${KDE_INSTALL_INCLUDEDIR}/Kollage)

ecm_setup_version(${PROJECT_VERSION}
    VARIABLE_PREFIX KOLLAGE
    VERSION_HEADER "${CMAKE_CURRENT_BINARY_DIR}/kollage_version.h"
    PACKAGE_VERSION_FILE "${CMAKE_CURRENT_BINARY_DIR}/KollageConfigVersion.cmake"
    SOVERSION 1
)
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/KollageConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/KollageConfig.cmake"
    INSTALL_DESTINATION  ${CMAKECONFIG_INSTALL_DIR}
    PATH_VARS CMAKE_INSTALL_PREFIX
)

add_subdirectory(src)
if (BUILD_TESTING)
  add_subdirectory(autotests)
endif()

install(FILES ${CMAKE_CURRENT_BINARY_DIR}/kollage_version.h DESTINATION ${Kollage_INSTALL_INCLUDEDIR} COMPONENT Devel)
install(EXPORT KollageTargets DESTINATION "${CMAKECONFIG_INSTALL_DIR}" FILE KollageTargets.cmake)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/KollageConfigVersion.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/KollageConfig.cmake"
    DESTINATION "${CMAKECONFIG_INSTALL_DIR}"
    COMPONENT Devel
)

feature_summary(WHAT ALL FATAL_ON_MISSING_REQUIRED_PACKAGES)

# add clang-format target for all our real source files
file(GLOB_RECURSE ALL_CLANG_FORMAT_SOURCE_FILES src/*.cpp src/*.h)
kde_clang_format(${ALL_CLANG_FORMAT_SOURCE_FILES})
kde_configure_git_pre_commit_hook(CHECKS CLANG_FORMAT)
