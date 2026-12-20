cmake_minimum_required(VERSION 3.20)

# Without a build type, CMake compiles with no optimisation and links vcpkg's
# debug libraries, which makes the per-pixel work on the UI thread several
# times slower. Default to an optimised build that keeps debug info; pass
# -DCMAKE_BUILD_TYPE=Debug for an unoptimised one. This has to come before
# project(), where vcpkg's toolchain chooses between its debug and release
# libraries. Multi-config generators (Visual Studio) pick the configuration
# at build time and are left alone.
get_property(isMultiConfig GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT CMAKE_BUILD_TYPE AND NOT isMultiConfig)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING
        "Build type: Debug, Release, RelWithDebInfo or MinSizeRel" FORCE)
endif()

project(GPUtopia2 CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# --- Dependencies via vcpkg ---
find_package(OpenGL REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(OpenCL REQUIRED)
find_package(glad CONFIG REQUIRED)
find_package(tinyfiledialogs CONFIG REQUIRED)
find_package(Stb REQUIRED)

# Everything except main(), so the tests can link the same code as the app.
set(CORE_SOURCES
    GPUtopia2/display.cpp
    GPUtopia2/app_menu.cpp
    GPUtopia2/blue_noise.cpp
    GPUtopia2/compositor.cpp
    GPUtopia2/layer_manager.cpp
    GPUtopia2/layer_scheduler.cpp
    GPUtopia2/layer_sync.cpp
    GPUtopia2/viewport_input.cpp
    GPUtopia2/cl_core.cpp
    GPUtopia2/cl_fractal.cpp
    GPUtopia2/cl_handler.cpp
    GPUtopia2/cl_error_window.cpp
    GPUtopia2/clipboard.cpp
    GPUtopia2/clipboard_ops.cpp
    GPUtopia2/color.cpp
    GPUtopia2/cubic_spline.cpp
    GPUtopia2/element_browser.cpp
    GPUtopia2/fileOperations.cpp
    GPUtopia2/flameRenderSettings.cpp
    GPUtopia2/formula_switch.cpp
    GPUtopia2/settingsPanels.cpp
    GPUtopia2/fractal_navigation.cpp
    GPUtopia2/fragment_parser.cpp
    GPUtopia2/gradient.cpp
    GPUtopia2/gradient_ugr.cpp
    GPUtopia2/gradient_browser.cpp
    GPUtopia2/gpu_worker.cpp
    GPUtopia2/gradientWindow.cpp
    GPUtopia2/history.cpp
    GPUtopia2/stack_file.cpp
    GPUtopia2/imageSettings.cpp
    GPUtopia2/info.cpp
    GPUtopia2/multi_edit.cpp
    GPUtopia2/param_explorer.cpp
    GPUtopia2/sampling.cpp
    GPUtopia2/selectFile.cpp
    GPUtopia2/test_gradients.cpp
)

add_library(GPUtopia2Core STATIC ${CORE_SOURCES})

target_include_directories(GPUtopia2Core PUBLIC
    GPUtopia2
    ${Stb_INCLUDE_DIR}
)

target_link_libraries(GPUtopia2Core PUBLIC
    OpenGL::GL
    glfw
    imgui::imgui
    OpenCL::OpenCL
    glad::glad
    tinyfiledialogs::tinyfiledialogs
)

if(WIN32)
    target_link_libraries(GPUtopia2Core PUBLIC user32)
elseif(UNIX AND NOT APPLE)
    find_package(X11)
    if(X11_FOUND)
        target_link_libraries(GPUtopia2Core PUBLIC X11::X11)
        target_compile_definitions(GPUtopia2Core PRIVATE GPUTOPIA_HAS_X11)
    endif()
endif()

# The app icon is compiled into the executable and set as the window icon.
# On Windows the resource script also gives the .exe file the icon; on Linux
# the file manager and panel take it from a desktop entry (see below).
set(APP_ICON ${CMAKE_CURRENT_SOURCE_DIR}/GPUtopia2/lincantea_256.png)
set(APP_ICON_SOURCE ${CMAKE_CURRENT_BINARY_DIR}/generated/app_icon_data.cpp)
add_custom_command(
    OUTPUT ${APP_ICON_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${APP_ICON} -DOUTPUT=${APP_ICON_SOURCE} -DSYMBOL=appIconPng
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake
    DEPENDS ${APP_ICON} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake
    COMMENT "Embedding app icon"
    VERBATIM
)

add_executable(${PROJECT_NAME} GPUtopia2/main.cpp ${APP_ICON_SOURCE})
if(WIN32)
    target_sources(${PROJECT_NAME} PRIVATE GPUtopia2/appicon.rc)
    # Use the Windows GUI subsystem so double-clicking the .exe does not open
    # a console window. Keep main() as the entry point on MSVC-ABI toolchains
    # (MinGW's CRT automatically wraps main() under -mwindows).
    set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE TRUE)
    if(MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
        target_link_options(${PROJECT_NAME} PRIVATE "LINKER:/ENTRY:mainCRTStartup")
    endif()
endif()
target_link_libraries(${PROJECT_NAME} PRIVATE GPUtopia2Core)

# Copy runtime assets to the build directory
set(ASSET_FILES
    GPUtopia2/segoeui.ttf
    GPUtopia2/DroidSansMono.ttf
    GPUtopia2/default.clf
)
foreach(ASSET ${ASSET_FILES})
    get_filename_component(ASSET_NAME ${ASSET} NAME)
    configure_file(${ASSET} ${CMAKE_CURRENT_BINARY_DIR}/${ASSET_NAME} COPYONLY)
endforeach()

# Keep clFragments in the build directory in sync on every build (not just at
# configure time) so edits to OpenCL helper/kernel/coloring fragments take
# effect immediately for both the app and tests.
file(COPY GPUtopia2/clFragments DESTINATION ${CMAKE_CURRENT_BINARY_DIR})
add_custom_target(sync_cl_fragments ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/GPUtopia2/clFragments
        ${CMAKE_CURRENT_BINARY_DIR}/clFragments
    COMMENT "Syncing clFragments to build directory"
    VERBATIM
)
add_dependencies(GPUtopia2Core sync_cl_fragments)

# --- Desktop entry (Linux) ---
# An ELF file has no icon of its own: panels, menus and file managers take it
# from a .desktop file that matches the window's WM_CLASS (set in main.cpp).
# `cmake --build . --target desktop-entry` installs a launcher for this build
# and the icon under $XDG_DATA_HOME (~/.local/share); `remove-desktop-entry`
# takes them out again.
if(UNIX AND NOT APPLE)
    if(DEFINED ENV{XDG_DATA_HOME} AND NOT "$ENV{XDG_DATA_HOME}" STREQUAL "")
        set(USER_DATA_DIR "$ENV{XDG_DATA_HOME}")
    else()
        set(USER_DATA_DIR "$ENV{HOME}/.local/share")
    endif()
    set(DESKTOP_FILE ${CMAKE_CURRENT_BINARY_DIR}/gputopia2.desktop)
    file(GENERATE OUTPUT ${DESKTOP_FILE} INPUT ${CMAKE_CURRENT_SOURCE_DIR}/GPUtopia2/gputopia2.desktop.in)
    set(DESKTOP_DIR ${USER_DATA_DIR}/applications)
    set(ICON_THEME_DIR ${USER_DATA_DIR}/icons/hicolor)
    set(ICON_DIR ${ICON_THEME_DIR}/256x256/apps)
    # If the user icon directory has a cache, GTK trusts it and does not see
    # a new icon until the cache is rebuilt.
    find_program(GTK_UPDATE_ICON_CACHE gtk-update-icon-cache)
    set(REFRESH_ICON_CACHE "")
    if(GTK_UPDATE_ICON_CACHE)
        set(REFRESH_ICON_CACHE COMMAND ${GTK_UPDATE_ICON_CACHE} -q -f -t ${ICON_THEME_DIR})
    endif()
    add_custom_target(desktop-entry
        COMMAND ${CMAKE_COMMAND} -E make_directory ${DESKTOP_DIR} ${ICON_DIR}
        COMMAND ${CMAKE_COMMAND} -E copy ${DESKTOP_FILE} ${DESKTOP_DIR}/gputopia2.desktop
        COMMAND ${CMAKE_COMMAND} -E copy ${APP_ICON} ${ICON_DIR}/gputopia2.png
        ${REFRESH_ICON_CACHE}
        COMMAND ${CMAKE_COMMAND} -E echo "Installed ${DESKTOP_DIR}/gputopia2.desktop and ${ICON_DIR}/gputopia2.png"
        DEPENDS ${PROJECT_NAME}
        VERBATIM
    )
    add_custom_target(remove-desktop-entry
        COMMAND ${CMAKE_COMMAND} -E rm -f ${DESKTOP_DIR}/gputopia2.desktop ${ICON_DIR}/gputopia2.png
        ${REFRESH_ICON_CACHE}
        VERBATIM
    )
endif()

# --- Tests ---
# They need an OpenCL device and run in the build directory, where the
# clFragments copy is. Run with `ctest` or `ctest --output-on-failure`.
option(GPUTOPIA2_BUILD_TESTS "Build the tests" ON)
if(GPUTOPIA2_BUILD_TESTS)
    enable_testing()
    add_executable(scheduler_test tests/scheduler_test.cpp)
    target_link_libraries(scheduler_test PRIVATE GPUtopia2Core)
    add_test(NAME scheduler COMMAND scheduler_test
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    # exit code 77: no usable OpenCL device
    set_tests_properties(scheduler PROPERTIES SKIP_RETURN_CODE 77)

    # Fragment parser goldens: runs on the fragments in the source tree, needs
    # no GPU. After an intended parser change, review the diff and run
    # `cmake --build . --target update-fragment-goldens`.
    add_executable(fragment_golden_test tests/fragment_golden_test.cpp)
    target_link_libraries(fragment_golden_test PRIVATE GPUtopia2Core)
    set(FRAGMENT_GOLDEN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/tests/golden)
    add_test(NAME fragment_golden
        COMMAND fragment_golden_test ${FRAGMENT_GOLDEN_DIR}
            --actual-dir ${CMAKE_CURRENT_BINARY_DIR}/golden-actual
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/GPUtopia2)
    # GPU compositor against a CPU reference; needs an OpenGL context
    add_executable(compositor_test tests/compositor_test.cpp)
    target_link_libraries(compositor_test PRIVATE GPUtopia2Core)
    add_test(NAME compositor COMMAND compositor_test WORKING_DIRECTORY )
    set_tests_properties(compositor PROPERTIES SKIP_RETURN_CODE 77)
    # Gradient math and node-editing tests (needs no GPU)
    add_executable(gradient_test tests/gradient_test.cpp)
    target_link_libraries(gradient_test PRIVATE GPUtopia2Core)
    add_test(NAME gradient COMMAND gradient_test)

    # Ultra Fractal .ugr gradient import/export and browser state tests (needs no GPU)
    add_executable(ugr_gradient_test tests/ugr_gradient_test.cpp)
    target_link_libraries(ugr_gradient_test PRIVATE GPUtopia2Core)
    add_test(NAME ugr_gradient COMMAND ugr_gradient_test)

    # Parameter explorer math, parameter read/write, and preview sizing tests (needs no GPU)
    add_executable(param_explorer_test tests/param_explorer_test.cpp)
    target_link_libraries(param_explorer_test PRIVATE GPUtopia2Core)
    add_test(NAME param_explorer COMMAND param_explorer_test)

    # Layer group operations, drag-and-drop, history, and serialization tests
    add_executable(layer_groups_test tests/layer_groups_test.cpp)
    target_link_libraries(layer_groups_test PRIVATE GPUtopia2Core)
    add_test(NAME layer_groups COMMAND layer_groups_test)
    set_tests_properties(layer_groups PROPERTIES SKIP_RETURN_CODE 77)

    # Focus-aware copy/paste serialization, compatibility rules, and image encoding tests
    add_executable(clipboard_test tests/clipboard_test.cpp)
    target_link_libraries(clipboard_test PRIVATE GPUtopia2Core)
    add_test(NAME clipboard COMMAND clipboard_test
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/GPUtopia2)

    # Render timer elapsed, estimation, pause/resume, and duration formatting tests (needs no GPU)
    add_executable(render_timer_test tests/render_timer_test.cpp)
    target_link_libraries(render_timer_test PRIVATE GPUtopia2Core)
    add_test(NAME render_timer COMMAND render_timer_test)

    # Event-driven frame pacer and VSync fallback tests (needs no GPU)
    add_executable(frame_pacer_test tests/frame_pacer_test.cpp)
    target_link_libraries(frame_pacer_test PRIVATE GPUtopia2Core)
    add_test(NAME frame_pacer COMMAND frame_pacer_test)

    # Viewport DPI-exempt sizing, discrete zoom ladder, title formatting, and scroll math (needs no GPU)
    add_executable(viewport_input_test tests/viewport_input_test.cpp)
    target_link_libraries(viewport_input_test PRIVATE GPUtopia2Core)
    add_test(NAME viewport_input COMMAND viewport_input_test)

    # Multi-layer selection, fragment/mapping matching, shared values, and numeric parsing tests
    add_executable(multi_edit_test tests/multi_edit_test.cpp)
    target_link_libraries(multi_edit_test PRIVATE GPUtopia2Core)
    add_test(NAME multi_edit COMMAND multi_edit_test)
    set_tests_properties(multi_edit PROPERTIES SKIP_RETURN_CODE 77)

    # Parameter default tracking, double-click reset, and Reset Parameters UI tests (needs no GPU)
    add_executable(param_reset_test tests/param_reset_test.cpp)
    target_link_libraries(param_reset_test PRIVATE GPUtopia2Core)
    add_test(NAME param_reset COMMAND param_reset_test
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/GPUtopia2)

    # Multi-entry .cl fragments, .clf parameter collections, and element browser tests (needs no GPU)
    add_executable(multi_formula_browser_test tests/multi_formula_browser_test.cpp)
    target_link_libraries(multi_formula_browser_test PRIVATE GPUtopia2Core)
    add_test(NAME multi_formula_browser COMMAND multi_formula_browser_test
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/GPUtopia2)

    # __switch: parsing, validation error messages, switched fractal construction, and multi-doc titles
    add_executable(formula_switch_test tests/formula_switch_test.cpp)
    target_link_libraries(formula_switch_test PRIVATE GPUtopia2Core)
    add_test(NAME formula_switch COMMAND formula_switch_test
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/GPUtopia2)

    add_custom_target(update-fragment-goldens
        COMMAND fragment_golden_test ${FRAGMENT_GOLDEN_DIR} --update
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/GPUtopia2
        VERBATIM)
endif()

# --- Benchmarks ---
option(GPUTOPIA2_BUILD_BENCHMARKS "Build the headless benchmark runner" ON)
if(GPUTOPIA2_BUILD_BENCHMARKS)
    add_executable(fractal_bench benchmarks/fractal_bench.cpp)
    target_link_libraries(fractal_bench PRIVATE GPUtopia2Core)
endif()
