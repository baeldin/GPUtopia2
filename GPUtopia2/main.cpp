// Dear ImGui: standalone example application for GLFW + OpenGL 3, using programmable pipeline
// (GLFW is a cross-platform general purpose library for handling windows, inputs, OpenGL/Vulkan/Metal graphics context creation, etc.)
// If you are new to Dear ImGui, read documentation from the docs/ folder + read the top of imgui.cpp.
// Read online: https://github.com/ocornut/imgui/tree/master/docs

#define  CL_TARGET_OPENCL_VERSION 210
#define  CL_HPP_TARGET_OPENCL_VERSION 210

#include <glad/glad.h>
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include <stdio.h>
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <thread>
#include <vector>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__)
#include <unistd.h>
#endif
#if defined(IMGUI_IMPL_OPENGL_ES2)
#include <GLES2/gl2.h>
#endif
#include <GLFW/glfw3.h> // Will drag system OpenGL headers
#include "display.h"
#include "frame_pacer.h"
#include "param_explorer.h"

// #define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

// [Win32] Our example includes a copy of glfw3.lib pre-compiled with VS2010 to maximize ease of testing and compatibility with old VS compilers.
// To link with VS2010-era libraries, VS2015+ requires linking with legacy_stdio_definitions.lib, which we do using this pragma.
// Your own project should not be affected, as you are likely to link with a newer binary of GLFW that is adequate for your version of Visual Studio.
#if defined(_MSC_VER) && (_MSC_VER >= 1900) && !defined(IMGUI_DISABLE_WIN32_FUNCTIONS)
#pragma comment(lib, "legacy_stdio_definitions")
#endif

static void GLErrorCallback(GLenum source, GLenum type, GLuint id,
    GLenum severity, GLsizei length,
    const GLchar* message,
    const void* userParam) {
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION) return;

    const char* severityStr = severity == GL_DEBUG_SEVERITY_NOTIFICATION
        ? "Notification"
        : severity == GL_DEBUG_SEVERITY_LOW ? "Low"
        : severity == GL_DEBUG_SEVERITY_MEDIUM ? "Med"
        : severity == GL_DEBUG_SEVERITY_HIGH ? "High"
        : "";
    fprintf(stderr, " -- GL: %s type = 0x%x, severity = %s, \n message = %s\n",
        (type == GL_DEBUG_TYPE_ERROR ? "** GL ERROR **" : ""), type,
        severityStr, message);
}

// The app icon (GPUtopia2/lincantea_256.png), compiled in by CMake.
extern const unsigned char appIconPng[];
extern const std::size_t appIconPng_size;

static void setWindowIcon(GLFWwindow* window)
{
    if (glfwGetPlatform() == GLFW_PLATFORM_WAYLAND)
        return;
    int width, height, channels;
    unsigned char* pixels = stbi_load_from_memory(appIconPng, int(appIconPng_size), &width, &height, &channels, 4);
    if (!pixels)
        return;
    GLFWimage image;
    image.width = width;
    image.height = height;
    image.pixels = pixels;
    glfwSetWindowIcon(window, 1, &image);
    stbi_image_free(pixels);
}

static void glfw_error_callback(int error, const char* description)
{
    fprintf(stderr, "Glfw Error %d: %s\n", error, description);
}

struct MainWindowEvents
{
    bool anyEvent = false;
    bool geometryChanged = false;
};

static MainWindowEvents g_winEvents;

