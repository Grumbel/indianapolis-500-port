// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gl/vr.hpp"

#if defined(INDY89_OPENXR)

// The platform types of the graphics bindings. On Linux the headers are
// omitted and the handles come from the current context.
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX 1
#endif
#include <windows.h>
#include <unknwn.h>
#undef near
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_OPENGL
#else
struct _XDisplay;
typedef struct _XDisplay Display;
typedef struct __GLXFBConfigRec* GLXFBConfig;
typedef unsigned long GLXDrawable;
typedef struct __GLXcontextRec* GLXContext;
typedef void* EGLDisplay;
typedef void* EGLConfig;
typedef void* EGLContext;
typedef unsigned int EGLenum;
#define XR_USE_PLATFORM_XLIB
#define XR_USE_PLATFORM_EGL
#define XR_USE_GRAPHICS_API_OPENGL
#endif
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#if defined(INDY89_OPENVR) && !defined(_WIN32)
#include <openvr/openvr.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>
#if !defined(_WIN32)
#include <dlfcn.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

// OpenXR's structures are meant to be begun with their type alone.
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"

namespace gl {

namespace {

struct Functions {
  PFNGLGENFRAMEBUFFERSPROC GenFramebuffers;
  PFNGLDELETEFRAMEBUFFERSPROC DeleteFramebuffers;
  PFNGLBINDFRAMEBUFFERPROC BindFramebuffer;
  PFNGLFRAMEBUFFERTEXTURE2DPROC FramebufferTexture2D;
  PFNGLBLITFRAMEBUFFERPROC BlitFramebuffer;
  decltype(&::glDisable) Disable;
  decltype(&::glGetError) GetError;
  bool load() {
    bool all = true;
    auto get = [&all](auto& f, const char* name) {
      f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(SDL_GL_GetProcAddress(name));
      all = all && f;
    };
    get(GenFramebuffers, "glGenFramebuffers");
    get(DeleteFramebuffers, "glDeleteFramebuffers");
    get(BindFramebuffer, "glBindFramebuffer");
    get(FramebufferTexture2D, "glFramebufferTexture2D");
    get(BlitFramebuffer, "glBlitFramebuffer");
    get(Disable, "glDisable");
    get(GetError, "glGetError");
    return all;
  }
  // SteamVR takes errors that are already there for its own.
  void forget_errors() const {
    for (int i = 0; i < 64 && GetError() != GL_NO_ERROR; ++i) {}
  }
} f;

#if defined(_WIN32)
// SDL loads opengl32.dll dynamically; read the current WGL context from it.
template <class F> F wgl_function(const char* name) {
  if (HMODULE mod = GetModuleHandleA("opengl32.dll"))
    return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(mod, name)));
  return nullptr;
}

bool current_wgl(XrGraphicsBindingOpenGLWin32KHR& b) {
  auto get_context = wgl_function<HGLRC (WINAPI*)()>("wglGetCurrentContext");
  auto get_dc = wgl_function<HDC (WINAPI*)()>("wglGetCurrentDC");
  if (!get_context || !get_dc) return false;
  HGLRC ctx = get_context();
  HDC dc = get_dc();
  if (!ctx || !dc) return false;
  b = {};
  b.type = XR_TYPE_GRAPHICS_BINDING_OPENGL_WIN32_KHR;
  b.hDC = dc;
  b.hGLRC = ctx;
  return true;
}
#else
// A function of the library that made the current context. SDL loads it
// privately, so it is not among the program's own symbols.
template <class F> F library_function(const char* name) {
  void* p = dlsym(RTLD_DEFAULT, name);
  for (const char* library : {"libGLX.so.0", "libGL.so.1", "libEGL.so.1"}) {
    if (p) break;
    if (void* h = dlopen(library, RTLD_LAZY | RTLD_NOLOAD)) p = dlsym(h, name);
  }
  return reinterpret_cast<F>(p);
}

