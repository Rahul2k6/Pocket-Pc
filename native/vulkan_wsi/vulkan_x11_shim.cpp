#define VK_USE_PLATFORM_XLIB_KHR
#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>

#include <android/hardware_buffer.h>
#include <android/log.h>

#include <xcb/xcb.h>
#include <xcb/dri3.h>
#include <xcb/present.h>

#include <dlfcn.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#define LOG_TAG "PocketPcVkWSI"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

static constexpr uint64_t kAHardwareBufferSocketModifier = 1255ULL;

namespace {

struct BackendDriver {
    void *handle = nullptr;
    PFN_vkGetInstanceProcAddr gipa = nullptr;
    PFN_vkGetDeviceProcAddr gdpa = nullptr;
    bool is_icd = false;
};

struct X11Surface {
    Display *dpy = nullptr;
    Window window = 0;
};

struct DeviceDispatch {
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkInstance instance = VK_NULL_HANDLE;

    PFN_vkGetDeviceProcAddr gdpa = nullptr;
    PFN_vkDestroyDevice destroyDevice = nullptr;
    PFN_vkGetDeviceQueue getDeviceQueue = nullptr;
    PFN_vkGetDeviceQueue2 getDeviceQueue2 = nullptr;
    PFN_vkCreateImage createImage = nullptr;
    PFN_vkDestroyImage destroyImage = nullptr;
    PFN_vkAllocateMemory allocateMemory = nullptr;
    PFN_vkFreeMemory freeMemory = nullptr;
    PFN_vkBindImageMemory bindImageMemory = nullptr;
    PFN_vkCreateFence createFence = nullptr;
    PFN_vkDestroyFence destroyFence = nullptr;
    PFN_vkWaitForFences waitForFences = nullptr;
    PFN_vkResetFences resetFences = nullptr;
    PFN_vkQueueSubmit queueSubmit = nullptr;
    PFN_vkQueueSubmit2 queueSubmit2 = nullptr;
    PFN_vkQueueWaitIdle queueWaitIdle = nullptr;
    PFN_vkDeviceWaitIdle deviceWaitIdle = nullptr;
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID getAhbProps = nullptr;

    VkQueue defaultQueue = VK_NULL_HANDLE;
    uint32_t defaultQueueFamily = 0;
};

struct InstanceDispatch {
    VkInstance instance = VK_NULL_HANDLE;
    PFN_vkGetInstanceProcAddr gipa = nullptr;
    PFN_vkDestroyInstance destroyInstance = nullptr;
    PFN_vkEnumeratePhysicalDevices enumeratePhysicalDevices = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties getMemoryProperties = nullptr;
    PFN_vkEnumerateDeviceExtensionProperties enumerateDeviceExtProps = nullptr;
    PFN_vkCreateDevice createDevice = nullptr;
};

struct SwapchainImage {
    AHardwareBuffer *ahb = nullptr;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    xcb_pixmap_t pixmap = 0;
};

struct SwapchainState {
    VkDevice device = VK_NULL_HANDLE;
    X11Surface *surface = nullptr;
    xcb_connection_t *xcb = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t presentSerial = 1;
    uint32_t nextImage = 0;
    bool fifoPacing = true;
    std::chrono::steady_clock::time_point lastPresent{};
    std::vector<SwapchainImage> images;
};

std::mutex g_lock;
BackendDriver g_backend;
std::unordered_map<VkInstance, InstanceDispatch *> g_instances;
std::unordered_map<VkPhysicalDevice, VkInstance> g_physToInst;
std::unordered_map<VkDevice, DeviceDispatch *> g_devices;
std::unordered_map<VkQueue, std::mutex *> g_queueMutexes;
std::unordered_map<VkQueue, VkDevice> g_queueToDevice;

void ensure_backend_loaded() {
    std::lock_guard<std::mutex> lk(g_lock);
    if (g_backend.gipa) return;

    Dl_info selfInfo{};
    dladdr((void *)&ensure_backend_loaded, &selfInfo);

    const char *customIcd = getenv("POCKETPC_VK_ICD");
    if (customIcd && customIcd[0]) {
        void *h = dlopen(customIcd, RTLD_NOW | RTLD_LOCAL);
        if (h) {
            auto icdGipa = (PFN_vkGetInstanceProcAddr)dlsym(h, "vk_icdGetInstanceProcAddr");
            if (!icdGipa) icdGipa = (PFN_vkGetInstanceProcAddr)dlsym(h, "vkGetInstanceProcAddr");
            if (icdGipa) {
                g_backend.handle = h;
                g_backend.gipa = icdGipa;
                g_backend.is_icd = true;
                LOGI("Loaded custom Vulkan ICD: %s", customIcd);
                return;
            }
            dlclose(h);
        } else {
            LOGE("Failed to load POCKETPC_VK_ICD (%s): %s", customIcd, dlerror());
        }
    }

    const char *candidates[] = {"/system/lib64/libvulkan.so", "/vendor/lib64/libvulkan.so"};
    for (const char *path : candidates) {
        void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (!h) {
            LOGE("dlopen(%s) failed: %s", path, dlerror());
            continue;
        }
        auto gipa = (PFN_vkGetInstanceProcAddr)dlsym(h, "vkGetInstanceProcAddr");
        auto gdpa = (PFN_vkGetDeviceProcAddr)dlsym(h, "vkGetDeviceProcAddr");
        Dl_info targetInfo{};
        if (gipa && dladdr((void *)gipa, &targetInfo) && targetInfo.dli_fbase != selfInfo.dli_fbase) {
            g_backend.handle = h;
            g_backend.gipa = gipa;
            g_backend.gdpa = gdpa;
            g_backend.is_icd = false;
            LOGI("Loaded Android system Vulkan: %s", path);
            return;
        }
        LOGE("Rejected self-aliasing handle for %s", path);
        dlclose(h);
    }
    LOGE("No usable Vulkan backend found");
}

std::mutex *get_queue_mutex(VkQueue queue) {
    std::lock_guard<std::mutex> lk(g_lock);
    auto it = g_queueMutexes.find(queue);
    if (it != g_queueMutexes.end()) return it->second;
    auto *m = new std::mutex();
    g_queueMutexes[queue] = m;
    return m;
}

DeviceDispatch *get_device_dispatch(VkDevice dev) {
    std::lock_guard<std::mutex> lk(g_lock);
    auto it = g_devices.find(dev);
    return it != g_devices.end() ? it->second : nullptr;
}

InstanceDispatch *get_instance_dispatch(VkInstance inst) {
    std::lock_guard<std::mutex> lk(g_lock);
    auto it = g_instances.find(inst);
    return it != g_instances.end() ? it->second : nullptr;
}

InstanceDispatch *get_instance_for_physdev(VkPhysicalDevice pd) {
    std::lock_guard<std::mutex> lk(g_lock);
    auto it = g_physToInst.find(pd);
    if (it == g_physToInst.end()) return nullptr;
    auto iit = g_instances.find(it->second);
    return iit != g_instances.end() ? iit->second : nullptr;
}

bool has_extension(const std::vector<VkExtensionProperties> &props, const char *name) {
    for (const auto &p : props) {
        if (strcmp(p.extensionName, name) == 0) return true;
    }
    return false;
}

bool is_blocked_instance_ext(const char *name) {
    static const char *const kBlocked[] = {
        "VK_KHR_android_surface",
        "VK_KHR_surface_maintenance1",
        "VK_EXT_surface_maintenance1",
        "VK_EXT_swapchain_colorspace",
        "VK_KHR_display",
        "VK_EXT_display_surface_counter",
        "VK_EXT_headless_surface",
    };
    for (const char *b : kBlocked) {
        if (strcmp(name, b) == 0) return true;
    }
    return false;
}

bool is_blocked_device_ext(const char *name) {
    static const char *const kBlocked[] = {
        "VK_KHR_swapchain_maintenance1",
        "VK_EXT_swapchain_maintenance1",
        "VK_KHR_present_id",
        "VK_KHR_present_id2",
        "VK_KHR_present_wait",
        "VK_KHR_present_wait2",
        "VK_KHR_incremental_present",
        "VK_KHR_swapchain_mutable_format",
        "VK_EXT_full_screen_exclusive",
        "VK_KHR_display_swapchain",
    };
    for (const char *b : kBlocked) {
        if (strcmp(name, b) == 0) return true;
    }
    return false;
}

bool query_window_geometry(xcb_connection_t *conn, xcb_window_t win,
                           uint16_t *outW, uint16_t *outH, uint8_t *outDepth) {
    xcb_get_geometry_cookie_t cookie = xcb_get_geometry(conn, win);
    xcb_get_geometry_reply_t *reply = xcb_get_geometry_reply(conn, cookie, nullptr);
    if (!reply) return false;
    *outW = std::max<uint16_t>(1, reply->width);
    *outH = std::max<uint16_t>(1, reply->height);
    *outDepth = reply->depth ? reply->depth : 24;
    free(reply);
    return true;
}

uint32_t pick_memory_type(const VkPhysicalDeviceMemoryProperties &memProps,
                          uint32_t typeBits, VkMemoryPropertyFlags preferred) {
    for (uint32_t i = 0; i < memProps.memoryTypeCount; i++) {
        if ((typeBits & (1u << i)) &&
            (memProps.memoryTypes[i].propertyFlags & preferred) == preferred) {
            return i;
        }
    }
    for (uint32_t i = 0; i < memProps.memoryTypeCount; i++) {
        if (typeBits & (1u << i)) return i;
    }
    return 0;
}

bool create_dri3_pixmap_for_ahb(xcb_connection_t *conn, xcb_window_t window,
                                AHardwareBuffer *ahb, uint16_t width, uint16_t height,
                                uint32_t strideBytes, uint8_t depth, xcb_pixmap_t *outPixmap) {
    int sv[2] = {-1, -1};
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        LOGE("socketpair failed: %s", strerror(errno));
        return false;
    }

