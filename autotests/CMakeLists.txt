# SPDX-FileCopyrightText: 2025 Carl Schwan <carl@carlschwan.eu>
# SPDX-License-Identifier: BSD-2-Clause

find_package(Qt6 ${REQUIRED_QT_VERSION} CONFIG REQUIRED Test)

add_executable(stackblurtest_bin
    stackblurtest_helpers.h
    stackblurtest.cpp
    ../src/annotations/stackblur.cpp
)
# needed to compile with Highway's dynamic dispatch
target_include_directories(stackblurtest_bin PRIVATE ../src/annotations)
target_link_libraries(stackblurtest_bin PRIVATE Qt::Test Qt::Gui Qt::Concurrent hwy::hwy)
ecm_mark_as_test(stackblurtest_bin)
add_test(NAME stackblurtest COMMAND stackblurtest_bin)
# Timeout after 10 seconds in case it hangs.
set_tests_properties(stackblurtest PROPERTIES TIMEOUT 10)
add_executable(annotationmodeltest_bin annotationmodeltest.cpp)
target_link_libraries(annotationmodeltest_bin PRIVATE Qt::Test Qt::Quick Kollage)
ecm_mark_as_test(annotationmodeltest_bin)
add_test(NAME annotationmodeltest COMMAND annotationmodeltest_bin)
set_tests_properties(annotationmodeltest PROPERTIES TIMEOUT 10 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(annotationviewporttest_bin annotationviewporttest.cpp)
target_include_directories(annotationviewporttest_bin PRIVATE ../src/annotations)
target_link_libraries(annotationviewporttest_bin PRIVATE Qt::Test Qt::Quick Kollage)
ecm_mark_as_test(annotationviewporttest_bin)
add_test(NAME annotationviewporttest COMMAND annotationviewporttest_bin)
set_tests_properties(annotationviewporttest PROPERTIES TIMEOUT 20 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Grabs what the viewport draws, so it renders with the software backend, which needs no GPU.
add_executable(annotationviewportrendertest_bin annotationviewportrendertest.cpp)
target_include_directories(annotationviewportrendertest_bin PRIVATE ../src/annotations)
target_link_libraries(annotationviewportrendertest_bin PRIVATE Qt::Test Qt::Quick Kollage)
ecm_mark_as_test(annotationviewportrendertest_bin)
add_test(NAME annotationviewportrendertest COMMAND annotationviewportrendertest_bin)
set_tests_properties(annotationviewportrendertest PROPERTIES TIMEOUT 20 ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_SCALE_FACTOR=1")

# Traits are internal to the library, so the helpers are compiled into the test directly.
add_executable(annotationtraitstest_bin
    annotationtraitstest.cpp
    ../src/annotations/traits.cpp
    ../src/annotations/stackblur.cpp
)
target_include_directories(annotationtraitstest_bin PRIVATE ../src/annotations)
target_link_libraries(annotationtraitstest_bin PRIVATE Qt::Test Qt::Quick Qt::Concurrent hwy::hwy Kollage)
ecm_mark_as_test(annotationtraitstest_bin)
add_test(NAME annotationtraitstest COMMAND annotationtraitstest_bin)
set_tests_properties(annotationtraitstest PROPERTIES TIMEOUT 10 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ImageDocument and its commands are not exported, so the test compiles them directly.
add_executable(imagedocumenttest_bin
    imagedocumenttest.cpp
    ../src/imagedocument.cpp
    ../src/commands/undocommand.cpp
    ../src/commands/cropcommand.cpp
    ../src/commands/mirrorcommand.cpp
    ../src/commands/resizecommand.cpp
    ../src/commands/rotatecommand.cpp
)
target_include_directories(imagedocumenttest_bin PRIVATE ../src)
target_link_libraries(imagedocumenttest_bin PRIVATE Qt::Test Qt::Gui Qt::Qml)
ecm_mark_as_test(imagedocumenttest_bin)
add_test(NAME imagedocumenttest COMMAND imagedocumenttest_bin)
set_tests_properties(imagedocumenttest PROPERTIES TIMEOUT 10 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")


add_executable(stackblurbenchmark_bin
    stackblurtest_helpers.h
    stackblurbenchmark.cpp
    ../src/annotations/stackblur.cpp
)
# needed to compile with Highway's dynamic dispatch
target_include_directories(stackblurbenchmark_bin PRIVATE ../src/annotations)
target_link_libraries(stackblurbenchmark_bin PRIVATE Qt::Test Qt::Gui Qt::Concurrent hwy::hwy)
# Enable benchmark specific features
target_compile_definitions(stackblurbenchmark_bin PRIVATE STACKBLURBENCHMARK)
ecm_mark_as_test(stackblurbenchmark_bin)
# Run the benchmarks with just 1 iteration during CI, so we known it works
# Run the binary manually if you want to do a heavier test.
add_test(NAME stackblurbenchmark_smoketest COMMAND stackblurbenchmark_bin "-iterations" "1")
# Timeout after 10 seconds in case it hangs.
# Limit smoketest variables to small sizes to keep it fast.
set_tests_properties(stackblurbenchmark_smoketest PROPERTIES TIMEOUT 10 ENVIRONMENT "STACKBLURBENCHMARK_RESOLUTION=min;STACKBLURBENCHMARK_RADIUS=min")