bool current_glx(XrGraphicsBindingOpenGLXlibKHR& b) {
  auto get_context = library_function<GLXContext (*)()>("glXGetCurrentContext");
  auto get_display = library_function<Display* (*)()>("glXGetCurrentDisplay");
  auto get_drawable = library_function<GLXDrawable (*)()>("glXGetCurrentDrawable");
  if (!get_context || !get_display || !get_drawable || !get_context()) return false;
  b = {};
  b.type = XR_TYPE_GRAPHICS_BINDING_OPENGL_XLIB_KHR;
  b.glxContext = get_context();
  b.xDisplay = get_display();
  b.glxDrawable = get_drawable();
  // The context's framebuffer configuration and its visual.
  auto query = library_function<int (*)(Display*, GLXContext, int, int*)>("glXQueryContext");
  auto choose = library_function<GLXFBConfig* (*)(Display*, int, const int*, int*)>("glXChooseFBConfig");
  auto visual = library_function<void* (*)(Display*, GLXFBConfig)>("glXGetVisualFromFBConfig");
  constexpr int GLX_FBCONFIG_ID = 0x8013, GLX_SCREEN = 0x800C;
  int id = 0, screen = 0, n = 0;
  if (query && choose && query(b.xDisplay, b.glxContext, GLX_FBCONFIG_ID, &id) == 0 &&
      query(b.xDisplay, b.glxContext, GLX_SCREEN, &screen) == 0) {
    const int attributes[] = {GLX_FBCONFIG_ID, id, 0};
    if (GLXFBConfig* list = choose(b.xDisplay, screen, attributes, &n); list && n > 0) {
      b.glxFBConfig = list[0];
      if (void* info = visual ? visual(b.xDisplay, b.glxFBConfig) : nullptr)  // XVisualInfo: Visual*, VisualID, ...
        b.visualid = uint32_t(static_cast<unsigned long*>(info)[1]);
    }
  }
  return true;
}

bool current_egl(XrGraphicsBindingEGLMNDX& b) {
  auto get_context = library_function<EGLContext (*)()>("eglGetCurrentContext");
  auto get_display = library_function<EGLDisplay (*)()>("eglGetCurrentDisplay");
  auto get_proc = library_function<PFN_xrEglGetProcAddressMNDX>("eglGetProcAddress");
  if (!get_context || !get_display || !get_proc || !get_context()) return false;
  b = {};
  b.type = XR_TYPE_GRAPHICS_BINDING_EGL_MNDX;
  b.context = get_context();
  b.display = get_display();
  b.getProcAddress = get_proc;
  auto query = library_function<unsigned (*)(EGLDisplay, EGLContext, int, int*)>("eglQueryContext");
  auto choose = library_function<unsigned (*)(EGLDisplay, const int*, EGLConfig*, int, int*)>("eglChooseConfig");
  constexpr int EGL_CONFIG_ID = 0x3028, EGL_NONE = 0x3038;
  int id = 0, n = 0;
  if (query && choose && query(b.display, b.context, EGL_CONFIG_ID, &id)) {
    const int attributes[] = {EGL_CONFIG_ID, id, EGL_NONE};
    choose(b.display, attributes, &b.config, 1, &n);
  }
  return true;
}
#endif

// OpenXR has x to the right, y up and z backward.
game::Vec3 rotate(const XrQuaternionf& q, game::Vec3 v) {
  const game::Vec3 u{q.x, q.y, q.z};
  const game::Vec3 t = game::cross(u, v) * 2;
  return v + t * q.w + game::cross(u, t);
}

// SteamVR's proximity button, from a side process. A second VR_Init in this
// process is the OpenXR session's own client: SteamVR rejects it and the
// headset stops being the scene. A headset without that sensor falls back
// to standby. The button counts only after it has once read as covered, so
// a stuck clear reading cannot hide the headset.
struct Wear {
  bool listening = false;
  bool has_sensor = false;
  bool seen_covered = false;
  bool near = false;
  bool standby_known = false;
  bool in_standby = false;
  bool announced = false;
#if defined(INDY89_OPENVR) && !defined(_WIN32)
  int fd = -1;
  pid_t pid = 0;
#endif