    xcb_pixmap_t pixmap = xcb_generate_id(conn);
    xcb_void_cookie_t cookie = xcb_dri3_pixmap_from_buffers_checked(
        conn, pixmap, window, 1,
        width, height,
        strideBytes, 0,
        0, 0, 0, 0, 0, 0,
        depth, 32,
        kAHardwareBufferSocketModifier,
        &sv[1]);

    bool sendOk = false;
    std::thread sender([fd = sv[0], ahb, &sendOk]() {
        struct pollfd pfd{fd, POLLIN, 0};
        if (poll(&pfd, 1, 3000) > 0 && (pfd.revents & POLLIN)) {
            uint8_t req = 0;
            if (read(fd, &req, 1) == 1) {
                sendOk = (AHardwareBuffer_sendHandleToUnixSocket(ahb, fd) == 0);
            }
        }
        close(fd);
    });

    xcb_flush(conn);
    xcb_generic_error_t *err = xcb_request_check(conn, cookie);
    sender.join();

    if (err || !sendOk) {
        LOGE("DRI3 pixmap creation failed (err=%p, err_code=%d, sendOk=%d)",
             (void *)err, err ? err->error_code : 0, sendOk ? 1 : 0);
        if (err) {
            free(err);
        } else {
            xcb_free_pixmap(conn, pixmap);
            xcb_flush(conn);
        }
        return false;
    }

    *outPixmap = pixmap;
    return true;
}

