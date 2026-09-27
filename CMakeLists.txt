cmake_minimum_required(VERSION 3.20)
project(GPUtopia2 CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# --- Dependencies via vcpkg ---
find_package(OpenGL REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(OpenCL REQUIRED)
find_package(GLEW REQUIRED)
find_package(tinyfiledialogs CONFIG REQUIRED)
find_package(Stb REQUIRED)

# Everything except main(), so the tests can link the same code as the app.
set(CORE_SOURCES
    GPUtopia2/display.cpp
    GPUtopia2/app_menu.cpp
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
    GPUtopia2/color.cpp
    GPUtopia2/cubic_spline.cpp
    GPUtopia2/fileOperations.cpp
    GPUtopia2/flameRenderSettings.cpp
    GPUtopia2/settingsPanels.cpp
    GPUtopia2/fractal_navigation.cpp
    GPUtopia2/gradient.cpp
    GPUtopia2/gpu_worker.cpp
    GPUtopia2/gradientWindow.cpp
    GPUtopia2/history.cpp
    GPUtopia2/imageSettings.cpp
    GPUtopia2/info.cpp
    GPUtopia2/sampling.cpp
    GPUtopia2/selectFile.cpp
    GPUtopia2/test_gradients.cpp
)

add_library(GPUtopia2Core STATIC ${CORE_SOURCES})

target_include_directories(GPUtopia2Core PUBLIC
    GPUtopia2
    ${Stb_INCLUDE_DIR}
)

# GLEW includes GL/glu.h by default which may not be installed; we don't use GLU.
target_compile_definitions(GPUtopia2Core PUBLIC GLEW_NO_GLU)

target_link_libraries(GPUtopia2Core PUBLIC
    OpenGL::GL
    glfw
    imgui::imgui
    OpenCL::OpenCL
    GLEW::GLEW
    tinyfiledialogs::tinyfiledialogs
)

# The app icon is compiled into the executable, so the window icon does not
# depend on a file next to it. On Windows the resource script also gives the
# .exe file itself the icon.
set(APP_ICON ${CMAKE_CURRENT_SOURCE_DIR}/GPUtopia2/lincantea_256.ico)
set(APP_ICON_SOURCE ${CMAKE_CURRENT_BINARY_DIR}/generated/app_icon_data.cpp)
add_custom_command(
    OUTPUT ${APP_ICON_SOURCE}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${APP_ICON} -DOUTPUT=${APP_ICON_SOURCE} -DSYMBOL=appIconIco
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake
    DEPENDS ${APP_ICON} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake
    COMMENT "Embedding app icon"
    VERBATIM
)

add_executable(${PROJECT_NAME} GPUtopia2/main.cpp ${APP_ICON_SOURCE})
if(WIN32)
    target_sources(${PROJECT_NAME} PRIVATE GPUtopia2/appicon.rc)
endif()
target_link_libraries(${PROJECT_NAME} PRIVATE GPUtopia2Core)

# Copy runtime assets to the build directory
set(ASSET_FILES
    GPUtopia2/segoeui.ttf
    GPUtopia2/DroidSansMono.ttf
)
foreach(ASSET ${ASSET_FILES})
    get_filename_component(ASSET_NAME ${ASSET} NAME)
    configure_file(${ASSET} ${CMAKE_CURRENT_BINARY_DIR}/${ASSET_NAME} COPYONLY)
endforeach()

# Copy clFragments directory to build directory
file(COPY GPUtopia2/clFragments DESTINATION ${CMAKE_CURRENT_BINARY_DIR})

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
endif()