  void start(const char* runtime) {
#if defined(INDY89_OPENVR) && !defined(_WIN32)
    if (!runtime || !std::strstr(runtime, "SteamVR")) return;
    int sp[2] = {-1, -1};
    if (pipe(sp) != 0) return;
    char exe[4096];
    const ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n < 0) {
      close(sp[0]);
      close(sp[1]);
      return;
    }
    exe[n] = 0;
    char flag[] = "--openvr-wear";
    char* args[] = {exe, flag, nullptr};
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, sp[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, sp[0]);
    posix_spawn_file_actions_addclose(&actions, sp[1]);
    const int rc = posix_spawn(&pid, exe, &actions, nullptr, args, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(sp[1]);
    if (rc != 0) {
      close(sp[0]);
      pid = 0;
      std::fprintf(stderr, "indy89: the proximity sensor is not readable\n");
      return;
    }
    fd = sp[0];
    fcntl(fd, F_SETFL, O_NONBLOCK);
    listening = true;
#else
    (void)runtime;
#endif
  }
  void stop() {
#if defined(INDY89_OPENVR) && !defined(_WIN32)
    if (pid > 0) {
      kill(pid, SIGTERM);
      waitpid(pid, nullptr, 0);
      pid = 0;
    }
    if (fd >= 0) close(fd);
    fd = -1;
    listening = false;
#endif
  }
  void poll() {
#if defined(INDY89_OPENVR) && !defined(_WIN32)
    if (fd < 0) return;
    unsigned char byte = 0;
    bool got = false;
    while (true) {
      const ssize_t n = read(fd, &byte, 1);
      if (n == 1) {
        got = true;
        continue;
      }
      if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
        close(fd);
        fd = -1;
        if (pid > 0) {
          waitpid(pid, nullptr, 0);
          pid = 0;
        }
        listening = false;
        has_sensor = false;
        standby_known = false;
        return;
      }
      break;
    }
    if (!got) return;
    // bit 0 sample, bit 1 sensor, bit 2 covered, bit 3 standby known, bit 4 in standby
    if ((byte & 0x01) == 0) return;
    if (byte & 0x02) {
      has_sensor = true;
      near = (byte & 0x04) != 0;
      if (near) seen_covered = true;
      standby_known = false;
    } else {
      has_sensor = false;
      standby_known = (byte & 0x08) != 0;
      in_standby = (byte & 0x10) != 0;
    }
    if (announced) return;
    if (has_sensor && seen_covered) {
      std::fprintf(stderr, "indy89: auto follows the proximity sensor\n");
      announced = true;
    } else if (!has_sensor && standby_known) {
      std::fprintf(stderr, "indy89: no proximity sensor; auto follows standby\n");
      announced = true;
    }
#endif
  }
};

}  // namespace

struct Vr::Impl {
  XrInstance instance = XR_NULL_HANDLE;
  XrSystemId system = XR_NULL_SYSTEM_ID;
  XrSession session = XR_NULL_HANDLE;
  XrSpace space = XR_NULL_HANDLE;
  XrEnvironmentBlendMode blend = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  bool running = false, ended = false, frame_begun = false;
  bool presence_ext = false, user_present = true;
  Wear wear;
  XrSessionState session_state = XR_SESSION_STATE_UNKNOWN;
  XrTime display_time = 0;
  XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
  XrSwapchain chain[2] = {};
  std::vector<XrSwapchainImageOpenGLKHR> images[2];
  unsigned framebuffer = 0;
  int w = 0, h = 0;
  std::string description;

  // The driver's place in the reference space: where the runtime says, until
  // the player wants another. Guessing it from the first poses does not work.
  bool recenter = false;
  float seat_yaw = 0;
  game::Vec3 seat;

  std::string error(const char* what, XrResult r) const {
    char name[XR_MAX_RESULT_STRING_SIZE] = {};
    if (instance == XR_NULL_HANDLE || XR_FAILED(xrResultToString(instance, r, name))) snprintf(name, sizeof name, "%d", int(r));
    return std::string(what) + ": " + name;
  }
  std::string init();
  void poll();
  void end(bool show);
  void locate(Eye eyes[2], bool tracked);
  bool worn() const {
    // A clear button is "off" only after the sensor has been covered once.
    if (wear.has_sensor && wear.seen_covered) return wear.near;
    if (!wear.has_sensor && wear.standby_known) return !wear.in_standby;
    if (presence_ext) return user_present;
    return session_state == XR_SESSION_STATE_VISIBLE || session_state == XR_SESSION_STATE_FOCUSED;
  }
};