void destroy_swapchain_resources(DeviceDispatch *dd, SwapchainState *sc) {
    if (dd && dd->deviceWaitIdle) {
        dd->deviceWaitIdle(dd->device);
    }
    for (auto &img : sc->images) {
        if (sc->xcb && img.pixmap) {
            xcb_free_pixmap(sc->xcb, img.pixmap);
        }
        if (dd) {
            if (img.fence) dd->destroyFence(dd->device, img.fence, nullptr);
            if (img.image) dd->destroyImage(dd->device, img.image, nullptr);
            if (img.memory) dd->freeMemory(dd->device, img.memory, nullptr);
        }
        if (img.ahb) {
            AHardwareBuffer_release(img.ahb);
        }
    }
    sc->images.clear();
    if (sc->xcb) {
        xcb_flush(sc->xcb);
        xcb_disconnect(sc->xcb);
        sc->xcb = nullptr;
    }
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkEnumerateInstanceExtensionProperties(
    const char *pLayerName, uint32_t *pPropertyCount, VkExtensionProperties *pProperties) {
    ensure_backend_loaded();
    if (!g_backend.gipa) return VK_ERROR_INITIALIZATION_FAILED;

    auto realEnum = (PFN_vkEnumerateInstanceExtensionProperties)
        g_backend.gipa(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
    if (!realEnum) return VK_ERROR_INITIALIZATION_FAILED;

    std::vector<VkExtensionProperties> out;
    if (!pLayerName) {
        uint32_t count = 0;
        VkResult r = realEnum(nullptr, &count, nullptr);
        if (r != VK_SUCCESS) return r;
        out.resize(count);
        if (count > 0) {
            r = realEnum(nullptr, &count, out.data());
            if (r != VK_SUCCESS && r != VK_INCOMPLETE) return r;
            out.resize(count);
        }
        out.erase(
            std::remove_if(out.begin(), out.end(),
                           [](const VkExtensionProperties &p) { return is_blocked_instance_ext(p.extensionName); }),
            out.end());
        auto addIfMissing = [&](const char *name, uint32_t specVer) {
            if (!has_extension(out, name)) {
                VkExtensionProperties ext{};
                strncpy(ext.extensionName, name, VK_MAX_EXTENSION_NAME_SIZE - 1);
                ext.specVersion = specVer;
                out.push_back(ext);
            }
        };
        addIfMissing(VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_SURFACE_SPEC_VERSION);
        addIfMissing(VK_KHR_XLIB_SURFACE_EXTENSION_NAME, VK_KHR_XLIB_SURFACE_SPEC_VERSION);
        addIfMissing(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME,
                     VK_KHR_GET_SURFACE_CAPABILITIES_2_SPEC_VERSION);
    } else {
        return realEnum(pLayerName, pPropertyCount, pProperties);
    }

    if (!pProperties) {
        *pPropertyCount = static_cast<uint32_t>(out.size());
        return VK_SUCCESS;
    }
    uint32_t toCopy = std::min<uint32_t>(*pPropertyCount, static_cast<uint32_t>(out.size()));
    memcpy(pProperties, out.data(), toCopy * sizeof(VkExtensionProperties));
    *pPropertyCount = toCopy;
    return toCopy < out.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkCreateInstance(
    const VkInstanceCreateInfo *pCreateInfo, const VkAllocationCallbacks *pAllocator,
    VkInstance *pInstance) {
    ensure_backend_loaded();
    if (!g_backend.gipa) return VK_ERROR_INITIALIZATION_FAILED;

    auto realCreate = (PFN_vkCreateInstance)g_backend.gipa(VK_NULL_HANDLE, "vkCreateInstance");
    if (!realCreate) return VK_ERROR_INITIALIZATION_FAILED;

    auto realEnum = (PFN_vkEnumerateInstanceExtensionProperties)
        g_backend.gipa(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
    std::vector<VkExtensionProperties> availInstExts;
    if (realEnum) {
        uint32_t cnt = 0;
        if (realEnum(nullptr, &cnt, nullptr) == VK_SUCCESS && cnt > 0) {
            availInstExts.resize(cnt);
            realEnum(nullptr, &cnt, availInstExts.data());
        }
    }

    std::vector<const char *> exts;
    if (pCreateInfo && pCreateInfo->ppEnabledExtensionNames) {
        for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount; i++) {
            const char *e = pCreateInfo->ppEnabledExtensionNames[i];
            if (strcmp(e, VK_KHR_XLIB_SURFACE_EXTENSION_NAME) == 0 ||
                strcmp(e, "VK_KHR_xcb_surface") == 0 ||
                strcmp(e, "VK_KHR_win32_surface") == 0 ||
                is_blocked_instance_ext(e)) {
                continue;
            }
            if ((strcmp(e, VK_KHR_SURFACE_EXTENSION_NAME) == 0 ||
                 strcmp(e, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME) == 0) &&
                !has_extension(availInstExts, e)) {
                continue;
            }
            exts.push_back(e);
        }
    }

    VkInstanceCreateInfo ci = *pCreateInfo;
    ci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ci.ppEnabledExtensionNames = exts.empty() ? nullptr : exts.data();

    VkResult res = realCreate(&ci, pAllocator, pInstance);
    if (res != VK_SUCCESS) {
        LOGE("real vkCreateInstance failed: %d", res);
        return res;
    }

    auto *id = new InstanceDispatch();
    id->instance = *pInstance;
    id->gipa = g_backend.gipa;
    id->destroyInstance = (PFN_vkDestroyInstance)id->gipa(*pInstance, "vkDestroyInstance");
    id->enumeratePhysicalDevices =
        (PFN_vkEnumeratePhysicalDevices)id->gipa(*pInstance, "vkEnumeratePhysicalDevices");
    id->getMemoryProperties = (PFN_vkGetPhysicalDeviceMemoryProperties)
        id->gipa(*pInstance, "vkGetPhysicalDeviceMemoryProperties");
    id->enumerateDeviceExtProps = (PFN_vkEnumerateDeviceExtensionProperties)
        id->gipa(*pInstance, "vkEnumerateDeviceExtensionProperties");
    id->createDevice = (PFN_vkCreateDevice)id->gipa(*pInstance, "vkCreateDevice");

    std::lock_guard<std::mutex> lk(g_lock);
    g_instances[*pInstance] = id;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL shim_vkDestroyInstance(
    VkInstance instance, const VkAllocationCallbacks *pAllocator) {
    InstanceDispatch *id = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_lock);
        auto it = g_instances.find(instance);
        if (it != g_instances.end()) {
            id = it->second;
            g_instances.erase(it);
        }
    }
    if (id && id->destroyInstance) {
        id->destroyInstance(instance, pAllocator);
    }
    delete id;
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkEnumeratePhysicalDevices(
    VkInstance instance, uint32_t *pCount, VkPhysicalDevice *pPhysicalDevices) {
    InstanceDispatch *id = get_instance_dispatch(instance);
    if (!id || !id->enumeratePhysicalDevices) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult r = id->enumeratePhysicalDevices(instance, pCount, pPhysicalDevices);
    if ((r == VK_SUCCESS || r == VK_INCOMPLETE) && pPhysicalDevices && *pCount > 0) {
        std::lock_guard<std::mutex> lk(g_lock);
        for (uint32_t i = 0; i < *pCount; i++) {
            g_physToInst[pPhysicalDevices[i]] = instance;
        }
    }
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkEnumerateDeviceExtensionProperties(
    VkPhysicalDevice physicalDevice, const char *pLayerName,
    uint32_t *pPropertyCount, VkExtensionProperties *pProperties) {
    InstanceDispatch *id = get_instance_for_physdev(physicalDevice);
    if (!id || !id->enumerateDeviceExtProps) return VK_ERROR_INITIALIZATION_FAILED;

    if (pLayerName) {
        return id->enumerateDeviceExtProps(physicalDevice, pLayerName, pPropertyCount, pProperties);
    }

    uint32_t count = 0;
    VkResult r = id->enumerateDeviceExtProps(physicalDevice, nullptr, &count, nullptr);
    if (r != VK_SUCCESS) return r;

    std::vector<VkExtensionProperties> out(count);
    if (count > 0) {
        r = id->enumerateDeviceExtProps(physicalDevice, nullptr, &count, out.data());
        if (r != VK_SUCCESS && r != VK_INCOMPLETE) return r;
        out.resize(count);
    }
    out.erase(
        std::remove_if(out.begin(), out.end(),
                       [](const VkExtensionProperties &p) { return is_blocked_device_ext(p.extensionName); }),
        out.end());

    if (!has_extension(out, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
        VkExtensionProperties sw{};
        strncpy(sw.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_MAX_EXTENSION_NAME_SIZE - 1);
        sw.specVersion = VK_KHR_SWAPCHAIN_SPEC_VERSION;
        out.push_back(sw);
    }

    if (!pProperties) {
        *pPropertyCount = static_cast<uint32_t>(out.size());
        return VK_SUCCESS;
    }
    uint32_t toCopy = std::min<uint32_t>(*pPropertyCount, static_cast<uint32_t>(out.size()));
    memcpy(pProperties, out.data(), toCopy * sizeof(VkExtensionProperties));
    *pPropertyCount = toCopy;
    return toCopy < out.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkCreateDevice(
    VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo *pCreateInfo,
    const VkAllocationCallbacks *pAllocator, VkDevice *pDevice) {
    InstanceDispatch *id = get_instance_for_physdev(physicalDevice);
    if (!id || !id->createDevice) return VK_ERROR_INITIALIZATION_FAILED;

    uint32_t extCount = 0;
    std::vector<VkExtensionProperties> availExts;
    if (id->enumerateDeviceExtProps(physicalDevice, nullptr, &extCount, nullptr) == VK_SUCCESS && extCount > 0) {
        availExts.resize(extCount);
        id->enumerateDeviceExtProps(physicalDevice, nullptr, &extCount, availExts.data());
    }

    std::vector<const char *> enabled;
    auto pushUnique = [&](const char *name) {
        for (const char *existing : enabled) {
            if (strcmp(existing, name) == 0) return;
        }
        enabled.push_back(name);
    };

    if (pCreateInfo && pCreateInfo->ppEnabledExtensionNames) {
        for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount; i++) {
            const char *e = pCreateInfo->ppEnabledExtensionNames[i];
            if (is_blocked_device_ext(e)) {
                continue;
            }
            if (strcmp(e, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0 &&
                !has_extension(availExts, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
                continue;
            }
            pushUnique(e);
        }
    }

    const char *extraExts[] = {
        VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
        VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
        VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME,
        VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,
    };
    for (const char *ext : extraExts) {
        if (has_extension(availExts, ext)) {
            pushUnique(ext);
        }
    }

    VkDeviceCreateInfo ci = *pCreateInfo;
    ci.enabledExtensionCount = static_cast<uint32_t>(enabled.size());
    ci.ppEnabledExtensionNames = enabled.empty() ? nullptr : enabled.data();

    VkResult res = id->createDevice(physicalDevice, &ci, pAllocator, pDevice);
    if (res != VK_SUCCESS) {
        LOGE("real vkCreateDevice failed: %d", res);
        return res;
    }

    PFN_vkGetDeviceProcAddr gdpa = g_backend.gdpa;
    if (!gdpa) {
        gdpa = (PFN_vkGetDeviceProcAddr)id->gipa(id->instance, "vkGetDeviceProcAddr");
    }

    auto *dd = new DeviceDispatch();
    dd->device = *pDevice;
    dd->physicalDevice = physicalDevice;
    dd->instance = id->instance;
    dd->gdpa = gdpa;

#define LOAD_DEV(field, name) dd->field = (decltype(dd->field))gdpa(*pDevice, #name)
    LOAD_DEV(destroyDevice, vkDestroyDevice);
    LOAD_DEV(getDeviceQueue, vkGetDeviceQueue);
    LOAD_DEV(getDeviceQueue2, vkGetDeviceQueue2);
    LOAD_DEV(createImage, vkCreateImage);
    LOAD_DEV(destroyImage, vkDestroyImage);
    LOAD_DEV(allocateMemory, vkAllocateMemory);
    LOAD_DEV(freeMemory, vkFreeMemory);
    LOAD_DEV(bindImageMemory, vkBindImageMemory);
    LOAD_DEV(createFence, vkCreateFence);
    LOAD_DEV(destroyFence, vkDestroyFence);
    LOAD_DEV(waitForFences, vkWaitForFences);
    LOAD_DEV(resetFences, vkResetFences);
    LOAD_DEV(queueSubmit, vkQueueSubmit);
    LOAD_DEV(queueSubmit2, vkQueueSubmit2);
    LOAD_DEV(queueWaitIdle, vkQueueWaitIdle);
    LOAD_DEV(deviceWaitIdle, vkDeviceWaitIdle);
    LOAD_DEV(getAhbProps, vkGetAndroidHardwareBufferPropertiesANDROID);
#undef LOAD_DEV

    if (pCreateInfo && pCreateInfo->queueCreateInfoCount > 0 && dd->getDeviceQueue) {
        dd->defaultQueueFamily = pCreateInfo->pQueueCreateInfos[0].queueFamilyIndex;
        dd->getDeviceQueue(*pDevice, dd->defaultQueueFamily, 0, &dd->defaultQueue);
    }

    {
        std::lock_guard<std::mutex> lk(g_lock);
        g_devices[*pDevice] = dd;
        if (dd->defaultQueue) {
            g_queueToDevice[dd->defaultQueue] = *pDevice;
            if (g_queueMutexes.find(dd->defaultQueue) == g_queueMutexes.end()) {
                g_queueMutexes[dd->defaultQueue] = new std::mutex();
            }
        }
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL shim_vkDestroyDevice(
    VkDevice device, const VkAllocationCallbacks *pAllocator) {
    DeviceDispatch *dd = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_lock);
        auto it = g_devices.find(device);
        if (it != g_devices.end()) {
            dd = it->second;
            g_devices.erase(it);
        }
        for (auto qit = g_queueToDevice.begin(); qit != g_queueToDevice.end();) {
            if (qit->second == device) {
                qit = g_queueToDevice.erase(qit);
            } else {
                ++qit;
            }
        }
    }
    if (dd && dd->destroyDevice) dd->destroyDevice(device, pAllocator);
    delete dd;
}

VKAPI_ATTR void VKAPI_CALL shim_vkGetDeviceQueue(
    VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex, VkQueue *pQueue) {
    DeviceDispatch *dd = get_device_dispatch(device);
    if (!dd || !dd->getDeviceQueue) return;
    dd->getDeviceQueue(device, queueFamilyIndex, queueIndex, pQueue);
    if (pQueue && *pQueue) {
        std::lock_guard<std::mutex> lk(g_lock);
        g_queueToDevice[*pQueue] = device;
        if (g_queueMutexes.find(*pQueue) == g_queueMutexes.end()) {
            g_queueMutexes[*pQueue] = new std::mutex();
        }
    }
}

VKAPI_ATTR void VKAPI_CALL shim_vkGetDeviceQueue2(
    VkDevice device, const VkDeviceQueueInfo2 *pQueueInfo, VkQueue *pQueue) {
    DeviceDispatch *dd = get_device_dispatch(device);
    if (!dd || !dd->getDeviceQueue2) return;
    dd->getDeviceQueue2(device, pQueueInfo, pQueue);
    if (pQueue && *pQueue) {
        std::lock_guard<std::mutex> lk(g_lock);
        g_queueToDevice[*pQueue] = device;
        if (g_queueMutexes.find(*pQueue) == g_queueMutexes.end()) {
            g_queueMutexes[*pQueue] = new std::mutex();
        }
    }
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkQueueSubmit(
    VkQueue queue, uint32_t submitCount, const VkSubmitInfo *pSubmits, VkFence fence) {
    VkDevice dev = VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> lk(g_lock);
        auto it = g_queueToDevice.find(queue);
        if (it != g_queueToDevice.end()) dev = it->second;
    }
    DeviceDispatch *dd = get_device_dispatch(dev);
    if (!dd || !dd->queueSubmit) return VK_ERROR_DEVICE_LOST;
    std::lock_guard<std::mutex> qlk(*get_queue_mutex(queue));
    return dd->queueSubmit(queue, submitCount, pSubmits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkQueueSubmit2(
    VkQueue queue, uint32_t submitCount, const VkSubmitInfo2 *pSubmits, VkFence fence) {
    VkDevice dev = VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> lk(g_lock);
        auto it = g_queueToDevice.find(queue);
        if (it != g_queueToDevice.end()) dev = it->second;
    }
    DeviceDispatch *dd = get_device_dispatch(dev);
    if (!dd || !dd->queueSubmit2) return VK_ERROR_DEVICE_LOST;
    std::lock_guard<std::mutex> qlk(*get_queue_mutex(queue));
    return dd->queueSubmit2(queue, submitCount, pSubmits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkQueueWaitIdle(VkQueue queue) {
    VkDevice dev = VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> lk(g_lock);
        auto it = g_queueToDevice.find(queue);
        if (it != g_queueToDevice.end()) dev = it->second;
    }
    DeviceDispatch *dd = get_device_dispatch(dev);
    if (!dd || !dd->queueWaitIdle) return VK_ERROR_DEVICE_LOST;
    std::lock_guard<std::mutex> qlk(*get_queue_mutex(queue));
    return dd->queueWaitIdle(queue);
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkCreateXlibSurfaceKHR(
    VkInstance instance, const VkXlibSurfaceCreateInfoKHR *pCreateInfo,
    const VkAllocationCallbacks *pAllocator, VkSurfaceKHR *pSurface) {
    if (!pCreateInfo || !pSurface) return VK_ERROR_INITIALIZATION_FAILED;
    auto *surf = new X11Surface{pCreateInfo->dpy, pCreateInfo->window};
    *pSurface = reinterpret_cast<VkSurfaceKHR>(surf);
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL shim_vkDestroySurfaceKHR(
    VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks *pAllocator) {
    delete reinterpret_cast<X11Surface *>(surface);
}

VKAPI_ATTR VkBool32 VKAPI_CALL shim_vkGetPhysicalDeviceXlibPresentationSupportKHR(
    VkPhysicalDevice physicalDevice, uint32_t queueFamilyIndex, Display *dpy, VisualID visualID) {
    return VK_TRUE;
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkGetPhysicalDeviceSurfaceSupportKHR(
    VkPhysicalDevice physicalDevice, uint32_t queueFamilyIndex,
    VkSurfaceKHR surface, VkBool32 *pSupported) {
    if (pSupported) *pSupported = VK_TRUE;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
    VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,
    VkSurfaceCapabilitiesKHR *pCaps) {
    if (!pCaps) return VK_ERROR_INITIALIZATION_FAILED;
    auto *surf = reinterpret_cast<X11Surface *>(surface);

    uint16_t w = 1280, h = 720;
    uint8_t depth = 24;
    if (surf && surf->window) {
        xcb_connection_t *conn = xcb_connect(nullptr, nullptr);
        if (conn && !xcb_connection_has_error(conn)) {
            query_window_geometry(conn, static_cast<xcb_window_t>(surf->window), &w, &h, &depth);
        }
        if (conn) xcb_disconnect(conn);
    }

    memset(pCaps, 0, sizeof(*pCaps));
    pCaps->minImageCount = 2;
    pCaps->maxImageCount = 4;
    pCaps->currentExtent = {w, h};
    pCaps->minImageExtent = {1, 1};
    pCaps->maxImageExtent = {4096, 4096};
    pCaps->maxImageArrayLayers = 1;
    pCaps->supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    pCaps->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    pCaps->supportedCompositeAlpha =
        VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR | VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    pCaps->supportedUsageFlags =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT |
        VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_STORAGE_BIT;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkGetPhysicalDeviceSurfaceFormatsKHR(
    VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,
    uint32_t *pSurfaceFormatCount, VkSurfaceFormatKHR *pSurfaceFormats) {
    static const VkSurfaceFormatKHR kFormats[] = {
        {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
        {VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
        {VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
        {VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
    };
    const uint32_t total = sizeof(kFormats) / sizeof(kFormats[0]);
    if (!pSurfaceFormats) {
        *pSurfaceFormatCount = total;
        return VK_SUCCESS;
    }
    uint32_t n = std::min(*pSurfaceFormatCount, total);
    memcpy(pSurfaceFormats, kFormats, n * sizeof(VkSurfaceFormatKHR));
    *pSurfaceFormatCount = n;
    return n < total ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkGetPhysicalDeviceSurfaceCapabilities2KHR(
    VkPhysicalDevice physicalDevice, const VkPhysicalDeviceSurfaceInfo2KHR *pSurfaceInfo,
    VkSurfaceCapabilities2KHR *pSurfaceCapabilities) {
    if (!pSurfaceInfo || !pSurfaceCapabilities) return VK_ERROR_INITIALIZATION_FAILED;
    return shim_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
        physicalDevice, pSurfaceInfo->surface, &pSurfaceCapabilities->surfaceCapabilities);
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkGetPhysicalDeviceSurfaceFormats2KHR(
    VkPhysicalDevice physicalDevice, const VkPhysicalDeviceSurfaceInfo2KHR *pSurfaceInfo,
    uint32_t *pSurfaceFormatCount, VkSurfaceFormat2KHR *pSurfaceFormats) {
    if (!pSurfaceInfo || !pSurfaceFormatCount) return VK_ERROR_INITIALIZATION_FAILED;
    if (!pSurfaceFormats) {
        return shim_vkGetPhysicalDeviceSurfaceFormatsKHR(
            physicalDevice, pSurfaceInfo->surface, pSurfaceFormatCount, nullptr);
    }
    uint32_t count = *pSurfaceFormatCount;
    std::vector<VkSurfaceFormatKHR> raw(count);
    VkResult r = shim_vkGetPhysicalDeviceSurfaceFormatsKHR(
        physicalDevice, pSurfaceInfo->surface, &count, raw.data());
    if (r == VK_SUCCESS || r == VK_INCOMPLETE) {
        for (uint32_t i = 0; i < count; i++) {
            pSurfaceFormats[i].surfaceFormat = raw[i];
        }
        *pSurfaceFormatCount = count;
    }
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkGetPhysicalDeviceSurfacePresentModesKHR(
    VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,
    uint32_t *pPresentModeCount, VkPresentModeKHR *pPresentModes) {
    static const VkPresentModeKHR kModes[] = {
        VK_PRESENT_MODE_FIFO_KHR,
        VK_PRESENT_MODE_IMMEDIATE_KHR,
    };
    const uint32_t total = sizeof(kModes) / sizeof(kModes[0]);
    if (!pPresentModes) {
        *pPresentModeCount = total;
        return VK_SUCCESS;
    }
    uint32_t n = std::min(*pPresentModeCount, total);
    memcpy(pPresentModes, kModes, n * sizeof(VkPresentModeKHR));
    *pPresentModeCount = n;
    return n < total ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkCreateSwapchainKHR(
    VkDevice device, const VkSwapchainCreateInfoKHR *pCreateInfo,
    const VkAllocationCallbacks *pAllocator, VkSwapchainKHR *pSwapchain) {
    DeviceDispatch *dd = get_device_dispatch(device);
    InstanceDispatch *id = dd ? get_instance_dispatch(dd->instance) : nullptr;
    if (!dd || !id || !pCreateInfo || !dd->createImage || !dd->allocateMemory || !dd->getAhbProps) {
        LOGE("vkCreateSwapchainKHR missing required Vulkan AHB functions");
        return VK_ERROR_INITIALIZATION_FAILED;
    }

    auto *surf = reinterpret_cast<X11Surface *>(pCreateInfo->surface);
    if (!surf || !surf->window) return VK_ERROR_SURFACE_LOST_KHR;

    xcb_connection_t *conn = xcb_connect(nullptr, nullptr);
    if (!conn || xcb_connection_has_error(conn)) {
        if (conn) xcb_disconnect(conn);
        LOGE("xcb_connect failed for swapchain");
        return VK_ERROR_SURFACE_LOST_KHR;
    }
    free(xcb_dri3_query_version_reply(conn, xcb_dri3_query_version(conn, 1, 2), nullptr));
    free(xcb_present_query_version_reply(conn, xcb_present_query_version(conn, 1, 2), nullptr));

    uint16_t winW = pCreateInfo->imageExtent.width;
    uint16_t winH = pCreateInfo->imageExtent.height;
    uint8_t winDepth = 24;
    query_window_geometry(conn, static_cast<xcb_window_t>(surf->window), &winW, &winH, &winDepth);

    uint32_t w = std::max<uint32_t>(1, pCreateInfo->imageExtent.width);
    uint32_t h = std::max<uint32_t>(1, pCreateInfo->imageExtent.height);
    uint32_t imgCount = std::max<uint32_t>(2, std::min<uint32_t>(4, pCreateInfo->minImageCount));

    VkPhysicalDeviceMemoryProperties memProps{};
    id->getMemoryProperties(dd->physicalDevice, &memProps);

    auto *sc = new SwapchainState();
    sc->device = device;
    sc->surface = surf;
    sc->xcb = conn;
    sc->width = w;
    sc->height = h;
    sc->fifoPacing = (pCreateInfo->presentMode == VK_PRESENT_MODE_FIFO_KHR ||
                      pCreateInfo->presentMode == VK_PRESENT_MODE_FIFO_RELAXED_KHR);

    bool wantBgra = (pCreateInfo->imageFormat == VK_FORMAT_B8G8R8A8_UNORM ||
                     pCreateInfo->imageFormat == VK_FORMAT_B8G8R8A8_SRGB);

    constexpr uint32_t kAhbFormatBgra8888 = 5;
    for (uint32_t i = 0; i < imgCount; i++) {
        SwapchainImage sImg{};

        AHardwareBuffer_Desc ahbDesc{};
        ahbDesc.width = w;
        ahbDesc.height = h;
        ahbDesc.layers = 1;
        ahbDesc.format = wantBgra ? kAhbFormatBgra8888
                                  : AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
        ahbDesc.usage = AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER |
                        AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
                        AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN |
                        AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN;

        bool usedFallbackRgba = false;
        if (AHardwareBuffer_allocate(&ahbDesc, &sImg.ahb) != 0) {
            ahbDesc.usage = AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER |
                            AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
                            AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN;
            if (AHardwareBuffer_allocate(&ahbDesc, &sImg.ahb) != 0 && wantBgra) {
                ahbDesc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
                AHardwareBuffer_allocate(&ahbDesc, &sImg.ahb);
                usedFallbackRgba = (sImg.ahb != nullptr);
            }
        }
        if (!sImg.ahb) {
            LOGE("AHardwareBuffer_allocate failed (%ux%u)", w, h);
            destroy_swapchain_resources(dd, sc);
            delete sc;
            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }

        AHardwareBuffer_Desc realDesc{};
        AHardwareBuffer_describe(sImg.ahb, &realDesc);

        VkAndroidHardwareBufferPropertiesANDROID ahbProps{
            VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID, nullptr};
        VkResult r = dd->getAhbProps(device, sImg.ahb, &ahbProps);
        if (r != VK_SUCCESS) {
            LOGE("vkGetAndroidHardwareBufferPropertiesANDROID failed: %d", r);
            AHardwareBuffer_release(sImg.ahb);
            destroy_swapchain_resources(dd, sc);
            delete sc;
            return r;
        }

        VkExternalMemoryImageCreateInfo extImg{
            VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr,
            VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &extImg};
        ici.flags = usedFallbackRgba ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = usedFallbackRgba ? VK_FORMAT_R8G8B8A8_UNORM : pCreateInfo->imageFormat;
        ici.extent = {w, h, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = pCreateInfo->imageArrayLayers ? pCreateInfo->imageArrayLayers : 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = pCreateInfo->imageUsage | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        ici.sharingMode = pCreateInfo->imageSharingMode;
        ici.queueFamilyIndexCount = pCreateInfo->queueFamilyIndexCount;
        ici.pQueueFamilyIndices = pCreateInfo->pQueueFamilyIndices;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        r = dd->createImage(device, &ici, pAllocator, &sImg.image);
        if (r != VK_SUCCESS && (ici.usage & VK_IMAGE_USAGE_STORAGE_BIT)) {
            ici.usage &= ~VK_IMAGE_USAGE_STORAGE_BIT;
            r = dd->createImage(device, &ici, pAllocator, &sImg.image);
        }
        if (r != VK_SUCCESS) {
            LOGE("vkCreateImage (AHB swapchain) failed: %d", r);
            AHardwareBuffer_release(sImg.ahb);
            destroy_swapchain_resources(dd, sc);
            delete sc;
            return r;
        }

        VkImportAndroidHardwareBufferInfoANDROID importInfo{
            VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, nullptr, sImg.ahb};
        VkMemoryDedicatedAllocateInfo dedInfo{
            VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, &importInfo, sImg.image, VK_NULL_HANDLE};
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &dedInfo};
        mai.allocationSize = ahbProps.allocationSize;
        mai.memoryTypeIndex = pick_memory_type(
            memProps, ahbProps.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

        r = dd->allocateMemory(device, &mai, pAllocator, &sImg.memory);
        if (r != VK_SUCCESS) {
            LOGE("vkAllocateMemory (AHB import) failed: %d", r);
            dd->destroyImage(device, sImg.image, pAllocator);
            AHardwareBuffer_release(sImg.ahb);
            destroy_swapchain_resources(dd, sc);
            delete sc;
            return r;
        }

        r = dd->bindImageMemory(device, sImg.image, sImg.memory, 0);
        if (r != VK_SUCCESS) {
            LOGE("vkBindImageMemory failed: %d", r);
            dd->freeMemory(device, sImg.memory, pAllocator);
            dd->destroyImage(device, sImg.image, pAllocator);
            AHardwareBuffer_release(sImg.ahb);
            destroy_swapchain_resources(dd, sc);
            delete sc;
            return r;
        }

        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0};
        if (dd->createFence(device, &fci, nullptr, &sImg.fence) != VK_SUCCESS) {
            dd->freeMemory(device, sImg.memory, pAllocator);
            dd->destroyImage(device, sImg.image, pAllocator);
            AHardwareBuffer_release(sImg.ahb);
            destroy_swapchain_resources(dd, sc);
            delete sc;
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }

        if (!create_dri3_pixmap_for_ahb(conn, static_cast<xcb_window_t>(surf->window),
                                        sImg.ahb, static_cast<uint16_t>(w),
                                        static_cast<uint16_t>(h),
                                        realDesc.stride * 4, winDepth, &sImg.pixmap)) {
            dd->destroyFence(device, sImg.fence, nullptr);
            dd->freeMemory(device, sImg.memory, pAllocator);
            dd->destroyImage(device, sImg.image, pAllocator);
            AHardwareBuffer_release(sImg.ahb);
            destroy_swapchain_resources(dd, sc);
            delete sc;
            return VK_ERROR_SURFACE_LOST_KHR;
        }

        sc->images.push_back(sImg);
    }

    if (pCreateInfo->oldSwapchain != VK_NULL_HANDLE) {
        // Caller destroys oldSwapchain separately via vkDestroySwapchainKHR.
    }

    *pSwapchain = reinterpret_cast<VkSwapchainKHR>(sc);
    LOGI("Created DRI3 AHB swapchain: %ux%u (%zu images, depth=%u)",
         w, h, sc->images.size(), winDepth);
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL shim_vkDestroySwapchainKHR(
    VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks *pAllocator) {
    if (swapchain == VK_NULL_HANDLE) return;
    auto *sc = reinterpret_cast<SwapchainState *>(swapchain);
    destroy_swapchain_resources(get_device_dispatch(device), sc);
    delete sc;
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkGetSwapchainImagesKHR(
    VkDevice device, VkSwapchainKHR swapchain, uint32_t *pSwapchainImageCount,
    VkImage *pSwapchainImages) {
    auto *sc = reinterpret_cast<SwapchainState *>(swapchain);
    if (!sc) return VK_ERROR_DEVICE_LOST;
    uint32_t total = static_cast<uint32_t>(sc->images.size());
    if (!pSwapchainImages) {
        *pSwapchainImageCount = total;
        return VK_SUCCESS;
    }
    uint32_t n = std::min(*pSwapchainImageCount, total);
    for (uint32_t i = 0; i < n; i++) {
        pSwapchainImages[i] = sc->images[i].image;
    }
    *pSwapchainImageCount = n;
    return n < total ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkAcquireNextImageKHR(
    VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout,
    VkSemaphore semaphore, VkFence fence, uint32_t *pImageIndex) {
    auto *sc = reinterpret_cast<SwapchainState *>(swapchain);
    DeviceDispatch *dd = get_device_dispatch(device);
    if (!sc || !dd || sc->images.empty()) return VK_ERROR_DEVICE_LOST;

    uint32_t idx = sc->nextImage % static_cast<uint32_t>(sc->images.size());
    sc->nextImage = (idx + 1) % static_cast<uint32_t>(sc->images.size());
    *pImageIndex = idx;

    if (semaphore != VK_NULL_HANDLE || fence != VK_NULL_HANDLE) {
        if (!dd->defaultQueue || !dd->queueSubmit) return VK_ERROR_DEVICE_LOST;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        if (semaphore != VK_NULL_HANDLE) {
            si.signalSemaphoreCount = 1;
            si.pSignalSemaphores = &semaphore;
        }
        std::lock_guard<std::mutex> qlk(*get_queue_mutex(dd->defaultQueue));
        VkResult r = dd->queueSubmit(dd->defaultQueue, 1, &si, fence);
        if (r != VK_SUCCESS) return r;
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkAcquireNextImage2KHR(
    VkDevice device, const VkAcquireNextImageInfoKHR *pAcquireInfo, uint32_t *pImageIndex) {
    if (!pAcquireInfo) return VK_ERROR_INITIALIZATION_FAILED;
    return shim_vkAcquireNextImageKHR(
        device, pAcquireInfo->swapchain, pAcquireInfo->timeout,
        pAcquireInfo->semaphore, pAcquireInfo->fence, pImageIndex);
}

VKAPI_ATTR VkResult VKAPI_CALL shim_vkQueuePresentKHR(
    VkQueue queue, const VkPresentInfoKHR *pPresentInfo) {
    if (!pPresentInfo) return VK_ERROR_INITIALIZATION_FAILED;
    VkDevice dev = VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> lk(g_lock);
        auto it = g_queueToDevice.find(queue);
        if (it != g_queueToDevice.end()) dev = it->second;
    }
    DeviceDispatch *dd = get_device_dispatch(dev);
    if (!dd || !dd->queueSubmit || !dd->waitForFences || !dd->resetFences) {
        return VK_ERROR_DEVICE_LOST;
    }

    if (pPresentInfo->swapchainCount == 0) return VK_SUCCESS;
    auto *firstSc = reinterpret_cast<SwapchainState *>(pPresentInfo->pSwapchains[0]);
    if (!firstSc || firstSc->images.empty()) return VK_ERROR_SURFACE_LOST_KHR;

    uint32_t firstIdx = pPresentInfo->pImageIndices[0];
    if (firstIdx >= firstSc->images.size()) return VK_ERROR_OUT_OF_DATE_KHR;
    VkFence presentFence = firstSc->images[firstIdx].fence;

    {
        std::lock_guard<std::mutex> qlk(*get_queue_mutex(queue));
        dd->resetFences(dev, 1, &presentFence);
        std::vector<VkPipelineStageFlags> stages(
            pPresentInfo->waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.waitSemaphoreCount = pPresentInfo->waitSemaphoreCount;
        si.pWaitSemaphores = pPresentInfo->pWaitSemaphores;
        si.pWaitDstStageMask = stages.empty() ? nullptr : stages.data();
        VkResult r = dd->queueSubmit(queue, 1, &si, presentFence);
        if (r != VK_SUCCESS) return r;
    }
    dd->waitForFences(dev, 1, &presentFence, VK_TRUE, UINT64_MAX);

    VkResult overall = VK_SUCCESS;
    for (uint32_t i = 0; i < pPresentInfo->swapchainCount; i++) {
        auto *sc = reinterpret_cast<SwapchainState *>(pPresentInfo->pSwapchains[i]);
        uint32_t idx = pPresentInfo->pImageIndices[i];
        VkResult perResult = VK_SUCCESS;
        if (!sc || !sc->xcb || idx >= sc->images.size()) {
            perResult = VK_ERROR_SURFACE_LOST_KHR;
        } else {
            xcb_present_pixmap(
                sc->xcb,
                static_cast<xcb_window_t>(sc->surface->window),
                sc->images[idx].pixmap,
                sc->presentSerial++,
                XCB_NONE, XCB_NONE,
                0, 0,
                XCB_NONE, XCB_NONE, XCB_NONE,
                XCB_PRESENT_OPTION_ASYNC,
                0, 0, 0, 0, nullptr);
            xcb_flush(sc->xcb);
        }
        if (pPresentInfo->pResults) pPresentInfo->pResults[i] = perResult;
        if (perResult != VK_SUCCESS) overall = perResult;
    }
    if (firstSc->fifoPacing) {
        auto now = std::chrono::steady_clock::now();
        if (firstSc->lastPresent.time_since_epoch().count() != 0) {
            auto nextFrame = firstSc->lastPresent + std::chrono::microseconds(16667);
            if (now < nextFrame) {
                std::this_thread::sleep_until(nextFrame);
                now = std::chrono::steady_clock::now();
            }
        }
        firstSc->lastPresent = now;
    }
    return overall;
}

PFN_vkVoidFunction lookup_wsi_or_instance(const char *pName) {
#define RET_IF(fn) if (strcmp(pName, #fn) == 0) return (PFN_vkVoidFunction)shim_##fn
    RET_IF(vkEnumerateInstanceExtensionProperties);
    RET_IF(vkCreateInstance);
    RET_IF(vkDestroyInstance);
    RET_IF(vkEnumeratePhysicalDevices);
    RET_IF(vkEnumerateDeviceExtensionProperties);
    RET_IF(vkCreateDevice);
    RET_IF(vkDestroyDevice);
    RET_IF(vkGetDeviceQueue);
    RET_IF(vkGetDeviceQueue2);
    RET_IF(vkQueueSubmit);
    RET_IF(vkQueueSubmit2);
    RET_IF(vkQueueWaitIdle);
    RET_IF(vkCreateXlibSurfaceKHR);
    RET_IF(vkDestroySurfaceKHR);
    RET_IF(vkGetPhysicalDeviceXlibPresentationSupportKHR);
    RET_IF(vkGetPhysicalDeviceSurfaceSupportKHR);
    RET_IF(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    RET_IF(vkGetPhysicalDeviceSurfaceCapabilities2KHR);
    RET_IF(vkGetPhysicalDeviceSurfaceFormatsKHR);
    RET_IF(vkGetPhysicalDeviceSurfaceFormats2KHR);
    RET_IF(vkGetPhysicalDeviceSurfacePresentModesKHR);
    RET_IF(vkCreateSwapchainKHR);
    RET_IF(vkDestroySwapchainKHR);
    RET_IF(vkGetSwapchainImagesKHR);
    RET_IF(vkAcquireNextImageKHR);
    RET_IF(vkAcquireNextImage2KHR);
    RET_IF(vkQueuePresentKHR);
#undef RET_IF
    return nullptr;
}

}  // namespace

extern "C" {

__attribute__((visibility("default")))
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion(uint32_t *pApiVersion) {
    ensure_backend_loaded();
    if (!g_backend.gipa) return VK_ERROR_INITIALIZATION_FAILED;
    auto realFn = (PFN_vkEnumerateInstanceVersion)
        g_backend.gipa(VK_NULL_HANDLE, "vkEnumerateInstanceVersion");
    if (realFn) return realFn(pApiVersion);
    if (pApiVersion) *pApiVersion = VK_API_VERSION_1_0;
    return VK_SUCCESS;
}

__attribute__((visibility("default")))
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(
    VkInstance instance, const char *pName) {
    if (!pName) return nullptr;
    if (strcmp(pName, "vkGetInstanceProcAddr") == 0) {
        return (PFN_vkVoidFunction)&vkGetInstanceProcAddr;
    }
    if (strcmp(pName, "vkGetDeviceProcAddr") == 0) {
        return (PFN_vkVoidFunction)&vkGetDeviceProcAddr;
    }
    if (PFN_vkVoidFunction f = lookup_wsi_or_instance(pName)) {
        return f;
    }
    ensure_backend_loaded();
    if (!g_backend.gipa) return nullptr;
    return g_backend.gipa(instance, pName);
}

__attribute__((visibility("default")))
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(
    VkDevice device, const char *pName) {
    if (!pName) return nullptr;
    if (strcmp(pName, "vkGetDeviceProcAddr") == 0) {
        return (PFN_vkVoidFunction)&vkGetDeviceProcAddr;
    }
    if (PFN_vkVoidFunction f = lookup_wsi_or_instance(pName)) {
        return f;
    }
    DeviceDispatch *dd = get_device_dispatch(device);
    if (dd && dd->gdpa) return dd->gdpa(device, pName);
    ensure_backend_loaded();
    if (g_backend.gdpa) return g_backend.gdpa(device, pName);
    return nullptr;
}

}  // extern "C"
