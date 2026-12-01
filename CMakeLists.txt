cmake_minimum_required(VERSION 3.24)

option(PURRMO_ENABLE_CUDA "Enable NVIDIA CUDA acceleration when CUDA Toolkit is present" ON)
option(PURRMO_CUDA_PORTABLE "Compile portable multi-arch CUDA SASS/PTX instead of host-native GPU only" OFF)
option(PURRMO_BUILD_TESTS "Build the PurrMo automated test suite" ON)

project(PurrMo VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

include(GNUInstallDirs)

set(PURRMO_USE_CUDA FALSE)
if(PURRMO_ENABLE_CUDA)
    if(NOT DEFINED CMAKE_CUDA_COMPILER)
        if(EXISTS "/opt/cuda/bin/nvcc")
            set(CMAKE_CUDA_COMPILER "/opt/cuda/bin/nvcc")
        elseif(EXISTS "/usr/local/cuda/bin/nvcc")
            set(CMAKE_CUDA_COMPILER "/usr/local/cuda/bin/nvcc")
        endif()
    endif()

    include(CheckLanguage)
    check_language(CUDA)
    if(CMAKE_CUDA_COMPILER)
        if(NOT DEFINED CMAKE_CUDA_ARCHITECTURES)
            if(PURRMO_CUDA_PORTABLE OR NOT EXISTS "/dev/nvidiactl")
                set(CMAKE_CUDA_ARCHITECTURES "75;80;86;89")
            else()
                set(CMAKE_CUDA_ARCHITECTURES "native")
            endif()
        endif()
        set(CMAKE_CUDA_STANDARD 17)
        set(CMAKE_CUDA_STANDARD_REQUIRED ON)
        enable_language(CUDA)
        find_package(CUDAToolkit QUIET)
        if(CUDAToolkit_FOUND)
            set(PURRMO_USE_CUDA TRUE)
        endif()
    endif()
endif()

find_package(Qt6 REQUIRED COMPONENTS
    Core
    Gui
    OpenGL
    Network
    Qml
    Quick
    QuickControls2
    Multimedia
    DBus
)
find_package(Qt6 QUIET COMPONENTS QuickShapes Test)
find_package(PkgConfig REQUIRED)

pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
    libavformat
    libavcodec
    libavutil
    libswscale
    libswresample
)
pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)

set(PURRMO_CORE_SOURCES
    src/models/purrmo_types.h
    src/models/output_resolution_helper.h
    src/models/output_resolution_helper.cpp
    src/models/frame_rate_scheduler.h
    src/models/frame_rate_scheduler.cpp
    src/models/render_progress_tracker.h
    src/models/render_progress_tracker.cpp
    src/models/render_queue_operations.h
    src/engine/video_warp_engine.h
    src/engine/video_warp_factory.cpp
    src/engine/cuda_optical_flow.cuh
    src/engine/gl_compute_warp_engine.h
    src/engine/gl_compute_warp_engine.cpp
    src/engine/cpu_optical_flow_engine.h
    src/engine/cpu_optical_flow_engine.cpp
    src/engine/device_hardware_inspector.h
    src/engine/device_hardware_inspector.cpp
    src/engine/sample_cat_clip_generator.h
    src/engine/sample_cat_clip_generator.cpp
    src/engine/media_export_helper.h
    src/engine/media_export_helper.cpp
    src/engine/slowmo_video_processor.h
    src/engine/slowmo_video_processor.cpp
    src/data/clip_repository.h
    src/data/clip_repository.cpp
    src/service/linux_notifications.h
    src/service/linux_notifications.cpp
    src/service/portal_file_picker.h
    src/service/portal_file_picker.cpp
    src/service/render_controller.h
    src/service/render_controller.cpp
    src/viewmodel/purrmo_viewmodel.h
    src/viewmodel/purrmo_viewmodel.cpp
    src/ui/rounded_image_item.h
    src/ui/rounded_image_item.cpp
)

if(PURRMO_USE_CUDA)
    list(APPEND PURRMO_CORE_SOURCES src/engine/cuda_optical_flow.cu)
endif()

add_library(purrmo_core STATIC ${PURRMO_CORE_SOURCES})

target_include_directories(purrmo_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(purrmo_core PUBLIC
    PURRMO_HAS_CUDA=$<BOOL:${PURRMO_USE_CUDA}>
)

target_link_libraries(purrmo_core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::OpenGL
    Qt6::Network
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::Multimedia
    Qt6::DBus
    PkgConfig::FFMPEG
    PkgConfig::SQLITE3
)

if(TARGET Qt6::QuickShapes)
    target_link_libraries(purrmo_core PUBLIC Qt6::QuickShapes)
endif()

if(PURRMO_USE_CUDA)
    if(TARGET CUDA::cudart_static)
        target_link_libraries(purrmo_core PUBLIC CUDA::cudart_static)
    else()
        target_link_libraries(purrmo_core PUBLIC CUDA::cudart)
    endif()
    message(STATUS "PurrMo: NVIDIA CUDA acceleration ENABLED (arch=${CMAKE_CUDA_ARCHITECTURES}) + OpenGL Compute + CPU DIS")
else()
    message(STATUS "PurrMo: CUDA Toolkit not enabled — building universal OpenGL 4.3 Compute + VA-API/QSV/NVENC/x264 + CPU DIS edition")
endif()

add_executable(purrmo
    src/main.cpp
    src/resources.qrc
)
target_link_libraries(purrmo PRIVATE purrmo_core)

if(PURRMO_BUILD_TESTS AND TARGET Qt6::Test)
    add_executable(purrmo_tests
        tests/purrmo_tests.cpp
        src/resources.qrc
    )
    target_link_libraries(purrmo_tests PRIVATE
        purrmo_core
        Qt6::Test
    )
endif()

install(TARGETS purrmo
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(FILES pkgbuild/purrmo.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
)
install(FILES assets/purrmo.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
)
install(FILES LICENSE
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/purrmo
)