std::string Vr::Impl::init() {
  if (!f.load()) return "no framebuffer objects";
#if defined(_WIN32)
  XrGraphicsBindingOpenGLWin32KHR wgl;
  if (!current_wgl(wgl)) return "the window has no current OpenGL/WGL context";
#else
  XrGraphicsBindingOpenGLXlibKHR glx;
  XrGraphicsBindingEGLMNDX egl;
  const bool use_glx = current_glx(glx);
  if (!use_glx && !current_egl(egl)) return "the window's OpenGL context is neither GLX nor EGL";

  // SteamVR's runtime needs these and looks for them by name, but knows only
  // the usual paths. What is loaded already is found.
  for (const char* library : {"libuuid.so.1", "libGL.so.1", "libEGL.so.1", "libvulkan.so.1"}) dlopen(library, RTLD_NOW | RTLD_GLOBAL);
#endif

  uint32_t n = 0;
  if (XR_FAILED(xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr)))
    return "no OpenXR runtime is active (start SteamVR, Monado or WiVRn, or set XR_RUNTIME_JSON)";
  std::vector<XrExtensionProperties> extensions(n, {XR_TYPE_EXTENSION_PROPERTIES});
  xrEnumerateInstanceExtensionProperties(nullptr, n, &n, extensions.data());
  std::vector<const char*> enable{XR_KHR_OPENGL_ENABLE_EXTENSION_NAME};
#if !defined(_WIN32)
  if (!use_glx) enable.push_back(XR_MNDX_EGL_ENABLE_EXTENSION_NAME);
#endif
  for (const char* name : enable)
    if (std::none_of(extensions.begin(), extensions.end(), [name](const auto& e) { return !strcmp(e.extensionName, name); }))
#if defined(_WIN32)
      return std::string("the OpenXR runtime does not support ") + name;
#else
      return std::string("the OpenXR runtime does not support ") + name + (use_glx ? "" : ", which a Wayland window needs; update it");
#endif
  const bool presence_available = std::any_of(extensions.begin(), extensions.end(), [](const auto& e) {
    return !strcmp(e.extensionName, XR_EXT_USER_PRESENCE_EXTENSION_NAME);
  });
  if (presence_available) enable.push_back(XR_EXT_USER_PRESENCE_EXTENSION_NAME);

  XrInstanceCreateInfo create{XR_TYPE_INSTANCE_CREATE_INFO};
  snprintf(create.applicationInfo.applicationName, XR_MAX_APPLICATION_NAME_SIZE, "Indianapolis 500: Spec-89");
  create.applicationInfo.applicationVersion = 1;
  create.applicationInfo.apiVersion = XR_API_VERSION_1_0;
  create.enabledExtensionCount = uint32_t(enable.size());
  create.enabledExtensionNames = enable.data();
  XrResult r = xrCreateInstance(&create, &instance);
  if (XR_FAILED(r)) {
    instance = XR_NULL_HANDLE;
    return error("xrCreateInstance", r) + (r == XR_ERROR_RUNTIME_FAILURE ? " (is the OpenXR runtime running?)" : "");
  }
  XrInstanceProperties runtime{XR_TYPE_INSTANCE_PROPERTIES};
  xrGetInstanceProperties(instance, &runtime);

  XrSystemGetInfo get{XR_TYPE_SYSTEM_GET_INFO};
  get.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
  r = xrGetSystem(instance, &get, &system);
  if (r == XR_ERROR_FORM_FACTOR_UNAVAILABLE) return std::string("no headset is connected (") + runtime.runtimeName + ")";
  if (XR_FAILED(r)) return error("xrGetSystem", r);
  XrSystemUserPresencePropertiesEXT presence{XR_TYPE_SYSTEM_USER_PRESENCE_PROPERTIES_EXT};
  XrSystemProperties headset{XR_TYPE_SYSTEM_PROPERTIES};
  if (presence_available) headset.next = &presence;
  xrGetSystemProperties(instance, system, &headset);
  // Kept for a runtime that has neither SteamVR's sensor nor its standby.
  presence_ext = presence_available && presence.supportsUserPresence;

  // Has to be asked before a session is created.
  PFN_xrGetOpenGLGraphicsRequirementsKHR requirements = nullptr;
  xrGetInstanceProcAddr(instance, "xrGetOpenGLGraphicsRequirementsKHR", reinterpret_cast<PFN_xrVoidFunction*>(&requirements));
  XrGraphicsRequirementsOpenGLKHR needs{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_KHR};
  if (requirements) requirements(instance, system, &needs);

  constexpr auto STEREO = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
  XrViewConfigurationView size[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
  r = xrEnumerateViewConfigurationViews(instance, system, STEREO, 2, &n, size);
  if (XR_FAILED(r) || n != 2) return error("the headset has no stereo view", r);
  w = int(std::max(size[0].recommendedImageRectWidth, size[1].recommendedImageRectWidth));
  h = int(std::max(size[0].recommendedImageRectHeight, size[1].recommendedImageRectHeight));
  XrEnvironmentBlendMode modes[8];
  if (XR_SUCCEEDED(xrEnumerateEnvironmentBlendModes(instance, system, STEREO, 8, &n, modes)) && n > 0) blend = modes[0];

  XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO};