static void installWakeCallbacks(GLFWwindow* window)
{
    // Installed before ImGui_ImplGlfw_InitForOpenGL(window, true) so ImGui
    // automatically chains to our input callbacks while leaving window-geometry
    // and refresh callbacks intact.
    glfwSetWindowPosCallback(window, [](GLFWwindow*, int, int) {
        g_winEvents.anyEvent = true;
        g_winEvents.geometryChanged = true;
    });
    glfwSetWindowSizeCallback(window, [](GLFWwindow*, int, int) {
        g_winEvents.anyEvent = true;
        g_winEvents.geometryChanged = true;
    });
    glfwSetFramebufferSizeCallback(window, [](GLFWwindow*, int, int) {
        g_winEvents.anyEvent = true;
        g_winEvents.geometryChanged = true;
    });
    glfwSetWindowRefreshCallback(window, [](GLFWwindow*) { g_winEvents.anyEvent = true; });
    glfwSetWindowCloseCallback(window, [](GLFWwindow*) { g_winEvents.anyEvent = true; });
    glfwSetWindowFocusCallback(window, [](GLFWwindow*, int) { g_winEvents.anyEvent = true; });
    glfwSetWindowIconifyCallback(window, [](GLFWwindow*, int) { g_winEvents.anyEvent = true; });
    glfwSetCursorPosCallback(window, [](GLFWwindow*, double, double) { g_winEvents.anyEvent = true; });
    glfwSetCursorEnterCallback(window, [](GLFWwindow*, int) { g_winEvents.anyEvent = true; });
    glfwSetMouseButtonCallback(window, [](GLFWwindow*, int, int, int) { g_winEvents.anyEvent = true; });
    glfwSetScrollCallback(window, [](GLFWwindow*, double, double) { g_winEvents.anyEvent = true; });
    glfwSetKeyCallback(window, [](GLFWwindow*, int, int, int, int) { g_winEvents.anyEvent = true; });
    glfwSetCharCallback(window, [](GLFWwindow*, unsigned int) { g_winEvents.anyEvent = true; });
    glfwSetDropCallback(window, [](GLFWwindow*, int, const char**) { g_winEvents.anyEvent = true; });
}

static double queryWindowMonitorRefreshHz(GLFWwindow* window)
{
    GLFWmonitor* bestMonitor = glfwGetWindowMonitor(window);
    if (!bestMonitor && glfwGetPlatform() != GLFW_PLATFORM_WAYLAND)
    {
        int wx = 0, wy = 0, ww = 0, wh = 0;
        glfwGetWindowPos(window, &wx, &wy);
        glfwGetWindowSize(window, &ww, &wh);
        int count = 0;
        GLFWmonitor** monitors = glfwGetMonitors(&count);
        int bestArea = 0;
        for (int i = 0; i < count; ++i)
        {
            int mx = 0, my = 0;
            glfwGetMonitorPos(monitors[i], &mx, &my);
            const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
            if (!mode)
                continue;
            const int ox = std::max(0, std::min(wx + ww, mx + mode->width) - std::max(wx, mx));
            const int oy = std::max(0, std::min(wy + wh, my + mode->height) - std::max(wy, my));
            const int area = ox * oy;
            if (area > bestArea)
            {
                bestArea = area;
                bestMonitor = monitors[i];
            }
        }
    }
    if (!bestMonitor)
        bestMonitor = glfwGetPrimaryMonitor();
    if (bestMonitor)
    {
        if (const GLFWvidmode* mode = glfwGetVideoMode(bestMonitor))
            if (mode->refreshRate > 0)
                return static_cast<double>(mode->refreshRate);
    }
    return 60.0;
}

// Tracks cross-viewport ImGui input and platform-window geometry changes so
// detached multi-viewport windows wake and settle identically to the main window.
struct ImGuiActivityTracker
{
    ImVec2 prevMousePos = ImVec2(-FLT_MAX, -FLT_MAX);
    struct ViewportRect { ImGuiID id; float x, y, w, h; };
    std::vector<ViewportRect> prevViewports;

    bool detectActivity(const ImGuiIO& io)
    {
        bool active = false;
        if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f ||
            io.MousePos.x != prevMousePos.x || io.MousePos.y != prevMousePos.y)
        {
            active = true;
        }
        prevMousePos = io.MousePos;

        if (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f || io.InputQueueCharacters.Size > 0)
            active = true;

