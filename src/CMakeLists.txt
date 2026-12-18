# SPDX-FileCopyrightText: 2020 Carl Schwan <carl@carlschwan.eu>
# SPDX-FileCopyrightText: 2025 Noah Davis <noahadvs@gmail.com>
# SPDX-License-Identifier: BSD-2-Clause

add_library(Kollage)
ecm_generate_qdoc(Kollage kollage.qdocconf)

ecm_add_qml_module(Kollage
    URI "org.kollage"
    CLASS_NAME KollagePlugin
    VERSION 1.0
    GENERATE_PLUGIN_SOURCE
    INSTALLED_PLUGIN_TARGET KollagePlugin
    DEPENDENCIES
        "QtQuick"
        "QtQuick.Controls"
        "QtQuick.Effects"
        "QtQuick.Shapes"
        "QtQuick.Templates"
        "org.kde.kirigami"
)

ecm_generate_export_header(Kollage
    VERSION ${PROJECT_VERSION}
    BASE_NAME Kollage
)
set_target_properties(Kollage PROPERTIES
    VERSION     ${PROJECT_VERSION}
    SOVERSION   1
    EXPORT_NAME Kollage
)

kconfig_target_kcfg_file(Kollage
    FILE annotationconfig.kcfg
    CLASS_NAME AnnotationConfig
    DEFAULT_VALUE_GETTERS
    GENERATE_MOC
    GENERATE_PROPERTIES
    MUTATORS
    QML_REGISTRATION
    SINGLETON
)

target_sources(Kollage PRIVATE
    annotations/annotationdocument.cpp
    annotations/annotationdocument.h
    annotations/annotationdocument_p.h
    annotations/annotationtool.cpp
    annotations/annotationtool.h
    annotations/annotationviewport.cpp
    annotations/annotationviewport.h
    annotations/history.cpp
    annotations/history.h
    annotations/layerstore.cpp
    annotations/layerstore.h
    annotations/qmlpainterpath.cpp
    annotations/qmlpainterpath.h
    annotations/stackblur.cpp
    annotations/stackblur.h
    annotations/traits.cpp
    annotations/traits.h
    annotations/utils.h

    commands/undocommand.cpp
    commands/undocommand.h
    commands/cropcommand.cpp
    commands/cropcommand.h
    commands/resizecommand.cpp
    commands/resizecommand.h
    commands/mirrorcommand.cpp
    commands/mirrorcommand.h
    commands/rotatecommand.cpp
    commands/rotatecommand.h
    resizehandle.cpp
    resizehandle.h
    resizerectangle.cpp
    resizerectangle.h
    imageitem.cpp
    imageitem.h
    imagedocument.cpp
    imagedocument.h
)

ecm_target_qml_sources(Kollage SOURCES
    annotations/AnnotationSelectionTool.qml
    annotations/CropTool.qml
    annotations/HoverOutline.qml
    annotations/TextTool.qml
    controls/BasicResizeHandle.qml
    controls/CropBackground.qml
    controls/RectangleCutout.qml
    controls/SelectionBackground.qml
    controls/SelectionHandle.qml
    controls/SelectionTool.qml
)

ecm_target_qml_sources(Kollage PRIVATE PATH private SOURCES
    annotations/private/AnimatedLoader.qml
    annotations/private/DashedOutline.qml
    annotations/private/Handle.qml
    annotations/private/Outline.qml
    annotations/private/TextContextMenu.qml
)

kde_target_enable_exceptions(Kollage PRIVATE)
target_link_libraries(Kollage
    PUBLIC
    Qt6::Core
    Qt6::Quick
    Qt6::Qml
    PRIVATE
    Qt6::Concurrent
    KF6::ConfigCore
    KF6::ConfigGui
    hwy::hwy
)

target_include_directories(Kollage PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/annotations>")
target_include_directories(Kollage INTERFACE "$<INSTALL_INTERFACE:${Kollage_INSTALL_INCLUDEDIR}>")

ecm_finalize_qml_module(Kollage DESTINATION ${KDE_INSTALL_QMLDIR} EXPORT KollageTargets)

ecm_generate_headers(Kollage_FORWARDING_HEADERS
    HEADER_NAMES
        AnnotationDocument
        AnnotationTool
        AnnotationViewport
        LayerStore
        Traits
    PREFIX Kollage
    REQUIRED_HEADERS Kollage_HEADERS
    RELATIVE annotations
)

include(ECMGeneratePriFile)
ecm_generate_pri_file(BASE_NAME Kollage LIB_NAME Kollage DEPS "core qml quick" FILENAME_VAR PRI_FILENAME )

install(TARGETS Kollage EXPORT KollageTargets ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})
install(FILES ${Kollage_FORWARDING_HEADERS}
    DESTINATION ${Kollage_INSTALL_INCLUDEDIR}/Kollage
    COMPONENT Devel
)
install(
    FILES
        ${Kollage_HEADERS}
        ${CMAKE_CURRENT_BINARY_DIR}/kollage_export.h
    DESTINATION ${Kollage_INSTALL_INCLUDEDIR}/kollage
    COMPONENT Devel
)
install(FILES ${PRI_FILENAME} DESTINATION ${ECM_MKSPECS_INSTALL_DIR})