#if defined(_WIN32)
  session_info.next = static_cast<const void*>(&wgl);
#else
  session_info.next = use_glx ? static_cast<const void*>(&glx) : static_cast<const void*>(&egl);
#endif
  session_info.systemId = system;
  f.forget_errors();
  r = xrCreateSession(instance, &session_info, &session);
  if (XR_FAILED(r)) { session = XR_NULL_HANDLE; return error("xrCreateSession", r); }
  XrReferenceSpaceCreateInfo space_info{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
  space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
  space_info.poseInReferenceSpace.orientation.w = 1;
  r = xrCreateReferenceSpace(session, &space_info, &space);
  if (XR_FAILED(r)) return error("xrCreateReferenceSpace", r);

  // The Amiga's colors are sRGB values and are copied as they are.
  xrEnumerateSwapchainFormats(session, 0, &n, nullptr);
  std::vector<int64_t> formats(n);
  r = xrEnumerateSwapchainFormats(session, n, &n, formats.data());
  if (XR_FAILED(r) || formats.empty()) return error("xrEnumerateSwapchainFormats", r);
  int64_t format = formats[0];
  for (int64_t want : {int64_t(GL_RGBA8), int64_t(GL_SRGB8_ALPHA8)})
    if (std::find(formats.begin(), formats.end(), want) != formats.end()) format = want;
  if (format != GL_SRGB8_ALPHA8) fprintf(stderr, "indy89: the headset has no sRGB pictures, colors may be too bright\n");

  for (int i = 0; i < 2; ++i) {
    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    ci.format = format;
    ci.sampleCount = ci.faceCount = ci.arraySize = ci.mipCount = 1;
    ci.width = uint32_t(w);
    ci.height = uint32_t(h);
    f.forget_errors();
    r = xrCreateSwapchain(session, &ci, &chain[i]);
    if (XR_SUCCEEDED(r)) r = xrEnumerateSwapchainImages(chain[i], 0, &n, nullptr);
    if (XR_SUCCEEDED(r)) {
      images[i].assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR});
      r = xrEnumerateSwapchainImages(chain[i], n, &n, reinterpret_cast<XrSwapchainImageBaseHeader*>(images[i].data()));
    }
    if (XR_FAILED(r)) return error("xrCreateSwapchain", r);
  }
  f.GenFramebuffers(1, &framebuffer);
  description = std::string(runtime.runtimeName) + ", " + headset.systemName + ", " + std::to_string(w) + "x" + std::to_string(h) + " per eye";
  wear.start(runtime.runtimeName);
  if (!wear.listening && !presence_ext)
    fprintf(stderr, "indy89: headset has no presence sensor; auto follows whether it is showing the picture\n");
  return "";
}

void Vr::Impl::poll() {
  wear.poll();
  XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
  XrResult result;
  while ((result = xrPollEvent(instance, &event)) == XR_SUCCESS) {
    if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) { running = false; ended = true; }
    if (event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING &&
        reinterpret_cast<const XrEventDataReferenceSpaceChangePending&>(event).referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL) {
      seat = {};  // recentered with the runtime's own means
      seat_yaw = 0;
      recenter = false;
    }
    if (event.type == XR_TYPE_EVENT_DATA_USER_PRESENCE_CHANGED_EXT) {
      const auto& presence = reinterpret_cast<const XrEventDataUserPresenceChangedEXT&>(event);
      if (presence.session == session) user_present = presence.isUserPresent != XR_FALSE;
    }
    if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
      const auto& change = reinterpret_cast<const XrEventDataSessionStateChanged&>(event);
      session_state = change.state;
      if (change.state == XR_SESSION_STATE_READY) {
        XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
        begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        running = XR_SUCCEEDED(xrBeginSession(session, &begin));
      } else if (change.state == XR_SESSION_STATE_STOPPING) {
        running = false;
        xrEndSession(session);
      } else if (change.state == XR_SESSION_STATE_EXITING || change.state == XR_SESSION_STATE_LOSS_PENDING) {
        running = false;  // the game goes on in the window
        ended = true;
      }
    }
    event = {XR_TYPE_EVENT_DATA_BUFFER};
  }
  if (XR_FAILED(result)) { // It has crashed.
    running = false;
    ended = true;
  }
}

