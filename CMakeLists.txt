cmake_minimum_required(VERSION 3.16)

project(now2mix VERSION 0.1.7 LANGUAGES CXX)

add_compile_definitions(
    APP_VERSION="${PROJECT_VERSION}"
    APP_VER_MAJOR=${PROJECT_VERSION_MAJOR}
    APP_VER_MINOR=${PROJECT_VERSION_MINOR}
    APP_VER_PATCH=${PROJECT_VERSION_PATCH}
)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOUIC_SEARCH_PATHS "${CMAKE_SOURCE_DIR}/src/ui")
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# now2sdk
if(WIN32 OR MINGW OR CMAKE_SYSTEM_NAME STREQUAL "Windows")
    if(DEFINED NOW2SDK_DIR AND EXISTS "${NOW2SDK_DIR}")
        set(SDK_DIR "${NOW2SDK_DIR}")
    else()
        set(SDK_DIR "${CMAKE_SOURCE_DIR}/win_SDK")
    endif()

    if(EXISTS "${SDK_DIR}/libnow2sdk.dll.a")
        set(LML_LIB "${SDK_DIR}/libnow2sdk.dll.a")
    else()
        set(LML_LIB "${SDK_DIR}/now2sdk.dll")
    endif()

    if(EXISTS "${SDK_DIR}/libnow2sdk_qt.dll.a")
        set(LML_QT_LIB "${SDK_DIR}/libnow2sdk_qt.dll.a")
    elseif(EXISTS "${SDK_DIR}/now2sdk_qt.dll")
        set(LML_QT_LIB "${SDK_DIR}/now2sdk_qt.dll")
    endif()

    link_directories("${SDK_DIR}")
elseif(APPLE)
    if(DEFINED NOW2SDK_DIR AND EXISTS "${NOW2SDK_DIR}")
        set(SDK_DIR "${NOW2SDK_DIR}")
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64" AND EXISTS "${CMAKE_SOURCE_DIR}/macos_SDKarm")
        set(SDK_DIR "${CMAKE_SOURCE_DIR}/macos_SDKarm")
    elseif(EXISTS "${CMAKE_SOURCE_DIR}/macos_SDKintel")
        set(SDK_DIR "${CMAKE_SOURCE_DIR}/macos_SDKintel")
    else()
        set(SDK_DIR "${CMAKE_SOURCE_DIR}/macos_SDK")
    endif()
    link_directories("${SDK_DIR}")
    set(LML_LIB "${SDK_DIR}/libnow2sdk.dylib")
    if(NOT EXISTS "${LML_LIB}")
        message(FATAL_ERROR "now2sdk library not found in ${SDK_DIR}")
    endif()
    if(EXISTS "${SDK_DIR}/libnow2sdk_qt.dylib")
        set(LML_QT_LIB "${SDK_DIR}/libnow2sdk_qt.dylib")
    endif()
else()
    if(DEFINED NOW2SDK_DIR AND EXISTS "${NOW2SDK_DIR}")
        set(SDK_DIR "${NOW2SDK_DIR}")
    else()
        set(SDK_DIR "${CMAKE_SOURCE_DIR}/linux_SDK")
    endif()
    link_directories("${SDK_DIR}")

    if(EXISTS "${SDK_DIR}/libnow2sdk.so")
        set(LML_LIB "${SDK_DIR}/libnow2sdk.so")
    elseif(EXISTS "${SDK_DIR}/libnow2sdk.so.0.2.2")
        set(LML_LIB "${SDK_DIR}/libnow2sdk.so.0.2.2")
    else()
        set(LML_LIB "now2sdk")
    endif()

    if(EXISTS "${SDK_DIR}/libnow2sdk_qt.so")
        set(LML_QT_LIB "${SDK_DIR}/libnow2sdk_qt.so")
    endif()
endif()

# Qt
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS
    Widgets
    OpenGLWidgets
    OpenGL
    Network
    Svg
)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS
    Widgets
    OpenGLWidgets
    OpenGL
    Network
    Svg
)