        for (int b = 0; b < IM_ARRAYSIZE(io.MouseDown); ++b)
        {
            if (io.MouseDown[b] || io.MouseClicked[b] || io.MouseReleased[b])
            {
                active = true;
                break;
            }
        }

        if (!active)
        {
            for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k)
            {
                const ImGuiKey key = static_cast<ImGuiKey>(k);
                if (ImGui::IsKeyPressed(key) || ImGui::IsKeyReleased(key))
                {
                    active = true;
                    break;
                }
            }
        }

        const ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
        if (static_cast<size_t>(pio.Viewports.Size) != prevViewports.size())
        {
            active = true;
        }
        else
        {
            for (int i = 0; i < pio.Viewports.Size; ++i)
            {
                const ImGuiViewport* vp = pio.Viewports[i];
                const ViewportRect& prev = prevViewports[static_cast<size_t>(i)];
                if (vp->ID != prev.id || vp->Pos.x != prev.x || vp->Pos.y != prev.y ||
                    vp->Size.x != prev.w || vp->Size.y != prev.h)
                {
                    active = true;
                    break;
                }
            }
        }
        prevViewports.resize(static_cast<size_t>(pio.Viewports.Size));
        for (int i = 0; i < pio.Viewports.Size; ++i)
        {
            const ImGuiViewport* vp = pio.Viewports[i];
            prevViewports[static_cast<size_t>(i)] = { vp->ID, vp->Pos.x, vp->Pos.y, vp->Size.x, vp->Size.y };
        }

        return active;
    }
};

int main(int, char**)
{
    // Change working directory to the executable's directory so relative asset paths work.
#if defined(_WIN32)
    wchar_t exePath[32768];
    DWORD len = GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(sizeof(exePath) / sizeof(exePath[0])));
    if (len > 0 && len < sizeof(exePath) / sizeof(exePath[0])) {
        std::filesystem::current_path(std::filesystem::path(exePath).parent_path());
    }
#elif defined(__linux__)
    char exePath[4096];
    ssize_t len = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
    if (len > 0) {
        exePath[len] = '\0';
        std::filesystem::current_path(std::filesystem::path(exePath).parent_path());
    }
#endif

    // Setup window
    glfwSetErrorCallback(glfw_error_callback);
    if (!glfwInit())
        return 1;

    // Decide GL+GLSL versions
#if defined(IMGUI_IMPL_OPENGL_ES2)
    // GL ES 2.0 + GLSL 100
    const char* glsl_version = "#version 100";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 2);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
#elif defined(__APPLE__)
    // GL 3.2 + GLSL 150
    const char* glsl_version = "#version 150";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);  // 3.2+ only
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);            // Required on Mac
#else
    // GL 3.0 + GLSL 130
    const char* glsl_version = "#version 130";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    //glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);  // 3.2+ only
    //glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);            // 3.0+ only
#endif

    // Create window with graphics context
    const std::string mainTitle = "Lincatëa";
#ifndef NDEBUG
    glfwWindowHint(GLFW_OPENGL_DEBUG_CONTEXT, GL_TRUE);
#endif
    // WM_CLASS / Wayland app_id, which desktops use to find the window's .desktop
    // entry and with it the icon for panels and task switchers.
    glfwWindowHintString(GLFW_X11_CLASS_NAME, "GPUtopia2");
    glfwWindowHintString(GLFW_X11_INSTANCE_NAME, "gputopia2");
    glfwWindowHintString(GLFW_WAYLAND_APP_ID, "gputopia2");
    GLFWwindow* window = glfwCreateWindow(1280, 720, reinterpret_cast<const char*>(u8"Lincatëa"), NULL, NULL);
    if (window == NULL)
        return 1;

    setWindowIcon(window);

    glfwMakeContextCurrent(window);
    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress)) {
        fprintf(stderr, "Failed to initialize GLAD\n");
        return 1;
    }