void Vr::Impl::end(bool show) {
  if (!frame_begun) return;
  frame_begun = false;
  XrCompositionLayerProjectionView eyes[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
  for (int i = 0; i < 2; ++i) {
    eyes[i].pose = views[i].pose;
    eyes[i].fov = views[i].fov;
    eyes[i].subImage.swapchain = chain[i];
    eyes[i].subImage.imageRect.extent = {w, h};
  }
  XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
  layer.space = space;
  layer.viewCount = 2;
  layer.views = eyes;
  const auto* layers = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer);
  XrFrameEndInfo info{XR_TYPE_FRAME_END_INFO};
  info.displayTime = display_time;
  info.environmentBlendMode = blend;
  info.layerCount = show ? 1 : 0;
  info.layers = show ? &layers : nullptr;
  f.forget_errors();
  xrEndFrame(session, &info);
}

void Vr::Impl::locate(Eye eyes[2], bool tracked) {
  auto position = [&](int i) {
    const XrVector3f& p = views[i].pose.position;
    return tracked ? game::Vec3{p.x, p.y, p.z} : game::Vec3{};
  };
  const game::Vec3 middle = (position(0) + position(1)) * 0.5f;
  if (recenter && tracked) {
    const game::Vec3 ahead = rotate(views[0].pose.orientation, {0, 0, -1}) + rotate(views[1].pose.orientation, {0, 0, -1});
    seat_yaw = std::atan2(-ahead.x, -ahead.z);
    seat = middle;
    recenter = false;
  }
  const game::Vec3 lean = tracked ? middle - seat : game::Vec3{};
  const float c = std::cos(seat_yaw), s = std::sin(seat_yaw);
  // From the reference space to the seat, whose z is forward.
  auto turn = [c, s](game::Vec3 v) { return game::Vec3{c * v.x - s * v.z, v.y, -(s * v.x + c * v.z)}; };
  for (int i = 0; i < 2; ++i) {
    const XrQuaternionf& q = views[i].pose.orientation;
    Eye& e = eyes[i];
    e.right = turn(rotate(q, {1, 0, 0}));
    e.up = turn(rotate(q, {0, 1, 0}));
    e.forward = turn(rotate(q, {0, 0, -1}));
    e.at = turn(lean + (position(i) - middle));
    e.left = std::tan(views[i].fov.angleLeft);
    e.right_edge = std::tan(views[i].fov.angleRight);
    e.top = std::tan(views[i].fov.angleUp);
    e.bottom = std::tan(views[i].fov.angleDown);
  }
}

Vr::Vr() : p_(std::make_unique<Impl>()) {}

Vr::~Vr() {
  if (p_->framebuffer) f.DeleteFramebuffers(1, &p_->framebuffer);
  if (p_->session != XR_NULL_HANDLE) xrDestroySession(p_->session);
  if (p_->instance != XR_NULL_HANDLE) xrDestroyInstance(p_->instance);
  p_->wear.stop();
}

std::string Vr::init() { return p_->init(); }