# Sources
set(PROJECT_SOURCES
    src/main.cpp
    src/core/CgPackage.h
    src/core/CgPackage.cpp
    src/core/GfxSequenceLoader.h
    src/core/GfxSequenceLoader.cpp
    src/core/ChannelStrip.h
    src/core/ChannelStrip.cpp
    src/core/BroadcastEngine.h
    src/core/BroadcastEngine.cpp
    src/core/ProcessResourceMonitor.h
    src/core/ProcessResourceMonitor.cpp
    src/ui/SplashWidget.h
    src/ui/SplashWidget.cpp
    src/ui/SplashWidget.ui
    src/ui/AddInputDialog.h
    src/ui/AddInputDialog.cpp
    src/ui/AddInputDialog.ui
    src/ui/CgEditorDialog.h
    src/ui/CgEditorDialog.cpp
    src/ui/CgEditorDialog.ui
    src/ui/AudioSettingsDialog.h
    src/ui/AudioSettingsDialog.cpp
    src/ui/AudioSettingsDialog.ui
    src/ui/ChannelCardWidget.h
    src/ui/ChannelCardWidget.cpp
    src/ui/ChannelCardWidget.ui
    src/ui/SoundcraftFaderWell.h
    src/ui/SubChannelMixerDialog.h
    src/ui/SubChannelMixerDialog.cpp
    src/ui/SubChannelMixerDialog.ui
    src/ui/AudioStripWidget.h
    src/ui/AudioStripWidget.cpp
    src/ui/AudioStripWidget.ui
    src/ui/ChannelSettingsDialog.h
    src/ui/ChannelSettingsDialog.cpp
    src/ui/ChannelSettingsDialog.ui
    src/ui/OutputSettingsDialog.h
    src/ui/OutputSettingsDialog.cpp
    src/ui/OutputSettingsDialog.ui
    src/ui/DisplayOutputWindow.h
    src/ui/DisplayOutputWindow.cpp
    src/ui/DisplayOutputWindow.ui
    src/ui/MultiviewScopesDialog.h
    src/ui/MultiviewScopesDialog.cpp
    src/ui/MultiviewScopesDialog.ui
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
    src/ui/MainWindow.ui
    src/core/AppUpdater.h
    src/core/AppUpdater.cpp
    src/ui/UpdateDialog.h
    src/ui/UpdateDialog.cpp
    src/ui/UpdateDialog.ui
    resources.qrc
)

if(WIN32 OR MINGW OR CMAKE_SYSTEM_NAME STREQUAL "Windows")
    list(APPEND PROJECT_SOURCES now2mix.rc)
endif()

# Executable
if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(now2mix
        MANUAL_FINALIZATION
        ${PROJECT_SOURCES}
    )
else()
    add_executable(now2mix
        ${PROJECT_SOURCES}
    )
endif()

# Includes & linking
target_include_directories(now2mix PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
    ${SDK_DIR}/header
    ${CMAKE_SOURCE_DIR}
)

target_link_libraries(now2mix PRIVATE
    Qt${QT_VERSION_MAJOR}::Widgets
    Qt${QT_VERSION_MAJOR}::OpenGLWidgets
    Qt${QT_VERSION_MAJOR}::OpenGL
    Qt${QT_VERSION_MAJOR}::Network
    Qt${QT_VERSION_MAJOR}::Svg
    ${LML_LIB}
    ${LML_QT_LIB}
)

if(WIN32 OR MINGW OR CMAKE_SYSTEM_NAME STREQUAL "Windows")
    set_target_properties(now2mix PROPERTIES
        OUTPUT_NAME "now2mix"
        WIN32_EXECUTABLE TRUE
    )
    if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "MinSizeRel")
        target_compile_options(now2mix PRIVATE "-fvisibility=hidden")
        target_link_options(now2mix PRIVATE "-s")
    endif()

    # Windows bundle
    if(CMAKE_CROSSCOMPILING)
        add_custom_command(TARGET now2mix POST_BUILD
            COMMAND /bin/bash ${CMAKE_SOURCE_DIR}/deploy_win_libs.sh $<TARGET_FILE_DIR:now2mix>/now2mix ${SDK_DIR} ${CMAKE_SOURCE_DIR}/win_deps/mingw64 $<TARGET_FILE:now2mix> ${CMAKE_SOURCE_DIR}/icon-mix.png
        )
    else()
        find_program(WINDEPLOYQT_EXECUTABLE windeployqt HINTS "${_qt_bin_dir}")
        add_custom_command(TARGET now2mix POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:now2mix>/now2mix"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:now2mix>" "$<TARGET_FILE_DIR:now2mix>/now2mix/"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/icon-mix.png" "$<TARGET_FILE_DIR:now2mix>/now2mix/"
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${SDK_DIR}" "$<TARGET_FILE_DIR:now2mix>/now2mix"
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/templates" "$<TARGET_FILE_DIR:now2mix>/now2mix/templates"
            COMMAND ${CMAKE_COMMAND} -E rm -rf "$<TARGET_FILE_DIR:now2mix>/now2mix/header" "$<TARGET_FILE_DIR:now2mix>/now2mix/now2sdk.net.dll" "$<TARGET_FILE_DIR:now2mix>/now2mix/now2sdk_gtk.dll"
        )
        if(WINDEPLOYQT_EXECUTABLE)
            add_custom_command(TARGET now2mix POST_BUILD
                COMMAND "${WINDEPLOYQT_EXECUTABLE}" --no-translations --no-compiler-runtime "$<TARGET_FILE_DIR:now2mix>/now2mix/now2mix.exe"
            )
        endif()
    endif()