#ifndef NDEBUG
    if (glDebugMessageCallback) {
        glEnable(GL_DEBUG_OUTPUT);
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        glDebugMessageCallback(GLErrorCallback, 0);
    }
#endif
    glfwSwapInterval(1); // Enable vsync

    // Setup Dear ImGui context
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    paramExplorer::registerSettingsHandler();
    ImGuiIO& io = ImGui::GetIO(); (void)io;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;       // Enable Keyboard Controls
    //io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;      // Enable Gamepad Controls
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;           // Enable Docking
    if (glfwGetPlatform() != GLFW_PLATFORM_WAYLAND) {
        io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;     // Enable Multi-Viewport / Platform Windows
    }
    //io.ConfigViewportsNoAutoMerge = true;
    //io.ConfigViewportsNoTaskBarIcon = true;

    // Setup Dear ImGui style
    ImGui::StyleColorsDark();
    //ImGui::StyleColorsClassic();

    // When viewports are enabled we tweak WindowRounding/WindowBg so platform windows can look identical to regular ones.
    ImGuiStyle& style = ImGui::GetStyle();
    if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
    {
        style.WindowRounding = 0.0f;
        style.Colors[ImGuiCol_WindowBg].w = 1.0f;
    }

    // Setup Platform/Renderer backends
    installWakeCallbacks(window);
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init(glsl_version);

    // Load Fonts
    // - If no fonts are loaded, dear imgui will use the default font. You can also load multiple fonts and use ImGui::PushFont()/PopFont() to select them.
    // - AddFontFromFileTTF() will return the ImFont* so you can store it if you need to select the font among multiple.
    // - If the file cannot be loaded, the function will return NULL. Please handle those errors in your application (e.g. use an assertion, or display an error and quit).
    // - The fonts will be rasterized at a given size (w/ oversampling) and stored into a texture when calling ImFontAtlas::Build()/GetTexDataAsXXXX(), which ImGui_ImplXXXX_NewFrame below will call.
    // - Read 'docs/FONTS.md' for more instructions and details.
    // - Remember that in C/C++ if you want to include a backslash \ in a string literal you need to write a double backslash \\ !
    //io.Fonts->AddFontDefault();
    //io.Fonts->AddFontFromFileTTF("../../misc/fonts/Roboto-Medium.ttf", 16.0f);
    //io.Fonts->AddFontFromFileTTF("../../misc/fonts/Cousine-Regular.ttf", 15.0f);
    //io.Fonts->AddFontFromFileTTF("../../misc/fonts/DroidSans.ttf", 16.0f);
    //io.Fonts->AddFontFromFileTTF("../../misc/fonts/ProggyTiny.ttf", 10.0f);
    io.Fonts->AddFontFromFileTTF("segoeui.ttf", 18.0f);
    ImFont* font_mono = io.Fonts->AddFontFromFileTTF("DroidSansMono.ttf", 18.f);

    //ImFont* font = io.Fonts->AddFontFromFileTTF("c:\\Windows\\Fonts\\ArialUni.ttf", 18.0f, NULL, io.Fonts->GetGlyphRangesJapanese());
    //IM_ASSERT(font != NULL);

    // Our state
    bool show_demo_window = false;
    ImVec4 clear_color = ImVec4(0.45f, 0.55f, 0.60f, 1.00f);

    FramePacer pacer;
    pacer.setMonitorRefreshHz(queryWindowMonitorRefreshHz(window));
    ImGuiActivityTracker activityTracker;
    FrameWaitAction nextWait{ FrameWaitKind::PollNow, 0.0 };

    // Wake glfwWaitEvents*() immediately whenever a background GPU job finishes.
    mainView::setGpuWakeCallback([] { glfwPostEmptyEvent(); });

    // Main loop
    while (true)
    {
        bool wokeFromIndefiniteWait = false;
        if (!glfwWindowShouldClose(window))
        {
            switch (nextWait.kind)
            {
            case FrameWaitKind::PollNow:
                glfwPollEvents();
                break;
            case FrameWaitKind::SleepThenPoll:
                if (nextWait.seconds > 0.0)
                    std::this_thread::sleep_for(std::chrono::duration<double>(nextWait.seconds));
                glfwPollEvents();
                break;
            case FrameWaitKind::WaitEventsTimeout:
                glfwWaitEventsTimeout(nextWait.seconds);
                break;
            case FrameWaitKind::WaitEventsIndefinitely:
                glfwWaitEvents();
                wokeFromIndefiniteWait = true;
                break;
            }
        }

        if (glfwWindowShouldClose(window))
        {
            if (mainView::requestClose())
                break;
            glfwSetWindowShouldClose(window, GLFW_FALSE);
            if (glfwGetWindowAttrib(window, GLFW_ICONIFIED))
                glfwRestoreWindow(window);
            if (glfwGetPlatform() != GLFW_PLATFORM_WAYLAND)
                glfwFocusWindow(window);
            g_winEvents.anyEvent = true;
        }

        const auto frameStart = std::chrono::steady_clock::now();

        if (g_winEvents.geometryChanged)
        {
            g_winEvents.geometryChanged = false;
            pacer.setMonitorRefreshHz(queryWindowMonitorRefreshHz(window));
        }
        const bool hadGlfwEvent = g_winEvents.anyEvent;
        g_winEvents.anyEvent = false;

        // Start the Dear ImGui frame
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        ImGui::DockSpaceOverViewport();
        // 1. Show the big demo window (Most of the sample code is in ImGui::ShowDemoWindow()! You can browse its code to learn more about Dear ImGui!).
        if (show_demo_window)
            ImGui::ShowDemoWindow(&show_demo_window);

        const FrameRefreshHint refreshHint = mainView::mainViewPort(font_mono);
        const bool hadImGuiActivity = activityTracker.detectActivity(io);
        const bool anyMouseDown = ImGui::IsAnyMouseDown();

        // Rendering
        ImGui::Render();
        if (mainView::shouldExit())
        {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
            break;
        }
        int display_w = 0, display_h = 0;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        const bool mainVisible = !glfwGetWindowAttrib(window, GLFW_ICONIFIED) && display_w > 0 && display_h > 0;
        if (mainVisible)
        {
            glViewport(0, 0, display_w, display_h);
            glClearColor(clear_color.x * clear_color.w, clear_color.y * clear_color.w, clear_color.z * clear_color.w, clear_color.w);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        }

        // Update and Render additional Platform Windows
        // (Platform functions may change the current OpenGL context, so we save/restore it to make it easier to paste this code elsewhere.
        //  For this specific demo app we could also call glfwMakeContextCurrent(window) directly)
        bool hasSecondaryViewports = false;
        if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
        {
            hasSecondaryViewports = (ImGui::GetPlatformIO().Viewports.Size > 1);
            GLFWwindow* backup_current_context = glfwGetCurrentContext();
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
            glfwMakeContextCurrent(backup_current_context);
        }

        double swapDurationSec = 0.0;
        if (mainVisible)
        {
            const auto swapStart = std::chrono::steady_clock::now();
            glfwSwapBuffers(window);
            swapDurationSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - swapStart).count();
        }

        const double frameDurationSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - frameStart).count();
        const bool hadActivity = hadGlfwEvent || hadImGuiActivity || wokeFromIndefiniteWait;
        const bool minimized = !mainVisible && !hasSecondaryViewports;
        nextWait = pacer.finishFrame(
            frameDurationSec,
            swapDurationSec,
            mainVisible,
            hadActivity,
            refreshHint,
            anyMouseDown,
            minimized);
    }

    // Disarm the GPU wake callback before tearing down GLFW so the worker thread
    // cannot call glfwPostEmptyEvent() after glfwTerminate().
    mainView::setGpuWakeCallback({});

    // Cleanup
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    glfwDestroyWindow(window);
    glfwTerminate();

    return 0;
}