Vr::Step Vr::begin_frame(Eye eyes[2], bool window_when_off) {
  Impl& s = *p_;
  s.poll();
  if (!s.running) return Step::Idle;
  XrFrameWaitInfo wait{XR_TYPE_FRAME_WAIT_INFO};
  XrFrameState state{XR_TYPE_FRAME_STATE};
  if (XR_FAILED(xrWaitFrame(s.session, &wait, &state))) return Step::Idle;
  XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
  f.forget_errors();
  if (XR_FAILED(xrBeginFrame(s.session, &begin))) return Step::Idle;
  s.frame_begun = true;
  s.display_time = state.predictedDisplayTime;
  // Still waited, so the runtime keeps the session. The window draws instead.
  if (window_when_off && !s.worn()) {
    s.end(false);
    return Step::Window;
  }
  XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO};
  locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
  locate.displayTime = s.display_time;
  locate.space = s.space;
  XrViewState valid{XR_TYPE_VIEW_STATE};
  uint32_t n = 0;
  for (XrView& v : s.views) v = {XR_TYPE_VIEW};
  if (!state.shouldRender || XR_FAILED(xrLocateViews(s.session, &locate, &valid, 2, &n, s.views)) || n != 2 ||
      !(valid.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {
    s.end(false);
    return Step::Skip;
  }
  s.locate(eyes, valid.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT);
  return Step::Render;
}

void Vr::submit(int eye, unsigned framebuffer) {
  Impl& s = *p_;
  uint32_t index = 0;
  XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
  if (XR_FAILED(xrAcquireSwapchainImage(s.chain[eye], &acquire, &index))) return;
  XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
  wait.timeout = XR_INFINITE_DURATION;
  if (XR_SUCCEEDED(xrWaitSwapchainImage(s.chain[eye], &wait)) && index < s.images[eye].size()) {
    f.BindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    f.BindFramebuffer(GL_DRAW_FRAMEBUFFER, s.framebuffer);
    f.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.images[eye][index].image, 0);
    f.Disable(GL_FRAMEBUFFER_SRGB);
    f.Disable(GL_SCISSOR_TEST);
    f.BlitFramebuffer(0, 0, s.w, s.h, 0, 0, s.w, s.h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    f.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
  }
  XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
  f.forget_errors();
  xrReleaseSwapchainImage(s.chain[eye], &release);
}

void Vr::end_frame() { p_->end(true); }
bool Vr::worn() const { return p_->worn(); }
bool Vr::ended() const { return p_->ended; }

int openvr_wear_report() {
#if defined(INDY89_OPENVR) && !defined(_WIN32)
  for (const char* library : {"libuuid.so.1", "libGL.so.1", "libEGL.so.1", "libvulkan.so.1"})
    dlopen(library, RTLD_NOW | RTLD_GLOBAL);
  vr::EVRInitError err = vr::VRInitError_None;
  vr::IVRSystem* system = vr::VR_Init(&err, vr::VRApplication_Background);
  if (err != vr::VRInitError_None || !system) return 1;
  unsigned char last = 0xff;
  while (getppid() != 1) {
    vr::VREvent_t event;
    while (system->PollNextEvent(&event, sizeof event)) (void)event;
    vr::ETrackedPropertyError error = vr::TrackedProp_Success;
    const bool has = system->GetBoolTrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd,
                                                           vr::Prop_ContainsProximitySensor_Bool, &error);
    unsigned char byte = 0x01;
    if (error == vr::TrackedProp_Success && has) {
      vr::VRControllerState_t state{};
      byte |= 0x02;
      if (system->GetControllerState(vr::k_unTrackedDeviceIndex_Hmd, &state, sizeof state) &&
          (state.ulButtonPressed & vr::ButtonMaskFromId(vr::k_EButton_ProximitySensor)) != 0)
        byte |= 0x04;
    } else if (error == vr::TrackedProp_Success) {
      const auto level = system->GetTrackedDeviceActivityLevel(vr::k_unTrackedDeviceIndex_Hmd);
      if (level != vr::k_EDeviceActivityLevel_Unknown) {
        byte |= 0x08;
        if (level == vr::k_EDeviceActivityLevel_Standby) byte |= 0x10;
      }
    } else {
      byte = 0;
    }
    if (byte != 0 && byte != last) {
      if (write(STDOUT_FILENO, &byte, 1) != 1) break;
      last = byte;
    }
    usleep(20000);
  }
  vr::VR_Shutdown();
  return 0;
#else
  return 1;
#endif
}
int Vr::width() const { return p_->w; }
int Vr::height() const { return p_->h; }
void Vr::recenter() { p_->recenter = true; }
const std::string& Vr::description() const { return p_->description; }

}  // namespace gl

#else

namespace gl {

struct Vr::Impl { std::string description; };
Vr::Vr() : p_(std::make_unique<Impl>()) {}
Vr::~Vr() = default;
std::string Vr::init() { return "this program was built without OpenXR"; }
const std::string& Vr::description() const { return p_->description; }
Vr::Step Vr::begin_frame(Eye*, bool) { return Step::Idle; }
void Vr::submit(int, unsigned) {}
void Vr::end_frame() {}
bool Vr::worn() const { return false; }
bool Vr::ended() const { return false; }
int openvr_wear_report() { return 1; }
int Vr::width() const { return 0; }
int Vr::height() const { return 0; }
void Vr::recenter() {}

}  // namespace gl

#endif