elseif(APPLE)
    set_target_properties(now2mix PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "now2mix"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.now2media.now2mix"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        INSTALL_RPATH "@executable_path/../Frameworks"
        BUILD_WITH_INSTALL_RPATH TRUE
    )
    target_link_libraries(now2mix PRIVATE "-framework IOKit" "-framework CoreFoundation")
    if(EXISTS "${CMAKE_SOURCE_DIR}/templates")
        add_custom_command(TARGET now2mix POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:now2mix>/Resources/templates"
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/templates" "$<TARGET_BUNDLE_CONTENT_DIR:now2mix>/Resources/templates"
        )
    endif()
else()
    # Use RPATH so nested plugin dependencies resolve from the bundle directory
    target_link_options(now2mix PRIVATE "-Wl,--disable-new-dtags" "-Wl,-rpath-link,${SDK_DIR}:$<TARGET_FILE_DIR:Qt${QT_VERSION_MAJOR}::Core>")
    target_link_libraries(now2mix PRIVATE "-Wl,--no-as-needed" Qt${QT_VERSION_MAJOR}::OpenGLWidgets Qt${QT_VERSION_MAJOR}::OpenGL "-Wl,--as-needed" ${CMAKE_DL_LIBS})

    # RPATH settings
    set_target_properties(now2mix PROPERTIES
        OUTPUT_NAME "now2mix.bin"
        SKIP_BUILD_RPATH FALSE
        BUILD_WITH_INSTALL_RPATH TRUE
        INSTALL_RPATH ""
        MACOSX_BUNDLE TRUE
        WIN32_EXECUTABLE FALSE
    )

    if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "MinSizeRel")
        target_compile_options(now2mix PRIVATE "-fvisibility=hidden")
        target_link_options(now2mix PRIVATE "-s")
    endif()

    # Linux launcher
    add_executable(now2mix_launcher launcher.cpp)
    set_target_properties(now2mix_launcher PROPERTIES OUTPUT_NAME "now2mix_launcher")

    add_dependencies(now2mix now2mix_launcher)

    # Desktop entry
    configure_file(
        ${CMAKE_SOURCE_DIR}/now2mix.desktop.in
        ${CMAKE_BINARY_DIR}/now2mix.desktop
        @ONLY
    )

    # Linux bundle & optional Win64 build
    add_custom_command(TARGET now2mix POST_BUILD
        COMMAND /bin/bash ${CMAKE_SOURCE_DIR}/deploy_linux_libs.sh $<TARGET_FILE_DIR:now2mix> ${SDK_DIR} ${CMAKE_SOURCE_DIR} $<TARGET_FILE:now2mix> $<TARGET_FILE:now2mix_launcher>
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/templates" "$<TARGET_FILE_DIR:now2mix>/templates"
    )
    option(AUTO_BUILD_WIN64 "Automatically trigger Windows cross-build from Linux post-build" ON)
    if(AUTO_BUILD_WIN64)
        add_custom_command(TARGET now2mix POST_BUILD
            COMMAND /bin/bash ${CMAKE_SOURCE_DIR}/build_win64.sh
        )
    endif()

    include(GNUInstallDirs)
    install(TARGETS now2mix
        BUNDLE DESTINATION .
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
endif()

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(now2mix)
endif()
